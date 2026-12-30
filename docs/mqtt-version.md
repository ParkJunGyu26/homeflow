# 1세대: MQTT와 집 서버

처음 만든 구조입니다. 이 저장소의 코드가 이 구조이고, 방의 ESP32에도 아직 이 펌웨어가 들어 있습니다.
2세대로 바꾼 이유는 [README](../README.md#구조를-바꾼-이유)에 있습니다.

## 구성 요소

| 구성 요소 | 하는 일 | 쉽게 말하면 |
|---|---|---|
| ESP32 | 1분마다 재고, 보내기 전에 자기 메모리에 저장 | 공책에 먼저 적는 기록원 |
| Mosquitto | 장치와 서버 사이에서 메시지 전달 | 우체국 |
| C# Collector | 값을 검사해 DB에 넣고, 저장됐다고 답장 | 접수 창구 |
| PostgreSQL | 측정값과 명령 기록 보관 | 서류 보관함 |
| Spring Boot | 휴대폰 화면과 제어 API 제공 | 리모컨 |

## 시스템 아키텍처

<div align="center">
<img src="images/mqtt-system.svg" width="860" alt="방의 센서와 ESP32, 집 서버의 Mosquitto, C# Collector, PostgreSQL, Spring Boot, 날씨 수집기, 휴대폰 웹이 어떤 통신으로 이어지는지 번호로 나타낸 구성도">
</div>

| | 측정값이 저장되기까지 |
|---|---|
| **1** | ESP32가 1분마다 DHT22를 읽는다 |
| **2** | 플래시에 먼저 저장하고 `home/livingroom/environment`로 보낸다 |
| **3** | Collector가 구독해서 받고 값을 검사한다 |
| **4** | `iot.raw_sensor_event`에 INSERT한다 |
| **5** | 커밋한 뒤 `home/livingroom/environment/ack`로 답장한다. ESP32는 답장을 받은 값만 지운다 |

| | 휴대폰에서 조회하고 제어할 때 |
|---|---|
| **A** | 휴대폰이 `GET /api/status`로 조회하고 `POST /api/commands`로 명령한다 |
| **B** | 명령을 보내기 전에 `control.command_request`에 기록한다 |
| **C** | `home/livingroom/ac/command`로 한 번만 보낸다 |
| **D** | ESP32가 적외선 신호를 에어컨에 쏜다 |
| **E** | 결과를 `home/livingroom/ac/result`로 돌려받아 `control.device_result`에 남긴다 |

측정값이 도착했는지는 MQTT의 QoS가 아니라 5번의 답장으로 확인합니다. Broker가 받은 것과 DB에 저장된 것은 다르기 때문입니다.

## 확인한 결과

| 상황 | 환경 | 결과 |
|---|---|---|
| 서버 약 19시간 중단 | 실제 장치 | 쌓인 1,161건 모두 저장 |
| 24시간 연속 측정 (서버 약 16시간 중단 포함) | 실제 장치 | 1,441건, 빠진 값 0 |
| DB 커밋 직후 Collector 강제 종료 20회 | 가상 장치 | 유실 0, 조회 중복 0 |

자세히: [저장과 재전송](store-and-forward.md) · [처음 구조의 장애 시험](failure-experiments.md)

## 이 구조에서 배운 것

- **메시지가 도착한 것과 저장된 것은 다릅니다.** Broker가 받았다고 지우면, Collector가 꺼져 있는 동안의 값을 잃습니다. 그래서 DB에 저장한 뒤에 답장합니다.
- **늘 켜진 서버가 전제입니다.** Broker, 수집기, DB, 웹이 모두 한 PC에 있어서 그 PC가 꺼지면 저장, 조회, 제어가 함께 멈춥니다. 측정값은 ESP32에 남지만 그동안 볼 수도, 제어할 수도 없습니다.
