"""Explicit isolated DB verification. No weather fixtures are inserted into home_climate."""
import argparse
from datetime import datetime, timedelta, timezone
import json
from pathlib import Path
import uuid

import psycopg
from psycopg import sql

import weather
from test_weather import BASE, body, reply


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', type=Path, required=True)
    args = parser.parse_args()
    config = weather.validate_config(weather.read_json(args.config))
    source = weather.connection_info(config)
    target = 'hc_weather_verify_' + datetime.now(timezone.utc).strftime('%Y%m%d%H%M%S') + '_' + uuid.uuid4().hex[:8]
    if target == source['dbname'] or not target.startswith('hc_weather_verify_'):
        raise RuntimeError('검증 DB 이름 경계 오류')
    with psycopg.connect(**dict(source, dbname='postgres'), autocommit=True) as admin:
        admin.execute(sql.SQL('CREATE DATABASE {} TEMPLATE template0').format(sql.Identifier(target)))
        admin.execute(sql.SQL('REVOKE CONNECT ON DATABASE {} FROM PUBLIC').format(sql.Identifier(target)))
        admin.execute(sql.SQL('COMMENT ON DATABASE {} IS {}').format(sql.Identifier(target),
                      sql.Literal('Isolated weather fixture tests. Not production observations.')))
    with psycopg.connect(**dict(source, dbname=target), autocommit=True) as conn:
        conn.execute((weather.PROJECT / 'database/003_create_weather.sql').read_text(encoding='utf-8'))
        conn.execute((weather.PROJECT / 'database/001_create_raw_sensor_event.sql').read_text(encoding='utf-8'))
    test_config = dict(config, region={'nx': 50, 'ny': 100})
    report = {'database': target, 'fixture': True, 'checks': []}
    with psycopg.connect(**dict(source, dbname=target)) as conn:
        good = reply(body())
        parsed = weather.parse_reply(good, BASE, 50, 100)
        first = weather.store(conn, test_config, BASE, good, parsed)
        second = weather.store(conn, test_config, BASE, good, parsed)
        assert first['observation_inserted'] and not second['observation_inserted']
        assert conn.execute('SELECT count(*) FROM weather.observation').fetchone()[0] == 1
        assert conn.execute('SELECT count(*) FROM weather.api_fetch').fetchone()[0] == 2
        assert bytes(conn.execute('SELECT raw_response FROM weather.api_fetch WHERE fetch_id=%s', (first['fetch_id'],)).fetchone()[0]) == good.body
        report['checks'].append('Duplicate fetch preserved twice; observation counted once; response bytes match')
        assert weather.eligibility(conn, test_config, BASE, BASE) == 'ALREADY_STORED'
        missing_base = BASE + timedelta(hours=1)
        invalid = reply(b'<response><header><resultCode>03</resultCode></header></response>')
        value = weather.parse_reply(invalid, missing_base, 50, 100)
        weather.store(conn, test_config, missing_base, invalid, value)
        assert conn.execute('SELECT count(*) FROM weather.observation').fetchone()[0] == 1
        assert weather.eligibility(conn, test_config, missing_base, BASE + timedelta(minutes=1)) == 'WAIT_RETRY'
        for _ in range(2):
            weather.store(conn, test_config, missing_base, invalid, value)
        assert weather.eligibility(conn, test_config, missing_base, BASE + timedelta(minutes=40)) == 'ATTEMPT_LIMIT'
        report['checks'].append('API failure raw preserved, no zero observations, retry interval and attempt limit enforced')
        transport = weather.Reply(BASE, BASE, None, None, 'TRANSPORT_ERROR')
        weather.store(conn, test_config, missing_base, transport, weather.parse_reply(transport, missing_base, 50, 100))
        assert conn.execute("SELECT raw_response IS NULL FROM weather.api_fetch WHERE status='TRANSPORT_ERROR'").fetchone()[0]
        report['checks'].append('Transport failure recorded without invented response/value')
        comparison = conn.execute((weather.PROJECT / 'weather/latest_comparison.sql').read_text(encoding='utf-8'),
                                  {'device_id': config['device_id'], 'source': weather.SOURCE, 'nx': 50, 'ny': 100}).fetchone()[0]
        assert comparison['indoor'] is None and comparison['outdoor']['temperature'] == 18.4
        assert 'base_age_seconds' in comparison['outdoor'] and 'fetch_age_seconds' in comparison['outdoor']
        report['checks'].append('Read-only latest comparison reports absent indoor as null and separate outdoor ages')
    report.update(status='PASSED', verified_at=datetime.now(timezone.utc).isoformat())
    weather.atomic_json(Path(config['root']) / 'docs/database-verification.json', report)
    print(json.dumps(report, ensure_ascii=False))


if __name__ == '__main__':
    try:
        main()
    except Exception as error:
        print('격리 DB 검증 실패:', type(error).__name__)
        raise SystemExit(1)
