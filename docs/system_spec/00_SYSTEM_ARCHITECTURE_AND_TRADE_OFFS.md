# System Architecture & Engineering Trade-Offs Specification

> **Document ID:** SPEC-00  
> **System Name:** A.U.R.A. (Assistive Universal Recognition Aid)  
> **Repository Baseline:** `Recognize-signlanguage-ver2` (Commit `351dde8` / `bbb2651`)  
> **Document Role:** Architectural Blueprint, System Ecosystem, and Design Decision Record (DDR).

---

## 1. High-Level Ecosystem & Architecture

A.U.R.A. is an edge-first, AI-assisted wearable communication device designed for bidirectional dialogue between Deaf/Hard-of-Hearing (DHH) individuals and hearing individuals. The overall architecture is structured across four tightly coupled engineering pillars:

```
                                    A.U.R.A. ECOSYSTEM ARCHITECTURE
 ┌──────────────────────────────────────────────────────────────────────────────────────────────────┐
 │                                                                                                  │
 │  1. WEARABLE HARDWARE (Glove & Wrist Unit)                                                       │
 │     ├── Sensory Subsystem: 5-finger resistive flex sensors (2.2") on custom voltage dividers     │
 │     ├── Acquisition Node: ESP32-C6 (dedicated 5-channel 12-bit ADC @ 30 Hz)                     │
 │     ├── Inter-Chip Bus: High-speed UART1 @ 500,000 baud (request-response framing)               │
 │     └── Master Processor: LilyGO T-Display-S3 AMOLED (ESP32-S3 N16R8: 16MB Flash, 8MB PSRAM)     │
 │           ├── IMU: QMI8658 6-axis accelerometer & gyroscope (I2C @ 0x6B)                         │
 │           ├── Audio Codec: ES8311 I2S mono microphone & DAC output (I2C @ 0x18, I2S @ 16kHz)     │
 │           ├── Display: 1.43" SH8601 AMOLED (368x448 px, QSPI @ 40MHz, LVGL GUI)                │
 │           └── PMU: AXP2101 power management & LiPo charging (I2C @ 0x34)                         │
 │                                                                                                  │
 │  2. EMBEDDED FIRMWARE (ESP-IDF v5.2 / FreeRTOS)                                                 │
 │     ├── Dual Profiles: Compile-time modular profiles (`gesture_ble` vs `assistive_core`)         │
 │     ├── Concurrency: 12 FreeRTOS tasks partitioned across Core 0 (sensors/UI) & Core 1 (AI/audio)│
 │     ├── Memory Management: PSRAM-backed DMA buffers, circular ring buffers, and TFLite Arena    │
 │     └── Debouncing & Endpointing: Two-stage utterance stabilization & hysteresis engine          │
 │                                                                                                  │
 │  3. EDGE MACHINE LEARNING (TinyML / TFLite Micro)                                                │
 │     ├── Input Feature Tensor: [1, 50, 11, 1] (50 timesteps x 11 sensor channels @ 30Hz = 1.65s)  │
 │     ├── Neural Network: CNN-32LSTM (Conv2D -> MaxPool -> Conv2D Bottleneck -> Unrolled LSTM)     │
 │     ├── Quantization: Full Int8 Quantization-Aware Training (QAT, 84.8 KB footprint)             │
 │     └── 10-Class Classification: 9 active sign gestures + 1 dedicated Neutral/Idle class         │
 │                                                                                                  │
 │  4. CLOUD BACKEND & AI INTERPRETATION (FastAPI on Google Cloud Run)                              │
 │     ├── Security: Hardware-bound HMAC-SHA256 request signing with nonce & replay mitigation      │
 │     ├── Speech-to-Sign Pipeline: 16kHz 16-bit Mono PCM speech ingestion                          │
 │     ├── LLM Orchestration: Google Gemini 1.5 Flash (STT, simplification, sign tokenization)     │
 │     └── 3D SignAvatars Pipeline: SMPL-X/MANO dataset extraction & automated Blender asset packer  │
 │                                                                                                  │
 └──────────────────────────────────────────────────────────────────────────────────────────────────┘
```

---

## 2. Two-Way Bidirectional Communication Flows

The system implements two distinct communication modes, deliberately separating local real-time processing from network-assisted intelligence:

### 2.1 Direction 1: "I Sign" (100% Offline, Device-Local)

The user signs with the data glove. The device recognizes gestures instantly without internet access, converting physical motion to text and audible speech:

```
 5x Flex Sensors ────► ESP32-C6 ADC (12-bit, 30Hz)
                              │
                              ▼ [UART1 @ 500k baud: {0x00, 0x00, payload[10], crc16, 0xFF, 0xFF}]
                       ESP32-S3 Master ◄──── QMI8658 IMU (ax, ay, az, gx, gy, gz)
                              │
                              ▼
                       prepare_data (50x11 Sliding Window, Stride=10, 1.65s window)
                              │
                              ▼
                       TFLite Micro (CNN-32LSTM QAT Int8 Model, ~85 KB Arena)
                              │
                              ▼ (Confidence >= 0.98, consecutive frames >= 2)
                       Utterance Debounce & Word Stabilization
                              │
               ┌──────────────┴──────────────┐
               ▼                             ▼
     AMOLED Screen (SH8601)        ES8311 Audio Codec (I2S)
     LVGL Text & Word History      Preloaded Flash PCM Speech Playback
```

* **Latency Budget:** Total round-trip latency from physical sign completion to audio output is **< 100 ms**.
* **Zero Cell Dependency:** Operates seamlessly off-grid, in subways, elevators, and rural areas.

---

### 2.2 Direction 2: "Listen" (Network-Assisted Speech-to-Sign)

A hearing conversational partner speaks into the wrist-mounted microphone. The device uploads the voice snippet to the cloud backend for transcription, text simplification, and sign animation playback:

```
 Hearing Speaker ────► ES8311 Mic (I2S DMA capture: 16kHz, 16-bit signed Mono PCM)
                              │
                              ▼
                       AURA Speech Buffer (3,200 to 640,000 bytes, up to 20s audio)
                              │
                              ▼
                       HMAC-SHA256 Cryptographic Signer (X-Device-Id, Nonce, Timestamp)
                              │
                              ▼ [HTTPS POST /v1/speech/interpret]
                       FastAPI Cloud Backend (Cloud Run Singapore)
                              │
                              ├─► Device Authentication & Replay Filter (NonceStore)
                              ├─► Idempotency Cache (InMemoryRequestRegistry)
                              └─► Google Gemini 1.5 Flash Pipeline
                                    ├── Speech-to-Text Transcription
                                    ├── Grammatical Simplification (Deaf-friendly syntax)
                                    └── Token Extraction -> ["HELLO", "NAME", "WHAT"]
                              │
                              ▼ [JSON Response: transcript, display_text, animation_tokens]
                       ESP32-S3 AMOLED Master
                              │
               ┌──────────────┴──────────────┐
               ▼                             ▼
     Display Speaker's Text        Render Sign Avatar Animations
     (LVGL Speech Transcript)      (Procedural Keyframes from Flash)
```

* **Latency Budget:** End-to-end round-trip latency over 4G/Wi-Fi is **< 2.5 seconds**.

---

## 3. Key Architectural Trade-Offs & Decisions

| Decision | Selected Approach | Alternative Rejected | Architectural Justification |
|---|---|---|---|
| **Dual-MCU vs Single MCU** | Dedicated ESP32-C6 for ADC + ESP32-S3 Master | Single ESP32-S3 doing both ADC & UI/AI | Sampling 5 high-impedance ADC channels at 30 Hz on ESP32-S3 introduces ADC DMA jitter and lock contention when the Octal PSRAM, QSPI AMOLED, and Wi-Fi radio operate simultaneously. Offloading ADC to a $1.20 ESP32-C6 provides glitch-free acquisition. |
| **Dual Firmware Profiles** | Compile-time profile split (`gesture_ble` vs `assistive_core`) | Monolithic firmware with runtime flags | Bluetooth (Bluedroid/NimBLE) consumes ~500 KB flash and ~60 KB internal SRAM. Compiling out BLE in `assistive_core` frees critical memory for TLS buffers, Wi-Fi stacks, and audio capture without risking out-of-memory panics. |
| **Edge TinyML vs Cloud Gesture AI** | On-device CNN-32LSTM QAT (~85 KB) | Streaming sensor data to cloud backend | Cloud inference incurs 300–800 ms network latency, variable cellular connectivity, recurring server costs, and privacy exposure. On-device TinyML guarantees immediate (<100ms) speech response anywhere. |
| **Authentication Scheme** | HMAC-SHA256 with nonce and timestamp | OAuth2 / Bearer JWT | Embedded IoT devices without browsers or secure web views cannot perform complex OAuth redirection flows. HMAC with shared secret guarantees tamper-proof payloads and anti-replay protection with zero user friction. |
| **Animation Engine** | Procedural keyframes embedded in Flash | Real-time 3D skeletal mesh deformation | Running a 3D SMPL-X/MANO skeletal mesh deformation engine on an ESP32-S3 MCU is mathematically impossible at 30 FPS. Keyframes compiled into flash provide instant 30 FPS animation playback with zero SD card read latency. |

---

## 4. Documentation Specification Suite Map

To reconstruct the entire system from scratch, refer to the numbered specifications in this directory:

* [01_HARDWARE_AND_PINOUT_SPEC.md](./01_HARDWARE_AND_PINOUT_SPEC.md): Complete pinout, schematic diagrams, voltage dividers, sensors, and power rails.
* [02_INTER_CHIP_UART_PROTOCOL.md](./02_INTER_CHIP_UART_PROTOCOL.md): 500 kbaud wire format, packet framing, C structs, and CRC-16 algorithms.
* [03_FIRMWARE_RTOS_AND_DRIVERS.md](./03_FIRMWARE_RTOS_AND_DRIVERS.md): FreeRTOS task table, queues, mutexes, memory budgets, and dual profiles.
* [04_TINYML_PIPELINE_AND_TRAINING.md](./04_TINYML_PIPELINE_AND_TRAINING.md): 50x11 input contract, CNN-LSTM neural architecture, QAT training, and TFLite Micro deployment.
* [05_CLOUD_BACKEND_AND_SECURITY.md](./05_CLOUD_BACKEND_AND_SECURITY.md): FastAPI architecture, HMAC auth contract, Gemini 1.5 prompt engineering, and endpoints.
* [06_ASSET_PIPELINE_AND_UI.md](./06_ASSET_PIPELINE_AND_UI.md): SignAvatars dataset pipeline, Blender headless rendering, and AMOLED UI state machine.
* [07_CLEAN_ROOM_REBUILD_GUIDE.md](./07_CLEAN_ROOM_REBUILD_GUIDE.md): Bill of Materials, step-by-step wiring, firmware flashing, backend hosting, and acceptance testing.
* [08_AUDIT_REPORT.md](./08_AUDIT_REPORT.md): Comprehensive discrepancy audit and ground-truth validation against commit `351dde8`.
