# NHOM9 – Smart Shelf IoT

## 1. Giới thiệu đề tài

Hệ thống kệ hàng thông minh giám sát và điều khiển độc lập ba kệ hàng bằng một vi điều khiển ESP32.

Đề tài thuộc môn Internet vạn vật (IoT), Trường Đại học Công Thương Thành phố Hồ Chí Minh (HUIT).

## 2. Thành viên thực hiện

| Thành viên | Vai trò |
|---|---|
| Hồ Viết Phú | Hardware & Embedded Firmware |
| Phạm Công Phú Quí | Network & Middleware |
| Lê Tuấn Kiệt | Application, Testing & Documentation |

## 3. Công nghệ sử dụng

- ESP32, HX711 và Loadcell
- Visual Studio Code
- PlatformIO
- Wokwi Simulator
- MQTT 3.1.1 và HiveMQ Broker
- Node-RED Dashboard
- Docker
- Telegram Bot API
- Git và GitHub

## 4. Kiến trúc hệ thống

HX711 → ESP32 → MQTT Broker → Node-RED → Dashboard / Telegram

Dashboard → MQTT Broker → ESP32 → LED / TARE → ACK

## 5. Chức năng chính

- Giám sát đồng thời ba kệ trên một ESP32.
- Đo khối lượng và ước tính số lượng sản phẩm.
- Phát hiện tồn kho thấp và khối lượng bất thường.
- Cảnh báo bằng LED RGB và Telegram.
- Điều khiển RESET_ALERT độc lập từng kệ.
- Hiệu chuẩn TARE và phản hồi ACK.
- Hiển thị dữ liệu thời gian thực trên Dashboard.

## 6. Cấu trúc mã nguồn

- `src/`: Firmware ESP32.
- `include/`: Các khai báo và cấu hình firmware.
- `node-red/`: Flow xử lý dữ liệu và Dashboard.
- `deployment/`: Cấu hình triển khai Docker.
- `docs/`: Tài liệu kỹ thuật và hình ảnh minh chứng.
- `platformio.ini`: Cấu hình PlatformIO.
- `diagram.json`: Sơ đồ mạch Wokwi.
- `wokwi.toml`: Cấu hình mô phỏng.

## 7. Hướng dẫn chạy

1. Cài đặt VS Code, PlatformIO IDE và Wokwi Simulator.
2. Mở thư mục project trong VS Code.
3. Build firmware bằng PlatformIO.
4. Khởi động Wokwi Simulator khi cả ba cảm biến ở 0 kg.
5. Khởi động môi trường Docker và Node-RED.
6. Cài đặt các node phụ thuộc và import file flows.json nếu triển khai mới.
7. Cấu hình Telegram Bot Token và Chat ID bằng biến môi trường riêng.
8. Mở Dashboard và kiểm tra dữ liệu của ba kệ.

## 8. Thông số MQTT

- Broker: broker.hivemq.com
- Port: 1883
- Topic giám sát: smartretail/shelves/+/telemetry

## 9. Bảo mật

Repository không chứa Bot Token, mật khẩu hoặc thông tin xác thực thật.

Broker MQTT công cộng được sử dụng phục vụ mô phỏng và học tập, không dành cho triển khai thương mại.