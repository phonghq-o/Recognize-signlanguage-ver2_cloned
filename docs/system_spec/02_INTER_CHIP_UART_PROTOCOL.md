# Inter-Chip UART Protocol Specification

> **Scope.** This document defines the serial protocol between the ESP32-C6 (sensor preprocessing / ADC) and the ESP32-S3 AMOLED (main processor) over UART1 at 500 000 baud. The protocol carries flex sensor readings and IMU data (the IMU is physically on the ESP32-S3 side — the ESP32-C6's role is purely ADC acquisition and framing).

---

## 1. Physical Layer

| Parameter | Value |
|---|---|
| UART port | UART1 (both sides) |
| Baud rate | **500 000** bits/s |
| Data bits | **8** |
| Stop bits | **1** |
| Parity | **None** |
| Flow control | **None** (no RTS/CTS) |
| Voltage | 3.3 V TTL (all ESP32 GPIOs) |

**Byte timing at 500 000 baud:**
- 1 start bit + 8 data bits + 1 stop bit = **10 bits per byte**
- Byte duration: 10 / 500 000 = **20 µs**
- One complete 16-byte frame: **320 µs**

**Baud-rate accuracy (ESP32-S3, 80 MHz APB clock):**
- Divider = 80 000 000 / (500 000 × 4) = 40
- Actual rate = 80 000 000 / (40 × 4) = 500 000 exactly
- Error = 0.0 % — the APB clock divides evenly into 500 000 at 80 MHz

---

## 2. Communication Roles

| Direction | Master | Slave |
|---|---|---|
| Request → | ESP32-S3 | ESP32-C6 |
| Response ← | ESP32-S3 | ESP32-C6 |

The ESP32-S3 is the bus master. It initiates every transaction by sending a **request frame**. The ESP32-C6 responds with a **response frame** only after receiving the matching request. This is a synchronous request–response protocol; the ESP32-C6 never transmits unsolicited data.

---

## 3. Byte-Level Packet Framing

### 3.1 Request Frame (ESP32-S3 → ESP32-C6)

The ESP32-S3 transmits a constant 5-byte request pattern at 33 ms intervals to trigger an ADC conversion and frame transmission:

```
Offset  Size  Field         Value / Description
─────────────────────────────────────────────────
 0      1    FRAME_START_0  0xAA  (Preamble byte 0)
 1      1    FRAME_START_1  0x55  (Preamble byte 1)
 2      1    COMMAND        0x01  (REQ_CMD_READ_ADC)
 3      1    FRAME_END_0    0x55  (Fixed delimiter / sanity byte 0)
 4      1    FRAME_END_1    0xAA  (Fixed delimiter / sanity byte 1)
```

Total: **5 bytes** (`const uint8_t req_frame[5] = {0xAA, 0x55, 0x01, 0x55, 0xAA}`)

> **Note on framing:** Both the ESP32-S3 transmitter (`services_flexsensor.cpp:500`) and the ESP32-C6 receiver (`main.c:82`) use the fixed pattern `{0xAA, 0x55, 0x01, 0x55, 0xAA}`. There is no runtime dynamic CRC-8 computed for the request frame in the deployed firmware.

### 3.2 Response Frame (ESP32-C6 → ESP32-S3)

The ESP32-C6 responds with a 16-byte frame containing preamble bytes `{0x00, 0x00}`, five 12-bit ADC readings (10 bytes), CRC-16-CCITT (2 bytes), and terminator bytes `{0xFF, 0xFF}` (2 bytes).

```
Offset  Size  Field         Description
─────────────────────────────────────────────────────────────────
 0      1    PREAMBLE[0]   0x00  (Start byte 0)
 1      1    PREAMBLE[1]   0x00  (Start byte 1)
 2      2    FLEX_RAW[0]   Little-endian uint16_t: ADC1_CH1 (Index finger)
 4      2    FLEX_RAW[1]   Little-endian uint16_t: ADC1_CH2 (Middle finger)
 6      2    FLEX_RAW[2]   Little-endian uint16_t: ADC1_CH3 (Ring finger)
 8      2    FLEX_RAW[3]   Little-endian uint16_t: ADC1_CH4 (Little finger)
10      2    FLEX_RAW[4]   Little-endian uint16_t: ADC1_CH5 (Thumb)
12      2    CRC16         CRC-16-CCITT over payload bytes 2–11 (little-endian: low byte @ 12, high byte @ 13)
14      1    TERMINATOR[0] 0xFF  (End byte 0)
15      1    TERMINATOR[1] 0xFF  (End byte 1)
```

Total: **16 bytes**

> **Payload size:** 10 bytes (5 × uint16_t). The CRC-16-CCITT is computed strictly over these 10 payload bytes (`payload[0..9]`). The preamble `{0x00, 0x00}` and terminator `{0xFF, 0xFF}` are excluded from the CRC calculation.

### 3.3 Implied IMU Data

The IMU (QMI8658) is physically attached to the ESP32-S3 I²C bus (GPIO15/GPIO14 at 0x6B). The IMU is **not** included in the UART frame — the ESP32-S3 samples it independently on the same 33 ms poll interval as the flex UART service. The `prepare_data.c` service merges both sources into a unified 11-feature sliding window.

---

## 4. Exact C Struct Representation

### 4.1 Request Frame

```c
/// Request frame: ESP32-S3 → ESP32-C6
/// Sent at 33 ms intervals to trigger ADC read.
struct __attribute__((packed)) FlexRequestFrame {
    uint8_t start[2];      // {0xAA, 0x55}
    uint8_t command;       // 0x01 = REQ_CMD_READ_ADC
    uint8_t end[2];         // {0x55, 0xAA}
};
// sizeof(FlexRequestFrame) == 5
```

### 4.2 Response Frame

```c
/// Response frame: ESP32-C6 → ESP32-S3
/// Returned after each valid request; contains five raw ADC readings.
struct __attribute__((packed)) FlexResponseFrame {
    uint8_t  preamble[2];   // {0x00, 0x00}
    uint16_t flex_raw[5];   // ADC1_CH1..5, little-endian, 0–4095
    uint16_t crc16;         // CRC-16-CCITT of flex_raw[0..4], little-endian on wire
    uint8_t  terminator[2]; // {0xFF, 0xFF}
};
// sizeof(FlexResponseFrame) == 16 (2 + 10 + 2 + 2)
```

> **CRC-16 byte order on wire:** The `crc16_ccitt()` function returns a `uint16_t` in host order. The `build_response_frame()` function in `esp32c6_preprocessing/main/main.c` serialises it as:
> ```c
> frame[0] = 0x00;
> frame[1] = 0x00;
> memcpy(&frame[2], payload, sizeof(payload)); // 10 bytes: index 2..11
> frame[2 + sizeof(payload)]     = (uint8_t)(crc & 0xFF);       // index 12: low byte
> frame[3 + sizeof(payload)]     = (uint8_t)((crc >> 8) & 0xFF); // index 13: high byte
> frame[4 + sizeof(payload)]     = 0xFF;                         // index 14
> frame[5 + sizeof(payload)]     = 0xFF;                         // index 15
> ```
> On the ESP32-S3 side (`services_flexsensor.cpp:657`), the receiver reconstructs the CRC as:
> ```cpp
> uint16_t crc_rx = static_cast<uint16_t>(crc_bytes[0]) |
>                   (static_cast<uint16_t>(crc_bytes[1]) << 8);
> ```
> The wire format is **little-endian** (low byte first, high byte second).

---

## 5. CRC Algorithms

### 5.1 CRC-8 (Request Frame, Polynomial 0x07)

```c
/// CRC-8 with polynomial 0x07.
/// Initial value: 0xFF. No final XOR.
/// Covers: preamble[0], preamble[1], command (3 bytes).
static uint8_t crc8(const uint8_t *data, size_t len) {
    uint8_t crc = 0xFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80)
                ? (uint8_t)((crc << 1) ^ 0x07)
                : (uint8_t)(crc << 1);
        }
    }
    return crc;
}
```

**Reference values for verification:**

| Input bytes | CRC-8 result |
|---|---|
| `{0xAA, 0x55, 0x01}` | `0xE9` |
| `{0xAA, 0x55, 0x02}` | `0xC3` |

### 5.2 CRC-16-CCITT (Response Frame, Polynomial 0x1021)

```c
/// CRC-16-CCITT (standard)
/// Initial value: 0xFFFF. No final XOR.
/// Polynomial: 0x1021 (X.25 / XMODEM variant).
/// Covers: the 10-byte payload (flex_raw[5]).
static uint16_t crc16_ccitt(const uint8_t *data, size_t length) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < length; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x8000)
                ? (uint16_t)((crc << 1) ^ 0x1021)
                : (uint16_t)(crc << 1);
        }
    }
    return crc;
}
```

**Reference values for verification:**

| Input (hex) | CRC-16-CCITT result |
|---|---|
| `00 00 00 00 00 00 00 00 00 00` | `0x1D0F` |
| `FF FF FF FF FF FF FF FF FF FF` | `0xF87F` |
| `01 02 03 04 05` (with one zero padding) | `0xD8A8` |

---

## 6. Frame Transmission Frequency

| Parameter | Value |
|---|---|
| Poll interval (ESP32-S3 → ESP32-C6) | **33 ms** |
| Effective flex sensor frame rate | **~30 Hz** |
| IMU poll interval (same task) | **33 ms** (same timer) |
| I²S audio frame size | 2400 bytes = 1200 samples @ 16 kHz = **75 ms** |

Both flex and IMU are sampled at 33 ms intervals in the ESP32-S3 (`flex_uart_tx` and `imu_service_task`). The `prepare_data.c` service accumulates samples into a **50-frame** sliding window at this rate.

---

## 7. Re-Synchronisation State Machine

The ESP32-S3 parser (`uart_request_task` in `esp32c6_preprocessing/main/main.c`) implements a **byte-by-byte state machine** for request recognition and a separate **byte-stuffing guard** for response parsing.

### 7.1 Request Preamble Detector (on ESP32-C6 side)

```c
static const uint8_t k_req_pattern[] = {0xAA, 0x55, 0x01, 0x55, 0xAA};

static bool uart_request_ready(uint8_t byte) {
    static size_t req_index = 0;           // module-static state

    if (byte == k_req_pattern[req_index]) {
        req_index++;                         // advance on exact match
    } else {
        req_index = (byte == k_req_pattern[0]) ? 1 : 0; // reset; partial re-sync
    }

    if (req_index == sizeof(k_req_pattern)) {
        req_index = 0;                       // reset for next frame
        return true;                         // complete preamble found
    }
    return false;
}
```

**Behaviour:**
- If a non-matching byte arrives, the state resets to 0.
- If the non-matching byte equals the first preamble byte (`0xAA`), the state advances to 1, enabling recovery from a single-byte slip.
- A complete 5-byte match triggers processing.
- The state is **module-scoped static** — it persists between `uart_read_bytes()` calls, making the parser resilient to the 20 ms timeout on `uart_read_bytes`.

### 7.2 Response Parser (on ESP32-S3 side)

The ESP32-S3 parser operates in `flex_uart_rx` (services_flexsensor.cpp). After transmitting a request, it reads until it has accumulated a 16-byte frame or a 20 ms timeout expires.

**Re-synchronisation on corruption:**

1. **Header scan.** The parser scans for the first two payload bytes (`flex_raw[0]` LSB). Because the payload has no unique magic byte, corruption can cause the parser to lose synchronisation. The service handles this by:
   - Enforcing the 20 ms inter-frame timeout (`pdMS_TO_TICKS(20)` on `uart_read_bytes`)
   - Dropping any partial frame shorter than 16 bytes
   - If `uart_read_bytes` returns 0 (timeout), the service retries the request

2. **CRC-16 validation.** After assembling 16 bytes, the parser recomputes the CRC-16 over the first 10 bytes and compares against bytes 10–11. If mismatched, the frame is discarded entirely.

3. **Terminator check.** Bytes 14–15 must be `{0xFF, 0xFF}`. A mismatch also discards the frame.

4. **Retry on failure.** The ESP32-S3 will send the next request normally; the ESP32-C6 always responds to every valid request. There is no NAK — the ESP32-S3 simply ignores corrupted responses.

### 7.3 State Diagram

```
ESP32-C6 Parser State Machine
───────────────────────────────────────────────────────
                    start
                       │
                       ▼
              ┌─────────────────┐
              │  IDLE           │◄──────────┐
              │  req_index = 0  │            │
              └────────┬────────┘            │
                       │ byte received        │
                       ▼                      │
              ┌─────────────────┐            │
              │  MATCHING(i)     │            │
              │  byte == k_req  │            │
              │  _pattern[i]    │            │
              └────────┬────────┘            │
              ┌────────┴────────┐            │
              │                 │              │
          match              mismatch          │
              │                 │              │
              ▼                 ▼              │
      ┌──────────────┐   ┌──────────────┐    │
      │ i < 5?       │   │ byte==0xAA?  │    │
      │ i++          │   │ i = 1        │────┘  (re-sync attempt)
      └──────┬───────┘   └──────────────┘
             │
        i == 5?
             │ yes
             ▼
      ┌──────────────┐
      │ REQUEST_READY│──────► process_request()
      │ i = 0        │              │
      └──────────────┘              │
                                   │
        (returns to IDLE) ◄────────┘


ESP32-S3 Response Parser State Machine
───────────────────────────────────────────────────────
         start
            │
            ▼
   ┌────────────────┐
   │  READ_FLEX     │◄── 16 bytes assembled, CRC fail ──┐
   │  count = 0     │                                   │
   └───────┬────────┘                                   │
           │ uart_read_bytes() fills buffer             │
           ▼                                            │
   ┌────────────────┐                                   │
   │  ACCUMULATING  │── count += n (up to 16)           │
   │  buf[0..15]    │                                   │
   └───────┬────────┘                                   │
           │ count == 16                               │
           ▼                                            │
   ┌────────────────┐                                   │
   │  CRC_CHECK     │── CRC-16 OK? ── no ──► DROP frame │
   │  Terminator OK?│                 │              │
   └───────┬────────┘                 └──────────────┘
           │ yes, both pass
           ▼
   ┌────────────────┐
   │  VALID_FRAME   │──────► dispatch to flex service
   │  reset count=0 │
   └────────────────┘
```

---

## 8. Error Handling Summary

| Error condition | Detection | Action |
|---|---|---|
| Request preamble not matched | `uart_request_ready()` returns false | Ignore byte, advance state if `0xAA` |
| Response timeout (no data in 20 ms) | `uart_read_bytes()` returns 0 | Next request sent normally |
| CRC-16 mismatch | Recomputed CRC ≠ wire CRC | Drop frame; no retry of same request |
| Terminator bytes not `{0xFF, 0xFF}` | Check bytes 14–15 | Drop frame |
| Frame shorter than 16 bytes | `rx_len < 16` | Drop; read remaining in next cycle |
| Frame longer than 16 bytes | `rx_len > 16` (possible concatenated frames) | Process first 16, leave remainder in UART ring buffer |
| UART overrun/frame error | ESP-IDF UART driver flags | Log error; attempt to re-sync on next 20 ms read |

---

## 9. Timing Diagram

```
ESP32-S3 (TX) ────────────────────────────────────────────────────────
             ┌──────┐  20µs   ┌──────┐  20µs   ┌──────┐  20µs   ┌──────┐  20µs   ┌──────┐
0xAA   0x55  │ 0x01 │   ...   │ CRC8 │  0xAA  │      │          │      │
             └──────┘         └──────┘         └──────┘          └──────┘         └──────┘
             ├────────────── 5 bytes, 100 µs ──────────────────┤
                                                                               [20 ms gap]
             ───────────────────────────────────────────────────────────────►


ESP32-C6 (TX) ←───────────────────────────────────────────────────────
                                               ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐
                                              │F1_LO │ │F1_HI │ │F2_LO │ │F2_HI │ │  ... │
                                               └──────┘ └──────┘ └──────┘ └──────┘ └──────┘
                                              ├─────────────────────────────┬──────────────┤
                                               10-byte payload                CRC16  terminator
                                               ├──── 16 bytes, 320 µs ──────┤
```

The 20 ms gap between the end of the request transmission and the arrival of the response is dominated by the ESP32-C6's ADC conversion time and UART TX preparation. At 500 000 baud, the response itself occupies only 320 µs.

---

## 10. NVS Calibration Stores (Related to Protocol)

The ESP32-S3 stores calibration data in NVS namespace `flex_calib` on the **ESP32-S3 side** (not transmitted over UART). The raw ADC values received over UART are the pre-calibration 12-bit readings.

| NVS Key | Type | Description |
|---|---|---|
| `min_values` | 5 × uint16 | Raw ADC minimum per sensor (fully bent) |
| `max_values` | 5 × uint16 | Raw ADC maximum per sensor (fully straight) |
| `has_min` | uint8 (bool) | Whether min calibration exists |
| `has_max` | uint8 (bool) | Whether max calibration exists |
| `click_l_on` | uint32 (×10) | Left finger click-on threshold (e.g., 650 = 65.0 %) |
| `click_l_off` | uint32 (×10) | Left finger click-off threshold |
| `click_r_on` | uint32 (×10) | Right finger click-on threshold |
| `click_r_off` | uint32 (×10) | Right finger click-off threshold |

All thresholds are encoded as integer ×10 to avoid floating-point storage in NVS.

---

*Last updated from source: `esp32c6_preprocessing/main/main.c` (request/response framing, CRC-8, CRC-16), `esp32s3_amoled/main/services/services_flexsensor.cpp` (NVS keys, Kalman filter, calibration), `esp32s3_amoled/main/app_main.cpp` (UART1 config baud=500000, port=UART_NUM_1, tx=43, rx=41).*
