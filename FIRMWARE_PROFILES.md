# AURA ESP32-S3 firmware profiles

The repository produces two separate firmware images from one shared source
tree. This avoids copying sensor, model, display, and driver fixes between two
folders while ensuring that unrelated services are not linked into each image.

## 1. Gesture + BLE

Profile name: `gesture_ble`

Included:

- ESP32-C3/C6 flex-sensor UART at 500000 baud.
- QMI8658 IMU sampling.
- Calibration and NVS ranges.
- Local TinyML gesture inference.
- Offline per-gesture PCM speech.
- BLE GATT sensor output.
- BLE HID and Air Mouse.
- Sensor log, resource, BLE, Air Mouse, settings, RTC, and battery UI.

Excluded at compile time:

- Wi-Fi and captive portal.
- Gesture-to-AI Chat.
- Microphone-to-backend interpretation.
- Speech-to-sign animation.
- Cloud HTTP/TLS conversation workers.
- Conversation UI and development chat console.

This is the appropriate image for extending and testing the gesture vocabulary
while preserving the older BLE/HID capabilities.

## 2. Assistive core

Profile name: `assistive_core`

Included:

- ESP32-C3/C6 flex-sensor UART and IMU.
- Calibration and local TinyML inference.
- Offline sign-to-speech output.
- AI Chat over authenticated HTTPS.
- Microphone speech interpretation.
- WebSocket PCM streaming during microphone capture, with HTTPS batch fallback.
- Text and SD-backed sign animation output.
- Wi-Fi provisioning, settings, OTA confirmation, RTC, and battery services.

Prototype cloud endpoints are compiled into this profile, so AI Chat and
speech interpretation reconnect to the Render backend after reboot without
requiring the development serial console.

Excluded at compile time:

- Bluetooth controller and host stack.
- BLE GATT.
- BLE HID and Air Mouse.
- BLE, Air Mouse, sensor-log, and resource applications.

This is the normal accessibility-product image. Bluetooth is not required for
the flex controller because the controller-to-S3 transport is wired UART.

## Build commands

Open PowerShell and load ESP-IDF first:

```powershell
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass
& 'C:\Espressif\frameworks\esp-idf-v5.2\export.ps1'
cd D:\BKI26\Recognize-signlanguage-ver2\esp32s3_amoled
```

Build Gesture + BLE:

```powershell
.\build_profile.ps1 gesture_ble
```

Build assistive core:

```powershell
.\build_profile.ps1 assistive_core
```

The independent firmware binaries are generated at:

- `build-gesture-ble/esp32s3_amoled.bin`
- `build-assistive-core/esp32s3_amoled.bin`

Build and flash a profile to COM9:

```powershell
.\build_profile.ps1 gesture_ble -Flash -Port COM9
.\build_profile.ps1 assistive_core -Flash -Port COM9
```

Add `-Monitor` to open the serial monitor after flashing. Use `-Fresh` after
changing profile defaults or when a build cache must be regenerated:

```powershell
.\build_profile.ps1 assistive_core -Fresh -Flash -Monitor -Port COM9
```

The `-Fresh` option removes only the selected profile's validated build folder.
It never deletes source files or the other profile's output.

## Verified build results

Both profiles were clean-built with ESP-IDF 5.2 on August 26, 2026.

| Profile | Firmware binary | OTA app-slot free | Static D/IRAM | Static IRAM |
|---|---:|---:|---:|---:|
| `gesture_ble` | 1,933,296 bytes | 1,081,360 bytes (36%) | 146,407 / 345,856 bytes | 16,383 / 16,384 bytes |
| `assistive_core` | 2,295,056 bytes | 719,600 bytes (24%) | 165,959 / 345,856 bytes | 16,383 / 16,384 bytes |

The firmware files fit their current approximately 2.9 MB OTA application
slots. The gesture image is smaller because the Wi-Fi, TLS, chat, speech
upload, and animation services are not linked. The assistive image omits the
Bluetooth controller, BLE host, HID, Air Mouse, and their screens.

The live-speech WebSocket transport adds 21,808 bytes of assistive firmware
flash and 72 bytes of static D/IRAM compared with the previous batch-only
assistive build. Its recording buffer and roughly 9 KB response/session context
are allocated temporarily in PSRAM only while Listen is active. The gesture/BLE
binary remains byte-for-byte the same size because the streaming service is not
linked into that profile.

Static IRAM is effectively full in both builds: only one byte remains in the
linker's fixed IRAM segment. Expanding the gesture vocabulary mainly grows the
model in flash and its tensors in RAM/PSRAM, so adding labels does not
necessarily consume this IRAM segment. Nevertheless, any future driver,
interrupt, networking, or compiler change that places more executable code in
IRAM must be checked with `idf.py size` and may require moving eligible code
back to flash.

## Important configuration rule

Do not build both products using the shared tracked `sdkconfig`. Each profile
uses a private generated sdkconfig inside its own build directory, so profile
selection, Bluetooth configuration, and serial-test state cannot leak from one
image into the other.
