C6 ZUPT v1.1 USB 전용 (Wi-Fi 사용 안 함)

변경: Adafruit_LSM6DS3TRC -> Adafruit_LSM6DS33 (LSM6DS3 WHO_AM_I 0x69 대응)
I2C 100kHz, 초기화 3회 재시도, 버전 식별 STATUS,FW_V1_1_USB_ONLY 추가.

Arduino IDE: Adafruit LSM6DS / Adafruit BMP3XX 설치, XIAO ESP32C6, 115200 baud.
업로드 후 리셋하고 STATUS,FW_V1_1_USB_ONLY / STATUS,CAL_DONE 확인.
주의: BLE는 아직 미구현. 실측 검증 전 위치추정값을 현장 안전 판단에 사용하지 말 것.
