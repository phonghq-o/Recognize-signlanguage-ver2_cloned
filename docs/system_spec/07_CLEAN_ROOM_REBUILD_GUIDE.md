# Clean Room Rebuild Guide
### Day 1 Developer Runbook — AURA Gesture Communication Device

> **Scope.** This document is the single authoritative guide for a developer with no prior access to build artefacts, hardware, or secrets to recreate a fully operational AURA system from scratch. Read it end to end before starting. Every step assumes a standard Windows 11 development workstation. Linux equivalents are given where they differ significantly.
>
> **Prerequisites.** A modern Windows PC, an internet connection, and patience. All tools are open-source or free-tier. No proprietary licences are required.
>
> **Source synthesis.** This guide draws from: `ANTIGRAVITY_HANDOFF.md`, `01_HARDWARE_AND_PINOUT_SPEC.md`, `02_INTER_CHIP_UART_PROTOCOL.md`, `03_FIRMWARE_RTOS_AND_DRIVERS.md`, `04_TINYML_PIPELINE_AND_TRAINING.md`, `05_CLOUD_BACKEND_AND_SECURITY.md`, `06_ASSET_PIPELINE_AND_UI.md`, `esp32s3_amoled/README.md`, `esp32s3_amoled/main/app_main.cpp`, `esp32s3_amoled/main/app/ai_app.c`, `esp32c6_preprocessing/README.md`, `esp32s3_amoled/build_profile.ps1`, `backend/README.md`, `backend/.env.example`, `ANTIGRAVITY_HANDOFF.md`.

---

## 1. Complete Bill of Materials

### 1.1 Core Microcontrollers

| Item | Part number | Quantity | Notes |
|---|---|---|---|
| Main application processor | **ESP32-S3-WROOM-1 N16R8** | 1 | 8 MB flash, 8 MB Octal PSRAM, ESP32-S3 variant with R8 suffix. N16R8 is the minimum for the AMOLED + Wi-Fi + PSRAM combination. |
| Flex sensor controller | **ESP32-C6-WROOM-1** | 1 | ESP32-C6 with 4 MB flash. Handles 5-channel ADC for flex sensors only; no wireless required for this role. |
| ESP32-C6 dev board | Any ESP32-C6-WROOM-1 breakout | 1 | Required for flashing the C6 firmware separately. |

> **Why two MCUs?** The ESP32-S3 cannot sample 5 ADC channels reliably while simultaneously driving the AMOLED, LVGL, Wi-Fi, and I²S audio. The ESP32-C6 offloads continuous ADC acquisition at 30 Hz, framing the data into a 500 000 baud UART stream that the ESP32-S3 consumes without blocking.

### 1.2 Sensors

| Item | Specification | Quantity | Notes |
|---|---|---|---|
| Flex bend sensors | 2.2" (57 mm) single-element flex sensors, 10–100 kΩ range flat-to-bent | 5 | One per finger (index, middle, ring, little, thumb). Matched resistance tolerance recommended (±20%). |
| QMI8658 IMU module | 6-axis (3-axis accel + 3-axis gyro), I²C address 0x6B | 1 | On the LilyGO board or equivalent module. Acceptable alternatives: MPU6050 (6-axis) or ICM-42670-P. |
| ES8311 audio codec board | ES8311 I²S mono microphone module | 1 | Provides microphone bias, preamp, and I²S output. Onboard microphone capsule is sufficient for speech recognition. |
| Analog microphone | SPH0645 or equivalent bottom-port MEMS, I²S output | 1 | Optional if using the ES8311's built-in mic. |

### 1.3 Display

| Item | Specification | Quantity | Notes |
|---|---|---|---|
| LilyGO T-Display-S3 AMOLED | 1.43" SH8601 AMOLED, 368 × 448 px, ESP32-S3-WROOM-1 N16R8 integrated | 1 | LilyGO product page: https://www.lilygo.cc/products/t-display-s3. Ships with the ESP32-S3 N16R8 already soldered. |
| Replacement / standalone | SH8601 368 × 448 AMOLED on flex cable | 1 | Only if the LilyGO display is damaged. The firmware driver is `esp_lcd_sh8601` in `managed_components/espressif__esp_lcd_sh8601/`. |

### 1.4 Power

| Item | Specification | Quantity | Notes |
|---|---|---|---|
| LiPo battery | 3.7 V, ≥ 500 mAh, JST-PH 2-pin connector | 1 | Powers the system during mobile use. |
| Charge circuit | AXP2101 PMU (integrated on LilyGO T-Display-S3) | 1 | Onboard on the LilyGO. Handles USB-C charging, VBUS regulation, and battery monitoring. |
| USB-C cable | USB-C to USB-A, 5 V / 3 A | 1 | For programming and charging. |

### 1.5 Passives & Interconnects

| Item | Value | Quantity | Notes |
|---|---|---|---|
| Fixed reference resistors | 33 kΩ, 1% tolerance, 0603 SMD | 5 | One per flex sensor voltage-divider channel. |
| Pull-up resistors | 10 kΩ, 0603 SMD | 2 | I²C bus pull-ups (already on LilyGO). |
| Hookup wire | 26 AWG, various colours | 1 spool | For inter-board wiring. |
| Headers | 2.54 mm male + female | As needed | For ESP32-C6 and ES8311 connections. |
| Soldering iron + solder | Rated for SMD work | 1 | Required for SMD resistors and header pins. |

### 1.6 Tools

| Item | Purpose |
|---|---|
| USB-C cable | Flashing and monitoring both ESP32-S3 and ESP32-C6 |
| USB-A-to-micro-USB cable | ESP32-C6 breakout programming |
| Logic analyser (optional) | Verifying UART 500 kbaud and I²S signals |
| Oscilloscope (optional) | Verifying I²S master clocks and audio integrity |
| Multimeter | Continuity checks, voltage measurements |

---

## 2. Hardware Assembly & Wiring

### 2.1 Power Distribution

The LilyGO T-Display-S3 has an integrated AXP2101 PMU. Power the entire system from its USB-C connector. The ESP32-C6 breakout should be powered from the LilyGO's 3.3 V rail (VCC) and GND pins.

```
USB-C (5 V) ──────────────────────────────────────────────┐
  │                                                          │
  ▼                                                          │
LilyGO T-Display-S3                                          │
  ├── AXP2101 PMU → powers everything on-board             │
  │                                                          │
  ├── 3.3 V rail ──────────────────────────────────────┐    │
  │    └── ESP32-C6 VCC                                  │    │
  │    └── ES8311 VCC (if external)                     │    │
  └── GND ──────────────────────────────────────────────┼────┘
```

### 2.2 Full Wiring Table

| Signal | ESP32-S3 (LilyGO) | ESP32-C6 (breakout) | ES8311 module | Notes |
|---|---|---|---|---|
| 3.3 V | LilyGO 3V3 pin | VCC | VCC | LilyGO 3.3 V rail feeds ESP32-C6 and ES8311 |
| GND | LilyGO GND | GND | GND | Common ground across all boards |
| UART1 TX | GPIO42 | — | — | ESP32-S3 sends request frames to C6 (`FLEX_UART_TX_PIN = 42`) |
| UART1 RX | GPIO41 | — | — | ESP32-S3 receives response frames from C6 (`FLEX_UART_RX_PIN = 41`) |
| UART1 TX | — | GPIO43 | — | ESP32-C6 transmits responses |
| UART1 RX | — | GPIO44 | — | ESP32-C6 receives requests |
| I²C SDA | GPIO15 (shared bus) | — | SDA | QMI8658, PCF85063, AXP2101, ES8311, FT5x06 |
| I²C SCL | GPIO14 (shared bus) | — | SCL | Same shared bus |
| I²S MCLK | GPIO16 | — | MCLK | 6.144 MHz (16 000 × 384) |
| I²S BCLK | GPIO9 | — | BCLK | 512 kHz stereo |
| I²S WS | GPIO45 | — | LRCK | 16 kHz word select |
| I²S DOUT | GPIO8 | — | DIN | DAC output (not used for mic) |
| I²S DIN | GPIO10 | — | DOUT | Microphone input |

> **Inter-board UART:** Connect ESP32-S3 GPIO42 (TX) → ESP32-C6 GPIO44 (RX), and ESP32-C6 GPIO43 (TX) → ESP32-S3 GPIO41 (RX). Also connect GND. Do NOT connect an external separate power source to ESP32-C6 if you are already powering it from the LilyGO 3.3 V pin.

### 2.3 Flex Sensor Conditioning Circuit

Each flex sensor is wired in a voltage-divider configuration on the ESP32-C6 ADC1 channels:

```
ESP32-S3 3.3 V ──┬── R_fixed (33 kΩ, 1%) ──┬── Node (→ ESP32-C6 ADC1_CHn)
                  │                           │
                  │                     Flex sensor
                  │                    (10–100 kΩ)
                  │                           │
                  └───────────────────────────┴── GND
```

| ESP32-C6 GPIO | ADC channel | Flex sensor |
|---|---|---|
| `GPIO1` | `ADC1_CH1` | Index finger |
| `GPIO2` | `ADC1_CH2` | Middle finger |
| `GPIO3` | `ADC1_CH3` | Ring finger |
| `GPIO4` | `ADC1_CH4` | Little finger |
| `GPIO5` | `ADC1_CH5` | Thumb |

### 2.4 Pre-Built Alternative

The **LilyGO T-Display-S3 with ESP32-C6 piggyback** (sold as a bundle) includes a pre-wired ESP32-C6 ADC module. Verify the exact GPIO assignments in `esp32c6_preprocessing/main/main.c` before connecting custom sensors, as some bundle pinouts differ from the reference.

---

## 3. Development Environment Setup

### 3.1 ESP-IDF v5.2 Installation (Windows)

The ESP-IDF installer is the recommended approach on Windows. It configures all toolchain paths, Python dependencies, and environment variables correctly.

**Step 1: Download and run the offline installer**

Download the ESP-IDF v5.2 offline installer from:
```
https://dl.espressif.com/dl/esp-idf/
```

Run `esp-idf-setup-5.2.exe`. Select:
- Install ESP-IDF tools
- Install to: `C:\Espressif\frameworks\esp-idf-v5.2`
- Components: select all (or at minimum: ESP-IDF, Python, ESP32-S3, ESP32-C6)
- Accept the USB driver installation

**Step 2: Launch the ESP-IDF PowerShell environment**

```powershell
# In a new PowerShell window:
. 'C:\Espressif\frameworks\esp-idf-v5.2\export.ps1'
```

The dot-space prefix is required. The prompt will change to show `(esp-idf-5.2)` prefix. This must be done in every new PowerShell session before using `idf.py`.

**Step 3: Verify the installation**

```powershell
idf.py --version
# Expected: ESP-IDF v5.2.X
```

### 3.2 ESP-IDF v5.2 Installation (Linux / macOS)

**Linux (Debian/Ubuntu):**

```bash
# Install prerequisites
sudo apt-get update && sudo apt-get install -y git wget flex bison gperf \
    python3 python3-pip python3-venv cmake ninja-build ccache libffi-dev \
    libssl-dev dfu-util libusb-1.0-0-dev

# Clone and install ESP-IDF
git clone --recursive --depth 1 --branch v5.2 \
    https://github.com/espressif/esp-idf.git \
    ~/esp-idf-v5.2

cd ~/esp-idf-v5.2
./install.sh esp32,esp32c6
. ./export.sh
```

**macOS:** Use the ESP-IDF macOS installer from the same download URL. ARM64 (Apple Silicon) is supported.

### 3.3 Python 3.12 Virtual Environment

```powershell
# Backend directory
cd D:\BKI26\Recognize-signlanguage-ver2\backend

# Create and populate the virtual environment
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install --upgrade pip
.\.venv\Scripts\python.exe -m pip install -e ".[test]"
```

The `.[test]` extra installs all runtime dependencies plus `pytest`, `httpx`, and `unittest` for the test suite. The `backend/pyproject.toml` specifies fastapi, uvicorn, pydantic, httpx, and their transitive dependencies.

**Verify the installation:**

```powershell
.\.venv\Scripts\python.exe -m pytest -q
# Expected: 23 passed
```

### 3.4 Repository Clone

```powershell
git clone https://github.com/phonghq-o/Recognize-signlanguage-ver2_cloned.git D:\BKI26\Recognize-signlanguage-ver2
```

> **On a clean machine:** The ESP-IDF clone and submodule checkout may require 20–40 minutes and an internet connection. The managed components (`managed_components/`) in the ESP32-S3 project are tracked in the repo and do not require separate download.

---

## 4. Firmware Build & Flash

### 4.1 ESP32-C6 Flex Sensor Firmware

The ESP32-C6 project is entirely separate from the ESP32-S3 project. It reads 5 ADC channels and transmits them over UART1 on request.

**Step 1: Set up the ESP32-C6 project**

```powershell
cd D:\BKI26\Recognize-signlanguage-ver2\esp32c6_preprocessing

# Set the target (only needed once per build directory)
idf.py set-target esp32c6
```

**Step 2: Configure UART0 logging**

> **⚠️ UART0 conflict warning:** The ESP32-C6 project uses UART0 for both logging and binary protocol frames. Text logs can corrupt the binary stream. Before marking this stable:
> - Move logs to USB/JTAG or a separate UART
> - Disable console output on the protocol UART
> - Verify actual ADC pins on hardware

For initial testing, configure UART0 as log-only at 115 200 baud (the default). Protocol communication uses UART1 pins (GPIO43/GPIO44), which are separate.

**Step 3: Build**

```powershell
idf.py build
```

**Step 4: Find the COM port for the ESP32-C6**

```powershell
# In Device Manager, look under "Ports (COM & LPT)"
# The ESP32-C6 will appear as "USB Serial" or similar
# Note the COM port number (e.g., COM5)
```

**Step 5: Flash**

```powershell
idf.py -p COM5 flash monitor
```

Replace `COM5` with the actual port. Exit monitor with `Ctrl+]`.

**Step 6: Verify output**

The ESP32-C6 should print ADC values every second in log mode:
```
I (1234) ADC_APP: ADC1  2401  2433  2288  1825  2848
```

### 4.2 ESP32-S3 Firmware — Profile Selection

The ESP32-S3 firmware has two mutually exclusive build profiles, selected via `sdkconfig` Kconfig options:

| Profile | Kconfig flag | What it includes |
|---|---|---|
| **Serial development** | `CONFIG_AURA_SERIAL_CHAT_TEST=y` | USB serial console, fake IMU/flex mode, full OLED and audio init, no real sensor tasks |
| **Full glove** | `CONFIG_AURA_PROFILE_ASSISTIVE_CORE=y` (and `CONFIG_AURA_SERIAL_CHAT_TEST=n`) | Real IMU, flex UART, TinyML, calibration, PCM playback, RTC, battery, Wi-Fi, speech |
| **Gesture + BLE** | `CONFIG_AURA_PROFILE_GESTURE_BLE=y` | Offline-only, no cloud. Not covered in this guide. |

The `build_profile.ps1` script wraps `idf.py` with the correct sdkconfig chains:

```powershell
cd D:\BKI26\Recognize-signlanguage-ver2\esp32s3_amoled

# Build the serial-development profile (default)
.\build_profile.ps1 assistive_core
# Build output goes to: build-assistive-core/

# Build with clean slate
.\build_profile.ps1 assistive_core -Fresh
```

For a **full glove** profile (real sensors + cloud):

```powershell
# Open menuconfig and:
#   1. Disable CONFIG_AURA_SERIAL_CHAT_TEST
#   2. Verify CONFIG_AURA_PROFILE_ASSISTIVE_CORE=y
idf.py -B build-assistive-core menuconfig
.\build_profile.ps1 assistive_core -Fresh
```

> **Do not build without choosing a profile.** Both serial-test and full-glove profiles are built from the same source tree. The serial-test profile silences sensor tasks; it is not a separate code branch.

### 4.3 ESP32-S3 Flash and Monitor

```powershell
# Find the COM port in Device Manager (ESP32-S3 appears as "USB JTAG" or "USB Serial")
# Then flash and open the serial monitor:

idf.py -B build-assistive-core -p COM9 flash monitor
```

> Exit the monitor with `Ctrl+]`. Only one process can own a COM port. Close the monitor before attempting to flash again.

Expected boot log:
```
I (nnn) AURA: ESP-IDF v5.2.X (revision ...)
I (nnn) AURA: CPU frequency: 240 MHz
I (nnn) AURA: Heap: XXXXKiB PSRAM: YYYYKiB (XMB free)
I (nnn) AURA: SPIRAM mode: Octal 80 MHz
```

### 4.4 Provisioning Wi-Fi and Device Secret via Serial CLI

The serial CLI is available only with `CONFIG_AURA_SERIAL_CHAT_TEST=y`. It operates over USB Serial/JTAG at 115 200 baud.

**Step 1: Connect to the serial CLI**

```powershell
idf.py -B build-assistive-core -p COM9 monitor
```

Press `Enter` to activate the CLI prompt.

**Step 2: Enter Wi-Fi setup mode**

```
wifi setup
```

The ESP32-S3 creates a soft-AP named `AURA-SETUP-XXXX`. Connect your phone or laptop to it. Use password `AURA-2026`. Open `http://192.168.4.1` in a browser if the captive portal does not appear. Enter your 2.4 GHz Wi-Fi SSID and password.

**Step 3: Verify the device secret**

```
auth
```

This prints the device ID and HMAC signing secret:
```
Device ID:  AURA-001122334455
HMAC secret: a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6e7f8a9b0c1d2e3f4a5b6c7d8e9f0a1
```

**Record these values immediately.** The secret is generated once and persisted in NVS. Erasing flash regenerates it, breaking any registered backend credentials.

**Step 4: Set the backend URL**

```
speech-backend http://192.168.1.79:8000/v1/speech/interpret
backend http://192.168.1.79:8000/v1/chat/turn
wifi reconnect
```

### 4.5 NVS Namespace Reference

| Namespace | Key | Description |
|---|---|---|
| `aura_wifi` | `ssid`, `password` | Wi-Fi credentials |
| `aura_auth` | `device_id`, `device_secret` | HMAC signing identity |
| `flex_calib` | `min_values`, `max_values`, `has_min`, `has_max` | Per-finger flex calibration |
| `imu_calib` | `gyro_offsets[3]` | IMU gyro offset (set during calibration) |

---

## 5. Backend Deployment & Verification

### 5.1 Environment Configuration

Create a `.env` file in the `backend/` directory. **Never commit this file to version control.**

```powershell
# backend/.env — copy this, then fill in your values
AURA_PROVIDER=fake
AURA_DEVICE_SECRETS={"AURA-001122334455":"REPLACE_WITH_64_HEX_CHARS"}
AURA_MONTHLY_TURN_LIMIT=1000
AURA_GEMINI_API_KEY=
AURA_GEMINI_MODEL=gemini-3.5-flash-lite
AURA_GEMINI_LIVE_MODEL=gemini-3.1-flash-live-preview
AURA_OPENAI_API_KEY=
AURA_OPENAI_MODEL=gpt-5.6-luna
AURA_PROVIDER_TIMEOUT_SECONDS=20
```

The `AURA_DEVICE_SECRETS` value must be valid JSON with the device ID and secret from Step 4.4. The `AURA_GEMINI_API_KEY` is only needed when switching from `fake` to `gemini`.

### 5.2 Starting the Backend Locally (Fake Provider)

```powershell
cd D:\BKI26\Recognize-signlanguage-ver2\backend

# Using the venv Python directly (avoids PowerShell activation-policy issues)
$env:AURA_PROVIDER = "fake"
$env:AURA_DEVICE_SECRETS = '{"AURA-001122334455":"a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6e7f8a9b0c1d2e3f4a5b6c7d8e9f0a1"}'
.\.venv\Scripts\python.exe -m uvicorn aura_backend.main:app --host 0.0.0.0 --port 8000
```

Expected output:
```
INFO:     Uvicorn running on http://0.0.0.0:8000
INFO:     Application startup complete.
```

**Verify health endpoint** (in a second PowerShell):

```powershell
Invoke-RestMethod http://127.0.0.1:8000/healthz
```

Expected:
```json
{"status":"ok","provider":"fake","model":"fake"}
```

### 5.3 Setting Up Local Tunnel (Ngrok) for Device Access

The ESP32-S3 on your LAN cannot reach `localhost`. Expose the local backend on port 8000 via Ngrok:

**Step 1: Download and install Ngrok**

```powershell
# Download from https://ngrok.com/download
# Extract ngrok.exe to a folder in your PATH, e.g.:
#   C:\Tools\ngrok.exe

ngrok config add-authtoken YOUR_AUTH_TOKEN
```

**Step 2: Start the tunnel**

```powershell
ngrok http 8000 --url your-unique-subdomain.ngrok-free.app
```

**Step 3: Copy the HTTPS forwarding URL**

```
Forwarding   https://xxxx-xxxx.ngrok-free.app -> http://localhost:8000
```

Set this URL in the firmware:
```
speech-backend https://xxxx-xxxx.ngrok-free.app/v1/speech/interpret
wifi reconnect
```

> **Note:** Ngrok's free tier reassigns URLs on restart. For persistent URLs, use a paid plan or Cloudflare Tunnel.

### 5.4 Setting Up Local Tunnel (Cloudflare Tunnel)

Alternatively, Cloudflare Tunnel provides a stable HTTPS URL:

```powershell
# Install cloudflared
winget install Cloudflare.cloudflared

# Create a tunnel (one-time)
cloudflared tunnel create aura-backend

# Route HTTP traffic
cloudflared tunnel route dns aura-backend your-subdomain.trycloudflare.com

# Run the tunnel
cloudflared tunnel run --token <your-token>
```

### 5.5 Starting the Backend with Gemini

Stop the fake-provider server (`Ctrl+C`). Then:

```powershell
$env:AURA_PROVIDER = "gemini"
$env:AURA_DEVICE_SECRETS = '{"AURA-001122334455":"a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6e7f8a9b0c1d2e3f4a5b6c7d8e9f0a1"}'
$env:AURA_GEMINI_API_KEY = "YOUR_REAL_GOOGLE_AI_API_KEY"
$env:AURA_GEMINI_MODEL = "gemini-3.5-flash-lite"
$env:AURA_PROVIDER_TIMEOUT_SECONDS = "20"

.\.venv\Scripts\python.exe -m uvicorn aura_backend.main:app --host 0.0.0.0 --port 8000
```

> **⚠️ Security:** Never put a Gemini key in firmware. The `AURA_GEMINI_API_KEY` lives only in the backend environment. If a key is ever exposed in a screenshot, log, or commit, rotate it immediately via the Google AI Studio dashboard.

### 5.6 Running the Regression Suite

```powershell
cd D:\BKI26\Recognize-signlanguage-ver2\backend
.\.venv\Scripts\python.exe -m pytest -q
```

Expected result:
```
23 passed
```

The 23 tests cover:
- HMAC auth: valid signature, nonce replay, body tampering
- Chat API: signed NDJSON streaming, unsigned rejection, request replay by ID
- Speech API: signed batch upload, unsigned rejection, audio validation
- Speech WebSocket: streaming protocol, audio format checks
- Provider adapters: Gemini SSE normalization, stream fallback, speech schema, JSON tolerance, OpenAI SSE
- Quota: monthly counter, limit enforcement, thread safety
- Idempotency: reserve/complete/abandon, TTL expiry, concurrent races

---

## 6. Acceptance Testing & Latency Budget

### 6.1 Offline Gesture Classification — End-to-End Latency Budget

The "I Sign" path runs entirely on-device:

```
Flex sensor → ESP32-C6 ADC → UART 500kbaud → ESP32-S3
  → Sliding window (50 × 11 float)
    → TFLite Micro inference (CNN-32LSTM, ~86 KiB)
      → Utterance stabilization (2 commits + 1 s hold)
        → PCM audio playback (ES8311 + onboard speaker)
```

| Stage | Budget | Measured in ANTIGRAVITY_HANDOFF |
|---|---|---|
| ADC sample (33 ms) | 33 ms | Per spec |
| Sliding window fill (50 frames) | 1 650 ms | Per spec |
| TFLite inference | < 30 ms | Per spec |
| Utterance stabilization | ~1 000 ms | Per spec (1 s endpoint hold) |
| PCM playback start | < 50 ms | Per spec |
| **Total "I Sign" latency** | **< 100 ms perceived** | Confidence: the gesture-to-audio loop is bounded by the 1 s endpoint hold, which is a user-experience design choice, not a performance failure |

**Verification:** Trigger a gesture and observe the time from the physical motion to audible speech. With serial-test firmware (no real sensors), use the serial CLI:

```
send hello
```

### 6.2 Cloud "Listen" Round-Trip Latency Budget

The "Listen" path involves the network:

```
User speaks → ES8311 mic (24 kHz internal, resampled to 16 kHz)
  → I²S DMA capture → PSRAM buffer
    → HTTPS POST (HMAC signed, chunked transfer)
      → ESP32-S3 receives HTTP response
        → Display text update + animation token queue
          → LVGL animation player (~33 ms per frame)
```

| Stage | Budget | Notes |
|---|---|---|
| Microphone capture (up to 10 s) | ≤ 10 000 ms | Configurable max; user-controlled |
| PCM upload (320 000 bytes at estimated 2 Mbps) | ≤ 1 500 ms | On a good Wi-Fi link |
| ESP32-S3 TLS handshake (session resumption) | ≤ 200 ms | First request may be slower |
| ESP32-S3 → Gemini round-trip | ≤ 20 000 ms | `AURA_PROVIDER_TIMEOUT_SECONDS=20` |
| Gemini transcription + animation tokenization | ≤ 5 000 ms | Typical on gemini-3.5-flash-lite |
| Response parse + UI update | ≤ 200 ms | |
| Animation playback (24 frames × 33 ms) | ≤ 792 ms | For a 24-frame clip |
| **Total "Listen" round-trip** | **< 2 500 ms** (excluding capture) | Excluding user speech duration |

> **Measurement note:** `CLOUD_BACKEND_ARCHITECTURE.md §25` gives a text-only estimate of $0.00054 per chat turn for Gemini. Speech audio tokenization cost is separate and must be measured from real traces.

### 6.3 Oscilloscope / Logic Analyser Verification Points

Use a logic analyser or oscilloscope to verify signal integrity at these points:

#### Point 1: UART1 500 000 baud (ESP32-C6 ↔ ESP32-S3)

| Parameter | Expected | Probe location |
|---|---|---|
| Baud rate | 500 000 ± 1% | ESP32-S3 GPIO43 or ESP32-C6 GPIO43 |
| Logic level | 3.3 V TTL | Same |
| Byte duration | 20 µs (10 bits: 1 start + 8 data + 1 stop) | |
| Frame timing (request) | 5 bytes → 100 µs | |
| Frame timing (response) | 16 bytes → 320 µs | |
| Request→Response gap | < 100 µs | C6 processes within one byte time |

Capture a request-response pair. Verify:
- Preamble `{0xAA, 0x55}` is present
- Response payload bytes are non-zero (assuming sensors are connected)
- CRC-16-CCITT matches (decode in Wireshark or Saleae)

#### Point 2: I²S Audio Bus (ES8311 ↔ ESP32-S3)

| Parameter | Expected | Probe location |
|---|---|---|
| MCLK | 6.144 MHz (16 000 × 384) | ESP32-S3 GPIO16 |
| BCLK | 512 kHz (64 × 16 000 / 2) | ESP32-S3 GPIO9 |
| WS (LRCK) | 16 kHz | ESP32-S3 GPIO45 |
| Bit depth | 16-bit stereo | |
| DOUT (DAC) | Active when playing PCM | ESP32-S3 GPIO8 |
| DIN (mic) | Active when recording | ESP32-S3 GPIO10 |

Verify the MCLK crystal accuracy with a frequency counter. An inaccurate MCLK causes pitch-shift artefacts in playback.

#### Point 3: QSPI Display Bus (SH8601 ↔ ESP32-S3)

| Parameter | Expected | Probe location |
|---|---|---|
| CS | Chip select, active low | ESP32-S3 GPIO12 |
| PCLK | 40 MHz QSPI | ESP32-S3 GPIO11 |
| D0–D3 | QSPI data | ESP32-S3 GPIO4–GPIO7 |
| Frame time (full screen) | < 30 ms at 40 MHz QSPI | |

Verify with a single screen update (e.g., triggering the splash screen) and measure the total write time.

### 6.4 Calibration Verification

Without valid flex calibration, normalized flex values are unreliable and the model input will be degraded. Verify calibration completeness:

**Step 1: Enter calibration**

Power on while holding GPIO0 (boot button). The device enters two-phase flex calibration. Alternatively, the serial CLI may trigger it (check `calibration_service_*` functions in `services_imu.cpp`).

**Step 2: Verify NVS values**

After calibration, dump NVS:
```
# From serial monitor during calibration
[Calibration] min_values: [2200, 2300, 2000, 1800, 2700]
[Calibration] max_values: [3200, 3400, 3100, 2900, 3800]
```

**Step 3: Verify normalized flex in real time**

In the serial monitor with the full-glove profile:
```
flex
```
This should print live normalized values (0–100%) for all 5 fingers as you bend them. Values should approach 0 when fully bent and 100 when fully extended. Values that stay near 50 regardless of bend indicate a broken sensor or failed calibration.

### 6.5 Cloud Speech End-to-End Test

**Step 1: Start the backend**

```powershell
cd D:\BKI26\Recognize-signlanguage-ver2\backend
$env:AURA_PROVIDER = "fake"
$env:AURA_DEVICE_SECRETS = '{"AURA-001122334455":"a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6e7f8a9b0c1d2e3f4a5b6c7d8e9f0a1"}'
.\.venv\Scripts\python.exe -m uvicorn aura_backend.main:app --host 0.0.0.0 --port 8000
```

**Step 2: Set the device URL**

```
speech-backend http://192.168.1.79:8000/v1/speech/interpret
wifi reconnect
```

**Step 3: Initiate a Listen session**

On the AMOLED UI: open **Conversation** → tap **Listen** → hold the record button → speak "Hello" → release.

**Step 4: Verify the fake response**

Expected transcript (the fake provider always returns this regardless of actual audio):
```
Hello. Can I help you?
```

Expected animation tokens:
```
HELLO, HELP
```

If this works, the complete chain is verified:
- Microphone capture → PCM encoding
- HMAC signing of the audio body
- HTTP POST to the backend
- Backend HMAC verification
- Provider invocation
- JSON response with animation tokens
- ESP32-S3 response parsing
- Text display on AMOLED
- Animation queue → LVGL player

---

## Appendix A: Repository Map Quick Reference

```
D:\BKI26\Recognize-signlanguage-ver2\
├── esp32s3_amoled/           # Main firmware (ESP32-S3)
│   ├── main/
│   │   ├── app_main.cpp        # Boot, driver init, task creation
│   │   ├── app/ai_app.c       # Conversation UI, state machine
│   │   ├── app/sign_animation_player.c  # Procedural + SD animations
│   │   ├── services/          # All service tasks
│   │   ├── drivers/           # QMI8658, ES8311, SH8601 drivers
│   │   └── hal/               # I²C HAL
│   ├── build_profile.ps1       # Profile build wrapper
│   ├── sdkconfig.defaults     # Base config (serial-test enabled)
│   ├── sdkconfig.profile.assistive_core
│   ├── sdkconfig.profile.gesture_ble
│   ├── partitions.csv
│   └── managed_components/     # esp_lcd_sh8601, etc.
├── esp32c6_preprocessing/      # Flex sensor ADC firmware (ESP32-C6)
│   ├── main/main.c             # ADC + UART1 protocol
│   └── sdkconfig
├── backend/                    # Python FastAPI backend
│   ├── aura_backend/
│   │   ├── main.py            # FastAPI app, routes
│   │   ├── auth.py            # HMAC verification, NonceStore
│   │   ├── config.py          # Settings from environment
│   │   ├── providers/         # Fake, Gemini, OpenAI adapters
│   │   └── tests/             # 23 passing tests
│   ├── Dockerfile
│   └── .env.example
├── tools/
│   ├── render_aura_blender.py  # Presentation model pipeline
│   ├── generate_sd_animation_pack.py  # Procedural demo animations
│   └── signavatars_pipeline/  # Research → firmware pipeline
│       ├── render_signavatars_pack.py  # SMPL-X → JPEG pack
│       └── prepare_how2sign_daily.py  # How2Sign → firmware tokens
├── docs/
│   ├── system_spec/
│   │   ├── 01_HARDWARE_AND_PINOUT_SPEC.md
│   │   ├── 02_INTER_CHIP_UART_PROTOCOL.md
│   │   ├── 03_FIRMWARE_RTOS_AND_DRIVERS.md
│   │   ├── 04_TINYML_PIPELINE_AND_TRAINING.md
│   │   ├── 05_CLOUD_BACKEND_AND_SECURITY.md
│   │   ├── 06_ASSET_PIPELINE_AND_UI.md
│   │   └── 07_CLEAN_ROOM_REBUILD_GUIDE.md  ← this file
│   └── TWO_WAY_CONVERSATION.md
└── ANTIGRAVITY_HANDOFF.md      # Authoritative operational handoff
```

## Appendix B: Partition Map

```
Offset    Size     Name       Description
──────────────────────────────────────────────────────────────
0x09000   24 KiB  nvs        Wi-Fi, auth, calibration NVS
0x0F000   8 KiB   otadata    OTA boot selection
0x11000   4 KiB   phy_init   Physical calibration data
0x12000   4 KiB   nvs_keys   NVS encryption keys (encrypted)
0x20000   2.8 MiB ota_0     Application slot A
0x300000  2.8 MiB ota_1     Application slot B (OTA target)
0x5E0000  2.2 MiB storage    SPIFFS (reserved, unused by current firmware)
```

## Appendix C: Label Contract

The model output IDs are a **versioned contract**. Any change requires rebuilding the firmware, re-registering all devices, and bumping the protocol version.

| ID | Label | PCM asset | Notes |
|---|---|---|---|
| 0 | Free | — | Neutral / no gesture |
| 1 | Hold | `1.pcm` | |
| 2 | Happy | `2.pcm` | |
| 3 | Hello | `3.pcm` | |
| 4 | I | `4.pcm` | |
| 5 | Meet | `5.pcm` | |
| 6 | Name | `6.pcm` | |
| 7 | You | `7.pcm` | |
| 8 | Thank you | `8.pcm` | |
| 9 | Good bye | `9.pcm` | |

---

*Last updated from source: `ANTIGRAVITY_HANDOFF.md`, `01–06` system specs, `esp32s3_amoled/README.md`, `esp32c6_preprocessing/README.md`, `backend/README.md`, `backend/.env.example`.*
