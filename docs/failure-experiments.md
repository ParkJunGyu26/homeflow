# 장애 실험 기록

관찰 사실과 원인에 대한 가설을 구분하여 기록한다. 시간은 별도 표기가 없으면 KST 기준이다.

## Trouble 01: ESP32 재부팅과 sequence 초기화

### Situation

- Device ID: `livingroom-esp32-01`
- Sampling interval: 10초
- sequence는 ESP32 RAM의 `nextSequence = 1`에서 시작한다.
- 현재 payload와 Raw Table에는 `boot_id` 또는 `session_id`가 없다.

### Problem

ESP32가 재부팅되면 sequence가 다시 시작되어 같은 `device_id + sequence` 조합이 재사용된다.

### Observation

- DB에서 확인된 재시작 경계:
  - 재부팅 전: sequence `3580`, event_time `2026-09-22 08:18:04`
  - 재부팅 후 DB 첫 수신: sequence `10`, event_time `2026-09-22 20:36:30`
- 동일한 device_id와 sequence를 가진 실제 사례:

| sequence | ingest_id | event_time | received_at |
|---:|---:|---|---|
| 81 | 1 | 2026-09-21 22:34:14 | 2026-09-21 22:34:12.506834 |
| 81 | 3573 | 2026-09-22 20:48:21 | 2026-09-22 20:48:21.046963 |
| 82 | 2 | 2026-09-21 22:34:24 | 2026-09-21 22:34:22.482116 |
| 82 | 3574 | 2026-09-22 20:48:31 | 2026-09-22 20:48:31.056618 |
| 83 | 3 | 2026-09-21 22:34:34 | 2026-09-21 22:34:32.504510 |
| 83 | 3575 | 2026-09-22 20:48:41 | 2026-09-22 20:48:41.065390 |

- 위 사례는 event_time이 약 22시간 차이 나며, 그 사이 sequence가 `3580 → 10`으로 감소했다. 서로 다른 ESP32 실행 구간에서 생성된 데이터라는 근거다.
- Primary Key는 `ingest_id` 하나다.
- `device_id`, `sequence` 또는 그 조합에는 UNIQUE constraint가 없다.
- Primary Key에 의해 생성된 `raw_sensor_event_pkey` 외에 별도 Index가 없다.

### Hypothesis

`nextSequence`가 비휘발성 저장소가 아닌 RAM에만 있기 때문에 재부팅 때 1로 초기화된다.

### Action

현재 취약한 구조의 장애 결과를 먼저 확보하기 위해 코드와 Schema를 변경하지 않았다.

### Result

`sequence`는 한 번의 부팅 안에서 순서와 누락을 확인하는 용도로는 쓸 수 있지만, 단독으로도 `device_id + sequence` 조합으로도 전체 수명 동안 이벤트를 고유하게 식별할 수 없다. Raw Event 자체의 DB 식별자는 현재 `ingest_id`다.

### Improvement

- 최소 변경안: ESP32 부팅마다 새로운 `boot_id`를 만들고 payload, nullable DB 컬럼, C# DTO와 INSERT에 추가한다.
- 실행 구간 내 논리 식별자는 `(device_id, boot_id, sequence)`로 구성한다.
- 기존 Raw 데이터는 `boot_id = NULL`로 유지한다.
- Raw Layer에는 UNIQUE constraint를 두지 않고 원문과 중복 가능성을 보존하며, 이후 품질 계층에서 해당 조합으로 중복을 판정한다.
- 운영형 설계에서는 충돌 가능성이 충분히 낮은 UUID 또는 장치의 영속 boot counter를 사용한다.

## Trouble 02: QoS 0 상태에서 Collector 중단

### Situation

- ESP32 Publish QoS: 0
- C# Subscribe 요청 QoS: 1
- End-to-End 실제 QoS: 0
- ESP32, Mosquitto, PostgreSQL은 계속 실행했다.
- Python Simulator는 실행하지 않았다.
- 장애 직전 DB Row 수: `4940`
- 장애 직전 마지막 ingest_id / sequence: `4940 / 1610`
- 마지막 event_time: `2026-09-23 01:03:19`

### Problem

C# Collector 프로세스를 종료하여 MQTT 메시지를 소비하거나 PostgreSQL에 저장할 수 없는 상태를 만들었다.

### Observation

- Collector 종료: `2026-09-23 01:03:29.683`
- Collector 재실행 명령: `2026-09-23 01:05:02.751`
- 실제 프로세스 중단 시간: 약 93초
- 중단 중 DB Row 수는 `4940`으로 유지됐다.
- 재실행 후 즉시 `home/livingroom/environment`를 다시 구독했다.
- 재실행 후 첫 저장:
  - ingest_id: `4941`
  - sequence: `1621`
  - event_time: `2026-09-23 01:05:09`
  - received_at: `2026-09-23 01:05:09.373339`
- 누락 sequence: `1611, 1612, 1613, 1614, 1615, 1616, 1617, 1618, 1619, 1620`
- 누락 건수: 10건
- 1분 이상 추가 관찰 후에도 누락 구간의 지연 적재: 0건
- 재실행 이후 관찰 구간 sequence `1621~1636`에서 중복: 0건
- 재실행 이후 수신 지연: 최소 0.365초, 최대 0.445초, 평균 0.409초
- 관찰 종료 시 Row 수: `4956`, 장애 직전보다 16건 증가
- 재실행 이후 sequence는 연속적으로 저장됐으며 Worker 프로세스는 실행 상태를 유지했다.

### Hypothesis

- ESP32가 QoS 0으로 Publish하므로 Collector가 연결되지 않은 동안의 메시지는 Broker의 영속 세션에 보장되어 저장되지 않는다.
- C# Subscribe가 QoS 1이고 `CleanSession=false`여도 Publisher 메시지의 QoS가 0이므로 End-to-End 전달 보장은 QoS 0이다.
- ESP32에는 이미 발행한 메시지를 보관하거나 재전송하는 Offline Queue가 없으므로 장애 중 측정 Event를 나중에 복구할 경로가 없다.

### Action

- Baseline 보존을 위해 QoS, ESP32, Collector 코드, DB Schema를 변경하지 않았다.
- Collector만 종료했다가 동일한 실행 명령으로 다시 시작했다.
- 재실행 후 로그와 DB를 1분 이상 관찰했다.

### Result

- 실제 데이터 유실이 발생했다: sequence `1611~1620` 10건.
- 과거 메시지는 뒤늦게 들어오지 않았다.
- 이번 실험으로 새로 발생한 중복은 없었다.
- Collector는 재실행 시 MQTT에 정상 연결하고 구독을 복구했다.
- Collector 프로세스 자체는 종료 상태에서 자동으로 다시 시작되지 않는다. 이번 재실행은 수동으로 수행했다.

### Improvement

- 현재 PubSubClient는 QoS 0 Publish만 지원하므로, 향후 QoS 1 Publish를 지원하는 MQTT Client 적용 및 Edge-side buffering을 함께 검토한다.
- QoS 1은 At Least Once이므로 Duplicate 가능성을 전제로 `(device_id, boot_id, sequence)` 기반 판정이 필요하다.
- Collector 프로세스 자동 시작과 장애 복구는 이후 Windows Service 같은 실행 관리 방식으로 별도 해결한다.
- Broker 장애까지 견뎌야 한다면 ESP32 Local Buffer, 재전송 정책, 크기 제한이 있는 Offline Queue가 필요하다.
- Raw Layer는 중복을 삭제하지 않고 보존하며 이후 Data Quality 단계에서 누락과 중복을 표시한다.

## Trouble 03: ESP32에서 MQTT Broker로 전달 불가

### Situation

- ESP32 Sampling interval: 10초
- PubSubClient Publish QoS: 0
- Collector, Mosquitto, PostgreSQL은 계속 실행했다.
- Python Simulator는 실행하지 않았다.
- ESP32 연결 IP: `192.168.0.10`
- Broker IP와 Port: `192.168.0.10:1883`

### Problem

서버 노트북 Windows Firewall에서 ESP32 IP가 Broker의 TCP 1883으로 보내는 traffic만 임시 차단했다.

### Observation

- 차단 시작: `2026-09-23 01:21:18.444`
- 차단 종료: `2026-09-23 01:22:19.566`
- 실제 차단 시간: 61.121초
- 장애 직전 마지막 정상 sequence: `1717`, event_time `01:21:10`
- 차단 직후 ESP32 로그:
  - sequence `1718`, `1719`: `MQTT publish success`
  - sequence `1720~1724`: `MQTT publish skipped: broker not connected`
  - reconnect 시도 중 `MQTT connection failed, state=-2`
- sequence `1718`, `1719`는 DB에 저장됐다.
  - `1718`: event_time `01:21:20`, received_at `01:21:34.724334`
  - `1719`: event_time `01:21:30`, received_at `01:21:34.739821`
- 복구 후 첫 sequence: `1725`
  - event_time `01:22:30`
  - received_at `01:22:29.899926`
- 누락 sequence: `1720, 1721, 1722, 1723, 1724`
- 실제 누락 건수: 5건
- 차단 구간 경계에서 생성된 Event는 약 7건이며, 이 중 2건은 지연 도착하고 5건은 누락됐다.
- 차단 해제부터 첫 정상 DB 수신까지 약 10.3초가 걸렸다.
- 복구 후 누락 Event의 재전송: 0건
- 실험 구간 Duplicate: 0건

### Hypothesis

- sequence `1718`, `1719`의 publish 호출은 로컬 TCP socket에 쓰는 데 성공했으며, MQTT 연결 단절을 감지하기 전에 TCP buffering 또는 재전송을 통해 Broker에 늦게 도달한 것으로 보인다.
- ESP32가 연결 단절을 감지한 뒤의 `1720~1724`는 payload를 보관하지 않고 건너뛰었기 때문에 복구할 수 없었다.
- reconnect 주기가 10초이므로 차단 해제 후 다음 reconnect 시도와 측정 주기에서 정상 전달이 재개됐다.

### Action

- ESP32 원격 IP만 대상으로 하는 Windows Firewall Block rule을 추가했다.
- 61.121초 뒤 해당 rule을 제거했다.
- Serial 로그와 PostgreSQL의 sequence, event_time, received_at을 비교했다.
- 실험 후 Firewall rule이 제거된 것을 확인했다.

### Result

- MQTT API의 `publish success`는 Broker 저장 완료나 DB 적재 완료를 뜻하지 않는다. 현재 QoS 0에서는 로컬 전송 성공에 가깝다.
- 연결 단절 감지 전 2건은 지연 도착했지만, 감지 후 생성된 5건은 완전히 유실됐다.
- ESP32의 sequence가 Publish 성공 여부와 관계없이 증가하므로 유실 구간이 `1720~1724` gap으로 확인됐다.
- Wi-Fi 연결은 유지됐고 MQTT Client는 재연결을 반복 시도해 장애 제거 후 자동 복구했다.

### Improvement

- 향후 QoS 1 Publish를 지원하는 MQTT Client 적용 및 Edge-side buffering을 검토한다.
- Broker 도달을 더 강하게 확인하려면 PUBACK 기반 완료 상태가 필요하다.
- Broker 자체가 접근 불가능한 동안의 측정값을 보존하려면 ESP32 Local Buffer와 크기 제한이 있는 Offline Queue가 필요하다.
- 재전송 시 Duplicate가 가능하므로 `(device_id, boot_id, sequence)` 식별 구조가 필요하다.

## Clock 관련 관찰

### Observation

- 과거 sequence `81~83`에서 `received_at - event_time`은 약 `-1.5초`였다.
- 즉 Collector의 수신 시각이 Device Event Time보다 약 1.5초 빠르게 기록됐다.
- Trouble 03의 sequence `1718`은 약 `+14.7초`, `1719`는 약 `+4.7초`의 양수 Offset을 보여 실제 전달 지연이 함께 관찰됐다.

### Interpretation

- 음수 값은 Network Latency로 설명할 수 없으며 Device와 PC clock 간 Observed Offset 또는 Clock Skew 후보로 기록한다.
- `received_at - event_time`에는 장치와 PC의 clock 차이, timestamp 초 단위 절삭, 실제 network 및 processing delay가 함께 포함된다.
- 따라서 단일 Row만으로 Network Latency와 Clock Skew를 분리할 수 없다.
- 향후 Pandas에서 부팅 세션별 Offset 분포와 시간에 따른 누적 변화를 분석한다.
