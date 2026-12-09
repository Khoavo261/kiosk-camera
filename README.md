# Kiosk điểm danh khuôn mặt – JC-ESP32P4-M3-DEV

Firmware ESP-IDF viết lại cho bo đang cắm ở **COM3** (USB-Serial CH340).

## Phần cứng (đọc trực tiếp từ bo)

| Thành phần | Chi tiết |
|---|---|
| SoC | ESP32-P4 rev v1.3, 2 nhân 360 MHz, MAC `30:ed:a0:ea:b1:08` |
| Bộ nhớ | Flash 16 MB (BoyaMicro), PSRAM 32 MB @200 MHz |
| Camera | OV5647 MIPI-CSI 2 lane (cổng J3), 800x800, I2C0 SCL=8 SDA=7 |
| Âm thanh | Codec ES8311 (I2C 0x18) + ampli NS4150 (bật bằng GPIO 11), 16 kHz |
| Mạng chính | Ethernet LAN (EMAC trong chip + PHY RMII) |
| Mạng dự phòng | Wi-Fi qua chip phụ ESP32-C6 (esp-hosted, SDIO CLK=18 CMD=19 D0-3=14-17, RESET=54) |

## Cách hoạt động

1. Khởi động, nối mạng: ưu tiên Ethernet, mất LAN thì tự chuyển sang Wi-Fi ESP32-C6.
2. Chụp ảnh OV5647, nén JPEG bằng phần cứng, gửi
   `POST {server}/api/v1/recognize?device_id=...&firmware_version=...` (`Content-Type: image/jpeg`).
3. Server trả về JSON:
   `matched, is_real, cooldown_hit, similarity, liveness_score, elapsed_ms,
   student_code, full_name, class_name, attendance_status, led_color, tts_pcm_url`.
4. In kết quả (ĐIỂM DANH / CHƯA KHỚP / ĐÃ GHI NHẬN TRƯỚC ĐÓ / CẢNH BÁO GIẢ MẠO),
   tải `tts_pcm_url` (PCM 16 kHz 16-bit mono) rồi đọc ra loa.
5. Cứ 30 giây gửi Heartbeat `{server}/api/v1/devices/heartbeat?...`. Nếu server trả
   `wifi_rev` mới hơn kèm `wifi_ssid` / `wifi_password` (từ Web Dashboard, Tab 3) thì bo lưu
   vào NVS và đổi sang Wi-Fi đó.

## Cấu trúc

```
main/main.c         vòng lặp chính: chụp → nhận diện → đọc tên
main/kiosk_cam.c    OV5647 → ISP → HW JPEG (esp_video, V4L2)
main/kiosk_http.c   recognize / heartbeat / tải TTS
main/kiosk_audio.c  ES8311 + NS4150 qua I2S
main/kiosk_eth.c    Ethernet LAN
main/kiosk_wifi.c   Wi-Fi dự phòng ESP32-C6, cấu hình lưu NVS
main/kiosk_net.c    chọn mạng ưu tiên
tools/mock_server.py  AI Server giả lập để thử
backup/             bản sao lưu nguyên 16 MB flash gốc
```

## Build & nạp

Đã cài sẵn ESP-IDF **v6.1.1** tại `E:\Espressif` (firmware gốc dùng v6.1-beta1).
Mở PowerShell và nạp môi trường trước khi build:

```powershell
$env:IDF_TOOLS_PATH='E:\Espressif\tools'; . E:\Espressif\esp-idf\export.ps1
cd e:\camera
```

```bash
idf.py set-target esp32p4   # chi can lan dau
idf.py menuconfig        # "Kiosk diem danh": Server URL, Device ID, mật khẩu Wi-Fi, chân I2S...
idf.py build
idf.py -p COM3 flash monitor
```

> ⚠ **Kiểm tra chân I2S trước khi dùng loa:** MCLK/BCLK/WS/DOUT mặc định là 13/12/10/9
> (theo bo ESP32-P4 tham chiếu), chưa đọc được từ firmware gốc. Hãy đối chiếu với sơ đồ
> mạch JC-ESP32P4-M3-DEV. Chân Ethernet MDC/MDIO/RST cũng vậy (31/52/51).

## Khôi phục firmware gốc

```bash
python -m esptool --port COM3 --baud 921600 write-flash 0 backup/esp32p4_full_flash_16MB.bin
```

## Thử với server giả lập

```bash
python tools/mock_server.py --port 8000
```

Đặt `KIOSK_SERVER_URL = http://<IP máy tính>:8000`. Ảnh cuối cùng bo gửi lên được lưu ở
`tools/captures/last.jpg`, xem file này để kiểm tra camera.
