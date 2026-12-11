# ESP32-C6 + Mi Band 6 MQTT Protocol Specification

서버 측 에이전트/백엔드 구현을 위한 **ESP32-C6 통합 펌웨어 (`C6_ZUPT_MIBAND6_MQTT_V1_0`)** MQTT 통신 규격서입니다.  
기존 Android 앱(`location_producer`)의 토픽 구조 및 JSON 최상위 키(`device_id`, `timestamp`, `gps`, `imu`, `barometer`, `heart_rate`)와 **하위 호환되도록 설계**되었으며, C6 전용 **ZUPT 추측항법(`zupt`)** 및 **생체/BLE 상태(`vital`)** 객체가 확장되어 있습니다.

---

## 1. 브로커 연결 정보 (Broker Connection)

| 항목 | 기본값 / 설명 |
|---|---|
| **Broker URI** | `ws://mqtt.gnfire.opik.net:80/` (MQTT over WebSocket) |
| **Client ID** | `C6_{device_id}_{6자리 HEX 랜덤}` (예: `C6_RESCUER_C6_01_A3F19C`) |
| **Default `device_id`** | `RESCUER_C6_01` (시리얼 명령 `SETID:<id>`로 변경 가능) |
| **Keep Alive** | `30` 초 |
| **LWT (Last Will)** | Topic: `sensors/{device_id}/status`, QoS: `1`, Retained: `true` |

---

## 2. 토픽 체계 (Topics)

| 토픽 | 방향 | QoS | Retain | 주기 / 설명 |
|---|---|---|---|---|
| `sensors/{device_id}/data` | Device → Broker | `0` | `false` | **20 Hz (50ms)** 센서 + ZUPT + 심박수 통합 JSON 스트림 |
| `sensors/{device_id}/status` | Device → Broker | `1` | `true` | 연결 시 `ONLINE`, 비정상 종료 시 LWT `OFFLINE` |
| `sensors/{device_id}/cmd` | Server → Device | `1` | `false` | 원격 제어 명령 수신 (`ZERO`, `RESET`, `HEADING:<deg>`, `HRON`, `HROFF`, `PING`) |

---

## 3. 상태 토픽 페이로드 (`sensors/{device_id}/status`)

### ONLINE (연결 직후 발행)
```json
{
  "device_id": "RESCUER_C6_01",
  "source_type": "esp32_c6",
  "status": "ONLINE",
  "fw": "C6_ZUPT_MIBAND6_MQTT_V1_0",
  "ip": "10.x.x.x",
  "rssi": -52,
  "timestamp": 1765272000123
}
```

### OFFLINE (LWT — 비정상 연결 끊김 시 브로커가 대리 발행)
```json
{
  "device_id": "RESCUER_C6_01",
  "source_type": "esp32_c6",
  "status": "OFFLINE",
  "reason": "unexpected_disconnect"
}
```

---

## 4. 실시간 센서 데이터 페이로드 (`sensors/{device_id}/data`, 20 Hz)

### 전체 JSON 예시 (정상 심박수 수신 중)
```json
{
  "device_id": "RESCUER_C6_01",
  "source_type": "esp32_c6",
  "seq": 1250,
  "timestamp": 1765272005450,
  "uptime_ms": 48210,
  "time_synced": true,
  "gps": {
    "lat": 0.0,
    "lng": 0.0,
    "alt": 0.0,
    "accuracy": 0.0,
    "is_valid": false
  },
  "imu": {
    "accel": { "x": 0.1120, "y": -0.0840, "z": 9.8140 },
    "gyro": { "x": 0.00120, "y": -0.00080, "z": 0.00040 },
    "roll": 0.48,
    "pitch": -0.65,
    "yaw": 124.30
  },
  "barometer": {
    "pressure": 1013.245,
    "temperature": 25.41,
    "rel_altitude": 0.125,
    "ref_ready": true
  },
  "zupt": {
    "x": 2.415,
    "y": -0.830,
    "z": 0.125,
    "vx": 0.000,
    "vy": 0.000,
    "stationary": 1,
    "error_code": 0
  },
  "heart_rate": {
    "bpm": 78,
    "is_valid": true,
    "status": "VALID",
    "updated_at": 1765272004900,
    "age_ms": 550,
    "source": "MiBand6"
  },
  "vital": {
    "battery_pct": 84,
    "ble_connected": true,
    "ble_auth": "AUTH_OK"
  }
}
```

### 심박수 비정상/미수신 시 예시 (`STALE` 또는 `UNAVAILABLE`)
```json
"heart_rate": {
  "bpm": 0,
  "is_valid": false,
  "status": "STALE",
  "updated_at": 1765271950000,
  "age_ms": 46200,
  "source": "MiBand6"
}
```
> **서버 처리 규칙:** `heart_rate.is_valid == false`인 경우 `bpm: 0`을 실제 심박수 0으로 해석하지 말고, `status`(`"STALE"` = 45초 이상 미수신 / `"UNAVAILABLE"` = 밴드 미연결) 상태로 표기해야 합니다.

---

## 5. 필드 상세 명세

### Top-Level
| 필드 | 타입 | 단위 / 설명 |
|---|---|---|
| `device_id` | string | 구조대원/장비 식별자 (`SETID:`로 설정) |
| `source_type` | string | 항상 `"esp32_c6"` (Android 앱과 구분용) |
| `seq` | uint32 | IMU 샘플 시퀀스 번호 (내부 100Hz 루프 기준 5샘플마다 = 20Hz 발행) |
| `timestamp` | uint64 | NTP 동기화 시 UTC Epoch(ms), 미동기화 시 부팅 후 `uptime_ms` (`time_synced` 참고) |
| `uptime_ms` | uint32 | ESP32 부팅 후 경과 시간 (ms) |
| `time_synced` | bool | `true`면 `timestamp`가 UTC Epoch ms, `false`면 NTP 대기 중 |

### `gps` (호환성 유지용 고정 객체)
- C6 하드웨어에는 GPS가 없으므로 `is_valid`는 항상 `false`입니다.

### `imu`
| 필드 | 타입 | 단위 / 설명 |
|---|---|---|
| `accel.x / y / z` | float | 가속도 ($\text{m/s}^2$, LSM6DS33 @ 104Hz) |
| `gyro.x / y / z` | float | 각속도 ($\text{rad/s}$, 부팅 캘리브레이션 + 정지 구간 바이어스 보정 적용) |
| `roll`, `pitch` | float | 상보필터 기울기 각도 (deg) |
| `yaw` | float | 누적 방위각 (`0.0 ~ 360.0` deg, `headingOffset` 적용) |

### `barometer`
| 필드 | 타입 | 단위 / 설명 |
|---|---|---|
| `pressure` | float | 기압 ($\text{hPa}$, BMP388 @ 10Hz 리드, IIR 필터 적용) |
| `temperature` | float | 센서 온도 ($\text{°C}$) |
| `rel_altitude` | float | 초기 기준 기압(`p0`) 대비 상대 고도 ($\text{m}$, 층고 추정용) |
| `ref_ready` | bool | 부팅 후 15샘플(~1.5초) 워밍업 완료 여부 (`true` 이후 `rel_altitude` 유효) |

### `zupt` (발 장착형 관성항법 ZUPT 결과)
| 필드 | 타입 | 단위 / 설명 |
|---|---|---|
| `x`, `y` | float | 수평 상대 변위 ($\text{m}$, 시작점/`ZERO` 기준) |
| `z` | float | 기압계 기반 상대 고도 ($\text{m}$) |
| `vx`, `vy` | float | 추정 수평 속도 ($\text{m/s}$, `stationary == 1`일 때 `0.0`) |
| `stationary` | int | `1` = 정지 구간(ZUPT 적용), `0` = 이동 중 |
| `error_code` | int | `0`=정상, `1`=IMU I2C 읽기 실패, `2`=IMU 이상치, `3`=IMU 프레임 정체, `4`=샘플 갭 |

### `heart_rate`
| 필드 | 타입 | 설명 |
|---|---|---|
| `bpm` | int | 유효 시 심박수 (1~240), 미수신/Stale 시 `0` |
| `is_valid` | bool | `BLE 연결 && 인증 완료 && 45초 이내 수신` 시 `true` |
| `status` | string | `"VALID"` \| `"STALE"` \| `"UNAVAILABLE"` |
| `updated_at` | uint64 | 마지막 유효 심박수 수신 시각 (UTC Epoch ms 또는 uptime ms) |
| `age_ms` | uint32 | 마지막 심박수 수신 후 경과 시간 (ms) |
| `source` | string | `"MiBand6"` |

### `vital`
| 필드 | 타입 | 설명 |
|---|---|---|
| `battery_pct` | int | Mi Band 6 배터리 잔량 (`0~100`, 미수신 시 `-1`) |
| `ble_connected` | bool | C6 ↔ Mi Band 6 BLE 연결 여부 |
| `ble_auth` | string | `"AUTH_OK"` \| `"AUTH_PENDING"` \| `"NO_DATA"` |

---

## 6. 서버 → 디바이스 원격 명령 (`sensors/{device_id}/cmd`)

Plain-text 문자열을 발행하면 C6가 즉시 실행합니다:

| Payload | 동작 |
|---|---|
| `ZERO` | ZUPT 상대좌표(`x, y, z, vx, vy`) 및 현재 기압 기준점(`p0`)을 0으로 초기화 |
| `RESET` | IMU/기압계 3초 재캘리브레이션 후 위치 초기화 |
| `HEADING:90.0` | `yaw` 방위각 오프셋을 지정 각도(deg)로 설정 |
| `HRON` / `HROFF` | Mi Band 6 연속 심박 측정 시작 / 중지 |
| `PING` | 시리얼로 `STATUS,PONG` 응답 |
