# 🧤 CẨM NANG HƯỚNG DẪN CHẾ TẠO GĂNG TAY THÔNG MINH NHẬN DIỆN NGÔN NGỮ KÝ HIỆU
*(Sign Language Recognition Smart Glove - TinyML & ESP-IDF)*

Tài liệu này hướng dẫn chi tiết từ khâu chuẩn bị linh kiện, sơ đồ đấu dây, cách gia công gắn cảm biến lên găng tay, quy trình nạp code cho hai vi điều khiển ESP32, cho đến cách hiệu chuẩn và huấn luyện mô hình AI.

---

## MỤC LỤC
1. [Danh sách linh kiện & Dụng cụ](#1-danh-sách-linh-kiện--dụng-cụ)
2. [Sơ đồ khối & Nguyên lý hoạt động](#2-sơ-đồ-khối--nguyên-lý-hoạt-động)
3. [Hướng dẫn đấu nối dây chi tiết](#3-hướng-dẫn-đấu-nối-dây-chi-tiết)
4. [Kỹ thuật gia công & Lắp ráp lên găng tay](#4-kỹ-thuật-gia-công--lắp-ráp-lên-găng-tay)
5. [Quy trình nạp Firmware (ESP-IDF v5.2)](#5-quy-trình-nạp-firmware-esp-idf-v52)
6. [Quy trình Hiệu chuẩn (Calibration)](#6-quy-trình-hiệu-chuẩn-calibration)
7. [Huấn luyện & Triển khai thêm Cử chỉ mới (TinyML)](#7-huấn-luyện--triển-khai-thêm-cử-chỉ-mới-tinyml)
8. [Lưu ý & Khắc phục sự cố thường gặp](#8-lưu-ý--khắc-phục-sự-cố-thường-gặp)

---

## 1. DANH SÁCH LINH KIỆN & DỤNG CỤ

### 1.1. Linh kiện điện tử
| STT | Tên linh kiện | Số lượng | Ghi chú |
| :--- | :--- | :--- | :--- |
| 1 | **LilyGO T-Display-S3 AMOLED** | 1 | Bo mạch chủ: Chạy TinyML, màn hình AMOLED SH8601, cảm biến nghiêng QMI8658, IC nguồn AXP2101, mạch giải mã âm thanh ES8311 & IC khuếch đại (đã tích hợp sẵn cụm âm thanh/loa trên mạch). |
| 2 | **ESP32-C3 SuperMini** (hoặc ESP32-C6) | 1 | Bo mạch phụ: Nhỏ gọn đặt ở mu bàn tay để đọc ADC 5 cảm biến uốn cong. |
| 3 | **Cảm biến uốn cong (Flex Sensor 2.2 inch)** | 5 | Chiều dài ~55mm, điện trở ~10kΩ khi thẳng, 22kΩ~125kΩ khi uốn cong. |
| 4 | **Điện trở 22kΩ (1/4W)** | 5 | Tạo mạch cầu phân áp (Voltage Divider) cùng với cảm biến flex. |
| 5 | **Dây nối DuPont / Dây điện mềm** | 1 tép | Dây đực-đực, đực-cái hoặc dây điện mềm nhiều sợi để luồn trên ngón tay. |
| 6 | **Pin Li-Po 3.7V (500mAh - 1000mAh)** | 1 | Cấp nguồn không dây cắm vào cổng pin của LilyGO S3. |

### 1.2. Vật liệu & Dụng cụ gia công
* **Găng tay co giãn:** 1 chiếc găng tay vải thun mỏng hoặc găng tay đi xe đạp vừa khít bàn tay.
* **Dụng cụ hàn:** Mỏ hàn thiếc, chì hàn, nhựa thông/mỡ hàn.
* **Vật liệu bảo vệ:** Ống gen co nhiệt các cỡ (2mm, 4mm, 6mm), keo nến (kèm súng bắn keo) hoặc keo epoxy 2 thành phần.
* **Dụng cụ cố định:** Kim chỉ may hoặc dải dán gai dính (Velcro), băng keo 2 mặt.

---

## 2. SƠ ĐỒ KHỐI & NGUYÊN LÝ HOẠT ĐỘNG

```
   ┌─────────────────────────────────────────────────────────────┐
   │                     ESP32-C3 SuperMini                      │
   │  • Đọc 5 cảm biến Flex qua ADC1 (GPIO 0..4)                 │
   │  • Đóng gói dữ liệu + mã kiểm tra lỗi CRC16                │
   └──────────────────────────────┬──────────────────────────────┘
                                  │ UART (500,000 baud)
                                  │ Dây TXD ──► RXD / RXD ◄── TXD
                                  ▼
   ┌─────────────────────────────────────────────────────────────┐
   │              LilyGO T-Display-S3 AMOLED (Master)            │
   │  • Đọc cảm biến nghiêng QMI8658 (I2C)                       │
   │  • Kết hợp dữ liệu uốn ngón + góc nghiêng bàn tay           │
   │  • Chạy mô hình trí tuệ nhân tạo TensorFlow Lite Micro      │
   │  • Hiển thị kết quả lên màn hình AMOLED (LVGL UI)           │
   │  • Phát âm thanh từ tương ứng qua loa (ES8311 Codec)        │
   │  • Gửi dữ liệu Bluetooth BLE tới máy tính/điện thoại        │
   └─────────────────────────────────────────────────────────────┘
```

---

## 3. HƯỚNG DẪN ĐẤU NỐI DÂY CHI TIẾT

### 3.1. Kết nối giữa LilyGO S3 và ESP32-C3 (Nguồn & UART)
| Chân LilyGO S3 | Chân ESP32-C3 | Màu dây gợi ý | Chức năng |
| :--- | :--- | :--- | :--- |
| **VBUS** | **5V / VBUS** | 🔴 Đỏ | Cấp nguồn 5V từ pin/cổng USB của S3 sang C3 |
| **GND** | **GND** | ⚫ Đen | Nối chung mass (Ground) giữa 2 bo mạch |
| **TXD (GPIO 42)** | **RX (GPIO 21)** | 🟠 Cam | S3 gửi lệnh yêu cầu đọc dữ liệu sang C3 |
| **RXD (GPIO 41)** | **TX (GPIO 20)** | 🟢 Xanh lá | C3 gửi gói tin 5 giá trị ADC về lại S3 |

---

### 3.2. Mạch cầu phân áp 5 cảm biến uốn cong (Flex Sensors)
Mỗi ngón tay sử dụng **1 Flex Sensor** và **1 Điện trở 22kΩ** mắc theo sơ đồ phân áp:

```text
       3.3V (ESP32-C3)
            │
            ├─────────────────────────────────────────┐
            │                                         │
        [Điện trở 22kΩ]                           [Điện trở 22kΩ] (x5 kênh)
            │                                         │
            ├────────► Vào chân ADC ESP32-C3          ├────────► Chân ADC
            │                                         │
     [Flex Sensor 2.2"]                        [Flex Sensor 2.2"]
            │                                         │
            └─────────────────────────────────────────┘
            │
       GND (ESP32-C3)
```

#### Bảng ánh xạ chân ADC trên ESP32-C3:
* **Ngón 1 (Ngón Cái):** Nối điểm chia áp vào chân **GPIO 0** (`ADC1_CH0`)
* **Ngón 2 (Ngón Trỏ):** Nối điểm chia áp vào chân **GPIO 1** (`ADC1_CH1`)
* **Ngón 3 (Ngón Giữa):** Nối điểm chia áp vào chân **GPIO 2** (`ADC1_CH2`)
* **Ngón 4 (Ngón Áp Út):** Nối điểm chia áp vào chân **GPIO 3** (`ADC1_CH3`)
* **Ngón 5 (Ngón Út):** Nối điểm chia áp vào chân **GPIO 4** (`ADC1_CH4`)

> **Nguyên lý đo:** 
> * Khi ngón tay duỗi thẳng ($R_{flex} \approx 10k\Omega$), điện áp tại chân ADC xấp xỉ **1.0V**.
> * Khi ngón tay gập cong ($R_{flex} \approx 100k\Omega$), điện áp tại chân ADC tăng lên xấp xỉ **2.7V**.

---

## 4. KỸ THUẬT GIA CÔNG & LẮP RÁP LÊN GĂNG TAY

### 4.1. Gia cố chống gãy chân Flex Sensor (Rất quan trọng!)
* Chân kim loại bấm ở gốc cảm biến flex là điểm yếu nhất và rất dễ đứt sau vài chục lần uốn gập.
* **Cách xử lý:** 
  1. Hàn dây điện mềm vào 2 chân kim loại.
  2. Bọc một đoạn gen co nhiệt ôm trọn từ mối hàn lên qua hết phần kim loại, sau đó hơ nhiệt cho co chặt lại.
  3. Bơm thêm một lớp keo nến hoặc keo epoxy phủ kín toàn bộ phần gốc này để biến nó thành một khối cứng cố định, **chỉ cho phép uốn cong trên thân dẻo màu đen/bạc**.

### 4.2. Gắn lên găng tay
1. Đeo găng tay vào bàn tay thực tế để định vị khớp xương các ngón.
2. Đặt 5 thanh cảm biến dọc theo mặt lưng của 5 ngón tay.
3. May các đai giữ bằng chỉ hoặc may dải dán Velcro ôm ngang thân cảm biến tại 3 điểm: **đầu móng tay, khớp giữa và mu bàn tay**.
   * *Lưu ý:* Không dán dính cứng toàn bộ thân cảm biến vào vải, hãy để nó có thể trượt nhẹ dọc theo ngón tay khi bạn nắm/duỗi bàn tay.
4. Gắn bo mạch **ESP32-C3** lên mu bàn tay (bằng băng dính xốp hoặc đế nhựa in 3D).
5. Gắn bo mạch **LilyGO S3 AMOLED** vào vị trí cổ tay (tương tự như đeo đồng hồ).

---

## 5. QUY TRÌNH NẠP FIRMWARE (ESP-IDF v5.2)

Mở terminal PowerShell trong thư mục dự án và chạy các lệnh khởi tạo:

```powershell
Set-ExecutionPolicy -ExecutionPolicy RemoteSigned -Scope Process
$env:IDF_PATH = "C:\Espressif\frameworks\esp-idf-v5.2"
. C:\Espressif\Initialize-Idf.ps1
```

### 5.1. Nạp code cho ESP32-C3 (Đọc ADC ngón tay)
```powershell
cd E:\BKI26\Recognize-signlanguage-ver2\esp32c6_preprocessing
idf.py set-target esp32c3
idf.py -p COMx flash monitor
```
*(Thay `COMx` bằng cổng COM thực tế của bo mạch C3).*

### 5.2. Nạp code cho LilyGO ESP32-S3 AMOLED (Bo mạch chủ AI & Màn hình)
```powershell
cd E:\BKI26\Recognize-signlanguage-ver2\esp32s3_amoled
idf.py set-target esp32s3
idf.py -p COMy flash monitor
```
*(Thay `COMy` bằng cổng COM của bo mạch S3).*

---

## 6. QUY TRÌNH HIỆU CHUẨN (CALIBRATION)

Mỗi người có kích thước bàn tay và độ chặt khi đeo găng tay khác nhau. Sau khi lắp ráp xong, bạn cần thực hiện hiệu chuẩn lần đầu:

1. Đeo găng tay vào và cấp nguồn.
2. Nhấn nút **BOOT (GPIO 0)** trên bo mạch LilyGO S3.
3. **Thao tác tay:**
   * Duỗi thẳng hết cỡ 5 ngón tay trong 2 giây.
   * Nắm chặt bàn tay lại hết cỡ trong 2 giây.
   * Lặp lại chu kỳ duỗi - nắm 2 đến 3 lần.
4. Bo mạch sẽ tự động lưu giá trị $Min$ và $Max$ của từng ngón vào bộ nhớ flash vĩnh viễn (NVS). Từ lúc này, thuật toán sẽ tự động chuẩn hóa góc uốn về khoảng $0.0 \rightarrow 1.0$ chuẩn xác.

---

## 7. HUẤN LUYỆN & TRIỂN KHAI THÊM CỬ CHỈ MỚI (TINYML)

Dự án đã tích hợp sẵn 10 từ/câu cơ bản:
* `0_Free` (Nghỉ), `1_Hold` (Giữ yên), `2_Happy` (Hạnh phúc), `3_Hello` (Xin chào), `4_I` (Tôi), `5_Meet` (Gặp gỡ), `6_Name` (Tên), `7_You` (Bạn), `8_Thank_you` (Cảm ơn), `9_Good_bye` (Tạm biệt).

### Các bước huấn luyện cử chỉ mới:
1. **Thu thập dữ liệu:**
   * Chạy phần mềm trên máy tính:
     ```powershell
     cd E:\BKI26\Recognize-signlanguage-ver2
     python get_data_sl.py
     ```
   * Kết nối Bluetooth BLE với găng tay. Thực hiện cử chỉ mới khoảng 50–100 lần để lưu file `.csv` trong thư mục `data/`.
2. **Train mô hình:**
   * Mở file `Machine_learning_model/Tiny_ML_QAT/C_LSTM_QAT_64.ipynb` trong Jupyter Notebook hoặc Google Colab.
   * Chạy toàn bộ các ô để huấn luyện mô hình mạng nơ-ron LSTM lượng tử hóa 8-bit (QAT) và xuất ra file `model_qat.tflite`.
3. **Nạp mô hình vào bo mạch:**
   * Copy file `model_qat.tflite` mới vào thư mục `esp32s3_amoled/spiffs/model_qat.tflite`.
   * Nạp lại phân vùng SPIFFS vào ESP32-S3 bằng lệnh:
     ```powershell
     cd esp32s3_amoled
     idf.py -p COMy flash
     ```

---

## 8. LƯU Ý & KHẮC PHỤC SỰ CỐ THƯỜNG GẶP

1. **Lỗi không nhận diện được cổng COM:**
   * Kiểm tra cáp USB-C phải là cáp truyền dữ liệu (Data Cable), không dùng cáp chỉ có chức năng sạc.
   * Cài đặt driver CH340 hoặc CP210x nếu máy tính báo "Unknown Device".
2. **Màn hình AMOLED bị treo/reset liên tục:**
   * Đảm bảo giá trị `tp_io_config.scl_speed_hz = 0` trong file `services_lcd.c` (đã được sửa sẵn).
3. **Giá trị đọc cảm biến uốn bị nhảy loạn:**
   * Kiểm tra dây nối chung mass (GND) giữa bo mạch S3, bo mạch C3 và các cảm biến. Tất cả các điểm GND phải được thông mạch với nhau.
