"""Compare a working portal request locally; never log its URL or API key."""
import argparse
from datetime import datetime, timezone
from getpass import getpass
import json
from pathlib import Path
import re
import sys
import urllib.parse

from weather import atomic_json, read_json


def key_difference(url_key, literal_plus_key, local_key):
    if re.fullmatch(r'(?i)(x{3,}|\*{3,}|your[_-]?(api[_-]?)?key|<.*>)', url_key):
        return 'REDACTED_URL_VALUE'
    if url_key == local_key:
        return 'MATCH'
    if literal_plus_key == local_key:
        return 'LITERAL_PLUS_DIFFERENCE'
    if re.search(r'%[0-9a-fA-F]{2}', local_key) and urllib.parse.unquote(local_key) == url_key:
        return 'LOCAL_KEY_URL_ENCODED'
    if re.search(r'%[0-9a-fA-F]{2}', url_key) and urllib.parse.unquote(url_key) == local_key:
        return 'URL_VALUE_DOUBLE_ENCODED'
    if url_key.strip() == local_key:
        return 'URL_VALUE_SURROUNDING_WHITESPACE'
    if url_key.strip('"\'') == local_key or local_key.strip('"\'') == url_key:
        return 'SURROUNDING_QUOTES'
    if local_key.removeprefix('serviceKey=').removeprefix('ServiceKey=') == url_key:
        return 'LOCAL_PARAMETER_PREFIX'
    if url_key.casefold() == local_key.casefold():
        return 'CASE_DIFFERENCE'
    return 'DIFFERENT_VALUES'


DIFFERENCE_MESSAGES = {
    'MATCH': 'URL을 한 번 디코딩한 키와 로컬 키가 정확히 일치합니다.',
    'REDACTED_URL_VALUE': 'URL의 키 부분에 xxxx 같은 가림 문자가 있습니다. 실제 성공 요청 URL을 사용하세요.',
    'LITERAL_PLUS_DIFFERENCE': 'URL의 +를 공백으로 읽으면 다르고, +를 그대로 읽으면 일치합니다. 표기 해석 차이이며 API 인증 성공을 뜻하지는 않습니다.',
    'LOCAL_KEY_URL_ENCODED': '로컬 파일에는 URL 인코딩된 값이 있고, 이를 디코딩하면 URL의 키와 일치합니다.',
    'URL_VALUE_DOUBLE_ENCODED': 'URL의 키를 한 번 더 디코딩해야 로컬 키와 일치합니다. 이중 인코딩 가능성이 있습니다.',
    'URL_VALUE_SURROUNDING_WHITESPACE': 'URL의 키 앞뒤에 공백 문자가 있습니다.',
    'SURROUNDING_QUOTES': '키를 둘러싼 따옴표 유무가 다릅니다.',
    'LOCAL_PARAMETER_PREFIX': '로컬 키에 serviceKey= 또는 ServiceKey= 접두어가 포함됐습니다.',
    'CASE_DIFFERENCE': '키의 영문 대소문자가 다릅니다. 대소문자를 자동으로 바꾸지는 않습니다.',
    'DIFFERENT_VALUES': '확인한 표기 차이로 설명되지 않습니다. 입력된 두 값이 다르며, 복사한 위치/내용을 확인해야 합니다.',
}


def compare_request(url, local_key):
    parsed = urllib.parse.urlsplit(url.strip())
    if (parsed.scheme not in ('https', 'http') or parsed.hostname != 'apis.data.go.kr'
            or parsed.username or parsed.password or parsed.port not in (None, 80, 443)
            or parsed.path != '/1360000/VilageFcstInfoService_2.0/getUltraSrtNcst'):
        raise ValueError('정상 API 응답의 요청 URL이 아닙니다. 포털 페이지 주소가 아닌 요청 URL을 사용하세요.')
    query = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
    names = [name for name in ('serviceKey', 'ServiceKey') if name in query]
    if len(names) != 1 or len(query[names[0]]) != 1 or not query[names[0]][0]:
        raise ValueError('요청 URL에서 인증키 파라미터 하나를 확인할 수 없습니다.')
    name = names[0]
    raw_value = next(part.partition('=')[2] for part in parsed.query.split('&')
                     if urllib.parse.unquote_plus(part.partition('=')[0]) == name)
    difference = key_difference(query[name][0], urllib.parse.unquote(raw_value), local_key.strip())
    return {'host': parsed.hostname, 'path': parsed.path, 'original_scheme': parsed.scheme,
            'key_parameter': names[0], 'key_matches_local_file': query[names[0]][0] == local_key.strip(),
            'difference_kind': difference,
            'request_parameter_names': sorted(query),
            'endpoint_matches_collector': True,
            'secrets_or_full_url_saved': False, 'http_request_performed': False}


def compare_key_value(supplied_key, local_key):
    supplied_key, local_key = supplied_key.strip(), local_key.strip()
    if not supplied_key or '://' in supplied_key:
        raise ValueError('일반 인증키 값만 입력하세요.')
    return {'input_mode': 'DIRECT_KEY',
            'key_matches_local_file': supplied_key == local_key,
            'local_key_contains_control': any(ord(c) < 32 or 127 <= ord(c) <= 159 for c in local_key),
            'supplied_key_contains_control': any(ord(c) < 32 or 127 <= ord(c) <= 159 for c in supplied_key),
            'matches_after_decoding_supplied': bool(re.search(r'%[0-9a-fA-F]{2}', supplied_key))
                and urllib.parse.unquote(supplied_key) == local_key,
            'matches_after_decoding_local': bool(re.search(r'%[0-9a-fA-F]{2}', local_key))
                and urllib.parse.unquote(local_key) == supplied_key,
            'secrets_or_full_url_saved': False, 'http_request_performed': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', required=True, type=Path)
    parser.add_argument('--key-only', action='store_true', help='Compare a hidden direct key input; no URL parsing, changes, or API requests.')
    args = parser.parse_args()
    if not sys.stdin.isatty():
        raise ValueError('사용자가 보는 터미널에서만 숨김 입력을 받습니다.')
    config = read_json(args.config)
    supplied = getpass('일반 인증키 값만 붙여넣고 Enter를 누르세요 (숨김 입력): ' if args.key_only
                       else '정상 응답의 요청 URL 전체를 붙여넣고 Enter를 누르세요 (숨김 입력): ')
    key = Path(config['key_file']).read_text(encoding='utf-8-sig').strip()
    result = compare_key_value(supplied, key) if args.key_only else compare_request(supplied, key)
    result['at'] = datetime.now(timezone.utc).isoformat()
    filename = 'direct-key-comparison.json' if args.key_only else 'portal-request-comparison.json'
    atomic_json(Path(config['root']) / 'docs' / filename, result)
    if args.key_only:
        print('직접 입력한 일반 인증키와 로컬 키:', '일치' if result['key_matches_local_file'] else '불일치')
        if result['local_key_contains_control'] or result['supplied_key_contains_control']:
            print('추가 확인: 저장값 또는 입력값에 제어문자가 있습니다. Ctrl+Shift+V 또는 터미널 오른쪽 클릭으로 붙여넣으세요.')
        if result['matches_after_decoding_supplied'] or result['matches_after_decoding_local']:
            print('추가 확인: URL 인코딩을 해제하면 일치합니다.')
    else:
        print('공식 초단기실황 요청 주소: 일치')
        print('인증키 파라미터 이름:', result['key_parameter'])
        print('포털 요청의 키와 로컬 키:', '일치' if result['key_matches_local_file'] else '불일치')
        print('비교 설명:', DIFFERENCE_MESSAGES[result['difference_kind']])
    print('전체 URL과 키는 저장/출력하지 않았습니다. 키 변경이나 API 호출도 하지 않았습니다.')


if __name__ == '__main__':
    try:
        main()
    except ValueError as error:
        # Only fixed local validation messages, never URL parser error contents.
        print('요청 URL 형식을 확인할 수 없습니다. 공식 초단기실황 API의 요청 URL인지 확인해 주세요.')
        raise SystemExit(1)
    except Exception as error:
        print('비교 실패:', type(error).__name__, '(URL/키는 출력하지 않았습니다)')
        raise SystemExit(1)
