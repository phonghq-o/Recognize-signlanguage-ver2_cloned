# Gesture-to-AI chat implementation

This firmware implements an English-first, one-hand custom gesture interface
to a provider-neutral AI backend. It is intentionally not described as a full
natural sign-language translator.

## Runtime flow

1. The 50 by 11 sensor input is retained, but `prepare_data.c` stores it in a
   ring and releases a window every 10 samples (about 330 ms at 33 ms/sample).
2. `services_ai` publishes `VALID`, `NEUTRAL`, or `LOW_CONFIDENCE` predictions.
   Low confidence is never rewritten to the semantic `Free` label.
3. `services_utterance` commits after two matching valid windows, suppresses a
   held duplicate until a neutral prediction, and submits after one second of
   low gyro motion plus stable flex readings. It accepts at most 32 words.
4. `services_chat` sends one signed JSON request, consumes chunked NDJSON, and
   posts fixed-size UI events. Provider credentials never enter firmware.
5. The LCD task drains the chat event queue and is the only task that mutates
   the AI Assist LVGL objects.

The chat screen keeps eight visible messages, four turn pairs for request
context, and at most 1,200 displayed assistant characters. Clear or reboot
removes conversation state.

## Configure and build

Use `idf.py menuconfig` under **AURA Gesture Chat** to set:

- `AURA_BACKEND_URL`: the complete HTTPS `/v1/chat/turn` endpoint.
- `AURA_DEVICE_SECRET`: development only. Leave empty in production and inject
  the unique device secret into encrypted NVS during manufacturing.
- `AURA_SETUP_PASSWORD`: password for `AURA-SETUP-XXXX`.

The default 8 MiB prototype flash table has two 0x2E0000-byte OTA slots,
encrypted NVS key storage, and a 0x220000-byte storage partition. The linked
chat build is about 2.53 MiB, so commercial hardware should use the planned
16 MiB flash rather than treating this prototype margin as sufficient. The model is linked into the
application image with the label map so model and firmware move atomically.

```powershell
idf.py build
idf.py flash monitor
```

On first AI Assist launch, scan the displayed Wi-Fi QR code or join the setup
SSID manually, then visit `http://192.168.4.1`. Settings also exposes Reconnect,
Setup, and Forget controls.

## AMOLED-only serial chat test

Enable `AURA_SERIAL_CHAT_TEST` under **AURA Gesture Chat** to validate the chat
transport and UI with only the ESP32-S3 AMOLED. This development profile uses
USB Serial/JTAG as the interactive console and intentionally does not start the
flex UART, IMU sampler, calibration worker, TinyML inference, audio worker, RTC
worker, or battery worker. Production defaults keep this option disabled.

After flashing, open a 115200-baud monitor. The useful commands are:

```text
backend http://<backend-host>:8000/v1/chat/turn
wifi setup
wifi reconnect
send hello
status
stop
retry
clear
help
```

`send <words>` converts the entered text into synthetic, confidence-1.0 gesture
tokens and submits them through the normal utterance queue. Everything after
that injection point is the production path: chat history, JSON construction,
HMAC authentication, Wi-Fi HTTP transport, NDJSON parsing, queued LVGL events,
and the message bubbles on the AMOLED.

For a local no-cost test, run the sibling backend with `AURA_PROVIDER=fake`,
register the development device ID/secret in `AURA_DEVICE_SECRETS`, and set the
runtime backend URL with the command above. The `auth` command prints those
development credentials; it must never be enabled or exposed in a production
build. The PC and device must have a routable LAN path, and the host firewall
must allow the backend port.

## Device authentication

Every request uses:

```text
Authorization: AURA-HMAC <device-id>:<unix-seconds>:<32-hex-nonce>:<signature>
```

The HMAC-SHA256 input is exactly:

```text
POST\n/v1/chat/turn\n<timestamp>\n<nonce>\n<lowercase SHA-256 hex of body>
```

The backend rejects unknown devices, timestamps outside five minutes, invalid
signatures, and reused nonces. Retries reuse `request_id` but generate a new
nonce. The backend request registry prevents a pre-ack retry from creating a
second provider call.

## Backend

The sibling [`backend`](../../backend) directory contains the Python 3.12
FastAPI service. `AURA_PROVIDER` selects `fake`, `gemini`, or `openai` for the
whole fleet. Use `fake` for firmware and load testing. Gemini defaults to
`gemini-3.5-flash-lite`; OpenAI defaults to `gpt-5.6-luna` through the Responses
API. Provider keys belong in the deployment secret manager.

The reference in-memory nonce, quota, and idempotency stores are correct for a
single process. Before horizontal production scaling, replace them with a
transactional shared store with the same contracts. The application does not
log prompts or responses.

## OTA and production security

`services_ota` accepts HTTPS URLs through the platform certificate bundle,
writes the inactive OTA slot, and confirms a pending image after all startup
services pass. Signature enforcement comes from the bootloader security
profile.

`sdkconfig.production.defaults.example` lists Secure Boot v2, release-mode
flash encryption, encrypted NVS, rollback, and anti-rollback settings. Do not
apply it directly to development boards: enabling the production profile burns
security eFuses and requires a tested signing-key custody and recovery process.
Generate and protect a unique production signing key, validate OTA/rollback on
sacrificial devices, then create a controlled production defaults file.

## Verification

Backend unit tests use the Python standard-library runner:

```powershell
$env:PYTHONPATH = "$PWD\backend"
python -m unittest discover -s backend\tests -v
```

The AMOLED-only serial mode validates the complete chat path after gesture
recognition. Full product validation still requires the real glove: tune
sample-level neutral thresholds per calibrated sensor units, verify two-match
word commits, exercise UTF-8 stream splits and cancellation, interrupt OTA
updates, and run the planned eight-hour soak and stable-network latency test.
