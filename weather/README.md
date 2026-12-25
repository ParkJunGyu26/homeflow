# 외부 날씨 수집

ESP32/MQTT/Collector와 독립적인 Python 수집기다. 센서 Raw와 제어에는 쓰지 않는다.
기상청 출처: [단기예보 조회서비스](https://www.data.go.kr/data/15084084/openapi.do).
초단기실황은 주거지 센서 측정값이 아니라 예보구역 대표 AWS 관측값이다.

## 설정과 실행

`config.example.json`은 실제 키·거주지 정보가 없는 예시다. 실제 config/키/로그/지역 확인 기록은
Git 밖의 사용자 전용 `HomeClimateWeather` 폴더에 둔다. DB 인증은 기존 보호된 백업 설정을 참조한다.
`requirements.txt`의 psycopg만 필요하며 HTTP/JSON/XML은 Python 표준 라이브러리를 사용한다.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File weather/set-api-key.ps1
.\.venv\Scripts\python.exe weather/weather.py collect-once --config "$env:LOCALAPPDATA/HomeClimateWeather/config.json"
.\.venv\Scripts\python.exe weather/weather.py latest --config "$env:LOCALAPPDATA/HomeClimateWeather/config.json"
```

키는 Decoding 값을 대화형 입력한다. VS Code 터미널에서는 `Ctrl+Shift+V` 또는 우클릭으로 붙여넣는다.
Encoding 값을 붙여넣으면 percent encoding을 한 번 해제하며, 키의 `+` 문자는 그대로 보존한다.
제어 문자·내부 공백·따옴표·전체 URL은 거부한다. 기존 키 교체는 `set-api-key.ps1 -Replace`를 사용한다.
명령줄·Git·로그에 키를 넣지 않는다. 기본 provider는 공공데이터포털이다.
최신 첨부 가이드의 API허브 주소/authKey와 공공데이터포털의 `serviceKey`는 구분한다.
공공데이터포털 인증 파라미터는 사용자가 실제 성공한 요청의 소문자 `serviceKey`를 사용한다.
기관이 다른 키를 자동으로 다른 endpoint에 재전송하지 않는다. provider 변경은 발급 기관 확인 후 명시적으로 한다.
HTTPS 인증서 검증을 유지하고 redirect/HTTP fallback은 허용하지 않는다.

## 시각과 주기

공식 260928 가이드 기준 초단기실황은 매시 정각 생성, 10분 이후 제공, 10분마다 최신 정보 갱신이다.
기본은 15분 지연을 두고 **시간당 하나의 기준시각**을 수집한다. PC 작업은 5분마다 실행 여부를 확인하고,
이미 저장된 기준시각은 API를 조회하지 않는다. 실패 시 최소 10분 간격, 기준시각당 최대 3회 시도한다.
PC 종료/절전 중 자료를 수집했다고 기록하지 않는다. 과거 공백 자동 backfill은 하지 않는다.

실제 API 응답과 DB 저장을 검증한 뒤 다음 명령으로 `HomeClimate-Weather` 작업을 등록한다.
로그인 시와 5분 간격으로 확인하며 기존 같은 이름의 작업은 덮어쓰지 않는다.
로그는 사용자 전용 폴더의 `status.json`과 `events.jsonl`에 남는다.
등록 성공과 실제 실행 성공은 작업 스케줄러의 실행 결과로 각각 확인한다.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File weather/register-task.ps1
Get-ScheduledTaskInfo -TaskName HomeClimate-Weather
```

- `requested_base_at`: 조회하려고 요청한 자료 기준시각. 실패해도 요청 정보는 남는다.
- `observed_at`: 응답의 baseDate/baseTime과 요청을 대조한 자료 기준시각(KST→timestamptz).
- `requested_at`/`received_at`: HTTP 조회 시작/본문 수신 완료 시각.
- `created_at`: DB INSERT 시각. 기준시각과 조회시각을 같은 의미로 해석하지 않는다.

## 저장과 중복

- `weather.api_fetch`: 원본 응답 bytea, SHA-256, endpoint(키/쿼리 제외), 격자, 시각, 오류를 append-only 보존한다.
- `weather.observation`: 기온 T1H/습도 REH와 원본 fetch 참조. `(source,nx,ny,observed_at)` UNIQUE.
- 같은 기준시각을 반복 조회해도 관측은 한 행이며 원본 조회 기록은 각각 남는다. 처음 수락한 관측은 덮어쓰지 않는다.
- 시간별 최초 수락 자료를 사용하는 정책이다. 같은 발표의 이후 수정값을 자동 반영하는 기능은 없다.
- 결측 코드(±900 이상), 비수치, 범위 밖 습도는 NULL이며 `MISSING_VALUES`다. 0도/습도0%는 유효 값으로 처리한다.
- 실패/불완전/다른 격자·시각 응답은 관측 행을 만들지 않고 원문/상태만 보존한다.

`latest_comparison.sql`과 `latest` 명령은 실내/외 최신 값, 각 기준·수신시각과 age를 읽기 전용으로 제공한다.
시각이 다른 최신 값의 비교이므로 동시 측정이나 인과관계로 해석하지 않는다. 임의의 stale 임계값은 정하지 않았다.
API/웹 재시작 없이 CLI로 조회한다. 웹 통합 소스와 빌드 검증은 준비했으며 현재 운영 API에는 아직 적용하지 않았다.
상세: 날씨 웹 통합 기록. 웹은 저장된 DB만 읽고 기상청을 추가 호출하지 않는다.

## 백업 및 검증

DB 준비는 `database/003_create_weather.sql`만 적용하고 기존 백업의 OS 잠금을 사용해 DDL과 백업을 직렬화한다.
백업은 전체 DB를 dump하고 모든 사용자 테이블을 프로파일링하므로 날씨 두 테이블도 포함된다.
운영 DB에 합성 날씨를 넣지 않는다. fixture 검증은 별도의 `hc_weather_verify_*` DB에서만 한다.
API 실제 조회/운영 날씨 INSERT/스케줄 실행은 인증키 준비 후 각각 검증한다.
Linux에서도 같은 Python과 외부 설정을 사용할 수 있으며 Windows 작업 스케줄러는 Windows 전용이다.
