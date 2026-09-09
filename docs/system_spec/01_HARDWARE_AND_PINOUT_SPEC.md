# Hardware and Pinout Specification

> **Document scope.** This specification covers the pinout, operating modes, and electrical characteristics of the AURA gesture recognition system, which spans two ESP32 platforms: the **ESP32-C6** (sensor preprocessing and ADC) and the **LilyGO ESP32-S3 AMOLED** (main application processor). Cross-platform signal relationships are documented here; the inter-chip serial protocol and framing are defined in `02_INTER_CHIP_UART_PROTOCOL.md`.

---

## 1. Complete Pinout Matrix

### 1.1 ESP32-C6 — Sensor Preprocessing Board (`esp32c6_preprocessing`)

The ESP32-C6 handles the 5-channel ADC acquisition of the flex sensor conditioning circuit. It is wired to the LilyGO ESP32-S3 AMOLED through UART1 (S3: `TX=GPIO42`, `RX=GPIO41`; C6: `TX=GPIO43`, `RX=GPIO44`). The same ESP32-C6 also manages a single RGB LED (WS2812) on GPIO 8.

| ESP32-C6 GPIO | Signal | Direction | Description |
|---|---|---|---|
| `GPIO1` | `ADC1_CH1` | Input | Flex sensor channel 1 (index finger) |
| `GPIO2` | `ADC1_CH2` | Input | Flex sensor channel 2 (middle finger) |
| `GPIO3` | `ADC1_CH3` | Input | Flex sensor channel 3 (ring finger) |
| `GPIO4` | `ADC1_CH4` | Input | Flex sensor channel 4 (little finger) |
| `GPIO5` | `ADC1_CH5` | Input | Flex sensor channel 5 (thumb) |
| `GPIO8` | `LED_STRIP` | Output | WS2812 single-LED status indicator |
| `GPIO43` | `UART1_TX` | Output | TX → ESP32-S3 GPIO41 (UART1_RX) |
| `GPIO44` | `UART1_RX` | Input | RX ← ESP32-S3 GPIO42 (UART1_TX) |
| — | `3V3` | Power | 3.3 V supply rail |
| — | `GND` | Power | Ground reference |

> **ADC attenuation.** All five channels use `ADC_ATTEN_DB_12` (≈3.9 V full-scale range at 12-bit resolution, i.e., 0–4095 counts). The ESP32-C6 ADC is powered from the 3.3 V rail, which is also the reference voltage for the voltage-divider circuit. This means the ADC reading is ratiometric: variations in VCC cancel out in the ratio computation.

### 1.2 LilyGO ESP32-S3 AMOLED — Main Processor (`esp32s3_amoled`)

All peripheral pin assignments are declared in `app_main.cpp` and `services_lcd.c`.

#### 1.2.1 I²C Shared Bus (I2C_NUM_0, SDA=GPIO15, SCL=GPIO14, 100 kHz)

All I²C devices share the same bus. The HAL enables internal pull-ups (`GPIO_PULLUP_ENABLE`) on both SDA and SCL.

| Device | I²C Address | SDA | SCL | Notes |
|---|---|---|---|---|
| QMI8658 IMU | `0x6B` | GPIO15 | GPIO14 | 6-axis accelerometer + gyroscope |
| PCF85063 RTC | `0x51` | GPIO15 | GPIO14 | Real-time clock |
| AXP2101 PMU | `0x34` | GPIO15 | GPIO14 | Power management IC |
| ES8311 Audio Codec (control) | `0x18` (`ES8311_ADDRRES_0`) | GPIO15 | GPIO14 | I²C control interface |
| FT5x06 Touch Controller | `0x38` | GPIO15 | GPIO14 | I²C (separate host) |
| TCA9554 IO Expander | `0x20` | GPIO15 | GPIO14 | I²C (separate host) |

> **Shared-bus constraint.** The camera, touch controller, and GT911 share the same I²C bus. The board physically muxes or disables one peripheral when another is in use. The firmware uses the `esp_io_expander_tca9554` component to control the bus arbitration lines on the TCA9554 (GPIO expander pins 0–2 driven low during camera access, then released).

#### 1.2.2 I²S Audio Bus (I2S_NUM_0)

| Signal | GPIO | Direction | Description |
|---|---|---|---|
| `MCLK` | GPIO16 | Output | Master clock (16 000 × 384 = 6 144 000 Hz) |
| `BCLK` | GPIO9 | Output | Bit clock (64 × 16 000 / 2 = 512 000 Hz, stereo) |
| `WS` | GPIO45 | Output | Word select / left-right clock (16 000 Hz) |
| `DOUT` | GPIO8 | Output | DAC output → ES8311 DIN |
| `DIN` | GPIO10 | Input | Microphone input ← ES8311 DOUT |

> **I²S mode.** The HAL configures Philips I²S standard mode with `I2S_SLOT_MODE_STEREO` and `I2S_DATA_BIT_WIDTH_16BIT`. The ES8311 operates in mono microphone mode internally; the I²S bus carries stereo frames, but only the left channel contains valid microphone data.

#### 1.2.3 UART1 — Flex Sensor Communication (500 000 baud, 8N1)

| Signal | GPIO | Direction | Description |
|---|---|---|---|
| `TX` | GPIO42 | Output | TX to ESP32-C6 `GPIO44` (`FLEX_UART_TX_PIN = 42`) |
| `RX` | GPIO41 | Input | RX from ESP32-C6 `GPIO43` (`FLEX_UART_RX_PIN = 41`) |

> **Baud rate tolerance.** At 500 000 baud ± 1.5 %, the ESP32-S3 UART1 tolerance at 80 MHz APB is well within ± 2 %, so no baud-rate adjustment is needed.

#### 1.2.4 QSPI Display Bus (SPI2_HOST)

| Signal | GPIO | Direction | Description |
|---|---|---|---|
| `CS` | GPIO12 | Output | Chip select (active low) |
| `PCLK` | GPIO11 | Output | SPI clock (40 MHz QSPI mode) |
| `D0` | GPIO4 | Bidir | QSPI data bit 0 |
| `D1` | GPIO5 | Bidir | QSPI data bit 1 |
| `D2` | GPIO6 | Bidir | QSPI data bit 2 |
| `D3` | GPIO7 | Bidir | QSPI data bit 3 |

#### 1.2.5 Power Rails (via AXP2101 PMU)

| Rail | Voltage | Controlled by | Use |
|---|---|---|---|
| `BLDO1` | 3.3 V | AXP2101 | Audio codec analog, SD card |
| `BLDO2` | 3.3 V | AXP2101 | Display and backlight |
| `Vbus` | 5 V | AXP2101 | USB-C charging input |
| `Battery` | 3.7–4.2 V | AXP2101 | LiPo battery (via IP5306-like path) |

#### 1.2.6 Miscellaneous GPIOs

| GPIO | Function | Notes |
|---|---|---|
| GPIO0 | Calibration button | Active low, pulled up |
| GPIO21 | Touch interrupt | FT5x06 `INT` pin, active low |
| GPIO46 | Power amplifier enable | Active high, drives external Class-D PA |

---

## 2. Five-Finger Flex Sensor Conditioning Circuit

### 2.1 Voltage Divider Schematic

Each of the five resistive flex sensors is biased by a **fixed reference resistor** ($R_{fixed}$) in a classic voltage-divider configuration:

```
   3.3 V ──────┬──────────────────┬──────────────────┐
               │                  │                  │
          ┌────┴────┐        ┌────┴────┐        ┌────┴────┐
          │ R_fixed  │        │ R_fixed  │        │ R_fixed  │
          │ (sensor  │        │ (sensor  │        │ (sensor  │
          │  rail)   │        │  rail)   │        │  rail)   │
          └────┬────┘        └────┬────┘        └────┬────┘
               │                  │                  │
           Flex R_flex         Flex R_flex         Flex R_flex
          (index→thumb)          (middle)           (ring)
               │                  │                  │
              GND                GND                GND
```

**Full topology per channel:**

```
3.3 V ──[R_fixed]── node V_sensor ──[R_flex]── GND
                   │
                   └─── ADC1_CHn (ESP32-C6 GPIO n)
```

### 2.2 Transfer Function

The voltage at the ADC input is:

$$V_{sensor} = V_{CC} \cdot \frac{R_{flex}}{R_{fixed} + R_{flex}}$$

The ESP32-C6 ADC produces a 12-bit unsigned integer:

$$ADC_{raw} = \left\lfloor 4095 \cdot \frac{V_{sensor}}{V_{CC}} \right\rfloor = \left\lfloor 4095 \cdot \frac{R_{flex}}{R_{fixed} + R_{flex}} \right\rfloor$$

Solving for the flex resistance:

$$R_{flex} = \frac{ADC_{raw}}{4095 - ADC_{raw}} \cdot R_{fixed}$$

where $ADC_{raw}$ is the raw 12-bit value (0–4095) and $R_{fixed}$ is the chosen reference resistor value in the same units as the result.

### 2.3 Reference Resistor Selection

The fixed reference resistor ($R_{fixed}$) should be chosen to centre the measurement range in the expected $R_{flex}$ operating range:

- **Flat (no bend):** $R_{flex} \approx 10\text{–}30\ \text{k}\Omega$
- **Full bend:** $R_{flex} \approx 40\text{–}100\ \text{k}\Omega$

A reference of $R_{fixed} = 33\ \text{k}\Omega$ gives approximately equal voltage span across this range:

$$V_{flat} \approx 3.3 \times \frac{20\text{k}}{33\text{k} + 20\text{k}} \approx 1.24\ \text{V}$$

$$V_{bent} \approx 3.3 \times \frac{70\text{k}}{33\text{k} + 70\text{k}} \approx 2.27\ \text{V}$$

This spans roughly 41 %–69 % of the 3.3 V rail, comfortably within the ESP32-C6 ADC's 3.9 V maximum attenuation range.

### 2.4 Calibration: Min/Max Flex Limits

The firmware stores per-sensor min/max raw ADC values in NVS under namespace `flex_calib`. These define the 0 %–100 % normalization range.

**Min value** (`min_values`, NVS key): Captured by asking the user to fully flex each finger (maximum resistance, minimum ADC count). The device holds this value as the "fully bent" baseline.

**Max value** (`max_values`, NVS key): Captured by asking the user to fully extend each finger (minimum resistance, maximum ADC count). The device holds this value as the "fully straight" ceiling.

**Normalization formula (applied at runtime):**

```c
normalized = (raw_adc - min_adc) / (max_adc - min_adc) * 100.0f;
if (normalized < 0.0f) normalized = 0.0f;
if (normalized > 100.0f) normalized = 100.0f;
```

The NVS keys `has_min` and `has_max` are booleans that track whether each calibration store has been populated.

**Click threshold hysteresis** is stored as ×10 integers (e.g., 650 = 65.0 %). The on/off pairs prevent oscillation:

```
Left  click ON:  normalized ≤ s_flex_left_on   (default 65.0 %)
Left  click OFF: normalized ≥ s_flex_left_off  (default 70.0 %)
Right click ON:  normalized ≤ s_flex_right_on  (default 70.0 %)
Right click OFF: normalized ≥ s_flex_right_off (default 75.0 %)
```

---

## 3. QMI8658 6-Axis IMU

### 3.1 I²C Interface

| Parameter | Value |
|---|---|
| I²C slave address | `0x6B` (SA0 = high) |
| Bus | I2C_NUM_0 (shared) |
| Clock frequency | 100 kHz |
| Register access | Standard I²C write-then-read protocol |

### 3.2 Accelerometer Configuration

| Parameter | Value |
|---|---|
| Full-scale range | **±16 g** (`ACC_RANGE_16G`) |
| Output data rate | **1000 Hz** (`ACC_ODR_1000Hz`) |
| Low-pass filter | **Mode 0** (`LPF_MODE_0`) |
| Enabled | Yes |
| Scale factor applied | **×10.0** (output in ±160 units) |

### 3.3 Gyroscope Configuration

| Parameter | Value |
|---|---|
| Full-scale range | **±1024 °/s** (`GYR_RANGE_1024DPS`) |
| Output data rate | **7174.4 Hz** (`GYR_ODR_7174_4Hz`) |
| Low-pass filter | **Mode 3** (`LPF_MODE_3`) |
| Enabled | Yes |

### 3.4 Unit Conversion Formulas

The QMI8658 outputs raw 16-bit signed integers. The driver (`drivers_qmi8658.cpp`) applies the following conversions before populating `ImuSample`:

**Accelerometer** (raw 16-bit two's complement, range ±32768 for ±16 g):

$$\text{accel\_g} = \frac{\text{raw}}{32768} \times 16$$

The driver further multiplies by 10, so the output `ax`, `ay`, `az` are in units of **±160**:

```c
out->ax = s_acc.x * 10.0f;   // raw accel × 10 → ±160 range
out->ay = s_acc.y * 10.0f;
out->az = s_acc.z * 10.0f;
```

**Gyroscope** (raw 16-bit two's complement, range ±32768 for ±1024 °/s):

$$\text{gyro\_dps} = \frac{\text{raw}}{32768} \times 1024$$

The driver passes the raw gyroscope value directly, so `gx`, `gy`, `gz` are in **°/s** (approximately ±1024).

**Temperature** (raw 8-bit unsigned, 0 = −40 °C, 1 LSB = 1 °C, offset + 0):

$$T_{°C} = \text{raw} - 0 \quad (\text{approximately; calibration offset varies})$$

The QMI8658 returns temperature as a raw 8-bit value. The driver passes it as `temperature_c` without additional offset.

### 3.5 Data-Ready Polling

The `imu_driver_read()` function first calls `s_qmi.getDataReady()` to poll the DRDY pin (or register flag). The IMU service task polls at a 33 ms interval (`svc_cfg.interval_ms = 33`), which corresponds to ~30 Hz effective sampling rate for the application layer. The raw IMU ODR (7174 Hz gyro, 1000 Hz accel) is higher, but only the values present at the 30 Hz poll tick are consumed.

---

## 4. ES8311 Audio Codec & Microphone

### 4.1 I²C Control Interface

| Parameter | Value |
|---|---|
| I²C slave address | `0x18` (`ES8311_ADDRRES_0`) |
| Bus | I2C_NUM_0 (shared) |
| Clock frequency | 100 kHz |

The ES8311 is configured via I²C register writes using the `es8311.h` / `es8311.cpp` component. The driver sets:

- **ADC resolution**: 16-bit (`ES8311_RESOLUTION_16`)
- **DAC resolution**: 16-bit (`ES8311_RESOLUTION_16`)
- **Microphone bias**: Enabled (required for electret capsule)
- **Microphone gain**: `ES8311_MIC_GAIN_42DB` (42 dB, enum value 7 — the highest valid scale)
- **ADC input mode**: Single-ended (the onboard microphone is a single-ended electret capsule)

> **Gain note.** The app_main comment warns that writing `ES8311_MIC_GAIN_MAX` (the enum's exclusive upper-bound sentinel) to register 0x16 sets `ADC_RAMCLR` and produces silence. The highest valid scale is 42 dB (enum value 7). Measured peak capture at 42 dB was approximately −44 dBFS, which is within the acceptable range for the small onboard electret microphone.

### 4.2 I²S Bus Configuration

| Parameter | Value |
|---|---|
| I²S port | `I2S_NUM_0` |
| Mode | Philips I²S Standard, Master |
| Word select | 16 000 Hz (period = 62.5 µs) |
| Bit clock | 512 000 Hz (64 × 16 000 / 2, for stereo 16-bit) |
| Data bit width | 16-bit |
| Slot mode | Stereo (left channel carries mono mic data) |
| MCLK source | GPIO16, driven by ESP32-S3 |
| MCLK frequency | 16 000 × 384 = **6 144 000 Hz** (`I2S_MCLK_MULTIPLE_384`) |

### 4.3 Recording Format

| Parameter | Value |
|---|---|
| Sample rate | 16 000 Hz |
| Bit depth | 16-bit signed PCM |
| Channels | Mono (left I²S slot) |
| Endianness | Little-endian |
| Buffer frame size | 2400 bytes (= 1200 mono samples = 75 ms per frame) |

The `audio_service` reads `frame_bytes = 2400` from the I²S DMA buffer in a FreeRTOS task at priority 6, providing audio chunks suitable for streaming or batch upload.

### 4.4 DAC Output (Playback)

| Parameter | Value |
|---|---|
| Output | Mono DAC → headphone jack |
| Volume | 0–100, default 40, persisted to NVS key `audio.volume` |
| PA enable | GPIO46 active high |

Playback uses `i2s_channel_preload_data()` for gapless startup, followed by `i2s_channel_write()` for continuous streaming. The ES8311 DAC is configured in the same `es8311_init()` call as the ADC.

---

## 5. LilyGO SH8601 AMOLED Display

### 5.1 Display Characteristics

| Parameter | Value |
|---|---|
| Driver IC | SH8601 (custom Sitronix-variant AMOLED driver) |
| Resolution | **368 × 448 pixels** |
| Active area | 1.8-inch circular-ish (AMOLED) |
| Interface | **QSPI** (4-bit data bus) |
| Bus host | SPI2_HOST |
| Pixel format | RGB565 (16 bpp) in the deployed build |
| Frame buffer depth | `LCD_BIT_PER_PIXEL` = 16 (RGB565) |

### 5.2 QSPI Interface Timing

| Parameter | Value |
|---|---|
| Pixel clock (PCLK) | 40 MHz |
| SPI mode | 0 (CPOL=0, CPHA=0) |
| Command/address width | 8-bit command, 32-bit in QSPI mode |
| Data width | 4-bit (QSPI, D0–D3) |
| Max transfer size | 368 × 448 × 3 bytes = 494 592 bytes |

The QSPI opcodes used by the driver:

```c
#define LCD_OPCODE_WRITE_CMD   0x02   // Write command
#define LCD_OPCODE_READ_CMD    0x03   // Read command
#define LCD_OPCODE_WRITE_COLOR 0x32   // Write color data (RAMWR)
```

When transmitting a command in QSPI mode, the driver packs:
```
bits[31:24] = LCD_OPCODE_WRITE_CMD  (0x02)
bits[23:16] = 0x00
bits[15:8]  = param_bytes (0 for no-param commands)
bits[7:0]   = LCD command byte
```

### 5.3 Initialization Sequence

```c
static const sh8601_lcd_init_cmd_t lcd_init_cmds[] = {
    {0x11, (uint8_t[]){0x00}, 0, 120},   // Sleep out, 120 ms delay
    {0x44, (uint8_t[]){0x01, 0xD1}, 2, 0}, // Column address set: 0x01D1 (369 pixels)
    {0x35, (uint8_t[]){0x00}, 1, 0},       // Tearing effect line on
    {0x53, (uint8_t[]){0x20}, 1, 10},     // Display brightness control
    {0x2A, (uint8_t[]){0x00, 0x00, 0x01, 0x6F}, 4, 0}, // CASET: 0x0000–0x016F
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xBF}, 4, 0}, // RASET: 0x0000–0x01BF
    {0x51, (uint8_t[]){0x00}, 1, 10},       // Write display brightness
    {0x29, (uint8_t[]){0x00}, 0, 10},       // Display on
    {0x51, (uint8_t[]){0xFF}, 1, 0},         // Max brightness
};
```

### 5.4 Backlight / Power GPIO Sequencing

The AXP2101 PMU controls the display power rail (`BLDO2`). Backlight is controlled via the PMU (not a direct GPIO). The startup sequence is:

1. **AXP2101 BLDO2 enable** → 3.3 V applied to display
2. **IO expander TCA9554 pins 0–2** → driven low for 200 ms (display reset via expansion GPIO)
3. **IO expander pins 0–2** → driven high (release reset)
4. **SPI2 QSPI bus init** → PCLK=GPIO11, CS=GPIO12, D0–D3=GPIO4–7
5. **SH8601 init sequence** → sleep out, column/row set, display on
6. **BLDO2 voltage** → 3300 mV (both `setBLDO1Voltage` and `setBLDO2Voltage` set to 3300)
7. **LVGL task start** → frame buffer flush begins

The display is rotated 180° by swapping X and Y axes and mirroring both (`esp_lcd_panel_swap_xy(panel_handle, false)` + `esp_lcd_panel_mirror(panel_handle, true, true)`).

### 5.5 LVGL DMA Buffer Configuration

| Parameter | Value |
|---|---|
| Buffer height | `LCD_V_RES / 8 = 56 rows` |
| Buffer width | Full width (368 pixels) |
| Buffer pixels | 368 × 56 = 20 608 |
| Buffer bytes | 20 608 × 2 = 41 216 bytes (RGB565) |
| Allocation | `MALLOC_CAP_DMA` (internal SRAM only, no PSRAM) |
| Double-buffered | Yes (two buffers allocated) |

The reduced flush granularity (56 rows vs. full-screen 448) was necessary to leave enough contiguous internal SRAM for the Wi-Fi driver buffers.

---

## 6. AXP2101 Power Management IC

| Parameter | Value |
|---|---|
| I²C address | `0x34` |
| Bus | I2C_NUM_0 (shared) |
| Clock frequency | 100 kHz |
| Library | `XPowersLib` (Espressif community component) |

The driver enables the following measurements:
- `enableVbusVoltageMeasure()` — USB-C input
- `enableBattVoltageMeasure()` — LiPo battery
- `enableSystemVoltageMeasure()` — 3.3 V rail
- `enableTemperatureMeasure()` — on-chip junction temperature
- `disableTSPinMeasure()` — TS pin (thermistor) disabled

Battery percentage is read via `getBatteryPercent()` (0–100 %). Battery voltage is read via `getBattVoltage()` (mV). The driver also controls two boost outputs:

| Output | Voltage | Enabled |
|---|---|---|
| `BLDO1` | 3.3 V | Yes |
| `BLDO2` | 3.3 V | Yes |

---

## 7. PCF85063 Real-Time Clock

| Parameter | Value |
|---|---|
| I²C address | `0x51` |
| Bus | I2C_NUM_0 (shared) |
| Clock frequency | 100 kHz |
| Registers | Time: 0x04–0x0A (seconds, minutes, hours, days, weekdays, months, years) |

The driver converts BCD to decimal on read and decimal to BCD on write:

```c
uint8_t bcd_to_dec(uint8_t value) { return ((value >> 4) * 10) + (value & 0x0F); }
uint8_t dec_to_bcd(uint8_t value) { return ((value / 10) << 4) | (value % 10); }
```

Year range: 2000–2099. The RTC service reads the time every 1000 ms (priority 11, the highest in the system) and updates the display.

---

## 8. FT5x06 Capacitive Touch Controller

| Parameter | Value |
|---|---|
| I²C address | `0x38` |
| Bus | I2C_NUM_0 (separate from shared I²C) |
| Interrupt pin | GPIO21 (active low) |
| Reset pin | −1 (not used; soft reset via I²C) |
| Resolution | Matches display: 368 × 448 |

The touch controller uses the `esp_lcd_touch_ft5x06` managed component. Swipe gestures are detected in `example_lvgl_touch_cb()`: an upward swipe from within 80 px of the bottom edge (y ≥ 368) triggers screen dismissal in all active app screens.

---

## 9. TCA9554 I/O Expander

| Parameter | Value |
|---|---|
| I²C address | `0x20` (`ESP_IO_EXPANDER_I2C_TCA9554_ADDRESS_000`) |
| Bus | I2C_NUM_0 (separate host) |
| Pins used | P0, P1, P2 as outputs |

Pins P0–P2 control the camera/display reset mux. All three are initially driven low for 200 ms during display init, then set high to release the display from reset.

---

## 10. Hardware Design Notes

### 10.1 Shared I²C Bus Arbitration

The shared I²C bus (GPIO15/GPIO14) carries four devices: QMI8658 (0x6B), PCF85063 (0x51), AXP2101 (0x34), and ES8311 (0x18). Since all have different addresses, there is no address collision. The camera and touch controller use a separate I²C host (TOUCH_HOST = I2C_NUM_0 but with dedicated SCL/SDA pins GPIO14/GPIO15 respectively — the same pins as the shared bus but driven through the TCA9554 expansion GPIO for bus muxing).

### 10.2 ADC Calibration

The ESP32-C6 firmware (`esp32c3_test_adc` / `esp32c6_preprocessing`) uses `adc_cali_create_scheme_curve_fitting()` to apply eFuse-calibrated ADC curve fitting when available. This converts raw 12-bit counts to millivolts:

```c
adc_cali_raw_to_voltage(calibration, raw_adc, &millivolts);
```

The ratiometric nature of the voltage divider means that VCC variations cancel out in the $R_{flex}$ computation — but applying the voltage calibration still improves absolute accuracy for the min/max calibration stores.

### 10.3 ESP32-C3 ADC Reference

The companion `esp32c3_test_adc` project demonstrates that on ESP32-C3 (and by extension ESP32-C6 with the same ESP-IDF ADC driver), the five ADC channels map to GPIO0–GPIO4:

```
ESP32-C3 GPIO0  → ADC1_CH0  (Flex 1 — Index)
ESP32-C3 GPIO1  → ADC1_CH1  (Flex 2 — Middle)
ESP32-C3 GPIO2  → ADC1_CH2  (Flex 3 — Ring)
ESP32-C3 GPIO3  → ADC1_CH3  (Flex 4 — Little)
ESP32-C3 GPIO4  → ADC1_CH4  (Flex 5 — Thumb)
```

Each channel is averaged over 16 samples (`FLEX_SAMPLE_COUNT = 16`) before reporting, providing a 4× effective resolution improvement through oversampling.

### 10.4 Power Sequencing Dependencies

```
                    ┌──────────────┐
USB-C 5V ──────────►│  AXP2101     │
                    │  PMU         │
                    └──┬────────┬──┘
                       │        │
               BLDO1=3.3V  BLDO2=3.3V
                   │            │
            Audio/SD Card   Display
            (ES8311,     (SH8601 AMOLED)
             SD card)
                   │            │
                   ▼            ▼
            I2S Codec ◄─── QSPI Display
            (GPIO16,      (GPIO11-12,
             9,45,8,10)    4-7)
                   │
                   ▼
            I2S Mic (ES8311 DOUT → GPIO10)
```

---

*Last updated from source: `esp32s3_amoled/main/app_main.cpp`, `esp32s3_amoled/main/services/services_lcd.c`, `esp32s3_amoled/main/drivers/drivers_qmi8658.cpp`, `esp32s3_amoled/main/drivers/drivers_es8311.cpp`, `esp32s3_amoled/managed_components/espressif__esp_lcd_sh8601/esp_lcd_sh8601.c`, `esp32c6_preprocessing/main/main.c`, `esp32c3_test_adc/main/main.c`.*
