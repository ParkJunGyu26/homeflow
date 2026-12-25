"""Failure tests with a virtual ESP32. See README.md.

Everything runs on 127.0.0.1 in a new temporary directory: PostgreSQL, Mosquitto, the Collector
and a device that uses the firmware's own storage code. No real device, database or broker.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import secrets
import shutil
import socket
import subprocess as sp
import sys
import tempfile
import threading
import time

import paho.mqtt.client as mqtt
import psycopg

REPO = Path(__file__).resolve().parents[2]
POSTGRES = Path('C:/Program Files/PostgreSQL/17/bin')
MOSQUITTO = Path('C:/Program Files/mosquitto')
READING, ACK, STATUS, COMMAND = ('home/livingroom/environment', 'home/livingroom/environment/ack',
                                 'home/livingroom/ac/status', 'home/livingroom/ac/command')
QUIET = dict(stdout=sp.DEVNULL, stderr=sp.DEVNULL)


def wait(condition, seconds, what):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = condition()
        if value:
            return value
        time.sleep(.05)
    raise AssertionError(f'not within {seconds} s: {what}')


def mqtt_client(port, on_message=None, topics=(), user=None, password=None, ca=None):
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id='test-' + secrets.token_hex(6))
    client.max_inflight_messages_set(1000)
    if user:
        client.username_pw_set(user, password)
    if ca:
        client.tls_set(ca)
    subscribed = threading.Event()
    refused = []
    client.on_connect = lambda c, u, f, reason, p: (refused.append(str(reason)) if reason.is_failure
                                                   else [c.subscribe(t) for t in topics] or subscribed.set())
    client.on_subscribe = lambda *a: subscribed.set()
    client.on_message = on_message
    client.reconnect_delay_set(1, 1)
    client.connect('127.0.0.1', port)
    client.loop_start()
    wait(lambda: subscribed.is_set() or refused, 10, 'MQTT connection')
    client.refused = refused
    return client


class Proxy:
    """Passes the Collector's database traffic. While hold is set, the database's answers do not get through."""

    def __init__(self, port, target):
        self.target, self.hold, self.sockets = target, False, []
        self.listener = socket.create_server(('127.0.0.1', port))
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            try:
                client, _ = self.listener.accept()
                server = socket.create_connection(('127.0.0.1', self.target))
            except OSError:
                return
            self.sockets += [client, server]
            threading.Thread(target=self.copy, args=(client, server, False), daemon=True).start()
            threading.Thread(target=self.copy, args=(server, client, True), daemon=True).start()

    def copy(self, source, target, answers):
        try:
            while data := source.recv(65536):
                while answers and self.hold:
                    time.sleep(.01)
                target.sendall(data)
        except OSError:
            pass
        source.close()
        target.close()

    def drop(self):
        for item in self.sockets:
            item.close()
        self.sockets, self.hold = [], False


class Stack:
    def __init__(self, args, proxy=False, scripts=('001_create_raw_sensor_event', '004_reliability', '005_constraints', '006_collector_role')):
        self.args, self.database_port, self.broker_port = args, args.port, args.port + 1
        self.dir = Path(tempfile.mkdtemp(prefix='homeflow-e2e-'))
        self.collector_process = self.broker_process = self.proxy = None
        self.collector_env, self.database_on, self.acks, self.clients = {}, False, [], []
        sp.run([POSTGRES / 'initdb', '-D', self.dir / 'pg', '-U', 'postgres', '-A', 'trust', '-E', 'UTF8', '--locale=C'],
               check=True, **QUIET)
        self.database_start()
        with psycopg.connect(self.dsn('postgres'), autocommit=True) as db:
            db.execute('CREATE ROLE climate_collector LOGIN')
            db.execute('CREATE DATABASE home_climate')
        for name in scripts:
            self.script(name)
        self.collector_port = self.database_port
        if proxy:
            self.collector_port = args.port + 2
            self.proxy = Proxy(self.collector_port, self.database_port)

    def script(self, name):
        sp.run([POSTGRES / 'psql', '-q', '-X', '-h', '127.0.0.1', '-p', str(self.database_port), '-U', 'postgres',
                '-d', 'home_climate', '-f', REPO / 'database' / (name + '.sql')], check=True, **QUIET)

    def dsn(self, name='home_climate'):
        return f'host=127.0.0.1 port={self.database_port} user=postgres dbname={name} connect_timeout=3'

    def sql(self, text, *values):
        with psycopg.connect(self.dsn(), autocommit=True) as db:
            cursor = db.execute(text, values or None)
            return cursor.fetchall() if cursor.description else None

    def database_start(self):
        sp.run([POSTGRES / 'pg_ctl', '-D', self.dir / 'pg', '-o', f'-p {self.database_port} -c listen_addresses=127.0.0.1',
                '-l', self.dir / 'pg.log', '-w', 'start'], check=True, **QUIET)
        self.database_on = True

    def database_stop(self, mode='fast'):
        sp.run([POSTGRES / 'pg_ctl', '-D', self.dir / 'pg', '-m', mode, '-w', 'stop'], check=True, **QUIET)
        self.database_on = False

    def broker_start(self, config=None):
        path = self.dir / 'broker.conf'
        if config or not path.exists():
            path.write_text(config or f'listener {self.broker_port} 127.0.0.1\nallow_anonymous true\n')
        self.broker_process = sp.Popen([MOSQUITTO / 'mosquitto.exe', '-c', path], **QUIET)
        def ready():
            try:
                socket.create_connection(('127.0.0.1', self.broker_port), 1).close()
                return True
            except OSError:
                assert self.broker_process.poll() is None, 'the broker did not accept its configuration'
        wait(ready, 10, 'broker')

    def collector_start(self, folder=None):
        dll = Path(folder or self.args.collector) / 'HomeClimate.Collector.dll'
        # Another APPDATA: the operating connection settings (user secrets) are out of reach.
        env = {k: v for k, v in os.environ.items() if not k.startswith(('ConnectionStrings', 'Mqtt__'))}
        env.update(APPDATA=str(self.dir / 'appdata'), Mqtt__Port=str(self.broker_port),
                   ConnectionStrings__Collector=f'Host=127.0.0.1;Port={self.collector_port};Username=climate_collector;'
                                                'Database=home_climate;Timeout=3;Command Timeout=30', **self.collector_env)
        env['ConnectionStrings__HomeClimate'] = env['ConnectionStrings__Collector']  # the name before phase 1
        self.collector_log = open(self.dir / 'collector.log', 'ab')
        self.collector_process = sp.Popen(['dotnet', dll], env=env, cwd=dll.parent, stdout=self.collector_log, stderr=self.collector_log)

    def collector_text(self):
        return (self.dir / 'collector.log').read_text(encoding='utf-8', errors='replace')

    def kill(self, name):
        process = getattr(self, name + '_process')
        process.kill()
        process.wait()

    def listen(self):
        """Every confirmation the Collector sends, whoever it is for."""
        def heard(_c, _u, message):
            self.acks.append(json.loads(message.payload))
        self.listener = mqtt_client(self.broker_port, heard, [ACK])
        self.clients.append(self.listener)
        return self.listener

    def acked(self, boot, sequence):
        return {'boot_id': boot, 'sequence': sequence} in self.acks

    def close(self, ok):
        for client in self.clients:
            client.disconnect()
            client.loop_stop()
        for name in ('collector', 'broker'):
            process = getattr(self, name + '_process')
            if process and process.poll() is None:
                self.kill(name)
        if self.proxy:
            self.proxy.listener.close()
            self.proxy.drop()
        if self.database_on:
            self.database_stop()
        if self.collector_process:
            self.collector_log.close()
        if ok:
            time.sleep(1)  # Windows releases the files of a stopped process a little later
            shutil.rmtree(self.dir, ignore_errors=True)
        else:
            print('kept for inspection:', self.dir)


class Device:
    """Sends the oldest stored reading, waits for its confirmation, sends it again: the rules of main.cpp."""

    def __init__(self, stack):
        self.stack, self.lock, self.sent = stack, threading.Lock(), {}
        self.paused, self.closed, self.drop_first, self.dropped = False, False, False, set()
        self.confirmed, self.connected = threading.Event(), False
        self.clock = int(time.time()) - 400000
        self.power_on()
        threading.Thread(target=self.loop, daemon=True).start()

    def power_on(self, synchronized=True):
        with self.lock:
            self.process = sp.Popen([self.stack.args.device, str(self.stack.dir / 'flash.bin')], stdin=sp.PIPE, stdout=sp.PIPE, text=True)
        self.boot, self.sequence = secrets.token_hex(16), 0
        if synchronized:
            self.synchronize(self.clock, 5)

    def reboot(self, synchronized=True):
        with self.lock:
            self.process.kill()
            self.process.wait()
        self.power_on(synchronized)

    def command(self, text):
        with self.lock:
            self.process.stdin.write(text + '\n')
            self.process.stdin.flush()
            return self.process.stdout.readline().strip()

    def synchronize(self, now, uptime):
        self.command(f'sync {self.boot} {now} {uptime}')

    def measure(self, count=1, shift=0, uptime=None):
        for _ in range(count):
            self.sequence += 1
            self.clock += 60
            k = len(self.sent)
            stamp = self.sequence * 60 if uptime else self.clock + shift
            assert self.command(f'append {self.boot} {self.sequence} {stamp} {200 + k % 90} {400 + k % 300}') == '1'
            self.sent[(self.boot, self.sequence)] = ((200 + k % 90) / 10, (400 + k % 300) / 10)

    def pending(self):
        return int(self.command('stats').split()[0])

    def heard(self, _c, _u, message):
        answer = json.loads(message.payload)
        key = (answer.get('boot_id'), answer.get('sequence'))
        if self.drop_first and key not in self.dropped:
            self.dropped.add(key)
            return
        if self.command(f'ack {key[0]} {key[1]}') == '1':
            self.confirmed.set()

    def loop(self):
        client, pause = None, .5
        while not self.closed:
            try:
                if client is None:
                    client = mqtt_client(self.stack.broker_port, self.heard, [ACK])
                text = 'none' if self.paused or not client.is_connected() else self.command('peek')
                if text == 'none':
                    time.sleep(.05)
                    continue
                self.confirmed.clear()
                client.publish(READING, text)
                pause = .5 if self.confirmed.wait(pause) else min(pause * 2, 4)
            except (OSError, AssertionError, ValueError):
                time.sleep(.2)
        if client:
            client.disconnect()
            client.loop_stop()

    def close(self):
        self.closed = True
        time.sleep(.3)
        self.process.kill()

    def check(self, name, extra=''):
        rows = self.stack.sql("""SELECT boot_id::text, sequence, temperature::float8, humidity::float8 FROM iot.raw_sensor_event
                                 WHERE quality_status='VALID' AND device_id='livingroom-esp32-01'""")
        stored = {(boot.replace('-', ''), sequence, t, h) for boot, sequence, t, h in rows}
        expected = {(*key, *value) for key, value in self.sent.items()}
        clean = self.stack.sql("SELECT count(*), count(DISTINCT (boot_id, sequence)) FROM iot.reading WHERE device_id='livingroom-esp32-01'")[0]
        print(f'{name}: measured={len(expected)} raw_rows={len(rows)} clean={clean[0]} lost={len(expected - stored)} '
              f'wrong={len(stored - expected)} on_device={self.pending()} {extra}', flush=True)
        assert stored == expected and clean == (len(expected), len(expected)) and self.pending() == 0


def start(args, proxy=False):
    stack = Stack(args, proxy)
    stack.broker_start()
    stack.collector_start()
    stack.listen()
    device = Device(stack)
    device.measure()
    wait(lambda: device.pending() == 0, 30, 'first reading')
    return stack, device


def upgrade(args):
    """The order of the plan, and back, with the Collector of the commit before phase 1."""
    stack = Stack(args, scripts=('001_create_raw_sensor_event',))
    device = None
    try:
        stack.sql('GRANT USAGE ON SCHEMA iot TO climate_collector; GRANT ALL ON iot.raw_sensor_event TO climate_collector')
        stack.broker_start()
        stack.listen()
        stack.collector_start(args.old_collector)
        device = Device(stack)

        def readings(step):
            device.measure(5)
            wait(lambda: device.pending() == 0, 40, step)
            empty = stack.sql('SELECT count(*) FROM iot.raw_sensor_event WHERE to_jsonb(raw_sensor_event) ->> %s IS NULL', 'boot_id')[0][0]
            print(f'  {step}: 5 more readings stored and answered, rows without boot_id {empty}', flush=True)
            return empty

        assert readings('before') == 5
        stack.script('004_reliability')
        assert readings('004 with the old Collector') == 10
        assert stack.sql('SELECT count(*) FROM iot.reading_legacy')[0][0] == 0
        stack.script('006_collector_role')
        stack.kill('collector')
        stack.collector_start()
        assert readings('new Collector') == 10
        stack.script('005_constraints')
        assert readings('005 fills them in') == 0
        device.check('after the upgrade')
        stack.kill('collector')
        stack.sql('ALTER TABLE iot.raw_sensor_event DROP CONSTRAINT raw_valid_is_complete, DROP CONSTRAINT raw_invalid_has_reason; DROP VIEW iot.reading, iot.reading_legacy')
        stack.collector_start(args.old_collector)
        assert readings('back to the old Collector') == 5
        stack.script('004_reliability')
        stack.script('005_constraints')
        stack.kill('collector')
        stack.collector_start()
        assert readings('and forward again') == 0
        device.check('T-upgrade there, back and there again')
        return stack, device
    except BaseException:
        if device:
            device.close()
        stack.close(False)
        raise


def outages(args, stack, device):
    slowest = 0
    for number in range(1, args.rounds + 1):
        for what, stop, resume in (('collector', lambda: stack.kill('collector'), stack.collector_start),
                                   ('database', stack.database_stop, stack.database_start),
                                   ('broker', lambda: stack.kill('broker'), stack.broker_start)):
            if args.only not in (None, what):
                continue
            before = len(stack.acks)
            stop()
            end = time.monotonic() + args.seconds
            for _ in range(10):
                device.measure()
                time.sleep(args.seconds / 10)
            time.sleep(max(0, end - time.monotonic()))
            assert device.pending() == 10 and len(stack.acks) == before
            resume()
            begin = time.monotonic()
            wait(lambda: device.pending() == 0, 120, f'recovery after {what} stop')
            took = time.monotonic() - begin
            slowest = max(slowest, took)
            print(f'  round {number}, {what} off for {args.seconds:.0f} s: 10 readings kept, all stored {took:.1f} s after the restart', flush=True)
    device.check('T4 outages', f'slowest_recovery={slowest:.1f}s')


def answers(args, stack, device):
    device.drop_first = True
    device.measure(20)
    wait(lambda: device.pending() == 0, 60, 'readings with lost answers')
    device.drop_first = False
    copies = stack.sql('SELECT count(*) FROM iot.raw_sensor_event')[0][0] - len(device.sent)
    device.check('T5 20 answers lost', f'copies_in_raw={copies}')
    assert copies >= 20

    device.paused = True
    time.sleep(.5)
    old = device.boot
    device.reboot()
    device.measure(150)
    fakes = ([dict(boot_id=old, sequence=i % 21 + 1) for i in range(100)]             # late, from the earlier start
             + [dict(boot_id=device.boot, sequence=i + 2) for i in range(100)]        # later readings
             + [dict(boot_id=secrets.token_hex(16), sequence=1) for _ in range(100)]  # another device or start
             + [dict(boot_id=device.boot, sequence=-1 - i) for i in range(100)])      # impossible numbers
    for fake in fakes:
        stack.listener.publish(ACK, json.dumps(fake))
    wait(lambda: len(stack.acks) >= 400 and stack.acks[-1] == fakes[-1], 15, 'fake answers delivered')
    time.sleep(.5)
    print(f'T20 400 wrong answers: readings deleted={150 - device.pending()}')
    assert device.pending() == 150
    device.paused = False
    wait(lambda: device.pending() == 0, 60, 'normal answers')

    device.paused = True
    device.reboot(synchronized=False)
    first = device.boot
    device.measure(70, uptime=True)
    device.reboot(synchronized=False)
    second, started = device.boot, device.clock
    device.measure(10, uptime=True)
    device.synchronize(started + 630, 630)
    device.paused = False
    wait(lambda: device.pending() == 0, 60, 'readings without a time')
    unknown = stack.sql("SELECT count(*) FROM iot.reading WHERE boot_id=%s AND time_quality='UNKNOWN' AND event_time IS NULL AND seconds_since_boot=sequence*60", first)[0][0]
    estimated = stack.sql("SELECT count(*) FROM iot.reading WHERE boot_id=%s AND time_quality='ESTIMATED' AND extract(epoch FROM event_time)=%s+sequence*60", second, started)[0][0]
    print(f'T22 no time: UNKNOWN without an invented time {unknown}/70, ESTIMATED with the right time {estimated}/10')
    assert (unknown, estimated) == (70, 10)

    device.reboot()
    device.measure(5)
    device.measure(10, shift=-3600)
    ahead = int(time.time()) + 3600 - device.clock
    device.measure(10, shift=ahead)
    device.measure(5)
    device.synchronize(device.clock, 5000)
    wait(lambda: device.pending() == 0, 60, 'wrong clock')
    found = dict(stack.sql("""SELECT CASE WHEN sequence BETWEEN 6 AND 25 THEN 'wrong' ELSE 'right' END || ' ' || time_quality, count(*)
                              FROM iot.reading WHERE boot_id=%s GROUP BY 1""", device.boot))
    print('T26 clock one hour behind and ahead:', found)
    assert found == {'wrong SUSPECT': 20, 'right SYNCED': 10}
    device.check('all answers')

    for boot in (secrets.token_hex(16), secrets.token_hex(16)):
        for _ in range(15):
            stack.listener.publish(STATUS, json.dumps(dict(device_id='livingroom-esp32-01', boot_id=boot, stored_readings=1)))
    stack.listener.publish(STATUS, 'not json')
    device.measure()
    wait(lambda: device.pending() == 0, 20, 'reading after a bad status')
    rows = stack.sql('SELECT count(*) FROM iot.device_status_log')[0][0]
    print(f'status: 30 reports of 2 starts stored as {rows} rows')
    assert rows == 2


def bad_values():
    good = dict(device_id='"d"', boot_id='"0123456789abcdef0123456789abcdef"', event_time='"2026-12-24T00:00:00Z"',
                temperature='20.1', humidity='50.0', sequence='1')

    def message(more='', **changes):
        return ('{' + ','.join(f'"{k}":{v}' for k, v in {**good, **changes}.items() if v) + more + '}').encode()

    stored, quarantined, kept = 'VALID, answered', 'quarantined, answered', 'quarantined, NOT answered'
    return [('empty', b'', kept),  # first, because the Collector compares with the previous one
            ('good', message(), stored), ('temperature 200', message(temperature='200'), stored),
            ('extra field', message(',"clock":"SYNCED"'), stored), ('same key twice', message(',"sequence":2'), stored),
            ('time is text', message(event_time='"yesterday"'), quarantined),
            ('year 0001', message(event_time='"0001-01-01T00:00:00+14:00"'), quarantined),
            ('year 9999', message(event_time='"9999-12-31T23:59:59-14:00"'), quarantined),
            ('huge temperature', message(temperature='1e400'), quarantined),
            ('temperature null', message(temperature='null'), quarantined),
            ('NUL in device_id', message(device_id='"a\\u0000b"'), kept), ('lone surrogate', message(device_id='"\\ud800"'), kept),
            ('sequence too large', message(sequence='99999999999999999999'), kept), ('sequence 0', message(sequence='0'), kept),
            ('sequence negative', message(sequence='-5'), kept), ('boot_id wrong', message(boot_id='"xyz"'), kept),
            ('boot_id missing', message(boot_id=None), kept), ('half a message', message()[:70], kept),
            ('NUL bytes', b'\0\0\0', kept)]


def values(args, stack, device):
    problems, counts = [], {}
    for name, payload, expected in bad_values():
        acks, rows = len(stack.acks), stack.sql('SELECT count(*) FROM iot.raw_sensor_event')[0][0]
        stack.listener.publish(READING, payload)
        wait(lambda: stack.sql('SELECT count(*) FROM iot.raw_sensor_event')[0][0] == rows + 1, 10, name)
        time.sleep(.15)
        quality, raw, reason = stack.sql('SELECT quality_status, raw_payload, parse_error FROM iot.raw_sensor_event ORDER BY ingest_id DESC LIMIT 1')[0]
        result = ('VALID' if quality == 'VALID' else 'quarantined') + (', answered' if len(stack.acks) == acks + 1 else ', NOT answered')
        counts[result] = counts.get(result, 0) + 1
        if result != expected or bytes(raw) != payload or (quality != 'VALID' and not reason):
            problems.append((name, result, reason))
    print('T6 19 values:', counts, 'problems:', problems)
    assert not problems

    rows = stack.sql('SELECT count(*) FROM iot.raw_sensor_event')[0][0]
    for _ in range(50):
        stack.listener.publish(READING, b'{"broken":')
    device.measure()  # a good reading afterwards is not held up
    wait(lambda: device.pending() == 0, 10, 'good reading after 50 broken ones')
    added = stack.sql('SELECT count(*) FROM iot.raw_sensor_event')[0][0] - rows
    print(f'same broken message 50 times: {added - 1} row, warning in the log: {"10 more times" in stack.collector_text()}')
    assert added == 2 and '10 more times' in stack.collector_text()

    lines = Path(args.messages).read_text().splitlines()
    acks = len(stack.acks)
    for start_at in range(0, len(lines), 50):
        for line in lines[start_at:start_at + 50]:
            stack.listener.publish(READING, line)
        wait(lambda: len(stack.acks) - acks >= min(start_at + 50, len(lines)), 20, 'answers to firmware messages')
    refused = stack.sql("SELECT count(*) FROM iot.raw_sensor_event WHERE quality_status<>'VALID' AND device_id='livingroom-esp32-01'")[0][0]
    print(f'messages made by the firmware code: {len(lines)}, refused {refused}')
    assert refused == 0
    stack.sql("DELETE FROM iot.raw_sensor_event WHERE device_id='livingroom-esp32-01'")
    device.sent.clear()

    boot = secrets.token_hex(16)
    for sequence in range(1, 21):
        for temperature in (20.0, 25.0):
            stack.listener.publish(READING, json.dumps(dict(device_id='pair', boot_id=boot, sequence=sequence, humidity=50, clock='SYNCED',
                event_time=time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()), temperature=temperature)))
    wait(lambda: stack.sql("SELECT count(*) FROM iot.raw_sensor_event WHERE device_id='pair'")[0][0] == 40, 20, 'pairs')
    found = dict(stack.sql("SELECT identity, count(*) FROM iot.reading WHERE device_id='pair' GROUP BY 1"))
    print('T13 20 numbers with two values each:', found)
    assert found == {'CONFLICT': 20}


def faults(args, stack, device):
    table = 'iot.raw_sensor_event'
    refuse = "CREATE FUNCTION iot.refuse() RETURNS trigger LANGUAGE plpgsql AS $$BEGIN RAISE EXCEPTION 'test' USING ERRCODE='{}'; END$$;" \
             f'CREATE TRIGGER refuse BEFORE INSERT ON {table} FOR EACH ROW EXECUTE FUNCTION iot.refuse()'
    accept = f'DROP TRIGGER refuse ON {table}; DROP FUNCTION iot.refuse()'
    cut = "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE usename='climate_collector'"
    cases = [('database stopped', None, None),
             ('table missing', f'ALTER TABLE {table} RENAME TO hidden', 'ALTER TABLE iot.hidden RENAME TO raw_sensor_event'),
             ('read-only', f'ALTER ROLE climate_collector SET default_transaction_read_only=on; {cut}', f'ALTER ROLE climate_collector RESET default_transaction_read_only; {cut}'),
             ('no permission', f'REVOKE INSERT ON {table} FROM climate_collector', f'GRANT INSERT ON {table} TO climate_collector'),
             ('disk full (53100)', refuse.format('53100'), accept),
             ('constraint (23514)', f'ALTER TABLE {table} ADD CONSTRAINT refuse CHECK (false) NOT VALID', f'ALTER TABLE {table} DROP CONSTRAINT refuse'),
             ('number range (22003)', refuse.format('22003'), accept)]
    for number, (name, apply, restore) in enumerate(cases, 1):
        stack.sql(apply) if apply else stack.database_stop()
        time.sleep(.3)
        acks, boot = len(stack.acks), secrets.token_hex(16)
        bad = json.dumps(dict(device_id='bad', boot_id=boot, sequence=number))  # identified, but without a measurement
        device.measure(3)
        for _ in range(5):
            stack.listener.publish(READING, bad)
            time.sleep(1)
        during = len(stack.acks) - acks
        assert during == 0 and device.pending() == 3, (name, during)
        stack.sql(restore) if restore else stack.database_start()
        def recovered():
            stack.listener.publish(READING, bad)
            time.sleep(.5)
            return stack.acked(boot, number) and device.pending() == 0
        wait(recovered, 60, name)
        kept = stack.sql("SELECT count(*) FROM iot.raw_sensor_event WHERE quality_status='INVALID_DATA' AND boot_id=%s", boot)[0][0]
        print(f'  {name}: answers during the fault 0, afterwards 3 readings and the quarantined value stored ({kept} copies)', flush=True)
        assert kept >= 1
    device.check('T7, T23 database faults')


def commit(args, stack, device):
    for number in range(1, args.rounds + 1):
        blocker = psycopg.connect(stack.dsn())
        blocker.execute('LOCK TABLE iot.raw_sensor_event IN SHARE MODE')
        device.measure()
        key = (device.boot, device.sequence)
        wait(lambda: stack.sql("SELECT 1 FROM pg_stat_activity WHERE usename='climate_collector' AND wait_event_type='Lock' AND query LIKE 'INSERT%%raw_sensor_event%%'"), 30, 'INSERT waiting')
        stack.database_stop('immediate')
        blocker.close()
        time.sleep(.3)
        assert not stack.acked(*key), 'answered without a commit'
        stack.database_start()
        wait(lambda: device.pending() == 0, 60, 'reading after the crash')
        assert stack.acked(*key)
    device.check(f'T8 {args.rounds} database crashes before the commit', 'answers_without_commit=0')


def confirm(args, stack, device):
    for number in range(1, args.rounds + 1):
        device.measure()  # opens the Collector's connection
        wait(lambda: device.pending() == 0, 30, 'warm-up')
        stack.proxy.hold = True
        device.measure()
        key = (device.boot, device.sequence)
        wait(lambda: stack.sql('SELECT 1 FROM iot.raw_sensor_event WHERE boot_id=%s AND sequence=%s', *key), 20, 'commit')
        assert not stack.acked(*key) and device.pending() == 1
        stack.kill('collector')
        stack.proxy.drop()
        stack.collector_start()
        wait(lambda: device.pending() == 0, 60, 'second copy')
    copies = stack.sql('SELECT count(*) FROM iot.raw_sensor_event')[0][0] - len(device.sent)
    device.check(f'T18 {args.rounds} Collector crashes between commit and answer', f'copies_in_raw={copies}')
    assert copies >= args.rounds


def broker(args, stack, _device):
    """The files of deploy/mosquitto as they are, except ports, directory and one extra account that sees everything."""
    folder = stack.dir / 'homeflow'
    folder.mkdir()
    openssl = shutil.which('openssl') or 'C:/Program Files/Git/usr/bin/openssl.exe'
    ssl = lambda *a: sp.run([openssl, *map(str, a)], check=True, cwd=folder, **QUIET)
    ssl('req', '-x509', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-keyout', 'ca.key', '-out', 'ca.crt', '-days', '2', '-subj', '/CN=test CA')
    ssl('req', '-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:prime256v1', '-nodes', '-keyout', 'server.key', '-out', 'server.csr', '-subj', '/CN=localhost')
    (folder / 'san').write_text('subjectAltName=IP:127.0.0.1,DNS:localhost')
    ssl('x509', '-req', '-in', 'server.csr', '-CA', 'ca.crt', '-CAkey', 'ca.key', '-CAcreateserial', '-days', '2', '-extfile', 'san', '-out', 'server.crt')
    users = {name: secrets.token_hex(12) for name in ('device-livingroom', 'collector', 'control-api', 'auditor')}
    for index, (name, password) in enumerate(users.items()):
        sp.run([MOSQUITTO / 'mosquitto_passwd.exe', '-b', *(['-c'] if index == 0 else []), folder / 'passwords', name, password], check=True, **QUIET)
    for name in ('acl', 'acl-step'):
        (folder / name).write_text((REPO / 'deploy/mosquitto' / name).read_text(encoding='utf-8') + '\nuser auditor\ntopic read #\n')
    plain, tls, ca = stack.broker_port, stack.args.port + 3, str(folder / 'ca.crt')

    def configure(name):
        text = (REPO / 'deploy/mosquitto' / name).read_text(encoding='utf-8')
        for old, new in (('C:/Program Files/mosquitto/homeflow', folder.as_posix()), ('listener 1883 127.0.0.1\n', 'listener 1883\n'),
                         ('listener 1883\n', f'listener {plain} 127.0.0.1\n'), ('listener 8883\n', f'listener {tls} 127.0.0.1\n')):
            assert old in text or '127.0.0.1' in old, old
            text = text.replace(old, new)
        assert folder.as_posix() in text and 'Program Files' not in ''.join(l for l in text.splitlines() if not l.startswith('#'))
        if stack.broker_process and stack.broker_process.poll() is None:
            stack.kill('broker')
        stack.broker_start(text)

    login = lambda name: dict(user=name, password=users[name])
    encrypted = dict(ca=ca)

    def refused(port, **how):
        try:
            client = mqtt_client(port, **how)
        except OSError:
            return True
        client.disconnect()
        client.loop_stop()
        return bool(client.refused)

    def together(calls):
        """Independent checks at the same time; every sender has its own mark."""
        with ThreadPoolExecutor(6) as pool:
            return {name: job.result() for name, job in [(name, pool.submit(call)) for name, call in calls.items()]}

    def delivered(topic, port, **how):
        """20 messages from one account: how many reach a subscriber that may see everything?"""
        got, mark = [], secrets.token_hex(8)
        audit = mqtt_client(plain, lambda c, u, m: got.append(1) if m.payload.decode(errors='replace') == mark else None, ['#'], **login('auditor'))
        client = mqtt_client(port, **how)
        for _ in range(20):
            client.publish(topic, mark)
        time.sleep(.7)
        for c in (client, audit):
            c.disconnect()
            c.loop_stop()
        return len(got)

    def overheard(topic, sender, port, **how):
        """Does this account receive what another one may send?"""
        got = []
        client = mqtt_client(port, lambda *a: got.append(1), [topic], **how)
        other = mqtt_client(tls, **login(sender), **encrypted)
        for _ in range(20):
            other.publish(topic, 'x')
        time.sleep(.7)
        for c in (client, other):
            c.disconnect()
            c.loop_stop()
        return len(got)

    wrong = dict(user='device-livingroom', password='wrong')
    configure('windows-step.conf')
    result = together(dict(
        old_firmware_reading=lambda: delivered(READING, plain), old_firmware_can_be_answered=lambda: delivered(ACK, plain, **login('collector')),
        new_firmware_reading=lambda: delivered(READING, tls, **login('device-livingroom'), **encrypted),
        collector_sends_command=lambda: delivered(COMMAND, plain, **login('collector')),
        anonymous_tls_refused=lambda: refused(tls, **encrypted), wrong_password_refused=lambda: refused(tls, **wrong, **encrypted) and refused(plain, **wrong)))
    print('step configuration:', result, flush=True)
    assert list(result.values()) == [20, 20, 20, 0, True, True]

    configure('windows-final.conf')
    allowed = together(dict(device_reading=lambda: delivered(READING, tls, **login('device-livingroom'), **encrypted),
                            device_status=lambda: delivered(STATUS, tls, **login('device-livingroom'), **encrypted),
                            collector_answer=lambda: delivered(ACK, plain, **login('collector')),
                            web_command=lambda: delivered(COMMAND, plain, **login('control-api'))))
    print('final configuration, allowed (of 20):', allowed, flush=True)
    blocked = together({f'{who} -> {topic}': lambda topic=topic, port=port, who=who, extra=extra: delivered(topic, port, **login(who), **extra)
                        for who, port, extra, topics in (('collector', plain, {}, (COMMAND, READING, STATUS)), ('control-api', plain, {}, (READING, ACK, STATUS)),
                                                         ('device-livingroom', tls, encrypted, (COMMAND, ACK))) for topic in topics})
    heard = {'web reads measurements': overheard(READING, 'device-livingroom', plain, **login('control-api')),
             'collector reads commands': overheard(COMMAND, 'control-api', plain, **login('collector'))}
    print('T9 blocked, messages that arrived (of 20 each):', blocked, heard, flush=True)
    ways = [(plain, {}), (tls, encrypted), (plain, wrong), (tls, dict(**wrong, **encrypted))]
    logins = sum(together({(i, n): lambda port=port, how=how: refused(port, **how) for i, (port, how) in enumerate(ways) for n in range(20)}).values())
    print(f'T9 anonymous or wrong password refused: {logins}/80', flush=True)
    assert set(allowed.values()) == {20} and not any(blocked.values()) and not any(heard.values()) and logins == 80

    # The real Collector with its account, and a device on TLS: stored and answered.
    stack.collector_env = dict(Mqtt__Username='collector', Mqtt__Password=users['collector'])
    stack.collector_start()
    answers_heard, boot = [], secrets.token_hex(16)
    unit = mqtt_client(tls, lambda c, u, m: answers_heard.append(json.loads(m.payload)), [ACK], **login('device-livingroom'), **encrypted)
    stack.clients.append(unit)
    message = json.dumps(dict(device_id='livingroom-esp32-01', boot_id=boot, sequence=1, temperature=20, humidity=50, clock='SYNCED', event_time='2026-12-24T00:00:00Z'))
    def answered():
        unit.publish(READING, message)
        time.sleep(1)
        return {'boot_id': boot, 'sequence': 1} in answers_heard
    wait(answered, 30, 'answer over TLS')
    unit.publish(STATUS, json.dumps(dict(device_id='livingroom-esp32-01', boot_id=boot)))
    wait(lambda: stack.sql('SELECT count(*) FROM iot.device_status_log')[0][0] == 1, 10, 'status')
    print('Collector with its account: reading stored and answered over TLS, status stored')


def restore(args, stack, _device):
    """The backup tool with test keys: encrypt, decrypt, restore into another PostgreSQL, compare."""
    sys.path.insert(0, str(REPO / 'backup'))
    import backup
    stack.script('002_create_control')
    stack.script('003_create_weather')
    stack.sql("""INSERT INTO iot.raw_sensor_event (mqtt_topic, received_at, raw_payload, quality_status, device_id, boot_id, sequence, event_time, temperature, humidity, clock_state)
                 SELECT 't', now(), convert_to('{"n":' || n || '}', 'UTF8'), 'VALID', 'd', gen_random_uuid(), n, now(), 20.1, 50, 'SYNCED' FROM generate_series(1, 5000) n""")
    root, tools = stack.dir / 'backup', Path(args.backup_tools)
    for name in ('runs', 'work'):
        (root / name).mkdir(parents=True)
    age = next(tools.glob('age-*'))
    sp.run([age / 'age-keygen.exe', '-o', root / 'test.key'], check=True, **QUIET)
    (root / 'recipients.txt').write_bytes(sp.run([age / 'age-keygen.exe', '-y', root / 'test.key'], check=True, capture_output=True).stdout)
    config = dict(root=str(root), postgres_bin=str(POSTGRES), credentials={}, age=str(age / 'age.exe'), identity=str(root / 'test.key'),
                  recipients=str(root / 'recipients.txt'), rclone=str(next(tools.glob('rclone-*')) / 'rclone.exe'),
                  rclone_config=str(root / 'none.conf'), remote_name='none', remote_folder='none', retention_days=30, minimum_free_bytes=1)
    os.environ.update(PGHOST='127.0.0.1', PGPORT=str(stack.database_port), PGUSER='postgres', PGDATABASE='home_climate')
    before = stack.sql('SELECT array_agg(datname ORDER BY datname) FROM pg_database')
    code = backup.execute_run(config, verify=True)
    record = json.loads(next((root / 'runs').glob('*/run.json')).read_text(encoding='utf-8'))
    print('backup exit', code, record.get('failure'), record['table_counts'])
    print('restored into:', record['verification_databases'][0]['server'], record['verification_databases'][0]['status'],
          '| source server has the same databases:', before == stack.sql('SELECT array_agg(datname ORDER BY datname) FROM pg_database'),
          '| temporary files left:', len(list((root / 'work').iterdir())))
    assert code == 0 and record['verification_databases'][0]['status'] == 'VERIFIED'
    assert before == stack.sql('SELECT array_agg(datname ORDER BY datname) FROM pg_database') and not list((root / 'work').iterdir())

    # A difference must be found: the same dump, compared with a manifest that expects one other row.
    with backup.work_directory(root) as work:
        manifest = backup.source_snapshot(config, work, dict(run_id='x'))
        manifest['tables']['iot.raw_sensor_event']['sha256'] = '0' * 64
        try:
            backup.restore_dump(config, work, manifest, dict(run_id='x'), 'LOCAL')
        except RuntimeError:
            print('a changed row is found')
        else:
            raise AssertionError('a changed row was not found')


def main():
    cases = dict(outages=outages, answers=answers, values=values, faults=faults, commit=commit, confirm=confirm, broker=broker, restore=restore, upgrade=None)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('case', choices=cases)
    parser.add_argument('--port', type=int, required=True, help='first of four free ports')
    parser.add_argument('--device')
    parser.add_argument('--collector')
    parser.add_argument('--old-collector', help='build of the Collector before phase 1, for upgrade')
    parser.add_argument('--only', choices=('collector', 'database', 'broker'), help='for outages')
    parser.add_argument('--messages', help='file written by test_reading_message.exe')
    parser.add_argument('--backup-tools', help='folder with age and rclone')
    parser.add_argument('--rounds', type=int, default=3)
    parser.add_argument('--seconds', type=float, default=5)
    args = parser.parse_args()
    ok, stack, device = False, None, None
    begin = time.monotonic()
    try:
        if args.case in ('broker', 'restore'):
            stack = Stack(args)
        elif args.case == 'upgrade':
            stack, device = upgrade(args)
        else:
            stack, device = start(args, proxy=args.case == 'confirm')
        if cases[args.case]:
            cases[args.case](args, stack, device)
        ok = True
        print(f'PASSED {args.case} in {time.monotonic() - begin:.0f} s')
    finally:
        if device:
            device.close()
        if stack:
            stack.close(ok)


if __name__ == '__main__':
    main()
