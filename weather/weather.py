"""Hourly KMA observations. No MQTT, Serial, IR or writes to sensor Raw."""
from __future__ import annotations

import argparse
from dataclasses import dataclass
from datetime import datetime, timedelta, timezone
from decimal import Decimal, InvalidOperation
import hashlib
import json
import os
from pathlib import Path
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

import psycopg

PROJECT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(PROJECT / 'backup'))
from backup import atomic_json, credentials, exclusive_lock, read_json

KST = timezone(timedelta(hours=9))
SOURCE = 'KMA_ULTRA_SRT_NCST'
PROVIDERS = {
    'data_go_kr': ('https://apis.data.go.kr/1360000/VilageFcstInfoService_2.0/getUltraSrtNcst', 'serviceKey'),
    'kma_api_hub': ('https://apihub.kma.go.kr/api/typ02/openApi/VilageFcstInfoService_2.0/getUltraSrtNcst', 'authKey'),
}


def utcnow():
    return datetime.now(timezone.utc)


def latest_base(at, delay_minutes):
    if at.tzinfo is None or not 10 <= delay_minutes <= 59:
        raise ValueError('발표 시각 설정 오류')
    return (at.astimezone(KST) - timedelta(minutes=delay_minutes)).replace(minute=0, second=0, microsecond=0)


def validate_config(config):
    region = config.get('region', {})
    if not isinstance(region.get('nx'), int) or not isinstance(region.get('ny'), int):
        raise ValueError('공식 격자 확인이 필요합니다')
    if not 1 <= region['nx'] <= 149 or not 1 <= region['ny'] <= 253:
        raise ValueError('격자 범위 오류')
    if config.get('provider') not in PROVIDERS:
        raise ValueError('인증키 발급 기관을 확인하세요')
    if not 10 <= config['availability_delay_minutes'] <= 59:
        raise ValueError('발표 후 대기 시간 오류')
    if not 1 <= config['max_attempts_per_base'] <= 6 or not 5 <= config['retry_interval_minutes'] <= 60:
        raise ValueError('재시도 설정 오류')
    if not 1 <= config['timeout_seconds'] <= 60:
        raise ValueError('HTTP 시간 제한 오류')
    return config


def connection_info(config):
    return credentials(read_json(config['db_config_file']))


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        # An API key in a query string must never be forwarded to another host.
        return None


@dataclass
class Reply:
    requested_at: datetime
    received_at: datetime
    http_status: int | None
    body: bytes | None
    error: str | None = None


def fetch(config, base, key):
    endpoint, parameter = PROVIDERS[config['provider']]
    params = {parameter: key, 'dataType': 'JSON', 'numOfRows': 1000, 'pageNo': 1,
              'base_date': base.strftime('%Y%m%d'), 'base_time': base.strftime('%H00'),
              'nx': config['region']['nx'], 'ny': config['region']['ny']}
    request = urllib.request.Request(endpoint + '?' + urllib.parse.urlencode(params),
                                     headers={'User-Agent': 'HomeClimateWeather/1.0'})
    started = utcnow()
    # Default TLS verification remains enabled. No HTTP fallback or trust-all.
    try:
        with urllib.request.build_opener(NoRedirect()).open(request, timeout=config['timeout_seconds']) as response:
            body = response.read()
            return Reply(started, utcnow(), response.status, body)
    except urllib.error.HTTPError as error:
        try:
            body = error.read()
            return Reply(started, utcnow(), error.code, body, 'HTTP_ERROR')
        except (TimeoutError, OSError):
            return Reply(started, utcnow(), error.code, None, 'TRANSPORT_ERROR')
    except (urllib.error.URLError, TimeoutError, OSError):
        # Exception strings can contain the URL including the key. Never log them.
        return Reply(started, utcnow(), None, None, 'TRANSPORT_ERROR')


def measurement(value, humidity=False):
    if value is None or str(value).strip() == '':
        return None
    try:
        number = Decimal(str(value))
    except InvalidOperation:
        return None
    # Official missing codes include values >=900 or <=-900.
    if not number.is_finite() or abs(number) >= 900 or (humidity and not 0 <= number <= 100):
        return None
    return float(number)


def parse_reply(reply, base, nx, ny):
    result = {'status': reply.error or 'INVALID_RESPONSE', 'error_code': reply.error,
              'result_code': None, 'observation': None}
    if reply.body is None:
        return result
    try:
        document = json.loads(reply.body.decode('utf-8-sig'))
        gateway = document.get('OpenAPI_ServiceResponse', {}).get('cmmMsgHeader', {})
        if gateway:
            code = str(gateway.get('returnReasonCode', 'UNRECOGNIZED'))
            error = str(gateway.get('errMsg', 'API_RESULT_ERROR'))
            return dict(result, status='HTTP_ERROR' if reply.http_status != 200 else 'API_ERROR',
                        result_code=code if re.fullmatch(r'[A-Za-z0-9_-]{1,32}', code) else 'UNRECOGNIZED',
                        error_code=error if re.fullmatch(r'[A-Z0-9_]{1,64}', error) else 'API_RESULT_ERROR')
        header = document['response']['header']
        code = str(header['resultCode'])
        result['result_code'] = code if re.fullmatch(r'[A-Za-z0-9_-]{1,32}', code) else 'UNRECOGNIZED'
        if reply.http_status != 200:
            return dict(result, status='HTTP_ERROR', error_code='HTTP_ERROR')
        if code != '00':
            return dict(result, status='API_ERROR', error_code='API_RESULT_ERROR')
        body = document['response']['body']
        items = body['items']['item']
        if not isinstance(items, list) or int(body['totalCount']) != len(items) or not items:
            raise ValueError('incomplete response')
        values = {}
        for item in items:
            if (str(item['baseDate']), str(item['baseTime']), int(item['nx']), int(item['ny'])) != (
                    base.strftime('%Y%m%d'), base.strftime('%H00'), nx, ny):
                raise ValueError('response does not match request')
            category = item['category']
            if category in values:
                raise ValueError('repeated category')
            values[category] = item.get('obsrValue')
        temperature = measurement(values.get('T1H'))
        humidity = measurement(values.get('REH'), humidity=True)
        return dict(result, status='FETCHED', error_code=None, observation={
            'temperature': temperature, 'humidity': humidity,
            'quality_status': 'VALID' if temperature is not None and humidity is not None else 'MISSING_VALUES'})
    except (ValueError, TypeError, KeyError, UnicodeError, AttributeError):
        # Authentication errors can be XML even when JSON was requested.
        try:
            root = ET.fromstring(reply.body)
            code = root.findtext('.//resultCode') or root.findtext('.//returnReasonCode')
            if code is not None:
                return dict(result, status='HTTP_ERROR' if reply.http_status != 200 else 'API_ERROR',
                            result_code=code if re.fullmatch(r'[A-Za-z0-9_-]{1,32}', code) else 'UNRECOGNIZED',
                            error_code='API_RESULT_ERROR')
        except ET.ParseError:
            pass
        return dict(result, status='HTTP_ERROR' if reply.http_status != 200 else 'INVALID_RESPONSE',
                    error_code='INVALID_RESPONSE')


def store(connection, config, base, reply, parsed):
    region = config['region']
    endpoint = PROVIDERS[config['provider']][0]  # No query string or key is stored.
    fetch_id = connection.execute('''
        INSERT INTO weather.api_fetch(source,endpoint,nx,ny,requested_base_at,requested_at,received_at,
            http_status,raw_response,response_sha256,result_code,status,error_code)
        VALUES (%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s) RETURNING fetch_id
    ''', (SOURCE, endpoint, region['nx'], region['ny'], base, reply.requested_at, reply.received_at,
          reply.http_status, reply.body, hashlib.sha256(reply.body).hexdigest() if reply.body is not None else None,
          parsed['result_code'], parsed['status'], parsed['error_code'])).fetchone()[0]
    inserted = False
    if parsed['observation'] is not None:
        value = parsed['observation']
        inserted = connection.execute('''
            INSERT INTO weather.observation(source,nx,ny,observed_at,temperature,humidity,quality_status,first_fetch_id)
            VALUES (%s,%s,%s,%s,%s,%s,%s,%s)
            ON CONFLICT(source,nx,ny,observed_at) DO NOTHING RETURNING observation_id
        ''', (SOURCE, region['nx'], region['ny'], base, value['temperature'], value['humidity'],
              value['quality_status'], fetch_id)).fetchone() is not None
    return {'fetch_id': fetch_id, 'observation_inserted': inserted, 'status': parsed['status'],
            'result_code': parsed['result_code'], 'base_at': base.isoformat()}


def eligibility(connection, config, base, at):
    region = config['region']
    args = (SOURCE, region['nx'], region['ny'], base)
    if connection.execute('SELECT 1 FROM weather.observation WHERE source=%s AND nx=%s AND ny=%s AND observed_at=%s', args).fetchone():
        return 'ALREADY_STORED'
    count, last = connection.execute('''SELECT count(*),max(requested_at) FROM weather.api_fetch
        WHERE source=%s AND nx=%s AND ny=%s AND requested_base_at=%s''', args).fetchone()
    if count >= config['max_attempts_per_base']:
        return 'ATTEMPT_LIMIT'
    if last is not None and at - last < timedelta(minutes=config['retry_interval_minutes']):
        return 'WAIT_RETRY'
    return 'DUE'


def collect_once(config):
    at = utcnow()
    base = latest_base(at, config['availability_delay_minutes'])
    key_path = Path(config['key_file'])
    if not key_path.exists() or not key_path.read_text(encoding='utf-8-sig').strip():
        return {'status': 'PENDING_API_KEY', 'base_at': base.isoformat()}
    key = key_path.read_text(encoding='utf-8-sig').strip()
    if any(ord(c) < 32 or 127 <= ord(c) <= 159 for c in key):
        return {'status': 'INVALID_LOCAL_API_KEY', 'reason': 'CONTROL_CHARACTER', 'base_at': base.isoformat()}
    if re.search(r'%[0-9A-Fa-f]{2}', key):
        raise ValueError('일반 인증키 Decoding을 입력하세요')
    with psycopg.connect(**connection_info(config)) as connection:
        connection.execute('SET TRANSACTION READ ONLY')
        reason = eligibility(connection, config, base, at)
    if reason != 'DUE':
        return {'status': reason, 'base_at': base.isoformat()}
    reply = fetch(config, base, key)
    parsed = parse_reply(reply, base, config['region']['nx'], config['region']['ny'])
    with psycopg.connect(**connection_info(config)) as connection:
        result = store(connection, config, base, reply, parsed)
    return result


def prepare_database(config):
    # DDL must not race the scheduled exported-snapshot backup.
    backup_config = read_json(config['db_config_file'])
    with exclusive_lock(backup_config['root']) as acquired:
        if not acquired:
            raise RuntimeError('백업 실행 중입니다. 완료 후 다시 시도하세요')
        with psycopg.connect(**connection_info(config), autocommit=True) as connection:
            connection.execute((PROJECT / 'database/003_create_weather.sql').read_text(encoding='utf-8'))
    return {'status': 'WEATHER_SCHEMA_READY'}


def compare_latest(config):
    with psycopg.connect(**connection_info(config)) as connection:
        connection.execute('SET TRANSACTION READ ONLY')
        connection.execute("SET LOCAL TIME ZONE 'UTC'")
        return connection.execute((PROJECT / 'weather/latest_comparison.sql').read_text(encoding='utf-8'),
                                  {'device_id': config['device_id'], 'source': SOURCE,
                                   'nx': config['region']['nx'], 'ny': config['region']['ny']}).fetchone()[0]


def record_event(config, value):
    root = Path(config['root'])
    value = {'at': utcnow().isoformat(), **value}
    with (root / 'events.jsonl').open('a', encoding='utf-8') as stream:
        stream.write(json.dumps(value, ensure_ascii=False, default=str) + '\n')
    state = read_json(root / 'status.json', {})
    state['last_execution'] = value
    if value.get('status') == 'FETCHED':
        state['last_fetch_success'] = value
    elif value.get('status') in ('API_ERROR', 'HTTP_ERROR', 'TRANSPORT_ERROR', 'INVALID_RESPONSE', 'INVALID_LOCAL_API_KEY', 'ERROR'):
        state['last_failure'] = value
    atomic_json(root / 'status.json', state)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=('prepare-db', 'collect-once', 'latest', 'status'))
    parser.add_argument('--config', type=Path, required=True)
    args = parser.parse_args()
    config = validate_config(read_json(args.config))
    if args.command == 'latest':
        print(json.dumps(compare_latest(config), ensure_ascii=False, indent=2, default=str))
        return 0
    if args.command == 'status':
        print(json.dumps(read_json(Path(config['root']) / 'status.json', {}), ensure_ascii=False, indent=2))
        return 0
    with exclusive_lock(config['root']) as acquired:
        if not acquired:
            print('SKIPPED_ALREADY_RUNNING')
            return 0
        try:
            result = prepare_database(config) if args.command == 'prepare-db' else collect_once(config)
            record_event(config, result)
            print(json.dumps(result, ensure_ascii=False))
            return 1 if result['status'] in ('API_ERROR','HTTP_ERROR','TRANSPORT_ERROR','INVALID_RESPONSE','INVALID_LOCAL_API_KEY') else 0
        except Exception as error:
            record_event(config, {'status': 'ERROR', 'error_type': type(error).__name__})
            print('날씨 작업 실패. 인증정보를 포함하지 않는 로컬 상태 기록을 확인하세요.')
            return 1


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except Exception as error:
        print('날씨 설정 오류:', type(error).__name__)
        raise SystemExit(1)
