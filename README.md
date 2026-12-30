<div align="center">

<img src="docs/images/summary.png" width="860" alt="HomeFlow는 집의 기기를 모듈로 붙이는 개인 IoT 플랫폼이다. 기기 모듈은 Climate(온습도, 에어컨, 1세대 운영), Room(창문, 사람, 빛, PC 시험), Air(공기청정기, 설계)이고, 수집, 저장, 명령, 로그인, 감시는 공통 Core가 맡는다. 제어는 수동에서 규칙 자동화, 예측 모델, LLM의 규칙 제안 순서로 넓힌다. 지금은 수동이다.">

**ESP32 (C++) · Cloudflare Workers (TypeScript) · D1 · HTTPS**

</div>

## 요약

- **모듈:** 기기마다 파이프라인을 새로 만들지 않는다. 수집·저장·제어·알림은 공통으로 쓰고 기기만 붙이고 뗀다.
- **신뢰성:** 유실 0건(At-least-once + 멱등 저장), 중복 실행 0건(At-most-once + TTL). PC 장애 시험 결과다.
- **비용:** 서버리스로 월 0원(무료 한도). 켜 둘 것은 ESP32 하나다. [MQTT에서 바꾼 이유](docs/design.md#구조를-바꾼-이유)
- **목표:** 수동 제어에서 규칙, 예측 모델, LLM 순서로 자동화를 넓힌다. **AI는 제안하고, 검증된 규칙만 실행한다.**

> **2026-12-30 기준** · 실제 장치에서 운영한 것은 Climate다. 서버는 새로 배포했고 ESP32는 옮기기 전이다. 새 구조는 PC 시험까지 마쳤고, 이 저장소의 코드는 아직 [1세대(MQTT)](docs/mqtt-version.md)다.

## 시스템 아키텍처

<div align="center">
<img src="docs/images/architecture.svg" width="860" alt="Edge의 ESP32가 Cloudflare Workers의 Device API로 측정값을 보내고 ACK와 명령을 받는다. Web API와 Cron Trigger가 D1을 쓴다. ESP32와 Cron Trigger의 Heartbeat를 Healthchecks.io가 지켜보고 Discord로 알린다. Web App은 Google OIDC와 TOTP로 로그인한다.">
</div>

**알림은 떼고 붙이는 모듈이다.** HomeFlow는 Heartbeat를 보낼 주소만 알고, 개발 소식은 [dev-news-to-discord](https://github.com/ParkJunGyu26/dev-news-to-discord)가 따로 보낸다. 둘은 서로의 코드를 모르고, 하나를 빼도 나머지는 그대로 돈다.

## 데이터 신뢰성

<div align="center">
<img src="docs/images/reliability.svg" width="860" alt="측정값은 At-least-once로 보내고 멱등하게 저장한다. ACK가 유실되면 재전송하고 기본 키가 같으면 무시한다. 명령은 At-most-once로 전달하고 15초 TTL이 지나면 거절한다.">
</div>

지나간 온도는 다시 잴 수 없어 **여러 번 보내고 한 번만 저장한다(멱등성).** 늦게 도착한 "켜기"는 위험해서 **다시 보내지 않는다.** [설계 이유](docs/design.md#핵심-설계) · [시험 결과](docs/design.md#확인한-결과)

## 더 보기

<details>
<summary><b>역할과 AI 활용</b></summary>

혼자 기획하고 운영하는 프로젝트입니다. AI의 도움을 받되, 무엇을 만들고 무엇을 믿을지는 직접 정했습니다.

- **설계**: 만들 기능과 구조를 정했습니다. AI와 대안을 논의하고 최종 선택은 직접 했습니다.
- **장치**: 회로를 연결하고 배선 문제를 찾았습니다. 에어컨이 실제로 켜졌는지는 눈으로 확인해 기록했습니다.
- **구현**: AI 코딩 에이전트를 활용해 개발했습니다.
- **검증**: 측정값이 유실될 허점을 AI로 교차 검토해 보완하고, 실제 장치와 DB에 남은 건수로 확인했습니다.

</details>

<details>
<summary><b>한계</b></summary>

- 에어컨의 실제 상태는 알 수 없어, 사용자가 보고 기록합니다.
- 송풍 ON과 OFF만 지원합니다.
- 버튼을 누르고 신호가 나가기까지 최대 약 5초가 걸립니다.
- 인터넷이 끊기면 조회와 제어를 할 수 없습니다. 측정값은 ESP32에 약 31일치까지 남습니다.
- 비공개 저장소에서 개발한 뒤 코드와 주요 문서만 옮긴 공개본이라 커밋 이력이 짧습니다. 주소와 지역은 예시 값입니다.

</details>

<details>
<summary><b>폴더와 시험 실행</b></summary>

지금 여기 있는 코드는 1세대입니다.

| 폴더 | 내용 |
|---|---|
| `device/esp32` | 펌웨어와 PC에서 돌리는 시험 |
| `collector/dotnet` | MQTT 수신, 값 검사, DB 저장 |
| `control/spring-boot` | 조회·제어 API와 휴대폰 웹 |
| `database` | PostgreSQL 스키마 (번호 순서대로 적용) |
| `weather` | 기상청 실황 수집 |
| `tests/e2e` | 가상 장치로 돌리는 장애 시험 |
| `deploy` | Docker Compose 설정 |

웹 테스트는 이렇게 돌립니다. 실제 장치나 별도 DB가 필요한 시험은 건너뜁니다.

```bash
cd control/spring-boot
mvn test
```

</details>
