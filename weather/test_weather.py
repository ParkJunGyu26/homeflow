"""Offline tests. Fixtures are not real KMA observations."""
from datetime import datetime, timezone
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import urllib.parse

import weather
from compare_portal_request import compare_request, compare_key_value


BASE = datetime(2026, 10, 11, 4, tzinfo=weather.KST)


def body(temperature='18.4', humidity='70', **overrides):
    items = [{'baseDate': BASE.strftime('%Y%m%d'), 'baseTime': BASE.strftime('%H00'),
              'nx': 50, 'ny': 100, 'category': c, 'obsrValue': v}
             for c, v in [('T1H', temperature), ('REH', humidity)]]
    for item in items:
        item.update(overrides)
    return json.dumps({'response': {'header': {'resultCode': '00'},
                                  'body': {'items': {'item': items}, 'totalCount': len(items)}}}).encode()


def reply(data):
    return weather.Reply(BASE, BASE, 200, data)


class WeatherTests(unittest.TestCase):
    def test_direct_key_comparison_does_not_apply_url_plus_rules(self):
        result = compare_key_value(' synthetic+/=\r\n', 'synthetic+/=')
        self.assertTrue(result['key_matches_local_file'])
        self.assertFalse(result['http_request_performed'])
        self.assertNotIn('synthetic', json.dumps(result))
        encoded = compare_key_value('synthetic%2B%2F%3D', 'synthetic+/=')
        self.assertFalse(encoded['key_matches_local_file'])
        self.assertTrue(encoded['matches_after_decoding_supplied'])
        self.assertFalse(compare_key_value('first', 'second')['key_matches_local_file'])
        with self.assertRaises(ValueError):
            compare_key_value('https://apis.data.go.kr/?serviceKey=synthetic', 'synthetic')
        self.assertTrue(compare_key_value('synthetic', '\x16')['local_key_contains_control'])

    def test_working_portal_url_comparison_never_returns_key(self):
        url = 'https://apis.data.go.kr/1360000/VilageFcstInfoService_2.0/getUltraSrtNcst?serviceKey=synthetic%2B%2F%3D&nx=60&ny=127'
        value = compare_request(url, 'synthetic+/=')
        self.assertTrue(value['key_matches_local_file'])
        self.assertNotIn('synthetic', json.dumps(value))
        self.assertNotIn(url, json.dumps(value))
        self.assertFalse(compare_request(url, 'different')['key_matches_local_file'])
        for invalid in ('https://another.invalid/?serviceKey=synthetic', url + '&ServiceKey=second', url + '&serviceKey=second'):
            with self.assertRaises(ValueError):
                compare_request(invalid, 'synthetic')

    def test_previous_day_before_availability(self):
        value = datetime(2026, 10, 10, 15, 14, tzinfo=timezone.utc)
        self.assertEqual(weather.latest_base(value, 15).isoformat(), '2026-10-10T23:00:00+09:00')
        self.assertEqual(weather.latest_base(value.replace(minute=15), 15).isoformat(), '2026-10-11T00:00:00+09:00')

    def test_url_mismatch_reasons_do_not_expose_keys(self):
        endpoint = 'https://apis.data.go.kr/1360000/VilageFcstInfoService_2.0/getUltraSrtNcst?serviceKey='
        cases = [
            ('synthetic%2B%2F%3D', 'synthetic+/=', 'MATCH'),
            ('xxxx', 'synthetic+/=', 'REDACTED_URL_VALUE'),
            ('synthetic+/=', 'synthetic+/=', 'LITERAL_PLUS_DIFFERENCE'),
            ('synthetic%2B%2F%3D', 'synthetic%2B%2F%3D', 'LOCAL_KEY_URL_ENCODED'),
            ('synthetic%252B%252F%253D', 'synthetic+/=', 'URL_VALUE_DOUBLE_ENCODED'),
            ('%20synthetic%20', 'synthetic', 'URL_VALUE_SURROUNDING_WHITESPACE'),
            ('%22synthetic%22', 'synthetic', 'SURROUNDING_QUOTES'),
            ('synthetic', 'serviceKey=synthetic', 'LOCAL_PARAMETER_PREFIX'),
            ('SYNTHETIC', 'synthetic', 'CASE_DIFFERENCE'),
            ('synthetic', 'different', 'DIFFERENT_VALUES'),
        ]
        for url_value, local_key, expected in cases:
            with self.subTest(reason=expected):
                result = compare_request(endpoint + url_value, local_key)
                self.assertEqual(result['difference_kind'], expected)
                serialized = json.dumps(result)
                self.assertNotIn('synthetic', serialized.lower())
                self.assertNotIn(endpoint + url_value, serialized)

    def test_zero_is_valid_missing_is_not_zero(self):
        for value in ('-999', '999', '-900', '900', 'NaN', 'Infinity', '', None, 'missing'):
            self.assertIsNone(weather.measurement(value))
        self.assertEqual(weather.measurement('0'), 0)
        self.assertEqual(weather.measurement('0', humidity=True), 0)
        self.assertIsNone(weather.measurement('101', humidity=True))

    def test_xml_auth_error_is_not_an_observation(self):
        original = b'<OpenAPI_ServiceResponse><cmmMsgHeader><returnReasonCode>30</returnReasonCode></cmmMsgHeader></OpenAPI_ServiceResponse>'
        incoming = reply(original)
        value = weather.parse_reply(incoming, BASE, 50, 100)
        self.assertEqual(value['status'], 'API_ERROR')
        self.assertEqual(value['result_code'], '30')
        self.assertIsNone(value['observation'])
        self.assertEqual(incoming.body, original)

    def test_gateway_json_http_error_retains_safe_codes(self):
        original = b'{"OpenAPI_ServiceResponse":{"cmmMsgHeader":{"errMsg":"SERVICE_KEY_IS_NULL","returnReasonCode":"20"}}}'
        incoming = weather.Reply(BASE, BASE, 401, original, 'HTTP_ERROR')
        value = weather.parse_reply(incoming, BASE, 50, 100)
        self.assertEqual(value['status'], 'HTTP_ERROR')
        self.assertEqual(value['result_code'], '20')
        self.assertEqual(value['error_code'], 'SERVICE_KEY_IS_NULL')
        self.assertIsNone(value['observation'])
        self.assertEqual(incoming.body, original)

    def test_grid_and_time_must_match_request(self):
        for override in ({'nx': 51}, {'baseTime': '0300'}, {'baseDate': '20261010'}):
            self.assertEqual(weather.parse_reply(reply(body(**override)), BASE, 50, 100)['status'], 'INVALID_RESPONSE')

    def test_truncated_and_duplicate_categories_are_rejected(self):
        doc = json.loads(body())
        doc['response']['body']['totalCount'] = 8
        self.assertEqual(weather.parse_reply(reply(json.dumps(doc).encode()), BASE, 50, 100)['status'], 'INVALID_RESPONSE')
        doc['response']['body']['totalCount'] = 2
        doc['response']['body']['items']['item'][1]['category'] = 'T1H'
        self.assertEqual(weather.parse_reply(reply(json.dumps(doc).encode()), BASE, 50, 100)['status'], 'INVALID_RESPONSE')

    def test_missing_field_remains_null(self):
        value = weather.parse_reply(reply(body(humidity='-999')), BASE, 50, 100)['observation']
        self.assertEqual(value['temperature'], 18.4)
        self.assertIsNone(value['humidity'])
        self.assertEqual(value['quality_status'], 'MISSING_VALUES')

    def test_key_encoded_once_and_https_endpoint(self):
        config = {'provider': 'data_go_kr', 'region': {'nx': 50, 'ny': 100}, 'timeout_seconds': 20}
        with patch.object(weather.urllib.request, 'build_opener') as opener:
            response = opener.return_value.open.return_value.__enter__.return_value
            response.status, response.read.return_value = 200, body()
            weather.fetch(config, BASE, 'synthetic+/=')
            request = opener.return_value.open.call_args.args[0]
            self.assertTrue(request.full_url.startswith('https://apis.data.go.kr/'))
            self.assertEqual(urllib.parse.parse_qs(urllib.parse.urlsplit(request.full_url).query)['serviceKey'], ['synthetic+/='])
        self.assertIsNone(weather.NoRedirect().redirect_request(None, None, 302, '', {}, 'https://another.invalid/'))

    def test_missing_key_never_calls_http_or_db(self):
        with tempfile.TemporaryDirectory(prefix='hc-weather-test-') as directory:
            config = {'key_file': str(Path(directory) / 'missing'), 'availability_delay_minutes': 15}
            with patch.object(weather, 'fetch') as http, patch.object(weather.psycopg, 'connect') as db:
                self.assertEqual(weather.collect_once(config)['status'], 'PENDING_API_KEY')
            http.assert_not_called()
            db.assert_not_called()

    def test_control_character_key_never_calls_http_or_db(self):
        with tempfile.TemporaryDirectory(prefix='hc-weather-test-') as directory:
            path = Path(directory) / 'invalid-key.txt'
            path.write_text('\x16', encoding='utf-8')
            config = {'key_file': str(path), 'availability_delay_minutes': 15}
            with patch.object(weather, 'fetch') as http, patch.object(weather.psycopg, 'connect') as db:
                self.assertEqual(weather.collect_once(config)['status'], 'INVALID_LOCAL_API_KEY')
            http.assert_not_called()
            db.assert_not_called()


if __name__ == '__main__':
    unittest.main(verbosity=2)
