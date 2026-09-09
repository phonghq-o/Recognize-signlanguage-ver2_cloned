# Project Context: Sign Language Recognition Smart Glove (TinyML + ESP-IDF)

This document serves as a comprehensive context reference for the **Sign Language Recognition Smart Glove** project. Use this file when working with Codex or other LLMs to provide instant project context.

---

## 1. Project Overview & Architecture

* **Goal:** A wearable smart glove that recognizes sign language gestures in real-time, displays classified signs on an AMOLED screen, plays audio pronunciation via an onboard codec, and streams sensor data to a desktop application.
* **Core Microcontrollers:**
  1. **ESP32-S3 AMOLED (LilyGO T-Display-S3 AMOLED):** Master controller. Runs TensorFlow Lite Micro (TinyML), drives the AMOLED display (LVGL/SH8601), reads IMU motion (QMI8658), handles BLE, and plays audio PCM files (ES8311 codec).
  2. **ESP32-C3 / ESP32-C6:** Slave controller mounted on the hand/glove. Reads 5 flex sensors via ADC and streams raw data to the S3 master over a high-speed UART connection.

```
┌──────────────────────────────────────────────────┐        UART        ┌─────────────────────────────────────────┐
│              ESP32-C3 / ESP32-C6                 ├───────────────────►│       ESP32-S3 (LilyGO AMOLED)          │
│                                                  │ 500k baud (Serial) │                                         │
│ • Reads 5x Flex Sensors (ADC1_CH0..4)            │                    │ • Combines Flex + QMI8658 IMU Data      │
│ • Packets data with CRC16                        │                    │ • Runs TensorFlow Lite Micro (TinyML)   │
└──────────────────────────────────────────────────┘                    │ • Displays result on SH8601 AMOLED      │
                                                                        │ • Plays audio PCM via ES8311 Codec      │
                                                                        └────────────────────┬────────────────────┘
                                                                                             │ BLE
                                                                                             ▼
                                                                                   ┌──────────────────┐
                                                                                   │ Python BLE GUI   │
                                                                                   │ (get_data_sl.py) │
                                                                                   └──────────────────┘
```

---

## 2. Hardware Connections & Circuit Design

### Flex Sensor Voltage Divider Circuit
* **Sensors:** 5x 2.2" Resistive Flex Sensors (~9kΩ–10kΩ flat, up to 22kΩ–125kΩ bent).
* **Pull-Down Resistors:** 5x 22kΩ fixed resistors.
* **Wiring Configuration:**
  ```text
  3.3V Power ───► (Flex Sensor Pin 1)
                  (Flex Sensor Pin 2) ───┬───► [ ESP32-C3 ADC Pin ]
                                         │
                                   [ 22kΩ Resistor ]
                                         │
  GND (0V)   ───────────────────────────┘
  ```
* **Behavior:**
  * Straight finger (~10kΩ): ADC Voltage ~ **1.0V** (Low)
  * Bent finger (~100kΩ): ADC Voltage ~ **2.7V** (High)

### ESP32-C3 Pinout
* `ADC1_CH0` (GPIO0): Finger 1 (Thumb)
* `ADC1_CH1` (GPIO1): Finger 2 (Index)
* `ADC1_CH2` (GPIO2): Finger 3 (Middle)
* `ADC1_CH3` (GPIO3): Finger 4 (Ring)
* `ADC1_CH4` (GPIO4): Finger 5 (Pinky)
* `TX` (GPIO20) / `RX` (GPIO21): UART connection to ESP32-S3

### ESP32-S3 Hardware Peripherals (LilyGO T-Display-S3 AMOLED)
* **Display:** SH8601 AMOLED via QSPI
* **Touch Controller:** FT5x06 / FT3168 via `I2C_NUM_0`
* **PMU (Power Manager):** AXP2101 (`I2C_NUM_0`, Addr `0x34`)
* **IMU (Accelerometer / Gyroscope):** QMI8658 (`I2C_NUM_0`, Addr `0x6B`, SDA: GPIO15, SCL: GPIO14)
* **Audio Codec:** ES8311 (`I2C_NUM_0`, Addr `0x18`, I2S_NUM_0, MCLK: GPIO16, BCLK: GPIO9, WS: GPIO45, DOUT: GPIO8)

---

## 3. Communication Protocol (UART S3 ↔ C3)

* **Baud Rate:** 500,000 baud
* **S3 Request Packet (Master):** `0xAA 0x55 0x01 0x55 0xAA` (5 bytes)
* **C3 Response Packet (Slave):**
  * `0x00 0x00` (Header: 2 bytes)
  * `[ADC1..5 Data]` (10 bytes: 5x `uint16_t` little-endian)
  * `[CRC16-CCITT]` (2 bytes)
  * `0xFF 0xFF` (Footer: 2 bytes)

---

## 4. Software & Environment Configuration

### Framework & Requirements
* **Framework:** ESP-IDF **v5.2** (Installed at `C:\Espressif\frameworks\esp-idf-v5.2`)
* **Target Chips:** `esp32s3` and `esp32c3`

### PowerShell Terminal Initialization Commands
Before running `idf.py` in a new PowerShell window:
```powershell
Set-ExecutionPolicy -ExecutionPolicy RemoteSigned -Scope Process
$env:IDF_PATH = "C:\Espressif\frameworks\esp-idf-v5.2"
. C:\Espressif\Initialize-Idf.ps1
```

### Build & Flash Commands

1. **ESP32-S3 Main Project (`esp32s3_amoled`):**
   ```powershell
   cd E:\BKI26\Recognize-signlanguage-ver2\esp32s3_amoled
   idf.py set-target esp32s3
   idf.py -p <COMPORT> flash monitor
   ```

2. **ESP32-C3 Preprocessing Project (`esp32c6_preprocessing`):**
   ```powershell
   cd E:\BKI26\Recognize-signlanguage-ver2\esp32c6_preprocessing
   idf.py set-target esp32c3
   idf.py -p <COMPORT> flash monitor
   ```

3. **ESP32-C3 ADC Resistance Test Scratchpad (`esp32c3_test_adc`):**
   ```powershell
   cd E:\BKI26\Recognize-signlanguage-ver2\esp32c3_test_adc
   idf.py set-target esp32c3
   idf.py -p <COMPORT> flash monitor
   ```

---

## 5. Machine Learning (TinyML) Pipeline

* **Data Collection:** Run `python get_data_sl.py` (requires `pip install bleak matplotlib`). Connects to S3 over BLE and logs sensor datasets to `data/*.csv`.
* **Classes (10 Categories):**
  * `0_Free`, `1_Hold`, `2_Happy`, `3_Hello`, `4_I`, `5_Meet`, `6_Name`, `7_You`, `8_Thank_you`, `9_Good_bye`
* **Model Training:** Notebooks located in `Machine_learning_model/Tiny_ML_QAT/` (uses LSTM with Quantization-Aware Training - QAT).
* **Model Deployment:** Exported 8-bit quantized `.tflite` file is placed in `esp32s3_amoled/spiffs/model_qat.tflite` and flashed into the ESP32-S3 SPIFFS partition.

---

## 6. Critical Fixes & Gotchas

1. **Legacy I2C Touch Driver Panic (`ESP_ERR_INVALID_ARG`):**
   * *Issue:* `esp_lcd_new_panel_io_i2c_v1` under ESP-IDF v5.2 requires `tp_io_config.scl_speed_hz` to be `0` when using legacy bus `I2C_NUM_0`.
   * *Fix:* In `services_lcd.c`:
     ```c
     esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
     tp_io_config.scl_speed_hz = 0;
     ```

2. **ESP32-C3 ADC Calibration:**
   * *Issue:* ESP32-C3 does NOT support `line_fit` calibration (`ESP_ERR_NOT_SUPPORTED`).
   * *Fix:* Must use **`curve_fitting`** scheme:
     ```c
     adc_cali_curve_fitting_config_t cali_config = {
         .unit_id = ADC_UNIT_1,
         .atten = ADC_ATTEN_DB_12,
         .bitwidth = ADC_BITWIDTH_DEFAULT,
     };
     adc_cali_create_scheme_curve_fitting(&cali_config, &cali_handle);
     ```

3. **Dependencies Lock File Error:**
   * *Issue:* If `dependencies.lock` contains hardcoded paths from another PC, CMake fails.
   * *Fix:* Delete `dependencies.lock` so ESP-IDF regenerates paths relative to `$env:IDF_PATH`.
