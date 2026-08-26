# AURA Engineering Handoff for Antigravity

Last verified: 2026-08-19

Branch at handoff: feature/two-way-conversation

Commit at handoff: 351dde8

Repository: https://github.com/phonghq-o/Recognize-signlanguage-ver2_cloned

## 1. Purpose of this file

This is the operational and engineering handoff for the current AURA repository. It explains what the system really does now, how data moves from the hardware through the firmware and backend, how to build and test it from a fresh Windows session, and which parts remain prototypes.

This file is written for Antigravity or any future coding agent. Read it before changing the firmware, backend, model, hardware protocol, deployment, or documentation.

The intended product is an affordable, configurable, one-hand gesture communication device. The present two-way Conversation feature has two user-facing directions:

1. **I Sign:** supported one-hand gestures are recognized locally on the ESP32-S3, displayed as text, and spoken with embedded PCM audio.
2. **Listen:** another person speaks into the device microphone; the ESP32-S3 uploads the recording to the backend; Gemini transcribes and simplifies it; the device displays the text and plays locally stored prototype sign animations for supported concepts.

The repository also contains a gesture-to-chatbot backend path. Its transport and provider code still exist, but the current Conversation UI always selects local direct communication, and no current UI or serial command restores assistant mode. Therefore, do not claim that gesture-to-AI chat is currently reachable from the normal product UI.

## 2. Product truth and maturity

Use these descriptions:

- Configurable one-hand gesture communication aid.
- Local gesture recognition with text and speech output.
- Network-assisted spoken-language interpretation with text and a small local animation vocabulary.
- Experimental gesture-controlled AI terminal when the assistant entry point is restored.

Do not describe the current system as:

- Universal sign-language translation.
- Full ASL, VSL, or any complete natural sign language.
- A replacement for a qualified human interpreter.
- Production-ready or medically certified.
- A system that understands facial expression, body motion, spatial grammar, or two-handed signs.

The deployed model recognizes ten classes, including a neutral class. The animation proof of concept contains five concepts. These are engineering demonstrations, not a linguistically validated sign-language corpus.

## 3. Authority and reading order

When documents conflict, use this order:

1. Current source code on the checked-out branch.
2. This handoff, if its date and commit still match.
3. Focused documents in **esp32s3_amoled/docs**.
4. Component READMEs.
5. Old presentations, reports, notebooks, and legacy context.

Recommended first read:

1. This file.
2. **esp32s3_amoled/main/app_main.cpp**
3. **esp32s3_amoled/main/app/ai_app.c**
4. **esp32s3_amoled/main/services/services_chat.cpp**
5. **esp32s3_amoled/main/services/services_speech.cpp**
6. **esp32s3_amoled/main/services/services_utterance.cpp**
7. **esp32s3_amoled/main/services/services_ai.cpp**
8. **backend/aura_backend/main.py**
9. **backend/aura_backend/config.py**
10. **backend/aura_backend/auth.py**
11. **backend/aura_backend/providers/gemini.py**

The original project context file was not copied into this cloned repository. Relevant facts have been incorporated here. Do not depend on another workspace to understand this clone.

## 4. Non-negotiable instructions for Antigravity

- Preserve unrelated user files and changes.
- Do not run destructive Git cleanup, reset, checkout, or broad deletion commands.
- Do not use git add . in this repository. Stage exact intended paths.
- Do not commit or delete untracked presentations, media, datasets, or test folders without explicit user permission.
- Do not expose provider keys, Wi-Fi passwords, device secrets, signing keys, or cloud credentials in source, logs, screenshots, commits, or documentation.
- Treat any key previously shown in chat or a screenshot as exposed and rotate it.
- Never put a Gemini or OpenAI key in ESP32 firmware. Provider secrets belong only on the backend.
- Do not enable Secure Boot, release flash encryption, anti-rollback, or an eFuse-affecting build without explicit approval, controlled keys, a recovery plan, and sacrificial test hardware.
- Do not erase flash unless loss of Wi-Fi credentials, device secret, and calibration data is intentional.
- Do not deploy multiple backend workers or instances while nonce, quota, metrics, and idempotency state are process-local.
- Do not change the model feature order, shape, labels, UART packet, endpoint paths, HMAC canonical form, or animation pack independently. Treat each as a versioned contract.
- Do not claim OpenAI supports Listen mode. The current OpenAI adapter supports chat only.
- Do not assume the placeholder api.aura-device.com endpoints are deployed.
- Do not claim the animations are loaded from an SD card. They are procedural keyframes compiled into firmware.
- Ask before flashing connected hardware, changing cloud infrastructure, provisioning real secrets, or modifying a production security profile.
- Update this file and the owning focused document after a behavior or contract change.

## 5. Current repository state

At this snapshot:

- Branch: feature/two-way-conversation
- HEAD: 351dde8
- Remote branch: origin/feature/two-way-conversation
- Backend tests: 23 passed, with one non-failing Starlette/TestClient deprecation warning.
- No project-owned automated firmware unit-test suite is present.
- Current firmware compile: passed for commit 351dde8 using the active serial-test sdkconfig.
- Current application image: 1840288 bytes; 39 percent of the smallest OTA slot remains free.
- There is no repository CI workflow.

Known untracked user material:

- A.U.R.A. - Presentation - Round 1- University Category.pdf
- A.U.R.A.-Presentation-Round-2-University.pdf
- A.U.R.A.-Report-Round-2-University.docx.pdf
- aura-competitive-matrix-table.png
- esp32c3_test_adc/

Preserve these unless the user explicitly says otherwise.

## 6. Repository map

| Path | Purpose |
|---|---|
| backend/ | Python 3.12 FastAPI backend, providers, auth, quota, metrics, tests |
| esp32s3_amoled/ | Main ESP32-S3 firmware, AMOLED UI, TinyML, Wi-Fi, audio, speech, chat, animation |
| esp32c6_preprocessing/ | Flex-sensor controller firmware and UART packet producer |
| esp32c3_test_adc/ | Untracked user test work; do not modify automatically |
| Machine_learning_model/ | Training and export experiments |
| data/ and export/ | Datasets and exported artifacts |
| Lib_helper/ | Legacy/helper material and large tracked content |
| thesis/ | Reports and document build artifacts |
| get_data_sl.py | Data acquisition utility |

Important firmware paths:

| Path | Responsibility |
|---|---|
| esp32s3_amoled/main/app_main.cpp | Board configuration, drivers, service composition, task profile |
| esp32s3_amoled/main/app/ai_app.c | Home and Conversation UI, I Sign and Listen behavior |
| esp32s3_amoled/main/app/sign_animation_player.c | Five procedural animation concepts and aliases |
| esp32s3_amoled/main/services/services_ai.cpp | Sensor windows, TFLite invocation, prediction publication |
| esp32s3_amoled/main/services/services_utterance.cpp | Stabilization, duplicates, neutral endpoint, submit/undo/clear |
| esp32s3_amoled/main/services/services_chat.cpp | Direct communication and dormant assistant transport |
| esp32s3_amoled/main/services/services_speech.cpp | Microphone capture and speech upload |
| esp32s3_amoled/main/services/services_wifi.cpp | Wi-Fi, captive portal, NVS credentials, SNTP |
| esp32s3_amoled/main/services/services_radio_mode.cpp | Wi-Fi versus BLE ownership |
| esp32s3_amoled/main/services/services_ota.cpp | OTA installation scaffold |
| esp32s3_amoled/main/services/services_debug_console.cpp | Development serial commands |
| esp32s3_amoled/main/Kconfig.projbuild | AURA firmware options |
| esp32s3_amoled/partitions.csv | NVS, OTA slots, storage layout |
| esp32s3_amoled/spiffs/model_qat.tflite | Model source embedded into the application image |

Important backend paths:

| Path | Responsibility |
|---|---|
| backend/aura_backend/main.py | FastAPI app, routes, lifecycle, singleton stores |
| backend/aura_backend/config.py | Environment settings and defaults |
| backend/aura_backend/auth.py | HMAC verification and nonce protection |
| backend/aura_backend/models.py | Chat and speech contracts |
| backend/aura_backend/service.py | Chat prompt and UTF-8-safe NDJSON chunking |
| backend/aura_backend/speech.py | Audio diagnostics and animation allowlist |
| backend/aura_backend/providers/fake.py | Deterministic no-network provider |
| backend/aura_backend/providers/gemini.py | Gemini chat and speech |
| backend/aura_backend/providers/openai.py | OpenAI chat only |
| backend/tests/ | Mocked provider and protocol tests |
| backend/Dockerfile | Python 3.12 container |

## 7. System architecture

~~~mermaid
flowchart LR
    F[Five flex sensors] --> C[ESP32-C3 or C6 ADC controller]
    C -->|500000 baud UART packet| S[ESP32-S3]
    I[QMI8658 IMU] --> S
    S --> M[50 x 11 TinyML window]
    M --> U[Prediction stabilization and endpoint]
    U --> D[I Sign: local text and PCM speech]

    P[Other person's speech] --> E[ES8311 microphone]
    E --> R[ESP32-S3 mono PCM recording]
    R -->|HMAC plus HTTP or HTTPS| B[FastAPI backend]
    B --> G[Gemini speech interpretation]
    G --> B
    B -->|Transcript plus animation tokens| A[AMOLED text and local animation]

    U -. assistant path exists but has no current entry point .-> B
~~~

There is no WebSocket. Chat uses one HTTP request with a chunked NDJSON response. Speech records first, uploads the complete PCM body, and receives one JSON response.

## 8. Hardware topology

The main firmware targets the integrated ESP32-S3 AMOLED board used by this repository:

- ESP32-S3 with 8 MiB flash and Octal PSRAM.
- SH8601 368 by 448 AMOLED.
- FT5x06 touch controller.
- QMI8658 IMU.
- ES8311 audio codec and onboard microphone/speaker path.
- AXP2101 PMU.
- PCF85063 RTC.
- External ESP32-C3/C6 flex controller over UART.

Configuration from **main/app_main.cpp**:

| Function | Configuration |
|---|---|
| Shared I2C | Port 0, SDA GPIO 15, SCL GPIO 14, initialized at 100 kHz |
| QMI8658 | Address 0x6B |
| PCF85063 | Address 0x51 |
| AXP2101 | Address 0x34 |
| Flex UART | UART1, 500000 baud, S3 TX GPIO 42, S3 RX GPIO 41 |
| ES8311 MCLK | GPIO 16 |
| ES8311 BCLK | GPIO 9 |
| ES8311 word select | GPIO 45 |
| ES8311 data out | GPIO 8 |
| ES8311 data in | GPIO 10 |
| Speaker amplifier | GPIO 46, active high |
| AMOLED CS and clock | GPIO 12 and GPIO 11 |
| AMOLED data | GPIO 4, 5, 6, and 7 |
| Touch interrupt | GPIO 21 |
| Boot/calibration button | GPIO 0, active low |

Audio is I2S0, 16 kHz, stereo 16-bit. Microphone gain is a valid 42 dB enum. Never replace it with ES8311_MIC_GAIN_MAX: in this driver MAX is an out-of-range sentinel and previously caused the ADC RAM-clear bit to be written.

Serial-test mode does not require the external glove workers, but startup still creates the integrated display, touch, IMU, RTC, PMU, and ES8311 drivers. A board missing those integrated peripherals is not a supported degraded configuration.

## 9. Flex-controller UART contract

The S3 sends this five-byte request about every 33 ms:

~~~text
AA 55 01 55 AA
~~~

The controller response is 16 bytes:

| Bytes | Meaning |
|---|---|
| 0-1 | Header 00 00 |
| 2-11 | Five uint16 flex readings, little endian |
| 12-13 | CRC16-CCITT, little endian |
| 14-15 | Footer FF FF |

The S3 uses a 5 ms timeout and one retry.

The sensor-controller source and README disagree about baud. Working code and S3 configuration use 500000; the older README says 115200. Treat 500000 as current truth.

There is a further risk: the C6 project uses UART0 for binary packets while logging is also configured on UART0. Text logs can corrupt the stream. Before calling this stable, move logs to USB/JTAG or another UART, disable console output on the protocol UART, and verify the actual ADC pins on hardware.

Always cross-connect TX to RX and connect a common ground.

## 10. TinyML and utterance pipeline

The embedded input is:

- 50 frames per window.
- 11 float features per frame.
- Order: accelerometer X/Y/Z, gyroscope X/Y/Z, five normalized flex values.
- One sample about every 33 ms.
- Ring-buffer step of 10 frames, giving an inference opportunity about every 330 ms.
- Each window covers about 1.65 seconds.

Label order is a contract:

| ID | Label |
|---:|---|
| 0 | Free |
| 1 | Hold |
| 2 | Happy |
| 3 | Hello |
| 4 | I |
| 5 | Meet |
| 6 | Name |
| 7 | You |
| 8 | Thank you |
| 9 | Good bye |

The model is **esp32s3_amoled/spiffs/model_qat.tflite**, about 192 KiB. Despite its directory name, CMake embeds it in the application with target_add_binary_data. It is not read from SPIFFS. Model, labels, and firmware update atomically with the app image.

Current rules:

- Confidence below 0.98 becomes LOW_CONFIDENCE.
- Label 0 becomes NEUTRAL.
- Low confidence is not converted to Free.
- A word commits after two matching valid predictions.
- A held word cannot commit again until neutral/release.
- Maximum prompt is 32 words.
- After a word, one second of uninterrupted low motion and stable flex submits.
- Neutral thresholds are gyro energy at or below 25 and maximum flex delta at or below 0.015.
- A new gesture cancels the endpoint timer.
- Undo, Clear, and Send-now are supported.

Flex calibration is mandatory in a full-glove build. Without a valid NVS-backed range, normalized flex retrieval fails. Verify live values for the actual glove instead of copying old thresholds blindly.

The model is described as QAT, but the runtime consumes float input. Do not convert to integer inference without tensor and exact-sequence accuracy tests.

### 10.1 Calibration workflow

In the current full-glove build, GPIO 0 starts calibration:

1. Keep the device stationary while 500 gyro samples are averaged and the offsets are saved.
2. Within five seconds, tilt the board to select a flex endpoint. AX above 8 with all raw flex values above 2200, 2300, 2000, 1800, and 2700 selects MAX. AX below -8 with values below those thresholds selects MIN.
3. Wait one second, then hold the hand stable during the three-second average.
4. Capture the opposite endpoint.
5. A window that fluctuates by more than ten percent retries automatically.

Those thresholds describe the present prototype sensors, not a universal glove. Recalibrate and measure drift after flex-sensor, resistor, liner, hand, or mounting changes.

### 10.2 Runtime tasks, queues, and ownership

Always-started workers:

| Worker | Stack and scheduling |
|---|---|
| Wi-Fi control | 4 KiB, priority 4 |
| LVGL/LCD | fixed 10 KiB, priority 2, core 1 |
| Utterance | 4 KiB, priority 3 |
| Chat | 12 KiB in serial test, 16 KiB otherwise, priority 4 |
| Speech | 16 KiB, priority 4 |
| Serial console | 6144 bytes, priority 2, serial-test only |

The normal full-glove profile also starts:

| Worker | Stack and scheduling |
|---|---|
| IMU | 8 KiB, priority 4, core 0 |
| Flex TX and RX | 4 KiB each, priority 3, core 0 |
| Calibration | 4 KiB, priority 3, core 0 |
| PCM playback | 4 KiB, priority 6, core 1 |
| RTC | 3072 bytes, priority 11, core 1 |
| Battery | 3072 bytes, priority 10, core 1 |
| TinyML | fixed 10 KiB, later priority 1, core 1 |

TinyML reserves a 4000 KiB tensor arena, preferably in PSRAM.

Important queue capacities:

- AI predictions: 8.
- Utterance submissions: 2.
- Chat retry: 1.
- Speech commands: 4.
- LCD/chat UI events: 24; the oldest event is discarded if full.
- Animation sequence: 24 IDs.

Only the LVGL/LCD task may mutate Conversation UI objects. Network, inference, speech, and other workers must send fixed-size UI events through the queue. Never update LVGL directly from an HTTP callback or sensor task.

## 11. User-facing Conversation modes

### 11.1 I Sign

Opening Conversation selects I Sign and sets DIRECT_COMMUNICATION.

1. IMU and flex samples form model windows.
2. TinyML publishes valid, neutral, or low-confidence predictions.
3. The utterance service stabilizes words and detects the one-second endpoint.
4. Recognized chips appear in the composer.
5. Submission creates a user bubble.
6. Local PCM speaks IDs 1 through 9.
7. No backend request is made.

Free, ID 0, is never spoken. There are nine meaningful PCM word assets.

In the tracked default serial-test profile, sampling, calibration, TinyML, and PCM playback are disabled. I Sign is a UI shell in that profile. Disable serial test for a real glove build.

### 11.2 Listen

Selecting Listen cancels chat, disables utterance recognition, gives the radio to Wi-Fi, and disables BLE GATT/HID coexistence.

1. User holds the green control.
2. ES8311/I2S reads 2048-byte stereo blocks.
3. Firmware chooses the stronger channel of each stereo frame and writes one signed 16-bit mono sample.
4. UI receives a level update about every 100 ms.
5. Releasing stops recording.
6. Below 8000 bytes, about 0.25 seconds, is rejected.
7. Maximum is 10 seconds or 320000 bytes.
8. PCM stays in PSRAM and is never written to flash or SD.
9. Firmware uploads it to /v1/speech/interpret.
10. Gemini returns transcript, display text, and animation tokens.
11. Text appears immediately.
12. Supported local tokens animate; unsupported meaning stays readable.

States include Listening, Sending audio, Transcribing, and Animating. Device timeout is 25 seconds and backend provider timeout defaults to 20 seconds. A Gemini structured-output retry can exceed that margin.

### 11.3 Gesture-to-AI assistant

The request builder, HMAC transport, NDJSON parser, backend, Gemini adapter, and OpenAI adapter remain.

However, **ai_app.c** sets DIRECT_COMMUNICATION during UI creation and nothing restores ASSISTANT. The serial send command follows current mode, so it does not reliably test /v1/chat/turn.

Before advertising or testing this path, add an explicit Chat UI mode or development command that invokes:

~~~text
chat_service_set_mode(CHAT_SERVICE_ASSISTANT)
~~~

Verify mode restoration and radio ownership. Add regression coverage. Do not silently turn the local I Sign mode into cloud chat.

## 12. Local animation proof of concept

Animations are procedural LVGL keyframes compiled into **sign_animation_player.c**. They are not video, GIF, sprite, SD-card, or 3D-avatar assets.

Supported tokens:

- HELLO
- YES
- NO
- HELP
- THANKS

Aliases:

| Token | Aliases |
|---|---|
| HELLO | hello, hi, hey |
| YES | yes, yeah, yep, ok, okay |
| NO | no, nope, not, never |
| HELP | help, assist, assistance |
| THANKS | thank, thanks, thankful |

Matching is case-insensitive and alphanumeric. Unknown words are skipped. Capacity is 24 animation IDs. The player updates about every 33 ms and exposes Skip, Replay, and Close.

It needs at least 300 pixels of height. The current layout supplies 366. An older 286-pixel layout caused Animating to remain visible with no player; reflash current firmware if that returns.

The motions are not validated ASL or VSL.

## 13. Firmware build profiles

The current dependency lock resolves ESP-IDF 5.2.7. Key managed versions include LVGL 8.4.0, ES8311 1.0.0~1, esp-nn 1.2.3, SH8601 1.0.0, and FT5x06 1.1.0~1. Do not update the dependency lock merely because newer components are reported during a build; upgrade deliberately and rerun hardware tests.

### 13.1 Tracked default: serial development

**esp32s3_amoled/sdkconfig.defaults** currently contains:

~~~text
CONFIG_AURA_SERIAL_CHAT_TEST=y
~~~

This profile:

- Enables the USB serial console.
- Disables runtime IMU, flex UART, calibration, TinyML, PCM playback, RTC, and battery tasks.
- Still initializes the integrated board drivers and supports Listen microphone recording.
- Is useful for Wi-Fi, backend, microphone, UI, and animation tests without the external flex controller.
- Is not the full-glove firmware.

Boot logs warn which tasks are disabled.

### 13.2 Full-glove development

Use menuconfig and disable **Enable development serial chat commands** under **AURA Gesture Chat**. This starts the sensor, calibration, TinyML, PCM, RTC, and battery workers. The serial command prompt is not present.

The live sdkconfig is ignored by Git. Record intentional team defaults in sdkconfig.defaults only after deciding which profile should be standard. Never assume another developer has the same ignored sdkconfig.

### 13.3 Production-security example

**sdkconfig.production.defaults.example** enables Secure Boot v2, release flash encryption, encrypted NVS, rollback, anti-rollback, and references a signing key.

It is reference material, not a safe drop-in profile. These options can burn irreversible eFuses. A production build needs controlled keys, manufacturing provisioning, recovery testing, and explicit approval.

## 14. Partitions and OTA status

| Partition | Size or role |
|---|---|
| nvs | 24 KiB |
| otadata | 8 KiB |
| phy_init | 4 KiB |
| nvs_keys | 4 KiB, encrypted flag |
| ota_0 | 0x2E0000 bytes |
| ota_1 | 0x2E0000 bytes |
| storage | 0x220000 bytes, SPIFFS |

The storage partition is currently unused by the model and animations.

OTA is scaffolding:

- ota_service_install() can download an HTTPS image to the inactive slot.
- No UI, serial command, rollout backend, manifest, or fleet controller invokes it.
- The running image is marked valid soon after startup, not after a complete health check.
- Signed-image enforcement depends on the inactive production security profile.

Do not call OTA complete until interrupted update, invalid signature, rollback, recovery, and model-label compatibility are tested.

## 15. Fresh Windows setup

Use **Windows PowerShell**, not Command Prompt, for this section. A normal PowerShell window works after exporting ESP-IDF. The prompt should begin with PS. Variables set with $env last only in that PowerShell process.

Verified paths:

~~~text
Repository: D:\BKI26\Recognize-signlanguage-ver2
ESP-IDF:    C:\Espressif\frameworks\esp-idf-v5.2
~~~

### 15.1 Create the backend environment

One time:

~~~powershell
cd D:\BKI26\Recognize-signlanguage-ver2\backend
py -3.12 -m venv .venv
.\.venv\Scripts\python.exe -m pip install --upgrade pip
.\.venv\Scripts\python.exe -m pip install -e ".[test]"
~~~

Activation is optional. The full venv Python path avoids PowerShell activation-policy problems.

The app does not automatically load .env. The repository also does not currently ignore .env, so do not create one containing secrets until .gitignore is fixed. Prefer temporary environment variables or a cloud secret manager.

### 15.2 Obtain the device ID and development secret

Flash a serial-test build, open the monitor, and enter:

~~~text
auth
~~~

Copy the MAC-derived device ID and development HMAC secret privately.

If no secret is compiled in, firmware generates a random 32-byte secret, stores its 64 hexadecimal characters in NVS namespace aura_auth, and reuses it. Erasing flash removes it and creates a new identity-secret pair.

### 15.3 Start the fake backend

Use the actual auth values:

~~~powershell
cd D:\BKI26\Recognize-signlanguage-ver2\backend
$env:AURA_PROVIDER = "fake"
$env:AURA_DEVICE_SECRETS = '{"AURA-REPLACE-WITH-DEVICE-ID":"REPLACE-WITH-DEVICE-SECRET"}'
.\.venv\Scripts\python.exe -m uvicorn aura_backend.main:app --host 0.0.0.0 --port 8000
~~~

Expected:

~~~text
Uvicorn running on http://0.0.0.0:8000
~~~

In a second PowerShell:

~~~powershell
Invoke-RestMethod http://127.0.0.1:8000/healthz
~~~

Status ok with provider fake proves process liveness only. It does not test HMAC.

Find the PC LAN address:

~~~powershell
ipconfig
~~~

Use the active Wi-Fi adapter IPv4, for example 192.168.1.79. Never use 127.0.0.1 or localhost on the ESP32.

At the device prompt:

~~~text
speech-backend http://192.168.1.79:8000/v1/speech/interpret
wifi reconnect
~~~

If Wi-Fi is not provisioned, use wifi setup and follow Section 16.

Open Conversation, choose Listen, hold, speak, and release. The fake provider ignores the waveform and should return:

~~~text
Hello. Can I help you?
~~~

It also returns HELLO and HELP. This verifies capture, signing, LAN transport, backend auth, response parsing, UI, and animation without API cost.

### 15.4 Start the real Gemini backend

Stop the old server with the actual Ctrl+C shortcut. Do not type the characters Ctrl+C as a command.

In one PowerShell:

~~~powershell
cd D:\BKI26\Recognize-signlanguage-ver2\backend
$env:AURA_PROVIDER = "gemini"
$env:AURA_DEVICE_SECRETS = '{"AURA-REPLACE-WITH-DEVICE-ID":"REPLACE-WITH-DEVICE-SECRET"}'
$env:AURA_GEMINI_API_KEY = "REPLACE-WITH-A-NEW-PRIVATE-KEY"
$env:AURA_GEMINI_MODEL = "gemini-3.5-flash-lite"
$env:AURA_PROVIDER_TIMEOUT_SECONDS = "20"
.\.venv\Scripts\python.exe -m uvicorn aura_backend.main:app --host 0.0.0.0 --port 8000
~~~

Runtime source defaults to gemini-3.5-flash-lite. **backend/.env.example** still contains gemini-2.5-flash-lite. Do not copy it without confirming access for the actual API project.

Settings are created when the module is imported. Restart Uvicorn after changing variables. /healthz does not validate the key, model, billing, or Gemini connectivity.

Gemini is the only current real provider that supports Listen. OpenAI handles chat only.

### 15.5 Load ESP-IDF in normal PowerShell

Open another PowerShell:

~~~powershell
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass
. 'C:\Espressif\frameworks\esp-idf-v5.2\export.ps1'
cd D:\BKI26\Recognize-signlanguage-ver2\esp32s3_amoled
~~~

The dot and space before the export path are intentional.

For a new build directory only:

~~~powershell
idf.py -B build-codex set-target esp32s3
~~~

Do not routinely run set-target because it can regenerate configuration.

Build:

~~~powershell
idf.py -B build-codex build
~~~

Find the current port in Device Manager. Flash and monitor:

~~~powershell
idf.py -B build-codex -p COM9 flash monitor
~~~

Replace COM9. Exit the monitor with Ctrl+]. Only one process can own the port.

A fresh clone may need Internet for the ESP-IDF component manager. The legacy Makefile is obsolete.

### 15.6 Change the profile

~~~powershell
cd D:\BKI26\Recognize-signlanguage-ver2\esp32s3_amoled
idf.py -B build-codex menuconfig
~~~

Open **AURA Gesture Chat**.

- Leave serial test on for AMOLED-only backend, microphone, and animation testing.
- Turn it off for IMU, flex UART, calibration, TinyML, battery, RTC, and PCM speech.
- Use development endpoint URLs only when a boot-only serial override is unsuitable.
- Production endpoints must be HTTPS.

Source defaults are placeholders:

~~~text
https://api.aura-device.com/v1/chat/turn
https://api.aura-device.com/v1/speech/interpret
~~~

Do not assume they exist.

## 16. Wi-Fi provisioning

The device supports 2.4 GHz Wi-Fi.

1. Start setup from UI or enter wifi setup.
2. Join AURA-SETUP-XXXX, derived from the last STA MAC bytes.
3. Use development password AURA-2026.
4. Open http://192.168.4.1 if the portal does not appear.
5. Enter the 2.4 GHz SSID and password.
6. Firmware stores them in NVS namespace aura_wifi and reconnects.

Captive DNS maps names to 192.168.4.1. Up to four clients may join. Station mode retries five times then falls back to setup. Settings exposes Reconnect, Setup, and Forget.

Development NVS is not encrypted. Production credentials need the secure provisioning plan.

After connection, the ESP32 synchronizes with pool.ntp.org. Wi-Fi association does not guarantee Internet, DNS, backend route, or valid clock.

HMAC time must be within 300 seconds by default. The laptop display clock does not set ESP32 time.

On ESP_ERR_NVS_NO_FREE_PAGES or ESP_ERR_NVS_NEW_VERSION_FOUND, startup erases and reinitializes NVS. That recovery also removes saved Wi-Fi, a generated device secret, and flex calibration. If a device unexpectedly returns to setup after a firmware/config migration, check this path before treating it as hardware failure.

## 17. Development serial console

Available only with CONFIG_AURA_SERIAL_CHAT_TEST, over USB Serial/JTAG at 115200:

~~~text
send <words>              Submit words to the current chat-service mode
animate <words>           Play matching animation concepts
backend <url>             Set chat endpoint for this boot
speech-backend <url>      Set speech endpoint for this boot
listen start              Start microphone capture
listen stop               Stop and upload capture
wifi setup                Start captive portal
wifi reconnect            Reconnect saved Wi-Fi
status                    Show Wi-Fi, chat, backend state
auth                      Show development device credentials
stop                      Cancel active chat response
retry                     Retry last chat utterance
clear                     Clear composer and history
help                      Print commands
~~~

Limitations:

- Endpoint overrides disappear on reboot.
- retry is chat-only; re-record speech.
- send follows current mode. Conversation initialization sets direct mode, so it is not a reliable backend-chat test.
- Synthetic words use a debug ID and do not map to PCM.
- Maximum is 32 short words.

If input does not work, click the real terminal, confirm the serial-test profile, correct USB Serial/JTAG port and 115200 baud, and close duplicate monitors.

## 18. Device authentication contract

Both POSTs use:

~~~text
Authorization: AURA-HMAC <device-id>:<unix-seconds>:<32-hex-nonce>:<64-hex-signature>
~~~

Canonical UTF-8 input:

~~~text
<UPPERCASE METHOD>
<EXACT PATH>
<TIMESTAMP TEXT>
<NONCE>
<LOWERCASE SHA256 HEX OF EXACT RAW BODY>
~~~

Paths are exactly /v1/chat/turn or /v1/speech/interpret. Sign exact transmitted bytes. JSON reserialization after signing invalidates chat auth.

For retries, retain request_id but generate a fresh timestamp, nonce, and signature. Never automatically resubmit after backend acknowledgement.

All auth failures are HTTP 401 AUTH_FAILED. Causes include unknown device, secret mismatch, stale clock, body mismatch, wrong path, malformed header, or replay.

HMAC authenticates and protects integrity; it does not encrypt. Use HTTPS outside trusted local development.

## 19. Chat endpoint

~~~http
POST /v1/chat/turn
Content-Type: application/json
Authorization: AURA-HMAC ...
~~~

~~~json
{
  "request_id": "00000000-0000-4000-8000-000000000000",
  "language": "en",
  "gestures": [
    {
      "id": 3,
      "label": "Hello",
      "confidence": 0.98,
      "timestamp_ms": 48120
    }
  ],
  "history": [
    {
      "role": "assistant",
      "text": "How can I help?"
    }
  ],
  "max_output_tokens": 180
}
~~~

Limits:

- English only.
- 1 to 32 gestures.
- Label length 1 to 20 after normalization.
- Up to eight history messages.
- Each history text up to 1200 characters.
- 1 to 180 output tokens.

The backend validates but does not use gesture ID, confidence, or timestamp in the model prompt. It joins labels and asks for clarification if meaning is ambiguous.

Response is application/x-ndjson:

~~~json
{"type":"start","request_id":"...","message_id":"..."}
{"type":"delta","text":"I can "}
{"type":"delta","text":"help with that."}
{"type":"done","input_tokens":412,"output_tokens":37}
~~~

Provider failure after streaming can be an error object inside HTTP 200. Success requires done, not merely status 200.

Device UI keeps eight messages and caps assistant display at 1200 characters. Backend deltas split at safe UTF-8 boundaries up to 160 bytes.

Firmware keeps only four user/assistant turn pairs in RAM, clears them on reboot or Clear, stores at most 599 characters per history entry in the transport structure, and gives one NDJSON line a 767-byte parsing buffer. Keep backend event lines compact even when total display text is longer.

## 20. Speech endpoint

~~~http
POST /v1/speech/interpret
Content-Type: application/octet-stream
X-Request-ID: <UUID>
X-Audio-Format: pcm-s16le
X-Sample-Rate: 16000
X-Animation-Pack: core-en-v1
Authorization: AURA-HMAC ...
~~~

Body:

- Mono signed 16-bit little-endian PCM.
- 16000 samples per second.
- Even byte count.
- Backend accepts 3200 to 640000 bytes, 0.1 to 20 seconds.
- Firmware sends 8000 to 320000 bytes, 0.25 to 10 seconds.

~~~json
{
  "request_id": "00000000-0000-4000-8000-000000000000",
  "transcript": "Hello, can you help me?",
  "display_text": "Hello, can you help me?",
  "animation_tokens": ["HELLO", "HELP"],
  "animation_pack": "core-en-v1",
  "confidence": 0.95
}
~~~

Transcript/display are at most 600 characters. At most 32 tokens are returned and filtered to the five supported concepts.

Backend logs content-free duration, peak, RMS, active percentage, and DC offset. It does not log waveform or transcript by default. Do not restate that as no retention: the provider receives audio and successful JSON can remain temporarily in idempotency memory.

The current firmware response buffer holds 3071 response bytes plus its terminator. Keep the speech JSON compact, preserve the 600-character text caps, and test worst-case escaping and UTF-8 before expanding the schema.

## 21. Backend architecture and configuration

The backend is Python 3.12 FastAPI. Settings and stores are created when **aura_backend.main** is imported. There is no database, Redis, queue, WebSocket, or automatic .env loader.

| Variable | Source default |
|---|---|
| AURA_PROVIDER | fake |
| AURA_DEVICE_SECRETS | empty JSON object |
| AURA_MONTHLY_TURN_LIMIT | 1000 |
| AURA_AUTH_CLOCK_SKEW_SECONDS | 300 |
| AURA_NONCE_TTL_SECONDS | 600 |
| AURA_PROVIDER_TIMEOUT_SECONDS | 20 |
| AURA_GEMINI_API_KEY | empty |
| AURA_GEMINI_MODEL | gemini-3.5-flash-lite |
| AURA_OPENAI_API_KEY | empty |
| AURA_OPENAI_MODEL | gpt-5.6-luna |

Empty device secrets reject every feature request. Missing provider keys do not fail startup; the first provider request fails.

Public routes:

- GET /healthz
- GET /metrics
- GET /docs
- GET /redoc
- GET /openapi.json
- POST /v1/chat/turn
- POST /v1/speech/interpret

/healthz reports liveness/config only. /metrics is aggregate and unauthenticated. Restrict diagnostics before production.

Process-local state:

- Nonce replay registry, nominal 600 seconds.
- Idempotency cache, hard-coded nominal 900 seconds.
- Per-device monthly quota.
- Aggregate metrics.
- Completed chat bytes and speech response JSON.

State resets on restart and is inconsistent across processes. Cleanup is lazy. Chat and speech share quota; a provider failure does not refund a reserved turn.

Idempotency behavior matters during retries:

- A completed request with the same device and request ID replays its cached response during the nominal 15-minute window.
- A duplicate while the first request is running returns HTTP 409.
- Chat can cache an error stream once response streaming has begun.
- Speech success is cached, but a speech provider failure is abandoned so the same request ID can be retried.
- A cache hit does not consume another quota turn.
- Quota already consumed by the original failed provider attempt is not refunded.

The app currently reads the entire request body before authentication and size/schema rejection. Put a strict body limit and rate limit at production ingress.

## 22. Provider behavior

### Fake

- No network or cost.
- Deterministic chat.
- Speech ignores audio and returns Hello. Can I help you? plus HELLO and HELP.
- Use it before diagnosing a real provider.

### Gemini

- Supports chat and speech.
- Chat prefers streaming SSE and falls back to non-stream only after streaming HTTP 404.
- Speech wraps PCM as an in-memory mono WAV.
- Requests structured transcript, display, tokens, and confidence.
- Gemini 3 Flash family uses minimal thinking.
- Thought parts are ignored.
- Fenced, prose-wrapped, or string-wrapped JSON is normalized.
- Null animation tokens are tolerated and tokens are filtered again.
- Empty or malformed structured output is retried once.
- Safety maps to UNSAFE_REQUEST; rate quota to QUOTA_EXCEEDED; provider/model/key/network issues generally to PROVIDER_BUSY.

### OpenAI

- Chat only.
- Uses Responses API streaming, store false, no tools, low verbosity, and no reasoning effort.
- Does not implement speech.
- Selecting it makes /v1/speech/interpret return provider-busy HTTP 503.

Provider choice is global to the process.

## 23. Stable error behavior

Codes include AUTH_FAILED, QUOTA_EXCEEDED, PROVIDER_BUSY, UNSAFE_REQUEST, TIMEOUT, INTERNAL_ERROR, and speech INVALID_AUDIO.

| Condition | Typical HTTP result |
|---|---:|
| Auth failure | 401 |
| Invalid chat | 400 |
| Invalid audio | 400 or 415 |
| Same request running | 409 |
| Quota | 429 |
| Speech provider failure | 503 |
| Provider timeout | 504 |
| Internal failure | 500 |
| Chat error after stream starts | 200 with NDJSON error |

## 24. Local networking rules

- Bind Uvicorn to 0.0.0.0.
- Give ESP32 the PC LAN IPv4.
- Device and PC must be routable.
- Allow inbound TCP 8000 on private Windows networks.
- Never expose or port-forward the local server to the Internet.
- VPNs can change route, DNS, interface choice, and LAN access. Disable for diagnosis or allow LAN traffic.
- Unexpected GET /, /login, /mcp, or similar traffic suggests public exposure.
- Runtime endpoints must be reapplied after reboot.
- Production must use an HTTPS platform endpoint.

## 25. Cloud deployment

The Dockerfile uses Python 3.12 slim, runs as non-root user 65532, listens on PORT, and starts one Uvicorn process.

From the backend directory, a Singapore-region pilot can use this pattern:

~~~powershell
gcloud run deploy aura-gesture-backend --source . --region asia-southeast1 --allow-unauthenticated --min-instances 1 --max-instances 1 --concurrency 80 --memory 512Mi --set-env-vars AURA_PROVIDER=gemini,AURA_GEMINI_MODEL=gemini-3.5-flash-lite --set-secrets AURA_DEVICE_SECRETS=aura-device-secrets:latest,AURA_GEMINI_API_KEY=aura-gemini-key:latest
~~~

Application HMAC is why platform ingress is unauthenticated. This does not make public diagnostics or unlimited bodies safe.

The max-instances setting is only a pilot safeguard. Before horizontal scaling or multiple Uvicorn workers, move nonce, idempotency, quota, and metrics to a shared transactional store. Enforce body limits at ingress, protect docs/metrics, add rate limiting, and test replay races.

Keep provider keys and the device registry in Secret Manager. Avoid source, firmware, Docker layers, tracked .env, and shell history when practical.

After deployment:

1. Read the HTTPS service URL.
2. Verify /healthz.
3. Make a signed controlled request.
4. Configure both exact endpoint paths.
5. Rebuild or add an approved persistent endpoint setting.
6. Verify device SNTP and HMAC.
7. Measure first text, total latency, failure, cancellation, and quota behavior.

## 26. Privacy and commercial security

Current positive properties:

- Provider keys remain backend-side.
- Devices use per-device HMAC authentication.
- Content is not logged by default.
- OpenAI chat requests store false.
- Audio stays in PSRAM and is not written to SD or flash.
- OTA slots and a security-profile example exist.

Current gaps:

- Development Wi-Fi and device secrets use unencrypted NVS.
- Onboarding is manual through auth.
- No manufacturing registry or secret rotation exists.
- Backend state is process-local.
- Complete bodies are read before authentication and size rejection.
- Health, metrics, and API docs are public.
- HMAC does not sign the speech metadata headers.
- HMAC does not encrypt content.
- Provider data policies still apply.
- OTA signing, rollout, recovery, and fleet control are incomplete.

Production requires unique provisioned secrets, encrypted NVS, HTTPS only, rotation/revocation, shared state, abuse controls, privacy review, secure OTA, monitoring, and accessibility testing.

## 27. Tests and verification

### 27.1 Backend tests

~~~powershell
cd D:\BKI26\Recognize-signlanguage-ver2\backend
.\.venv\Scripts\python.exe -m pytest -q
~~~

Handoff result:

~~~text
23 passed
~~~

There is one non-failing Starlette/TestClient warning. Provider traffic is mocked. Tests do not validate a live key, Cloud Run, hardware, persistence, or load.

### 27.2 Firmware build

~~~powershell
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass
. 'C:\Espressif\frameworks\esp-idf-v5.2\export.ps1'
cd D:\BKI26\Recognize-signlanguage-ver2\esp32s3_amoled
idf.py -B build-codex build
~~~

Never cite an old ignored binary as evidence. Record command, commit, sdkconfig profile, image size, and result.

Handoff build result for commit 351dde8 and the active serial-test profile:

~~~text
Build passed
esp32s3_amoled.bin: 0x1c14a0 bytes (1840288)
Smallest app partition: 0x2e0000 bytes
Free in smallest app partition: 39 percent
~~~

### 27.3 Manual smoke matrix

| Test | Profile/provider | Expected |
|---|---|---|
| Boot and UI | Serial test | AMOLED/touch load and disabled-task warnings show |
| Console | Serial test | help, status, and auth work |
| Animation | Serial test | animate hello yes no help thanks plays five motions |
| Captive portal | Serial test | 2.4 GHz credentials save and reconnect |
| Fake Listen | Serial test plus fake | Text appears and HELLO/HELP play |
| Real Listen | Serial test plus Gemini | Speech transcribes; supported concepts animate |
| Microphone | Either | Peak/RMS nonzero and below clipping |
| Flex UART | Full glove | Clean frames and valid CRC with no text corruption |
| Calibration | Full glove | Min/max persist and normalized range is useful |
| Recognition | Full glove | Stabilization, release, and endpoint work |
| Local output | Full glove | Bubble and IDs 1-9 PCM play offline |
| Radio switch | Both | Listen disables BLE and exit restores intended mode |
| Auth | Any | Bad secret, stale time, replay, and tamper reject |
| Cancellation | Gemini | No leaks or stuck UI |
| Reboot | Any | Wi-Fi/auth persist; runtime URL does not |

### 27.4 Still unverified

- Reproducible model training/export/version manifest.
- Held-out-user exact sequence accuracy.
- False commits during long idle periods.
- Two-board UART soak.
- Eight-hour device soak.
- Weak Wi-Fi and VPN route matrix.
- Speech retry timing on hardware.
- Interrupted OTA, invalid signature, rollback, recovery.
- Concurrent backend load with shared state.
- Deaf, hard-of-hearing, speech-disabled, and signer review.
- Linguistic validation of animations.

## 28. Troubleshooting

### Clock sync fails

- Wi-Fi association is insufficient.
- Check ESP32 DNS and Internet.
- Check pool.ntp.org reachability.
- Laptop time does not set ESP32 time.
- Backend skew defaults to plus or minus 300 seconds.

### AUTH_FAILED

- Run auth on a development build.
- Register the exact ID and secret.
- Restart Uvicorn after setting variables.
- Confirm flash was not erased after registration.
- Confirm exact path and exact body signing.
- Confirm SNTP and use a fresh nonce.

### HTTP client says authentication header information is missing

- Confirm current firmware is flashed.
- Confirm the URL includes the complete endpoint path.
- Inspect current HMAC construction, not an old screenshot.

### Health is green but request is 503

- Health does not validate provider key/model.
- Variables must be in the same PowerShell that launched Uvicorn.
- Restart after changing them.
- Confirm the Gemini model is available to that API project.
- Never select OpenAI for Listen.

### Gemini model is 404

- Older aliases may be unavailable to new users.
- Use the list available to the real API project.
- Source default is gemini-3.5-flash-lite.
- Set the model explicitly and restart.

### Gemini speech is invalid or empty

- Read content-free capture metrics.
- Peak/RMS near zero means silence or capture failure.
- Near 32767 means clipping.
- Strong audio plus HTTP 200 and long delay suggests provider structured output or timeout.
- Current parser ignores thought parts, handles null tokens, and retries malformed/empty output once.
- Compare firmware 25-second timeout with provider retry time.

### Transcript appears but Animating is stuck

- Flash current firmware.
- Player needs 300 pixels; current layout gives 366.
- Older firmware gave 286.
- Confirm a supported token was returned.
- Unsupported words intentionally remain text only.

### Microphone is silent

- Inspect AURA_SPEECH capture metrics.
- Confirm peak and RMS move while speaking.
- Verify ES8311 pins and I2S.
- Use a valid gain such as 42 dB, never the MAX sentinel.
- Test fake provider to separate capture from Gemini.

### ESP32 cannot reach local backend

- Bind 0.0.0.0.
- Use PC LAN IPv4, not localhost.
- Allow private inbound TCP 8000.
- Confirm routability.
- Disable VPN or allow LAN.
- Reapply endpoint after reboot.

### Serial input does not work

- Use serial-test firmware.
- Use USB Serial/JTAG at 115200.
- Close duplicate monitors.
- Focus the real terminal.
- Exit idf.py monitor with Ctrl+].

### retry queues but does not repeat Listen

- retry is chat-only.
- Re-record speech.
- Assistant mode currently has no UI/serial switch.

### I Sign does not recognize

- Read boot warnings for serial test.
- Build full-glove profile.
- Verify 500000-baud UART and clean binary frames.
- Move console logs off the protocol UART.
- Complete flex calibration.
- Confirm feature order and threshold.

### Port 8000 is busy

- Stop the previous Uvicorn with its terminal Ctrl+C.
- Do not run multiple copies with conflicting environments.
- If port changes, update the complete device URL.

### Unexpected Internet requests appear

- Remove router port forwarding.
- Restrict firewall to private LAN.
- Do not publicly expose the local server.
- Cloud ingress needs rate and body limits.

## 29. Known contradictions and debt

Resolve deliberately:

1. sdkconfig.defaults enables serial test while Kconfig and product intent default it off.
2. Older docs describe assistant-first UI; current UI exposes local I Sign and network Listen.
3. send no longer reliably reaches /v1/chat/turn because direct mode remains set.
4. C6 README says 115200 while code uses 500000.
5. C6 protocol and console share UART0.
6. .env.example uses Gemini 2.5 while source uses 3.5.
7. The app does not load .env and .env is not ignored.
8. OpenAI adapter does not support speech.
9. Old Cloud Run docs omitted max-instances despite in-memory state.
10. Health is not readiness; metrics/docs are public.
11. OTA exists only as scaffold.
12. Training/export lineage lacks a version manifest.
13. QAT naming conflicts with float runtime input.
14. SPIFFS exists but model/animations are embedded.
15. Runtime URLs disappear on reboot.
16. No manufacturing onboarding registers secrets.
17. Speech client/server timeouts leave little retry margin.
18. Backend reads bodies before auth/size rejection.
19. Repository contains large tracked generated/data/third-party files.
20. No CI or first-party firmware tests exist.

## 30. Recommended next phase

1. Keep I Sign local and Listen interpreted; add a third explicit AI Chat mode only if chatbot access remains a goal.
2. Add a service-mode switch and regression coverage.
3. Decide whether tracked defaults should be serial or full glove, then align Kconfig and docs.
4. Move C6 logs off binary UART and soak-test 500000 baud.
5. Add secure persistent endpoint configuration.
6. Design device onboarding and secret rotation.
7. Ignore .env and align Gemini examples.
8. Give provider retries enough timeout headroom and safe diagnostics.
9. Add Redis/database state before scaling.
10. Restrict diagnostics and enforce body/rate limits.
11. Expand animations only with signer review; retain text fallback.
12. Create a model manifest with firmware version, hash, tensor types, features, labels, dataset, and calibration.
13. Add CI for backend tests, configuration lint, secret scanning, and firmware compilation.
14. Complete signed OTA only after key lifecycle design.
15. Run accuracy, latency, soak, failure, and accessibility pilots.

## 31. Safe change workflow

Before editing:

~~~powershell
cd D:\BKI26\Recognize-signlanguage-ver2
git status --short --branch
git log -1 --oneline
~~~

Then:

1. Identify the owning component.
2. Read its source and tests.
3. State assumptions that change behavior.
4. Make the smallest coherent change.
5. Preserve unrelated work.
6. Run backend tests for backend/protocol changes.
7. Build current firmware for firmware/config changes.
8. Perform the relevant hardware smoke test.
9. Review exact diff and scan for secrets.
10. Update this handoff when architecture or contracts change.

Review:

~~~powershell
git --no-pager diff --check
git --no-pager diff --stat
git status --short
~~~

Stage exact paths:

~~~powershell
git add ANTIGRAVITY_HANDOFF.md
git add path\to\the\other\intended\file
git diff --cached --check
git diff --cached --stat
~~~

Commit and push only when requested:

~~~powershell
git commit -m "docs: add AURA engineering handoff"
git push
~~~

Never use a broad add to make status clean. Current untracked artifacts belong to the user.

## 32. Supporting documents

Reconcile these against source:

- **CLOUD_BACKEND_ARCHITECTURE.md**
- **esp32s3_amoled/README.md**
- **esp32s3_amoled/docs/GESTURE_CHAT_IMPLEMENTATION.md**
- **esp32s3_amoled/docs/TEXT_TO_ANIMATION_POC.md**
- **esp32s3_amoled/docs/TWO_WAY_CONVERSATION.md**
- **backend/README.md**
- **backend/.env.example**

If a document describes the older assistant-first UI, label it historical rather than changing current behavior without approval.

## 33. Completion checklist for Antigravity

Before reporting a task complete, answer:

- Which firmware profile was built?
- Which commit and sdkconfig produced the image?
- Which provider/model was active?
- Was backend fake, local Gemini, OpenAI chat, or cloud?
- Were ID and secret registered without exposure?
- Did ESP32 have valid SNTP time?
- Were exact endpoint paths configured?
- Did backend tests pass?
- Did current firmware build pass?
- Which hardware smokes passed?
- Were unsupported concepts preserved as text?
- Did product claims remain within validated vocabulary?
- Were unrelated files preserved?
- Were secrets and eFuses protected?
- Was this handoff updated if the contract changed?

If any answer is unknown, report it as unverified instead of guessing.
