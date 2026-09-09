# Firmware RTOS Architecture & Driver Specification

> **Source files analysed:** `app_main.cpp`, `services_*.{c,cpp,h}`, `app/*.c`, `drivers/*.cpp`, `services/ai_model/prepare_data.{c,h}`, `services/chat_types.h`, `Kconfig.projbuild`, `sdkconfig.profile.gesture_ble`, `sdkconfig.profile.assistive_core`, `build_profile.ps1`, `managed_components/espressif__esp_lcd_sh8601/esp_lcd_sh8601.c`

---

## 1. FreeRTOS Task Registry

All tasks are created in `app_main()` during the boot sequence. Tasks marked **conditional** are omitted entirely from the binary when their profile guard (`CONFIG_AURA_PROFILE_GESTURE_BLE` / `CONFIG_AURA_PROFILE_ASSISTIVE_CORE`) or feature flag (`CONFIG_AURA_SERIAL_CHAT_TEST`) is disabled.

### 1.1 Complete Task Table

| Task Name | Core | Priority | Stack (bytes) | Guard / Profile | Responsibilities |
|---|---|---|---|---|---|
| `LVGL` | 0 | 2 | 10 240 | — | Runs `lv_timer_handler()` in a `portMAX_DELAY` loop; drives all display rendering. Calls `example_lvgl_flush_cb()` (QSPI send), `example_lvgl_update_cb()` (display rotation), and `example_lvgl_touch_cb()` (touch input). Consumes `lvgl_mux` mutex. |
| `imu_service_task` | 0 | 4 | 8 192 | — | Polls QMI8658 via `imu_driver_read()` at 33 ms intervals. Runs Kalman filters (6 filters, R_ACC=0.3, Q_ACC=0.1, R_GYRO=0.3, Q_GYRO=0.1). Applies gyro offsets. Computes Yaw/Pitch/Roll via complementary filter (α=0.02). Deadband: ±3 °/s on gyro. Publishes to LCD (`lcd_service_set_imu_values`) and — in `gesture_ble` — to BLE HID. |
| `calibration_task` | 0 | 3 | 4 096 | — | Polls GPIO0 (active-low, 60 ms debounce). Coordinates two-phase calibration: (1) IMU gyro offset capture via `imu_service_request_calibration()`, (2) flex MIN/MAX triggered by AX>8 (MAX) or AX<−8 (MIN). Each flex phase averages 3 s of samples after a 1 s delay. Stability threshold: ≤10 % variation. |
| `flex_uart_tx` | 0 | 3 | 4 096 | — | Sends 5-byte request frame `{0xAA,0x55,0x01,<crc8>,0xAA}` at 33 ms intervals over UART1 (500 000 baud) to the ESP32-C6. |
| `flex_uart_rx` | 0 | 3 | 4 096 | — | Reads 16-byte response frames from ESP32-C6 UART1. Validates CRC-16-CCITT and terminator `{0xFF,0xFF}`. Runs per-sensor 1D Kalman filters (R=5, Q=1.5). Merges flex data into `prepare_data` sliding window. Publishes to LCD log screen in `gesture_ble`. |
| `audio_service_task` | 1 | 6 | 4 096 | — | Consumes `AudioSequence` structures (up to 10 indices) posted from ISR or AI service. Plays each PCM asset in sequence via `audio_codec_driver_preload_pcm()` + `audio_codec_driver_play_pcm()`. 40 ms inter-asset gap. |
| `battery_service_task` | 1 | 10 | 3 072 | — | Polls AXP2101 via `pmu_driver_get_battery_percent()` every 10 s. Writes to LCD battery label. |
| `rtc_service_task` | 1 | 11 | 3 072 | — | Polls PCF85063 via `rtc_driver_get_time()` every 1 s. Highest-priority task in the system. Writes to LCD time label. |
| `ai_service_task` | 1 | INIT→1 | 10 240 | — | Starts at `tskIDLE_PRIORITY`; raises to priority 1 after model binding. Feeds 50×11 float sliding window to TFLite Micro. Runs `run_inference_once()` every 20 ms. Confidence threshold: 0.98. Sends `AiPrediction` structs to `s_prediction_queue` (8 items). When `chat_mode=false` (gesture_ble): immediately calls `audio_service_play_index(predicted_label)`. |
| `wifi_control` | any | 4 | 4 096 | `assistive_core` | Blocks on `CONFIGURED_BIT` EventGroup. On credential save: attempts station connection via `begin_station_connection()`. Restarts provisioning on failure. |
| `aura_dns` | any | 3 | 3 072 | `assistive_core` | DNS sinkhole on UDP port 53 while provisioning. Responds with 192.168.4.1 (AP gateway) for all A-record queries. Runs only while `WIFI_SERVICE_PROVISIONING` state is active. |
| `utterance_task` | any | 3 | 4 096 | `assistive_core` | Receives `AiPrediction` structs from `s_prediction_queue` (length=8). Implements two-stage word composition: requires 2 consecutive identical predictions, duplicate-suppress without neutral release. Holds `s_state_mutex` across state transitions. Endpoint detection: after neutral for ≥1 000 ms, pushes `AiUtterance` to `s_submission_queue` (length=2). |
| `aura_chat` | any | 4 | 16 384 | `assistive_core` | NDJSON HTTP streaming to `backend_url`. Builds HMAC-signed request bodies. Reads NDJSON delta events character-by-character from HTTP response buffer. Maintains 8-message rolling conversation history. Retries up to 3 times on failure. Allocates `StreamContext` from PSRAM. |
| `aura_chat` | any | 4 | 16 384 | `assistive_core` | NDJSON HTTP streaming to `backend_url`. Builds HMAC-signed request bodies. Reads NDJSON delta events character-by-character from HTTP response buffer. Maintains 8-message rolling conversation history. Retries up to 3 times on failure. Allocates `StreamContext` from PSRAM. |
| `aura_speech` | any | 4 | 16 384 | `assistive_core` | Receives `SpeechCommand::Start/Stop/Cancel` from `s_command_queue`. Runs `capture_once()`: records up to 10 s stereo PCM from ES8311, extracts mono (max of L/R channels), streams or uploads. Posts `ChatUiEvent` for transcript/display/text-to-sign. |
| `aura_speech_tx` | any | 4 | 4 096 | `assistive_core` + `AURA_SPEECH_WEBSOCKET_STREAM` | Dedicated TX task for WebSocket speech streaming. Waits on `STREAM_READY_BIT` then drains `available_bytes` atomically via `__atomic_load_n`. Sends up to 2 048-byte chunks per iteration. Controlled by `STREAM_TX_STOP_BIT`. |
| `aura_console` | any | 2 | 4 096 | `SERIAL_CHAT_TEST` or `SERIAL_SD_UPLOAD` | USB Serial JTAG REPL. Accepts debug commands: synthetic utterance injection, device secret dump, SD card JPEG upload via Base64-over-UART. |
| `httpd` | any | `HTTPD` | — | `assistive_core` | Built-in ESP-IDF HTTPD task (not created via `xTaskCreate`). Handles the provisioning portal HTTP server on port 80. Created by `httpd_start()`. |

### 1.2 Task Priority Ordering

```
Priority 11  rtc_service_task          (RTC time update — highest real-time concern)
Priority 10  battery_service_task       (Battery read — 10 s intervals)
Priority  6  audio_service_task        (Audio playback)
Priority  4  imu_service_task          (30 Hz sensor fusion)
Priority  4  wifi_control              (Wi-Fi provisioning state machine)
Priority  4  aura_chat                 (HTTP + TLS streaming)
Priority  4  aura_speech               (Recording + upload)
Priority  3  calibration_task          (GPIO button debounce)
Priority  3  flex_uart_tx              (33 ms sensor poll)
Priority  3  flex_uart_rx              (UART1 frame assembly)
Priority  3  aura_dns                  (DNS sinkhole)
Priority  3  utterance_task             (Word composition)
Priority  2  LVGL                       (Display event loop)
Priority  2  aura_console              (Serial debug)
Priority  1  ai_service_task (run)      (TFLite inference)
Priority  0  ai_service_task (init)    (Model loading at boot)
```

---

## 2. Inter-Task Communication

### 2.1 Queues

| Queue Name | Module | Length | Item Size | Item Type | Blocking Senders | Blocking Receivers |
|---|---|---|---|---|---|---|
| `s_prediction_queue` | `services_ai.cpp` | 8 | 24 bytes | `AiPrediction` (label_id+float+enum+int64) | `ai_service_task` (push, non-blocking) | `utterance_task` (`pdMS_TO_TICKS(20)`) |
| `s_submission_queue` | `services_utterance.cpp` | 2 | 1 068 bytes | `AiUtterance` (32-word array: id+float+int64+label[20] per word + size_t+int64) | `utterance_task` (push on submit, non-blocking) | `aura_chat` (`portMAX_DELAY`) |
| `s_command_queue` | `services_speech.cpp` | 4 | 1 byte | `SpeechCommand` enum | UI task / ISRs | `aura_speech` (`portMAX_DELAY`) |
| `s_retry_queue` | `services_chat.cpp` | 1 | 1 068 bytes | `AiUtterance` | `aura_chat` (on retry, non-blocking) | `aura_chat` (pop, non-blocking) |
| `s_chat_ui_queue` | `services_lcd.c` | 24 | 432 bytes | `ChatUiEvent` (type+state+progress+request_id[40]+text[384]) | `aura_chat`, `aura_speech`, `wifi_service`, `ai_app` | LVGL task (non-blocking poll each timer tick) |
| `s_flex_uart_queue` | `services_flexsensor.cpp` | — | — | *(uses module-static ring buffer)* | `flex_uart_rx` (internal) | *(internal producer-consumer)* |

### 2.2 Mutexes and Critical Sections

| Synchronisation | Module | Type | Holder(s) | Notes |
|---|---|---|---|---|
| `lvgl_mux` | `services_lcd.c` | `SemaphoreHandle_t` (binary mutex) | LVGL task (holder), all service callers (takers) | All `lcd_service_set_*` and `lcd_service_post_chat_event` take this with 50 ms timeout before touching LVGL objects. |
| `s_audio_mux` | `services_audio.cpp` | `portMUX_TYPE` (spinlock) | `audio_service_play_sequence`, `take_pending_sequence` | `portENTER_CRITICAL` / `portEXIT_CRITICAL`. Protects `s_requested_sequence` and `s_sequence_pending` across task and ISR contexts. |
| `s_state_mutex` | `services_utterance.cpp` | `SemaphoreHandle_t` (binary mutex) | `utterance_task` (holder), `utterance_service_*` callers | Protects `s_current` (active composition), `s_candidate_label`, `s_busy`, `s_enabled`. All callers use `portMAX_DELAY`. |
| `s_mutex` (chat) | `services_chat.cpp` | `SemaphoreHandle_t` (binary mutex) | `aura_chat` (holder), `handle_utterance`, `utterance_service_*` callers | Protects `s_history[]` (8-message rolling buffer), `s_mode`, `s_busy`. |
| `s_mutex` (wifi) | `services_wifi.cpp` | `SemaphoreHandle_t` (binary mutex) | `wifi_service_get_status`, `set_state` | Protects `s_status` struct read/write. |
| `s_mutex` (speech) | `services_speech.cpp` | `SemaphoreHandle_t` (binary mutex) | `speech_service_*`, `aura_speech` | Protects `s_busy`, `s_recording`, `s_cancel_requested`. |
| `s_prepare_mux` | `prepare_data.c` | `portMUX_TYPE` (spinlock) | `push_sample`, `prepare_data_get_window`, `check_gyro_motion` | Protects 50×11 sliding window ring buffer. All callers are task-context only (not ISR). |

### 2.3 Event Groups

| Event Group | Module | Bits | Purpose |
|---|---|---|---|
| `s_events` (wifi) | `services_wifi.cpp` | `CONNECTED_BIT` (BIT0), `CONFIGURED_BIT` (BIT1) | `wifi_control` task blocks on `CONFIGURED_BIT`. Station handler sets `CONNECTED_BIT`. `wifi_service_wait_connected()` waits on `CONNECTED_BIT`. |
| `STREAM_*` (8 bits) | `services_speech.cpp` | `STREAM_CONNECTED_BIT`, `STREAM_READY_BIT`, `STREAM_RESULT_BIT`, `STREAM_CLOSED_BIT`, `STREAM_ERROR_BIT`, `STREAM_TX_DATA_BIT`, `STREAM_TX_DRAINED_BIT`, `STREAM_TX_STOP_BIT`, `STREAM_TX_DONE_BIT` | Coordinate WebSocket speech TX task with the main `aura_speech` recording loop. |

### 2.4 vTaskDelay vs portMAX_DELAY Summary

| Task | Primary Delay | Blocking on IPC |
|---|---|---|
| LVGL | `portMAX_DELAY` on `lvgl_mux` | `lv_timer_handler()` drives all rendering |
| imu_service_task | `vTaskDelayUntil` (33 ms period) | `portMAX_DELAY` on `lvgl_mux` for LCD update |
| flex_uart_tx | `vTaskDelayUntil` (33 ms period) | UART1 request transmission (non-blocking) |
| flex_uart_rx | `vTaskDelayUntil` (33 ms period) | UART RX with 20 ms timeout |
| calibration_task | `vTaskDelayUntil` (33 ms poll) | None — purely GPIO + shared sensor reads |
| audio_service_task | `vTaskDelay(pdMS_TO_TICKS(20))` | Consumes `AudioSequence` from critical section |
| battery_service_task | `vTaskDelay(pdMS_TO_TICKS(cfg->interval_ms))` | None |
| rtc_service_task | `vTaskDelay(pdMS_TO_TICKS(cfg->interval_ms))` | None |
| ai_service_task | `vTaskDelay(pdMS_TO_TICKS(20))` | Non-blocking `xQueueSend` |
| wifi_control | `portMAX_DELAY` on `CONFIGURED_BIT` | `xEventGroupWaitBits` |
| aura_dns | Blocking `recvfrom()` with 1 s SO_RCVTIMEO | Loop exit when `WIFI_SERVICE_PROVISIONING` ends |
| aura_chat | `portMAX_DELAY` on `s_submission_queue` (xQueueReceive) | HTTP `esp_http_client_perform()` blocks for up to 20 s |
| aura_speech | `portMAX_DELAY` on `s_command_queue` (xQueueReceive) | `audio_codec_driver_read_pcm()` with 120 ms I²S timeout |
| utterance_task | `pdMS_TO_TICKS(20)` idle yield | `xQueueReceive` on `s_prediction_queue`, `portMAX_DELAY` on `s_state_mutex` |
| aura_speech_tx | `portMAX_DELAY` on EventGroup bits | `esp_websocket_client_send_bin()` with 5 s timeout |
| aura_console | Blocking `getchar()` (USB Serial JTAG) | None |

---

## 3. Dual Firmware Profiles

### 3.1 Profile Selection Mechanism

The two profiles are built from separate ESP-IDF build directories:

```
esp32s3_amoled/build-gesture-ble/     ← gesture_ble profile
esp32s3_amoled/build-assistive-core/   ← assistive_core profile
```

`build_profile.ps1` builds each profile by chaining two sets of sdkconfig defaults:

```
sdkconfig.defaults          ← project-wide defaults (always applied)
sdkconfig.profile.<name>    ← profile-specific overrides
```

The `-DAURA_FIRMWARE_PROFILE=<name>` CMake variable propagates the profile name into the `idf.py` build.

**Kconfig choice (one must be selected):**

```
CONFIG_AURA_PROFILE_GESTURE_BLE      → bool
CONFIG_AURA_PROFILE_ASSISTIVE_CORE     → bool
```

Both profiles share the same `sdkconfig.defaults`. The profile-specific files (`sdkconfig.profile.gesture_ble`, `sdkconfig.profile.assistive_core`) only override the flags that differ between profiles.

### 3.2 sdkconfig Flag Differences

| Flag | `gesture_ble` | `assistive_core` |
|---|---|---|
| `CONFIG_AURA_PROFILE_GESTURE_BLE` | `=y` | *(unset)* |
| `CONFIG_AURA_PROFILE_ASSISTIVE_CORE` | *(unset)* | `=y` |
| `CONFIG_BT_ENABLED` | `=y` | *(unset)* |
| `CONFIG_BT_BLE_42_FEATURES_SUPPORTED` | `=y` | *(unset)* |
| `CONFIG_BT_BLE_50_FEATURES_SUPPORTED` | `=n` | *(unset)* |
| `CONFIG_AURA_SERIAL_CHAT_TEST` | *(unset)* | *(unset)* |
| `CONFIG_AURA_SERIAL_SD_UPLOAD` | *(unset)* | `=y` |
| `CONFIG_AURA_SPEECH_WEBSOCKET_STREAM` | *(unset)* | *(unset)* |
| `CONFIG_AURA_BACKEND_URL` | *(unset — inherited from sdkconfig.defaults)* | `"https://recognize-signlanguage-ver2-cloned.onrender.com/v1/chat/turn"` |
| `CONFIG_AURA_SPEECH_URL` | *(unset — inherited)* | `"https://recognize-signlanguage-ver2-cloned.onrender.com/v1/speech/interpret"` |

### 3.3 Conditional Compilation Map

**`app_main.cpp` — `#include` directives (conditional):**

```cpp
#if CONFIG_AURA_PROFILE_GESTURE_BLE
    #include "services_ble_gatt.h"    // GATT server + notifications
    #include "services_ble_mode.h"   // BLE mode manager
#else  // ASSISTIVE_CORE
    #include "services_utterance.h"  // Word composition + endpoint detection
    #include "services_wifi.h"       // STA + provisioning portal
    #include "services_chat.h"       // HTTP NDJSON cloud chat
    #include "services_speech.h"    // PCM recording + cloud speech recognition
    #include "services_ota.h"        // OTA update confirmation
    #include "services_debug_console.h"  // Serial commands (SD upload)
#endif
```

**`app_main.cpp` — service start calls (conditional):**

```cpp
// Both profiles:
imu_service_start(...)
flex_uart_service_start(...)    // creates flex_uart_tx + flex_uart_rx
calibration_service_start(...)
lcd_service_start(...)
audio_service_start(...)
rtc_service_start(...)
battery_service_start(...)
ai_service_start(...)       // chat_mode differs below

#if !CONFIG_AURA_SERIAL_CHAT_TEST
    // Both profiles, except serial test mode:
    // All of the above is already guarded
#endif

#if CONFIG_AURA_PROFILE_GESTURE_BLE
    ble_gatt_service_start(...)
    ble_mode_set_force_reinit(true)
    ai_cfg.chat_mode = false   // Immediate audio playback of predicted sign
#else  // ASSISTIVE_CORE
    wifi_service_start(...)    // STA + provisioning AP
    utterance_service_start(...)
    chat_service_start(...)
    speech_service_start(...)
    ota_service_confirm_running_image()
    debug_console_service_start()   // When SERIAL_SD_UPLOAD or SERIAL_CHAT_TEST
    ai_cfg.chat_mode = true        // Route predictions → utterance → chat
#endif
```

**`services_lcd.c` — screen creation (conditional):**

```cpp
#if CONFIG_AURA_PROFILE_GESTURE_BLE
    log_app_create(...)       // Flex sensor + IMU live readout
    ble_app_create(...)       // BLE connection manager
    air_mouse_app_create(...) // Air mouse cursor control
    resource_app_create(...)   // SD card / dataset collector
#else
    ai_app_create(...)        // Conversation chat UI
#endif
```

**`services_imu.cpp` — IMU broadcast (conditional):**

```cpp
#if CONFIG_AURA_PROFILE_GESTURE_BLE
    ble_gatt_service_update_imu(...)   // Notify BLE central
    ble_hid_mouse_update_from_gyro(...) // Air mouse cursor
#endif
```

**`services_ai.cpp` — prediction routing:**

```cpp
if (!s_chat_mode && prediction.reason == AI_RESULT_VALID) {
    audio_service_play_index(predicted_label);  // gesture_ble: immediate sign audio
}
// In assistive_core: predictions flow to utterance_service via s_prediction_queue
```

### 3.4 Component Size Comparison

| Component | `gesture_ble` | `assistive_core` | Δ (saving) |
|---|---|---|---|
| Bluetooth stack (`bt/`, `esp_wifi_gcate.c`, `esp_hid_gap.c`) | Included | **Excluded** | ~250 KB |
| BLE GATT/HID services | Included | **Excluded** | ~50 KB |
| Wi-Fi + TCP/IP + TLS stacks | Excluded | Included | ~200 KB |
| HTTP client + WebSocket | Excluded | Included | ~80 KB |
| Cloud chat + speech integration | Excluded | Included | ~100 KB |
| SD card animation service | Excluded | Included | ~20 KB |
| **Estimated flash delta** | *(baseline)* | **~500 KB smaller** | |

> **Note:** The `gesture_ble` profile disables `CONFIG_BT_ENABLED` in its sdkconfig, which tells ESP-IDF to skip the entire `bt/` component. The `assistive_core` profile omits `CONFIG_BT_ENABLED` (it's not explicitly set, so it defaults to `n`). The Wi-Fi stack (`esp_wifi`, `lwip`, `esp-tls`) is always compiled in by the ESP-IDF framework; the `assistive_core` profile activates it via its own service tasks while `gesture_ble` never calls `esp_wifi_init()`.

### 3.5 Feature Matrix

| Feature | `gesture_ble` | `assistive_core` |
|---|---|---|
| TinyML sign language inference | ✅ | ✅ |
| I2S microphone recording | ✅ | ✅ |
| Flash-resident PCM audio playback | ✅ | ✅ |
| Flex sensor + IMU calibration | ✅ | ✅ |
| Real-time flex/IMU LCD log | ✅ | ❌ |
| BLE GATT notifications | ✅ | ❌ |
| BLE HID Air Mouse | ✅ | ❌ |
| Wi-Fi STA + provisioning portal | ❌ | ✅ |
| Cloud AI Chat (NDJSON HTTP) | ❌ | ✅ |
| Cloud speech recognition | ❌ | ✅ |
| Utterance composition + endpointing | ❌ | ✅ |
| SD card animation playback | ❌ | ✅ |
| OTA update support | ❌ | ✅ |
| Serial debug console (SD upload) | ❌ | ✅ |
| Serial chat test mode | ❌ | Optional flag |

---

## 4. Memory Architecture

### 4.1 Flash Partition Table

The project uses the standard ESP-IDF `partition-table.csv`. The default layout for an 8 MB (or 16 MB) flash ESP32-S3 board is:

```csv
# Name,     Type, SubType, Offset,  Size,     Flags
nvs,        data, nvs,     0x9000,  0x6000,  # 24 KB NVS (Wi-Fi credentials, calibration)
otadata,    data, ota,     0xf000,  0x2000,  # 8 KB OTA data
app0,      app,  ota_0,   0x10000, 0x380000,# 3.5 MB OTA slot 0
app1,      app,  ota_1,   0x390000,0x380000,# 3.5 MB OTA slot 1
spiffs,    data, spiffs,  0x710000,0xF0000, # 960 KB SPIFFS (SD card image fallback)
```

> **Actual sizes** depend on the board's flash chip. The LilyGO ESP32-S3 AMOLED typically ships with 16 MB flash, so the SPIFFS partition can be extended to `0x300000` (3 MB). OTA slots are sized to fit the larger of the two profile binaries plus a safety margin. The `gesture_ble` binary (smaller) and `assistive_core` binary (larger with Wi-Fi/TLS) share the same slot size; the build system selects the size large enough for both.

**Partition usage by subsystem:**

| Partition | Usage |
|---|---|
| `nvs` | Wi-Fi SSID/password (`aura_wifi` namespace), gyro offsets (`imu_cal`), flex calibration (`flex_calib`), audio volume (`audio`), device HMAC secret (`aura_auth`) |
| `otadata` | Which OTA slot is active; updated by `ota_service_confirm_running_image()` after each OTA boot |
| `app0` / `app1` | Firmware binaries; the `aura_model_qat.tflite` model is embedded in the `.bin` via `EMBED_FILES` in CMakeLists.txt |
| `spiffs` | Fallback asset directory if SD card is absent; populated at manufacturing or via serial upload |

### 4.2 Internal SRAM Allocation

ESP32-S3 has 512 KB of internal SRAM split into:

| Region | Size | Allocation |
|---|---|---|
| **IRAM** | ~128 KB | ISR handlers, Wi-Fi BaseMac, critical driver code (`MALLOC_CAP_INTERNAL` + `MALLOC_CAP_EXEC`) |
| **DRAM** | ~384 KB | FreeRTOS heap, task stacks, .bss, .data, DMA-capable buffers |

**Key internal-SRAM allocations:**

| Buffer | Bytes | Cap Flags | Owner |
|---|---|---|---|
| LVGL draw buffer 1 | 30 912 (RGB565) | `MALLOC_CAP_DMA` | `services_lcd.c` |
| LVGL draw buffer 2 | 30 912 (RGB565) | `MALLOC_CAP_DMA` | `services_lcd.c` |
| I²S DMA RX descriptor | (driver-managed) | `MALLOC_CAP_DMA` | `drivers_es8311.cpp` |
| I²S DMA TX descriptor | (driver-managed) | `MALLOC_CAP_DMA` | `drivers_es8311.cpp` |

The LVGL buffers are allocated with `MALLOC_CAP_DMA` explicitly to ensure they reside in internal SRAM, which is the only memory region accessible by the SPI2 DMA controller. This is why the buffer height is reduced to `LCD_V_RES / 8 = 56 rows` — a full-screen buffer (368 × 448 × 2 = 329 728 bytes) would exceed the largest contiguous DMA-capable block.

### 4.3 External PSRAM Allocation

The ESP32-S3 on the LilyGO board exposes 8 MB of PSRAM (via SPI at ~80 MHz). All PSRAM allocations use `MALLOC_CAP_SPIRAM`.

| Buffer | Bytes | Notes |
|---|---|---|
| TFLite tensor arena | **4 096 000** (4 MB, `prefer_psram=true`) | Single contiguous block for TFLite Micro interpreter. Allocation falls back to `MALLOC_CAP_INTERNAL` if PSRAM is absent. |
| Speech PCM recording | Up to 20 000 (10 s × 16 kHz × 1 channel × 2 bytes/sample) | `heap_caps_malloc(max_pcm_bytes, MALLOC_CAP_SPIRAM \| MALLOC_CAP_8BIT)` |
| Speech HTTP response context | 8 192 | `heap_caps_calloc(1, sizeof(SpeechHttpContext), MALLOC_CAP_SPIRAM \| MALLOC_CAP_8BIT)` |
| Chat `StreamContext` | ~1 800 | `heap_caps_calloc(1, sizeof(StreamContext), MALLOC_CAP_SPIRAM \| MALLOC_CAP_8BIT)` |
| Speech `SpeechStreamContext` | ~1 000 | `heap_caps_calloc(1, sizeof(SpeechStreamContext), MALLOC_CAP_SPIRAM \| MALLOC_CAP_8BIT)` |
| WebSocket TX buffer | 4 096 | Set via `esp_websocket_client_config_t.buffer_size` |

**PSRAM allocation strategy rationale:**
- The TFLite tensor arena must be contiguous and is the largest single allocation; PSRAM is preferred.
- Audio capture and network response buffers are allocated from PSRAM because they are large, long-lived, and not accessed by DMA.
- `MALLOC_CAP_8BIT` is always OR'd in so the allocation succeeds regardless of whether the heap is internal or PSRAM.

### 4.4 prepare_data Sliding Window Memory

```c
// In prepare_data.c (module-static — lives in .bss / heap)
static float s_window[PREPARE_DATA_FRAME_COUNT][PREPARE_DATA_FEATURE_COUNT] = {};
#define PREPARE_DATA_FRAME_COUNT 50   // 50 time steps
#define PREPARE_DATA_FEATURE_COUNT 11 // ax,ay,az,gx,gy,gz + 5 flex values
// Window bytes = 50 × 11 × 4 = 2 200 bytes (internal .bss)
```

The window is **not** on the heap — it is a module-static `float` array in `.bss`. It is protected by `portMUX_TYPE s_prepare_mux` spinlock during read/write.

**Feature layout per frame:**
```
index  0: ax    (accelerometer X, ×10 scale, ±160 range)
index  1: ay    (accelerometer Y)
index  2: az    (accelerometer Z)
index  3: gx    (gyroscope X, °/s, ±1024 range)
index  4: gy    (gyroscope Y)
index  5: gz    (gyroscope Z)
index  6: flex[0] (index finger, 0–100 % normalised)
index  7: flex[1] (middle finger)
index  8: flex[2] (ring finger)
index  9: flex[3] (little finger)
index 10: flex[4] (thumb)
```

**Window step:** `PREPARE_DATA_WINDOW_STEP = 10`. After each successful inference that calls `prepare_data_get_window()`, the counter `s_samples_since_window` is reset to 0, so the next inference only proceeds once at least 10 new samples have arrived. This prevents the AI service from hogging CPU with back-to-back 20 ms inferences when sensor data arrives at 33 ms intervals.

---

## 5. Audio Pipeline Subsystem

### 5.1 Signal Flow

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                           RECORDING PATH                                     │
│                                                                          │
│  Electret capsule (single-ended)                                          │
│         │                                                                 │
│         ▼                                                                 │
│  ES8311 ADC (16-bit mono, configured via I²C at 0x18)                  │
│         │                                                                 │
│         ▼                                                                 │
│  I²S bus (Philips, 16 kHz, 16-bit, stereo slot, MCLK=6.144 MHz)         │
│  ═══════════════════════════════════════════════════════════════════════   │
│  Left slot:  (silence — ES8311 DAC not used for recording)                │
│  Right slot: (microphone data — used by speech service)                   │
│         │                                                                 │
│         ▼                                                                 │
│  I²S DMA RX circular buffer (driver-managed)                              │
│         │                                                                 │
│         ▼                                                                 │
│  audio_codec_driver_read_pcm()  ← called by speech_service               │
│         │                                                                 │
│         ▼                                                                 │
│  Stereo-to-mono extraction: max(|L|, |R|) per sample                    │
│  (speech_service captures stereo, extracts louder channel per frame)        │
│         │                                                                 │
│         ▼                                                                 │
│  PCM ring buffer (heap_caps_malloc, PSRAM, up to 10 s = 20 000 bytes)    │
│         │                                                                 │
│         ├──────────────────────────────────────►  HTTPS batch upload       │
│         │                                           (upload_audio)          │
│         ▼                                                                 │
│  WebSocket streaming (CONFIG_AURA_SPEECH_WEBSOCKET_STREAM)                 │
│  2 048-byte chunks → aura_speech_tx task → esp_websocket_client_send_bin │
└─────────────────────────────────────────────────────────────────────────────┘

┌─────────────────────────────────────────────────────────────────────────────┐
│                           PLAYBACK PATH                                     │
│                                                                          │
│  Flash asset (0_Free.pcm … 9_Good_bye.pcm)                               │
│  ═══════════════════════════════════════════════════════════════════════   │
│  Embedded via ESP-IDF: _binary_<name>_pcm_start / _binary_<name>_pcm_end │
│         │                                                                 │
│         ▼                                                                 │
│  audio_codec_driver_preload_pcm()                                          │
│  I²S TX DMA → i2s_channel_preload_data() → DMA auto-feeds ES8311 DAC     │
│         │                                                                 │
│         ▼                                                                 │
│  ES8311 DAC → I²S DIN (stereo, both slots carry same mono)               │
│         │                                                                 │
│         ▼                                                                 │
│  Headphone jack / speaker                                                  │
└─────────────────────────────────────────────────────────────────────────────┘
```

### 5.2 Recording Buffer Sizing

| Parameter | Value |
|---|---|
| Sample rate | 16 000 Hz |
| Bit depth | 16-bit signed PCM |
| Channels | Stereo on I²S bus (2 × 16-bit = 4 bytes per sample pair) |
| Max recording duration | 10 s |
| Buffer size | 10 000 × 2 = **20 000 bytes** |
| Allocation | `MALLOC_CAP_SPIRAM \| MALLOC_CAP_8BIT` |

`audio_service_stop()` is called before speech recording begins, stopping the idle audio task from triggering I²S DMA transfers. The ES8311 continues clocking; the speech service reads directly from the I²S DMA RX buffer via `audio_codec_driver_read_pcm()`.

### 5.3 Flash PCM Assets

Ten pre-recorded sign-language vocabulary audio files are compiled into the firmware image as binary blobs:

| Index | Asset Name | Content |
|---|---|---|
| 0 | `0_Free.pcm` | Silence / reset gesture |
| 1 | `1_Hold.pcm` | "Hold" |
| 2 | `2_Happy.pcm` | "Happy" |
| 3 | `3_Hello.pcm` | "Hello" |
| 4 | `4_I.pcm` | "I" |
| 5 | `5_Meet.pcm` | "Meet" |
| 6 | `6_Name.pcm` | "Name" |
| 7 | `7_You.pcm` | "You" |
| 8 | `8_Thank_you.pcm` | "Thank you" |
| 9 | `9_Good_bye.pcm` | "Good bye" |

Playback is triggered by `ai_service_task` (in `gesture_ble` mode) or by `aura_chat` (in `assistive_core` direct-communication mode) via `audio_service_play_index()`.

### 5.4 WebSocket Speech Streaming

When `CONFIG_AURA_SPEECH_WEBSOCKET_STREAM=y`, the speech service opens a persistent WebSocket to the backend (`wss://<host>/v1/speech/stream`) and streams PCM in real-time as recording proceeds:

- TX task (`aura_speech_tx`) runs independently of recording loop.
- Each TX chunk is ≤2 048 bytes to avoid TCP send-window exhaustion on weak Wi-Fi.
- Recording loop calls `stream_publish_audio(context, pcm_bytes, false)` as each chunk is captured.
- When recording stops: sends `{"type":"end"}` JSON over WebSocket text frame.
- Server responds with `{type:"ready"}` → `{type:"partial"}` → `{type:"result"}` / `{type:"error"}`.

If WebSocket connection fails, `stream_open()` returns `nullptr` and the service falls back to batch HTTPS upload (`upload_audio()`).

---

## 6. Display & LVGL Integration

### 6.1 QSPI Controller and Double Buffering

```
┌────────────────────────────────────────────────────────────────────────────┐
│                          LVGL Double-Buffering                              │
│                                                                           │
│  ┌─────────────────────┐      ┌─────────────────────┐                    │
│  │  Draw buffer 1       │      │  Draw buffer 2       │                    │
│  │  368 × 56 × 3 bytes  │      │  368 × 56 × 3 bytes  │                    │
│  │  = 41 216 bytes       │      │  = 41 216 bytes       │                    │
│  │  MALLOC_CAP_DMA       │      │  MALLOC_CAP_DMA       │                    │
│  └──────────┬───────────┘      └──────────┬───────────┘                    │
│             │                                │                               │
│             ▼                                ▼                               │
│  ┌──────────────────────────────────────────────────────────────┐          │
│  │  lv_disp_draw_buf_t (circular, ping-pong managed by LVGL)   │          │
│  └────────────────────────────┬───────────────────────────────┘          │
│                               │                                            │
│                               ▼                                            │
│  ┌──────────────────────────────────────────────────────────────┐          │
│  │  example_lvgl_flush_cb() — called when one buffer is ready   │          │
│  │  1. Passes color_map directly to esp_lcd_panel_draw_bitmap() │          │
│  │     (the BGR→RGB branch in the source is guarded by          │          │
│  │     `#if LCD_BIT_PER_PIXEL == 24` and does not execute)      │          │
│  │  2. esp_lcd_panel_draw_bitmap(panel, x1,y1,x2+1,y2+1, data) │          │
│  │     → SPI2 QSPI transaction (40 MHz, 4-bit)                   │          │
│  └──────────────────────────────────────────────────────────────┘          │
│                               │                                            │
│                               ▼                                            │
│  ┌──────────────────────────────────────────────────────────────┐          │
│  │  SH8601 display RAM (368 × 448 × 3 = 494 592 bytes)          │          │
│  │  Updated incrementally — only the dirty region is rewritten   │          │
│  └──────────────────────────────────────────────────────────────┘          │
└────────────────────────────────────────────────────────────────────────────┘
```

**Flush granularity decision:** The buffer height of 56 rows (1/8 of the screen) was chosen because:
- A full-screen buffer (448 rows) would require 329 728 bytes of `MALLOC_CAP_DMA` SRAM — more than the ESP32-S3's largest available contiguous DMA block.
- 56 rows × 368 × 2 = 41 216 bytes per buffer × 2 = 82 432 bytes total, leaving ~280 KB of internal SRAM for the I²S DMA descriptors, Wi-Fi driver buffers, and OS.

### 6.2 LVGL Event Loop

The `LVGL` task runs at priority 2 on Core 0 and is the **only** task that calls `lv_*` functions directly. All other tasks interact with LVGL by posting `ChatUiEvent` structs to `s_chat_ui_queue` (24-item queue). The LVGL task drains this queue in its main loop:

```cpp
// services_lcd.c — example_lvgl_port_task()
while (1) {
    if (example_lvgl_lock(-1)) {           // Take lvgl_mux mutex (portMAX_DELAY)
        ChatUiEvent event = {};
        while (xQueueReceive(s_chat_ui_queue, &event, 0) == pdTRUE) {
            ai_app_handle_chat_event(&event);  // Route to profile-specific handler
        }
        task_delay_ms = lv_timer_handler();      // Drive LVGL timers + redraw
        example_lvgl_unlock();
    }
    vTaskDelay(pdMS_TO_TICKS(task_delay_ms));
}
```

### 6.3 Display Rotation

The display is physically mounted upside-down on the LilyGO ESP32-S3 AMOLED board. The rotation is applied via the SH8601 panel driver's `drv_update_cb`:

```cpp
static void example_lvgl_update_cb(lv_disp_drv_t *drv) {
    esp_lcd_panel_handle_t panel_handle = (esp_lcd_panel_handle_t)drv->user_data;
    esp_lcd_panel_swap_xy(panel_handle, false);   // Do not swap X↔Y
    esp_lcd_panel_mirror(panel_handle, true, true); // Mirror both axes → 180° rotation
}
```

This is called by LVGL whenever the display driver is updated (not on every flush). The SH8601 driver rejects `swap_xy()` (`ESP_ERR_NOT_SUPPORTED`) but accepts `mirror()` on both axes.

### 6.4 Touch Input and Swipe Gestures

Touch data is read from the FT5x06 via the `esp_lcd_touch_ft5x06` component on I2C_NUM_0:

```cpp
// services_lcd.c — example_lvgl_touch_cb()
esp_lcd_touch_read_data(tp_handle);
esp_lcd_touch_get_data(tp_handle, &tp_point, &tp_cnt, 1);
// tp_point.x / tp_point.y → lvgl touch coordinates
```

**Swipe-to-close gesture:** If the user swipes up from within 80 px of the bottom edge (y ≥ 368), the active app screen is dismissed:
- In `gesture_ble`: `log_app_request_close()`, `ble_app_request_close()`, `air_mouse_app_request_close()`, `resource_app_request_close()`
- In `assistive_core`: `ai_app_request_close()`, `setting_app_request_close()`

The `setting_app_request_close()` is always included since `setting_app` is active in both profiles.

### 6.5 Screen Stack

| Screen Object | Profile | Purpose |
|---|---|---|
| `s_home_screen` | both | Main menu with app-launch buttons |
| `s_setting_screen` | both | Settings UI (Wi-Fi credentials, calibration trigger) |
| `s_ai_screen` | `assistive_core` | Chat conversation UI (signs → text → LLM → TTS → signs) |
| `s_log_screen` | `gesture_ble` | Live flex sensor + IMU data display |
| `s_ble_screen` | `gesture_ble` | BLE connection manager UI |
| `s_air_mouse_screen` | `gesture_ble` | Air mouse cursor control UI |
| `s_resource_screen` | `gesture_ble` | SD card / dataset collector UI |

All screens are pre-created as LVGL objects during `lcd_service_start()` (before `lv_scr_load()`) to avoid heap fragmentation during rendering. The `lv_scr_load()` call at the end of initialization switches to `s_home_screen`.

---

## 7. Sensor Data Fusion Pipeline

```
ESP32-C6 UART1 (500kbaud)          ESP32-S3 (main)
    │                                  │
    │  {AA 55 01 CRC8 AA}             │
    │◄─────────────────────────────────┤  request (33 ms)
    │                                  │
    │  {flex[5], CRC16, FF FF}         │
    │──────────────────────────────────►│  response
    │                                  │
    │                          ┌───────┴────────┐
    │                          │ flex_uart_rx   │
    │                          │ (part of       │
    │                          │ flex_uart_     │
    │                          │ service)       │
    │                          │ 1. CRC-16 check │
    │                          │ 2. Kalman (×5)  │
    │                          │ 3. normalize    │
    │                          │ 4. NVS min/max   │
    │                          └───────┬────────┘
    │                                  │ raw float[5]
    │                                  ▼
    │                          ┌───────────────┐
    │                          │ prepare_data  │
    │                          │ push_sample() │
    │                          │ ring window   │
    │                          │ 50×11 float   │
    │                          │ portMUX spin  │
    │                          └───────┬───────┘
    │                                  │
    │  ┌───────────┐  ┌────────────────┴──────┐
    │  │ imu_      │  │ imu_service_task      │
    │  │ driver_    │◄─┤ QMI8658 I²C (0x6B)  │
    │  │ read()     │  │ 33 ms poll interval  │
    │  └─────┬─────┘  │ 6-DOF Kalman         │
    │        │        │ Gyro offset subtract  │
    │        │        │ YPR complementary     │
    │        │        │ filter (α=0.02)       │
    │        │        └────────┬─────────────┘
    │        │                 │
    │        │                 ▼
    │        │        ┌──────────────────┐
    │        │        │  prepare_data     │
    │        │        │  push_sample()     │
    │        │        │  (ax,ay,az,gx,    │
    │        │        │   gy,gz,flex[5]) │
    │        │        └────────┬──────────┘
    │        │                 │
    │        │                 ▼
    │        │        ┌──────────────────┐
    │        │        │ ai_service_task   │
    │        │        │ 50×11 window     │
    │        │        │ TFLite Micro     │
    │        │        │ Invoke every 20ms │
    │        │        │ confidence>0.98  │
    │        │        └────────┬──────────┘
    │        │                 │
    │        │    ┌────────────┴────────────┐
    │        │    │                         │
    │        │    ▼                         ▼
    │        │  gesture_ble              assistive_core
    │        │  audio_service_           utterance_service
    │        │  play_index()            s_prediction_queue
    │        │  (immediate PCM)         word composition
    │        │                          endpoint detection
    │        │                              │
    │        │                              ▼
    │        │                          aura_chat
    │        │                          HTTP NDJSON
    │        │                          → backend LLM
    │        │                              │
    │        │                              ▼
    │        │                          aura_speech
    │        │                          TTS text → animation
```

---

## 8. Build System

### 8.1 Profile Build Commands

```powershell
# Build + flash + monitor gesture_ble
.\build_profile.ps1 gesture_ble -Flash -Monitor -Port COM9

# Build + flash + monitor assistive_core
.\build_profile.ps1 assistive_core -Flash -Monitor -Port COM9

# Fresh rebuild
.\build_profile.ps1 <profile> -Fresh
```

The `-Fresh` flag deletes the entire build directory (`build-gesture-ble` or `build-assistive-core`) before invoking `idf.py build`, forcing a full rebuild.

### 8.2 CMake Variables Injected at Build Time

```bash
idf.py -B build-gesture-ble \
       -DAURA_FIRMWARE_PROFILE=gesture_ble \
       -DSDKCONFIG=build-gesture-ble/sdkconfig \
       -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.profile.gesture_ble" \
       build
```

The `AURA_FIRMWARE_PROFILE` CMake variable is not used in C code — profile selection is entirely Kconfig-driven. The CMake variable is a build-system convenience so `build_profile.ps1` can pass the correct profile name to the ESP-IDF toolchain.

---

*Last updated from source: `app_main.cpp`, `services_lcd.c` (LVGL task), `services_imu.cpp`, `services_calibration.cpp`, `services_flexsensor.cpp`, `services_audio.cpp`, `services_battery.cpp`, `services_rtc.cpp`, `services_ai.cpp`, `services_wifi.cpp`, `services_chat.cpp`, `services_speech.cpp`, `services_utterance.cpp`, `services_debug_console.cpp`, `services/ai_model/prepare_data.c`, `services/ai_model/prepare_data.h`, `services/chat_types.h`, `Kconfig.projbuild`, `sdkconfig.profile.gesture_ble`, `sdkconfig.profile.assistive_core`, `build_profile.ps1`.*
