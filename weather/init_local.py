"""Initialize local settings from the downloaded official administrative grid file."""
import argparse
import hashlib
import os
from pathlib import Path
import sys
import zipfile
import xml.etree.ElementTree as ET

from weather import atomic_json, read_json


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--grid-file', required=True, type=Path)
    parser.add_argument('--admin-code', required=True)
    parser.add_argument('--root', required=True, type=Path)
    parser.add_argument('--backup-config', required=True, type=Path)
    args = parser.parse_args()
    if not args.root.is_dir():
        raise RuntimeError('먼저 secure-local.ps1로 로컬 폴더를 준비하세요')
    if (args.root / 'config.json').exists():
        raise RuntimeError('기존 지역 설정을 덮어쓰지 않습니다')
    ns = {'s': 'http://schemas.openxmlformats.org/spreadsheetml/2006/main'}
    matches = []
    with zipfile.ZipFile(args.grid_file) as package:
        shared = [''.join(x.itertext()) for x in ET.fromstring(package.read('xl/sharedStrings.xml')).findall('s:si', ns)]
        for row in ET.fromstring(package.read('xl/worksheets/sheet1.xml')).findall('.//s:row', ns):
            values = {}
            for cell in row.findall('s:c', ns):
                value = cell.find('s:v', ns)
                value = value.text if value is not None else ''
                values[''.join(c for c in cell.attrib['r'] if c.isalpha())] = shared[int(value)] if value and cell.attrib.get('t') == 's' else value
            if values.get('B') == args.admin_code:
                matches.append((row.attrib['r'], values))
    if len(matches) != 1:
        raise RuntimeError('공식 격자에서 유일한 행정구역 행을 확인하지 못했습니다')
    row_number, row = matches[0]
    region = {'name': ' '.join(row[c] for c in ('C','D','E')), 'administrative_code': row['B'],
              'nx': int(row['F']), 'ny': int(row['G'])}
    config = read_json(Path(__file__).with_name('config.example.json'))
    config.update(root=str(args.root.resolve()), db_config_file=str(args.backup_config.resolve()),
                  key_file=str(args.root.resolve() / 'kma-service-key.txt'), region=region)
    atomic_json(args.root / 'config.json', config)
    (args.root / 'docs').mkdir(exist_ok=True)
    atomic_json(args.root / 'docs/grid-provenance.json', {
        'source': 'https://www.data.go.kr/data/15084084/openapi.do',
        'attachment_id': 'FILE_000000007696658', 'guide_version': '260928', 'grid_version': '2607',
        'grid_sha256': hashlib.sha256(args.grid_file.read_bytes()).hexdigest(),
        'worksheet': 'sheet1', 'row': row_number, 'region': region,
        'scope': 'Official administrative representative point; polygon/grid intersections not established.'})
    print('공식 격자에서 지역 설정을 로컬에 저장했습니다. 인증키는 아직 입력하지 않았습니다.')


if __name__ == '__main__':
    try:
        main()
    except Exception as error:
        print('로컬 설정 실패:', type(error).__name__)
        sys.exit(1)
