# 장애 시험 (가상 장치)

실제 ESP32, 운영 DB, 운영 Broker를 쓰지 않는다. 시험마다 임시 PostgreSQL과 Mosquitto를 `127.0.0.1`에 새로 띄우고, 저장소의 Collector와 펌웨어의 저장·시각·메시지 코드를 그대로 실행한다. 끝나면 모두 지운다.

```powershell
# 1. 가상 장치 만들기 (zig는 임시 폴더의 것을 써도 된다)
python -m ziglang c++ -std=c++11 -O2 -I device/esp32/include tests/e2e/device.cpp -o $env:TEMP\device.exe
# 2. Collector를 임시 폴더에 빌드 (실행 중인 Collector의 파일을 건드리지 않는다)
dotnet build collector/dotnet -o $env:TEMP\collector-test
# 3. 시험 하나 실행. 포트가 다르면 여러 개를 동시에 실행할 수 있다
python tests/e2e/run.py outages --device $env:TEMP\device.exe --collector $env:TEMP\collector-test --port 21000
```

| 이름 | 시험 | 내용 |
|---|---|---|
| `outages` | T4 | Collector, DB, Broker를 각각 멈췄다 켜기. `--seconds`로 멈추는 시간을, `--only`로 대상을 정한다 |
| `answers` | T5, T20, T22, T26 | 확인 응답 유실, 늦은 응답, 시각 없는 값, 잘못된 시계 |
| `values` | T6, T13 | 잘못된 값 19종, 같은 번호의 다른 값, 펌웨어가 만드는 최소·최대 메시지 |
| `faults` | T7, T23 | DB 오류 7종. 정상 값과 격리할 값 모두 |
| `commit` | T8 | 커밋 전에 DB 강제 종료 |
| `confirm` | T18 | 커밋한 뒤, 확인 응답을 보내기 전에 Collector 강제 종료 |
| `broker` | T9 | 전환 설정과 최종 설정의 접속·권한 |
| `upgrade` | 작업 순서 3a~3c | 기존 Collector에서 새 DB와 새 Collector로 바꾸고, 되돌리고, 다시 바꾸기. `--old-collector`에 이전 빌드 지정 |
| `restore` | T11의 도구 | 암호화한 백업을 별도 PostgreSQL에 복구 |

`outages`, `commit`, `confirm`은 `--rounds`로 횟수를 정한다. 펌웨어 단독 시험은 `device/esp32/test/host/`에 있다.
