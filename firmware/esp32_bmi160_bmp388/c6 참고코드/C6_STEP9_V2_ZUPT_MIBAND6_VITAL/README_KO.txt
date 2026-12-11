STEP9-V2 통합 펌웨어 (ESP32-C6 / Mi Band 6)

변경점
1. STEP9-V1의 ECDH/AES 인증 절차 및 D, 21필드 유지.
2. 상대고도(z) -10m 누적 문제: BMP 기준점 설정을 초기 안정화 15회 측정 후 수행(10Hz 시 약 1.5초). ZERO는 그 시점의 현재 압력으로 상대고도 0 설정.
3. 센서 주기 측정: BMP 읽기 5샘플마다 → 10샘플마다(100Hz IMU 목표, 약 10Hz BMP), PERF 실제 수집률/갭 로그 매 10초.
4. HR, BATTERY, BLE 원래 텍스트를 유지하면서 VITAL, 계열 신규 로그 추가. 심박 지연(45초) 시 -1 STALE, 연결 해제 시 -1 UNAVAILABLE. 이는 생체정보 수치가 아님.
5. SpO2 원격 측정은 지원 여부 미확인. 원격 측정 명령을 보내지 않음.

주의: Arduino ESP32 3.3.10 / NimBLE-Arduino 2.x 및 Adafruit LSM6DS/BMP3XX 라이브러리 사용. 빌드 및 실제 하드웨어 테스트 전임.

검증: 재부팅 후 ALT,REFERENCE_READY 확인. D 필드의 z(상대고도)는 따뜻해진 뒤 0m 근처, 정지 10분간 추이 확인. C6를 고정한 상태에서 PERF imu_hz 확인. HR/battery와 VITAL가 함께 나오는지 확인.

데이터 형식
D,<기존 20개 숫자>  // 기존 21필드(CSV 첫 D 포함) 그대로
VITAL,HR,<bpm>,<millis>,VALID
VITAL,HR,-1,<millis>,STALE/UNAVAILABLE
VITAL,BATTERY,<pct>,<millis>,VALID
VITAL,BLE,CONNECTED/DISCONNECTED,<millis>,AUTH_PENDING/AUTH_OK/NO_DATA

개선 한계: 이 버전은 BLE 작업을 별도 FreeRTOS 태스크로 분리하지 않았음. PERF에서 유효 주파수를 검증해야 하며 ZUPT/PDR 정확도는 실제 보행시험 필요.
