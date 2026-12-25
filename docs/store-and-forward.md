# ESP32 자체 저장과 재전송 — 2026-12-23

> 2026-12-23 첫 적용 당시의 기록입니다. 이후 실제 장치에서 서버 약 19시간 중단과 24시간 연속 측정을 확인했고, DB에는 `boot_id` 열을 추가했습니다(`database/004_reliability.sql`). 최신 결과는 [README](../README.md)를 보세요.

노트북(서버 노트북)을 하루 종일 켜 둘 수 없으므로, ESP32가 측정값을 먼저 저장하고 노트북이 켜졌을 때 보낸다.
**실제 ESP32에서 저장, 재부팅 후 보존, 운영 DB로의 전송까지 확인했다. 실제 전원 차단은 아직 확인하지 않았다.**

## 동작

```text
측정 → 플래시에 저장 → MQTT 발행 → Collector가 DB에 INSERT → 확인 응답 → ESP32에서 삭제
                         ↑                                        │
                         └── 응답이 없으면 같은 값을 다시 발행 ←──┘
```

| 항목 | 내용 |
|---|---|
| 저장 위치 | 기본 파티션 표에 있던 미사용 1.4MB 영역. 파일 시스템 없이 순환 기록 |
| 용량 | 44,577건 = 60초 주기 약 31일. 가득 차면 오래된 값부터 버리고 개수를 기록 |
| 식별자 | `boot_id` + `sequence`. 센서 payload에 `boot_id`를 추가 |
| 확인 응답 | `home/livingroom/environment/ack`에 `{"boot_id": "...", "sequence": 1}` |
| 재전송 간격 | 5초에서 시작해 두 배씩, 최대 60초 |
| 시각 없음 | 부팅 후 NTP 응답 전 값은 RAM에 60건까지 두었다가 시각을 계산해 저장 |

**확인 응답을 DB INSERT 뒤에 보내는 이유.** MQTT QoS 1의 응답은 Broker가 받았다는 뜻일 뿐이다.
Broker만 켜져 있고 Collector가 꺼져 있으면, ESP32는 값을 지웠는데 DB에는 없는 상태가 된다.
DB 저장을 확인한 뒤 지우면 Broker·Collector·DB 중 무엇이 멈춰도 값이 ESP32에 남는다.

**중복은 생길 수 있다.** 확인 응답이 사라지면 같은 값을 다시 보내므로 Raw에 두 행이 남는다.
분석할 때 다음과 같이 한 행만 고른다.

```sql
SELECT DISTINCT ON (device_id, convert_from(raw_payload, 'UTF8')::jsonb ->> 'boot_id', sequence) *
FROM iot.raw_sensor_event
WHERE quality_status = 'VALID'
ORDER BY device_id, convert_from(raw_payload, 'UTF8')::jsonb ->> 'boot_id', sequence, ingest_id;
```

이전 펌웨어의 행은 `boot_id`가 없어 서로 다른 부팅의 같은 `sequence`가 합쳐진다. 새 펌웨어 이후의 데이터에만 사용한다.

## 변경한 파일

- `device/esp32/include/reading_store.h`: 저장소. Arduino에 의존하지 않아 PC에서 같은 코드를 시험한다.
- `device/esp32/src/main.cpp`: 저장, 발행, 확인 응답 처리. 상태 메시지에 `stored_readings`, `dropped_readings` 추가.
- `collector/dotnet/Worker.cs`, `SensorReading.cs`: INSERT 후 확인 응답. `boot_id`가 없는 이전 형식에는 응답하지 않는다.
- `deploy/mosquitto/acl`, `deploy/validation/acl`: 확인 응답 토픽 권한.

DB 스키마는 바꾸지 않았다. `boot_id`는 원문(`raw_payload`)에 보존된다.

## 시험 결과

### 저장소 (PC, 모의 플래시)

`device/esp32/test/host/test_reading_store.cpp`. 컴파일 방법은 파일 첫머리에 있다.

| 시험 | 결과 |
|---|---|
| 임의 시점 정전 15,000회 (쓰기·지우기 도중 포함) | 저장에 성공한 최근 값(용량 이내)의 유실 0건 |
| 12시간 중단 (720건, 중간 재부팅 포함) | 720건 모두 순서대로 전송 |
| 용량 초과 | 오래된 값부터 버리고 개수가 재부팅 후에도 유지 |
| 90일 연속 기록 | 구역당 지우기 약 3회 |
| 고의로 망가뜨린 코드 4종 | 모두 시험에서 검출 |

### 전체 연결 (임시 Mosquitto·PostgreSQL, 실제 Collector)

ESP32 대신 같은 저장소 코드를 쓰는 가상 장치를 사용했다. 운영 DB와 Mosquitto 서비스는 사용하지 않았다.

| 상황 | 측정(누적) | DB 고유 행 | 유실 |
|---|---:|---:|---:|
| 정상 | 20 | 20 | 0 |
| Collector 중단 후 재시작 | 30 | 30 | 0 |
| PC 전체 12시간 중단 + ESP32 재부팅 | 750 | 750 | 0 |
| DB만 중단 후 재시작 (Collector 유지) | 760 | 760 | 0 |
| 확인 응답 5개 유실 | 780 | 780 (전체 785행) | 0 |
| 이전 형식·잘못된 JSON | 각 1 | 각 1 | 확인 응답 없음 |

배포용 ACL도 임시 Broker에서 확인했다. 확인 응답은 Collector 계정만 보낼 수 있다.
펌웨어 빌드는 성공했다. Flash 75.8%, RAM 16.7%이며 TLS 구성은 Flash 86.0%다.

### 실제 ESP32 (2026-12-23 01:51 KST 업로드)

| 확인 | 결과 |
|---|---|
| 업로드 전 저장 영역 1.4MB | 전부 비어 있음 |
| 기존 펌웨어 | 보관 파일과 일치. `analytics/results/store-and-forward-20261223/firmware-before/`에 복사 (Git 제외) |
| 시작 | `READING_STORE=READY`, 용량 44,577건, 명령 검사 self-test PASS |
| 노트북에 연결할 수 없는 상태에서 측정 | 2건 저장, 측정 간격 60초 유지 |
| EN 핀 리셋 | 새 `boot_id`로 시작했고 저장된 2건 유지 |

IR은 송신하지 않았다. 시리얼 로그는 같은 폴더에 있다.

## 아직 확인하지 않은 것

- 실제 전원 차단 후 보존
- 노트북이 완전히 꺼진 상태에서의 장시간 저장
- 플래시에 쓰는 동안 리모컨 신호 수신에 주는 영향

## 한계

- 가장 오래된 값 하나가 저장되지 못하면 뒤의 값도 전송되지 않는다(U4).
- 센서 읽기 실패(NaN)는 여전히 기록되지 않는다.
- 측정 순간에 정전되면 그 한 건은 잃을 수 있다. NTP 응답 전에 다시 꺼지면 RAM의 값도 잃는다.
- 밀린 값을 받는 동안 웹 화면의 "최신" 온습도에는 과거 값이 잠시 표시된다.
- 현재 로컬 Broker는 익명 접속을 허용하므로, 같은 LAN에서 확인 응답을 위조해 값을 지우게 할 수 있다.

## 실제 기기 전송 결과

2026-12-23에 쌓인 36건을 운영 DB에 모두 저장했다. 유실 0건, 중복 0건이었다. 수신 도중 멈추는 결함(U1)도 고쳤다.

이전 Collector는 확인 응답을 보내지 않으므로, 이 펌웨어에는 반드시 새 Collector를 사용한다.
