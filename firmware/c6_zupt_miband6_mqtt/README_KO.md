# ESP32-C6 통합 펌웨어 (`c6_zupt_miband6_mqtt`) 빌드 및 사용 가이드

참고 코드(`C6_STEP9_V2_ZUPT_MIBAND6_VITAL`)의 **ZUPT(LSM6DS33 + BMP388) + Mi Band 6 BLE 직접 연동(Huami 2021 ECDH/AES)** 기능에 **Wi-Fi + 비동기 WebSocket MQTT 전송**을 통합한 단독 게이트웨이 펌웨어입니다.

---

## 1. Arduino IDE 환경 및 라이브러리

- **보드 패키지:** `esp32` by Espressif Systems **3.3.x** (예: 3.3.10)
- **선택 보드:** `XIAO_ESP32C6`
- **필수 라이브러리 (Library Manager에서 설치):**
  - `NimBLE-Arduino` (**2.x**)
  - `Adafruit LSM6DS`
  - `Adafruit BMP3XX Library`
- **MQTT 라이브러리:** **추가 설치 불필요** (ESP32 Core 3.3.x 내장 `mqtt_client.h` 사용)

---

## 2. 기본 설정값 (코드 내장 기본값)

별도 설정 전 최초 부팅 시 아래 값으로 동작하며, 시리얼 명령으로 NVS에 영구 저장·변경할 수 있습니다.

- **Wi-Fi SSID:** `Pixel_8415`
- **Wi-Fi Password:** `1q2w3e4r5t`
- **MQTT Broker URI:** `ws://mqtt.gnfire.opik.net:80/`
- **Device ID:** `RESCUER_C6_01`
- **Mi Band 6 MAC:** `f8:a4:f8:b4:1d:e5`

---

## 3. 최초 1회 시리얼 설정 (`115200 baud`)

업로드 후 Arduino Serial Monitor(`115200 baud`, `Both NL & CR` 또는 `Newline`)에서 내 밴드 정보와 장비 ID를 입력합니다. (입력값은 NVS 플래시에 저장되어 재부팅 후에도 유지됩니다.)

```text
SETMAC:aa:bb:cc:dd:ee:ff
SETKEY:0x0123456789abcdef0123456789abcdef
SETID:RESCUER_01
CFG
```

### 전체 시리얼 명령어
- `CFG` : 현재 저장된 설정, Wi-Fi IP/RSSI, MQTT 상태 확인 *(Auth Key 원문은 출력하지 않음)*
- `SETWIFI:<ssid>,<password>` : Wi-Fi 정보 변경 및 즉시 재연결
- `SETBROKER:<uri>` : 브로커 URI 변경 (`ws://...`, `wss://...`, `mqtt://...`)
- `SETID:<device_id>` : MQTT 토픽용 디바이스 ID 변경
- `SETMAC:<aa:bb:cc:dd:ee:ff>` : Mi Band 6 MAC 주소 변경
- `SETKEY:<32자리 hex>` : Mi Band 6 Auth Key 저장 (`0x` 접두사 유무 무관)
- `STATUS` / `HRSTATUS` / `MQTTSTATUS` : 센서·BLE·심박·MQTT 상세 상태 조회
- `ZERO` / `RESET` / `HEADING:<각도>` : ZUPT 원점 초기화 / 재캘리브레이션 / 방위 오프셋
- `HRON` / `HROFF` / `BAT` : 심박 측정 제어 / 배터리 조회

---

## 4. 정상 동작 확인 체크리스트

1. 시리얼 모니터에서 `STATUS,C6_ZUPT_MIBAND6_MQTT_V1_0`, `CRYPTO,INVERSE_SELFTEST=PASS`, `STATUS,CAL_DONE` 확인
2. 핫스팟(`Pixel_8415`) 연결 후 `WIFI,CONNECTED,ip=...` → `MQTT,STARTED` → `MQTT,CONNECTED` 확인
3. Mi Band 6 연결 시 `AUTH,SUCCESS_BAND_ACK` → `VITAL,BLE,CONNECTED,...,AUTH_OK` → `VITAL,HR,<bpm>,...,VALID` 확인
4. 10초마다 출력되는 `PERF,imu_hz=...,mqtt_pub=...`에서 `mqtt_pub` 카운트가 초당 약 20씩 증가하는지 확인
5. 서버/모니터링 측에서 `sensors/{device_id}/status` (`ONLINE`) 및 `sensors/{device_id}/data` (20Hz JSON) 수신 확인

> **주의:** 실외/실제 현장 안전 판단 용도로 쓰기 전, Wi-Fi + BLE 동시 가동 상태에서 실제 IMU 수집률(`imu_hz`)과 ZUPT 보행 오차를 반드시 실측 검증하세요.
