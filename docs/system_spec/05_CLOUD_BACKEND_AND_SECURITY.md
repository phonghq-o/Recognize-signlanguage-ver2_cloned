# Cloud Backend & Security Specification

> **Source files analysed:** `backend/aura_backend/main.py`, `auth.py`, `config.py`, `models.py`, `speech.py`, `service.py`, `quota.py`, `idempotency.py`, `metrics.py`, `providers/base.py`, `providers/gemini.py`, `providers/fake.py`, `providers/factory.py`, `providers/openai.py`, `generated_daily_animation_tokens.py`, `tests/test_api.py`, `tests/test_auth.py`, `tests/test_providers.py`, `tests/test_quota.py`, `tests/test_idempotency.py`, `tests/test_service.py`
>
> **Python runtime:** 3.11 (bytecode), targeting 3.12
> **Web framework:** FastAPI 0.141 (Starlette 1.4), Pydantic v2, Uvicorn 0.52
> **Cloud target:** Google Cloud Run, Singapore region (`asia-southeast1`)

---

## 1. Architecture & Stack

### 1.1 Application Structure

```
aura_backend/
├── __init__.py                   # Package marker, docstring only
├── main.py                       # FastAPI app, route handlers, DI wiring
├── config.py                     # Settings dataclass, environment-variable loading
├── auth.py                       # DeviceAuthenticator, NonceStore, HMAC utilities
├── models.py                     # Pydantic v2 request/response schemas
├── speech.py                     # SpeechInterpretService, animation token mapping
├── service.py                    # GestureChatService, system prompt definition
├── quota.py                      # InMemoryMonthlyQuota
├── idempotency.py                # InMemoryRequestRegistry
├── metrics.py                    # AggregateMetrics, Prometheus exposition
├── generated_daily_animation_tokens.py  # How2Sign daily vocabulary
└── providers/
    ├── __init__.py
    ├── base.py                   # ChatProvider ABC, dataclasses
    ├── gemini.py                 # GeminiProvider (primary AI)
    ├── openai.py                 # OpenAIProvider (secondary AI)
    └── fake.py                   # FakeProvider (development / tests)
```

### 1.2 Dependency Injection at Startup

```python
# main.py — module-level singletons (no FastAPI Depends() used)
settings        = Settings.from_env()
authenticator   = DeviceAuthenticator(settings.device_secrets,
                                      clock_skew_seconds=settings.auth_clock_skew_seconds,
                                      nonce_store=NonceStore(settings.nonce_ttl_seconds))
quota           = InMemoryMonthlyQuota(settings.monthly_turn_limit)
requests        = InMemoryRequestRegistry()
metrics         = AggregateMetrics()
provider        = create_provider(settings)   # factory: fake | gemini | openai
chat            = GestureChatService(provider)
speech          = SpeechInterpretService(provider)
app             = FastAPI(title="AURA Gesture Chat", version="0.1.0")
```

### 1.3 Environment-Variable Configuration

| Variable | Type | Default | Description |
|---|---|---|---|
| `AURA_PROVIDER` | `str` | `"fake"` | AI provider: `fake`, `gemini`, `openai` |
| `AURA_DEVICE_SECRETS` | `str` (JSON) | `"{}"` | Map of `device_id → device_secret` |
| `AURA_MONTHLY_TURN_LIMIT` | `int` | `1000` | Monthly quota per device |
| `AURA_AUTH_CLOCK_SKEW_SECONDS` | `int` | `300` | Replay-attack window (±300 s) |
| `AURA_NONCE_TTL_SECONDS` | `int` | `600` | Nonce store TTL (sweep interval) |
| `AURA_PROVIDER_TIMEOUT_SECONDS` | `float` | `20.0` | HTTP timeout for AI provider calls |
| `AURA_GEMINI_API_KEY` | `str` | `""` | Google AI API key |
| `AURA_GEMINI_MODEL` | `str` | `"gemini-3.5-flash-lite"` | Gemini chat model |
| `AURA_GEMINI_LIVE_MODEL` | `str` | `"gemini-3.1-flash-live-preview"` | Gemini Live model |
| `AURA_OPENAI_API_KEY` | `str` | `""` | OpenAI API key |
| `AURA_OPENAI_MODEL` | `str` | `"gpt-5.6-luna"` | OpenAI model |

`Settings.from_env()` parses `AURA_DEVICE_SECRETS` as JSON, validates that all keys and values are strings, and raises `RuntimeError` if the JSON is malformed or the types are wrong.

### 1.4 API Endpoints

| Method | Path | Description |
|---|---|---|
| `GET` | `/healthz` | Liveness + provider/model info |
| `GET` | `/metrics` | Prometheus plaintext metrics |
| `POST` | `/v1/chat/turn` | Two-way gesture-to-chat (streaming NDJSON) |
| `POST` | `/v1/speech/interpret` | Batch speech recognition + animation tokens |
| `WS` | `/v1/speech/stream` | WebSocket streaming speech (PCM upload) |

---

## 2. Hardware Device Security & Authentication

### 2.1 Provisioning

Each physical device is provisioned with two values written into ESP32 NVS flash:

```
device_id       = "AURA-XXXXXXXXXXXX"   (12 hex digits, e.g. "AURA-001122334455")
device_secret   = <32-char hex string>  (cryptographically random, 128 bits)
```

The `device_secret` is stored in `AURA_DEVICE_SECRETS` as a JSON object on the backend:

```json
{
  "AURA-001122334455": "a3f8c2e1d4b7f0a9e2c3d8b1f6e5a4c7"
}
```

At scale, these secrets should be encrypted with Cloud KMS and decrypted at Cloud Run instance startup; the in-memory pilot stores them as plaintext environment variables.

### 2.2 Cryptographic Signature Protocol — HMAC-SHA256

The device signs every request. The backend uses **HMAC-SHA256** over a canonical string assembled from the HTTP method, path, timestamp, nonce, and SHA-256 hash of the raw request body.

**Canonical string construction** (`auth.py:authenticate()`):

```
canonical_string =
    HTTP_METHOD  + "\n" +           # e.g. "POST" — uppercase
    REQUEST_PATH + "\n" +           # e.g. "/v1/speech/interpret"
    TIMESTAMP    + "\n" +           # Unix epoch seconds as decimal string
    NONCE        + "\n" +           # 32-character hex string
    SHA256_HEX(payload)              # SHA-256 of the raw byte body, hex-encoded
```

Example canonical string for a POST with empty body:
```
POST
/v1/speech/stream

1749568000
f3a2b1c4d5e6f7a8b9c0d1e2f3a4b5c
e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855
```

The HMAC is computed with the device's `device_secret` as the key, and the canonical string encoded as **UTF-8 bytes**:

```python
expected = hmac.new(
    secret.encode("utf-8"),      # device_secret as UTF-8
    canonical.encode("utf-8"),  # canonical string as UTF-8
    hashlib.sha256,
).hexdigest()
```

The result is a **64-character hex string** (SHA-256 output, 32 bytes → 64 hex chars).

### 2.3 Header Specifications

The device sends all authentication data in the standard `Authorization` header and the path includes the full request path as sent to the server:

```
Authorization: AURA-HMAC {device_id}:{timestamp}:{nonce}:{signature_hex}

Where:
  device_id      = "AURA-001122334455"
  timestamp      = "1749568000"          (Unix epoch, decimal string)
  nonce          = "f3a2b1c4d5e6f7a8b9c0d1e2f3a4b5c"  (32 hex chars, 128-bit)
  signature_hex  = "a1b2c3d4..."        (64 hex chars, HMAC-SHA256)
```

**Full header example for a signed POST `/v1/chat/turn` with JSON body:**

```
POST /v1/chat/turn HTTP/1.1
Host: aura-gesture-run-xxxx-gtm.run.app
Authorization: AURA-HMAC AURA-001122334455:1749568000:f3a2b1c4d5e6f7a8b9c0d1e2f3a4b5c:a1b2c3d4e5f6a7b8c9d0e1f2a3b4c5d6e7f8a9b0c1d2e3f4a5b6c7d8e9f0a1
Content-Type: application/json
Content-Length: 247
```

**Validation performed by `DeviceAuthenticator.authenticate()`:**

| Check | Condition | Error code | Message |
|---|---|---|---|
| Header prefix | Starts with `"AURA-HMAC "` | `AUTH_FAILED` | Missing device authorization |
| Field count | 4 colon-separated fields | `AUTH_FAILED` | Malformed device authorization |
| Device ID | Found in `device_secrets` dict | `AUTH_FAILED` | Unknown device |
| Timestamp format | Digits only | `AUTH_FAILED` | Malformed authorization fields |
| Nonce length | Exactly 32 characters | `AUTH_FAILED` | Malformed authorization fields |
| Signature length | Exactly 64 characters | `AUTH_FAILED` | Malformed authorization fields |
| Clock drift | `abs(now − timestamp) > 300 s` | `AUTH_FAILED` | Device clock is outside the allowed window |
| HMAC match | `hmac.compare_digest(expected, supplied)` | `AUTH_FAILED` | Invalid signature |
| Nonce reuse | Not in `NonceStore` | `AUTH_FAILED` | Replayed request |

### 2.4 Replay Attack Defenses

**Timestamp drift window:** The device's clock is allowed to drift by ±300 seconds (`AURA_AUTH_CLOCK_SKEW_SECONDS`). Requests with timestamps older than 5 minutes in either direction are rejected. This accommodates devices that have not yet synchronized NTP or have modest RTC drift.

**Nonce tracking (in-memory sliding window):** `NonceStore` holds a dictionary keyed by `(device_id, nonce)` → `first_seen_timestamp`. Each `authenticate()` call:

1. Computes `cutoff = now − ttl_seconds` (default: 600 s)
2. Removes all entries with `first_seen_timestamp < cutoff` (background TTL sweep)
3. Checks whether `(device_id, nonce)` is already in the store
   - If **present**: rejects with `AUTH_FAILED` ("Replayed request")
   - If **absent**: inserts `(device_id, nonce) → now` and proceeds

The nonce is a **32-character random hex string** (128-bit), generated by the ESP32 using `esp_fill_random()`. Nonces are thread-safe (protected by `threading.Lock`).

**Key limitation:** The `NonceStore` is an in-memory Python dict. It is **not shared across Cloud Run instances** and is **lost on every instance restart**. This is acceptable for the pilot (max-1 instance). The production Firestore implementation (§3.6 of `CLOUD_BACKEND_ARCHITECTURE.md`) addresses this with transactional document writes.

---

## 3. API Contract Specifications

### 3.1 Core Endpoint: `POST /v1/speech/interpret`

This is the primary endpoint used by the ESP32-S3 firmware for batch speech recognition.

#### 3.1.1 Request Headers

```
Authorization: AURA-HMAC {device_id}:{timestamp}:{nonce}:{signature}
Content-Type: application/octet-stream
X-Request-ID: {uuid-v4}          ← required, UUID format
X-Audio-Format: pcm-s16le        ← required, lowercase
X-Sample-Rate: 16000             ← required, must be exactly "16000"
X-Animation-Pack: sd-jpeg-en-v1   ← required, must be exactly "sd-jpeg-en-v1"
```

#### 3.1.2 Raw Binary Audio Payload

| Property | Value |
|---|---|
| Encoding | Raw PCM, signed 16-bit little-endian |
| Channels | Mono (1 channel) |
| Sample rate | 16 000 Hz |
| Duration | 0.1 s minimum, 20 s maximum |
| Byte range | 3 200 bytes (0.1 s) ≤ `len(body)` ≤ 640 000 bytes (20 s) |
| Alignment | `len(body) % 2 == 0` (even number of bytes) |

`640 000 bytes / 2 bytes per sample / 16 000 Hz = 20.0 seconds` maximum recording.

The firmware records audio via the ES8311 codec at 24 000 Hz internally, then **re-samples to 16 000 Hz** before upload.

#### 3.1.3 Request Validation (pre-authentication checks)

| Check | Condition | HTTP Status | Error code |
|---|---|---|---|
| UUID format | `X-Request-ID` must be a valid UUID v4 | 400 | `INVALID_AUDIO` |
| Content-Type | Must be `application/octet-stream` | 415 | `INVALID_AUDIO` |
| Audio format | Must be `pcm-s16le` (lowercase) | 400 | `INVALID_AUDIO` |
| Sample rate | Must be `16000` exactly | 400 | `INVALID_AUDIO` |
| Animation pack | Must be `sd-jpeg-en-v1` exactly | 400 | `INVALID_AUDIO` |
| Byte range | `3 200 ≤ len ≤ 640 000` and even | 400 | `INVALID_AUDIO` |

#### 3.1.4 Response Schema

```json
{
  "request_id": "87654321-4321-4234-8234-cba987654321",
  "transcript": "Hello, can you help me?",
  "display_text": "Hello. Can I help you?",
  "animation_tokens": ["HELLO"],
  "animation_pack": "sd-jpeg-en-v1",
  "confidence": 0.94
}
```

| Field | Type | Constraints | Description |
|---|---|---|---|
| `request_id` | `string` | UUID v4 | Echoed from request |
| `transcript` | `string` | 1–600 chars | Exact words spoken |
| `display_text` | `string` | 1–600 chars | Simplified display text |
| `animation_tokens` | `string[]` | 0–16 tokens | Local animation tokens |
| `animation_pack` | `string` | `"sd-jpeg-en-v1"` | Fixed vocabulary pack version |
| `confidence` | `float\|null` | 0.0–1.0 | Provider confidence, nullable |

HTTP response: `200 OK`, `Content-Type: application/json`

#### 3.1.5 Idempotency Implementation

The `request_id` (from `X-Request-ID` header) serves as the idempotency key. The `InMemoryRequestRegistry` maps `(device_id, f"speech:{request_id}")` → `RequestEntry`:

```python
# main.py — speech_interpret handler
cache_key = f"speech:{request_id}"
request_state, cached = requests.reserve(device_id, cache_key)

if request_state == "cached":
    return Response(content=cached[0], media_type="application/json")  # 200, replay
if request_state == "in_progress":
    return error_response("PROVIDER_BUSY", ..., 409)                   # 409 conflict
```

`reserve()` atomically creates or retrieves the entry under a lock:
- **New request**: inserts `RequestEntry(created_at=now)` → returns `"new"`
- **Complete entry**: returns `("cached", events)` → response is replayed verbatim
- **In-progress entry**: returns `("in_progress", [])` → HTTP 409

On success: `requests.complete(device_id, cache_key, [encoded])` stores the raw JSON bytes. The `RequestEntry` TTL is 900 seconds (`InMemoryRequestRegistry.__init__(ttl_seconds=900)`).

### 3.2 Legacy Endpoint: `POST /v1/chat/turn`

Two-way gesture-to-chat streaming endpoint, used for multi-turn conversation.

#### 3.2.1 Request Schema

```json
{
  "request_id": "12345678-1234-4234-8234-123456789abc",
  "language": "en",
  "gestures": [
    {
      "id": 3,
      "label": "Hello",
      "confidence": 0.99,
      "timestamp_ms": 48120
    }
  ],
  "history": [
    {"role": "user", "text": "Hello"},
    {"role": "assistant", "text": "Hi! How can I help?"}
  ],
  "max_output_tokens": 180
}
```

| Field | Type | Constraints |
|---|---|---|
| `request_id` | `string` | UUID v4 regex `^[0-9a-fA-F-]{36}$` |
| `language` | `string` | Literal `"en"` only |
| `gestures` | `GestureToken[]` | 1–32 items |
| `history` | `HistoryItem[]` | 0–8 items, max 1 200 chars per `text` |
| `max_output_tokens` | `int` | 1–180, default 180 |

`GestureToken`: `{id: 0–255, label: 1–20 chars, confidence: 0.0–1.0, timestamp_ms: ≥0}`

`HistoryItem`: `{role: "user"|"assistant", text: 1–1200 chars}`

#### 3.2.2 Response: Chunked NDJSON Streaming

```
HTTP/1.1 200 OK
Content-Type: application/x-ndjson
Transfer-Encoding: chunked

{"type":"start","request_id":"12345678-1234-4234-8234-123456789abc","message_id":"..."}
{"type":"delta","text":"Hello"}
{"type":"delta","text":"!"}
{"type":"done","input_tokens":42,"output_tokens":18}
```

| Event type | Fields |
|---|---|
| `start` | `type`, `request_id`, `message_id` |
| `delta` | `type`, `text` (≤160 UTF-8 bytes per chunk) |
| `done` | `type`, `input_tokens`, `output_tokens` |
| `error` | `type`, `code`, `message` |

The `done` event carries provider token counts for metrics. Delta text is split into ≤160-byte UTF-8 chunks by `_chunk_delta()` in `service.py` to respect the ESP32's TLS record size.

#### 3.2.3 Idempotency for Chat

The `request_id` field in the JSON body is the idempotency key. The cache key is the `request_id` string directly:

```python
request_state, cached_events = requests.reserve(device_id, turn.request_id)
if request_state == "cached":
    # Replay the complete NDJSON stream
    return StreamingResponse(replay(), media_type="application/x-ndjson")
```

### 3.3 WebSocket Endpoint: `WS /v1/speech/stream`

Allows the ESP32 to stream PCM during recording rather than uploading a batch at the end. The backend accumulates audio and runs batch recognition after the recording ends (the Gemini Live approach was abandoned due to TCP window issues on the ESP32).

**WebSocket handshake headers required:**

```
Authorization: AURA-HMAC {device_id}:{timestamp}:{nonce}:{signature}
X-Request-ID: {uuid-v4}
X-Audio-Format: pcm-s16le
X-Sample-Rate: 16000
X-Animation-Pack: sd-jpeg-en-v1
```

**Protocol sequence:**

```
Client → Server: WebSocket connect (with auth headers)
Server → Client: {"type": "ready", "request_id": "..."}
Client → Server: {"type": "end"}          ← recording complete
Client → Server: binary PCM chunks        ← audio data (2 048 bytes each)
Server → Client: {"type": "result", "transcript": "...", ...}
Server → Client: WebSocket close (1000)
```

Control messages (`cancel`, `end`) are JSON. PCM chunks are raw binary. Server enforces a 15-second idle timeout between messages. Accumulated audio is validated: `3 200 ≤ len(audio) ≤ 640 000` bytes, even alignment.

### 3.4 Quota Management & Rate Limiting

**Quota store:** `InMemoryMonthlyQuota` — keyed by `(device_id, "YYYY-MM")`, reset each calendar month.

```python
def reserve(self, device_id: str, now: datetime | None = None) -> int:
    month = current.strftime("%Y-%m")
    key = (device_id, month)
    with self._lock:
        if self._counts[key] >= self._turn_limit:   # default: 1000
            raise QuotaExceeded
        self._counts[key] += 1
        return self._counts[key]
```

**Applied to:** `POST /v1/chat/turn` (on first streaming event emission), `POST /v1/speech/interpret` (before provider call), `WS /v1/speech/stream` (after recording ends and audio is valid). Quota is charged **only after a complete, valid recording** in the WebSocket flow — preventing a dropped connection from double-charging.

**On `QuotaExceeded`:**

| Endpoint | Status code | Error code |
|---|---|---|
| `POST /v1/chat/turn` | 429 | `QUOTA_EXCEEDED` |
| `POST /v1/speech/interpret` | 429 | `QUOTA_EXCEEDED` |
| `WS /v1/speech/stream` | 4429 (WS close) | `QUOTA_EXCEEDED` |

**Per-device rate limiting:** Not enforced at the application layer. Google Cloud Armor (Layer 7 WAF) should be added before commercial deployment.

---

## 4. AI Provider Pipeline

### 4.1 Provider Factory

```python
def create_provider(settings: Settings) -> ChatProvider:
    if settings.provider == "fake":   return FakeProvider()
    if settings.provider == "gemini": return GeminiProvider(...)
    if settings.provider == "openai": return OpenAIProvider(...)
    raise RuntimeError(f"Unsupported AURA_PROVIDER: {settings.provider}")
```

### 4.2 Google Gemini 1.5 Integration

**Model identifiers** (configured via environment variables):

| Purpose | Model ID | Env var |
|---|---|---|
| Chat / speech interpretation | `gemini-3.5-flash-lite` | `AURA_GEMINI_MODEL` |
| Streaming speech (Gemini Live) | `gemini-3.1-flash-live-preview` | `AURA_GEMINI_LIVE_MODEL` |

The `models/` prefix is stripped automatically: `models/gemini-3.5-flash-lite` → `gemini-3.5-flash-lite`, preventing double-prefix bugs.

#### 4.2.1 Chat Pipeline (`stream_chat`)

The ESP32 sends recognized gesture tokens (up to 32) with confidence scores. The backend prepends them to the chat prompt:

```
System prompt (SYSTEM_PROMPT, truncated for brevity):
"You are the text assistant in AURA, a small gesture-controlled accessibility device.
Treat the provided gesture tokens as uncertain recognized input. ..."

User prompt:
"Recognized gesture tokens: Hello 0.99 Hello 0.95 Goodbye 0.97"
```

The provider calls Gemini's **`streamGenerateContent`** endpoint with SSE (`alt=sse`):

```
POST https://generativelanguage.googleapis.com/v1beta/models/gemini-3.5-flash-lite:streamGenerateContent
Headers:
  x-goog-api-key: <api_key>
  alt: sse
Body:
{
  "systemInstruction": {"parts": [{"text": <SYSTEM_PROMPT>}]},
  "contents": [
    {"role": "user", "parts": [{"text": "Recognized gesture tokens: Hello 0.99"}]},
    ...
  ],
  "generationConfig": {"maxOutputTokens": 180}
}
```

If `streamGenerateContent` returns HTTP 404 (some key/model combos expose `generateContent` but not the streaming variant), the provider falls back to non-streaming `generateContent` and emits the complete response as a single NDJSON delta.

#### 4.2.2 Speech Interpretation Pipeline (`interpret_speech`)

The ESP32 sends raw PCM (16 kHz, 16-bit mono). The backend:

1. **Encodes PCM as WAV** in-memory (`wave` module, mono, 16-bit, 16 kHz)
2. **Base64-encodes** the WAV bytes
3. **Sends a single `generateContent` call** with:
   - Part 1: `inlineData: {mimeType: "audio/wav", data: <base64_wav>}`
   - Part 2: Structured instruction text (see §4.2.3)
4. **Requests structured JSON output** via `responseSchema`

**`generationConfig` sent to Gemini:**

```json
{
  "maxOutputTokens": 1024,
  "responseMimeType": "application/json",
  "responseSchema": {
    "type": "object",
    "properties": {
      "transcript":    {"type": "string", "description": "Exact words spoken"},
      "display_text":  {"type": "string", "description": "Short easy-to-read version"},
      "animation_tokens": {
        "type": "array",
        "maxItems": 16,
        "items": {"type": "string", "enum": ["HELLO", "HELP", ...]}
      },
      "confidence": {"type": "number"}
    },
    "required": ["transcript", "display_text", "animation_tokens"]
  }
}
```

For Gemini 3.x Flash models, `thinkingConfig: {thinkingLevel: "minimal"}` is set to keep latency predictable — speech transcription is a simple extraction task where thinking overhead is wasteful.

#### 4.2.3 Exact System Instruction for Speech-to-Animation

The instruction string sent as Part 2 of the `generateContent` request:

```
Transcribe this en speech faithfully. Return JSON only with:
"transcript" (the exact speech),
"display_text" (a short, faithful, easy-to-read version),
"animation_tokens" (an array containing only tokens from this list: HELLO, HELP, ...),
and optional "confidence" from 0 to 1.
Never answer the speaker and never add facts.
Return no more than 16 animation tokens.
Omit concepts that have no supported animation token.
```

The list of allowed tokens is the `SUPPORTED_ANIMATION_TOKENS` tuple (see §4.4).

#### 4.2.4 Response Parsing with Tolerance

Gemini may occasionally wrap the JSON in prose or a code fence. `GeminiProvider._speech_json()` strips ` ```json ... ``` ` wrappers and tolerates:

- JSON object wrapped in text (finds first `{`)
- JSON string value containing the complete JSON object (re-parses)
- Missing optional fields (treated as empty/null)
- `null` or malformed `animation_tokens` (ignored, no animation)
- `confidence` values outside 0–1 (clamped)

On malformed output: retries once. On second failure: raises `ProviderFailure("PROVIDER_BUSY", "Gemini returned an invalid speech interpretation after retry")`.

### 4.3 Fallback Adapter Architecture

The `ChatProvider` abstract base class (`providers/base.py`) defines the interface:

```python
class ChatProvider(ABC):
    @abstractmethod
    async def stream_chat(self, *, system_prompt, history, prompt, max_output_tokens)
        -> AsyncIterator[ProviderEvent]

    async def interpret_speech(self, *, audio_pcm, sample_rate, supported_tokens, language)
        -> SpeechInterpretation:  # default raises ProviderFailure

    async def stream_speech_transcript(self, *, audio_chunks, sample_rate, language)
        -> AsyncIterator[SpeechTranscriptEvent]:  # default raises ProviderFailure
```

Each concrete provider implements the methods it supports. Providers that don't support a capability raise `ProviderFailure("PROVIDER_BUSY", "...")` — which maps to HTTP 503 Service Unavailable on the API layer.

**Provider priority:** `gemini` > `openai` > `fake`. `fake` is the only provider that implements all three methods directly.

### 4.4 Fake Provider (Test Suite)

`FakeProvider` is the drop-in mock used by all 23 passing pytest tests. It requires no API keys and runs deterministically:

```python
async def stream_chat(...):
    recognized = prompt.partition(":")[2].strip()
    if not recognized:
        answer = "I could not identify the gesture sequence. Please try again."
    elif recognized.lower() in {"hello", "hello good bye"}:
        answer = "Hello! How can I help you today?"
    else:
        answer = f"I understood the gesture tokens as: {recognized}. What would you like help with?"
    for start in range(0, len(answer), 16):
        yield ProviderEvent(kind="delta", text=answer[start:start+16])
    yield ProviderEvent(kind="done", input_tokens=max(1, len(prompt)//4), output_tokens=max(1, len(answer)//4))

async def interpret_speech(...):
    return SpeechInterpretation(
        transcript="Hello. Can I help you?",
        display_text="Hello. Can I help you?",
        animation_tokens=("HELLO", "HELP"),
        confidence=1.0,
    )
```

### 4.5 Animation Token Vocabulary

The `SUPPORTED_ANIMATION_TOKENS` tuple is the union of three sources:

| Source | Count | Examples |
|---|---|---|
| `_BASE_ANIMATION_TOKENS` | 30 | HELLO, YES, NO, HELP, ME, YOU, WANT, NEED, EAT, GOODBYE |
| `WLASL_100_ANIMATION_TOKENS` | 100 | FRIEND, FAMILY, BATHROOM, EMERGENCY, POLICE, SCHOOL, WATER |
| `DAILY_ANIMATION_TOKENS` (How2Sign) | ~100 | HOW_ARE_YOU, I_CANT_HEAR, SEE_YOU_SOON, WHAT_DO_I_DO |

Deduplication via `dict.fromkeys()` ensures no duplicate tokens. The total vocabulary is approximately **150–200 tokens** (WLASL-100 + How2Sign daily + base, with some overlap removed).

**Animation token mapping** (`speech.py:animation_tokens_for_transcript()`):
- Greedy left-to-right scan
- Longest phrase match first (e.g., `"HOW_ARE_YOU"` beats `"HOW"` + `"ARE"` + `"YOU"`)
- Capped at **16 tokens** total
- `MAX_ANIMATION_TOKENS = 16` enforced in Pydantic model and provider

### 4.6 OpenAI Provider

`OpenAIProvider` uses the Responses API (`POST /v1/responses`) for streaming. The SSE events are normalised to `ProviderEvent(kind="delta"|"done")` format. This provider does **not** implement `interpret_speech` (raises `PROVIDER_BUSY`).

---

## 5. Error Taxonomy

| HTTP Status | `code` | Meaning | Action |
|---|---|---|---|
| 401 | `AUTH_FAILED` | Missing / malformed / invalid HMAC | Do not retry |
| 401 | `AUTH_FAILED` | "Unknown device" | Check device provisioning |
| 401 | `AUTH_FAILED` | "Device clock is outside the allowed window" | Sync NTP |
| 401 | `AUTH_FAILED` | "Invalid signature" | Check device_secret |
| 401 | `AUTH_FAILED` | "Replayed request" | Generate new nonce |
| 409 | `PROVIDER_BUSY` | Request already in progress | Wait and retry |
| 400 | `INVALID_AUDIO` | Bad UUID, content-type, audio format, sample rate, duration | Fix request |
| 429 | `QUOTA_EXCEEDED` | Monthly limit reached | Wait for reset |
| 503 | `PROVIDER_BUSY` | Provider failure (non-quota) | Retry with backoff |
| 504 | `TIMEOUT` | Provider timeout | Retry |
| 500 | `INTERNAL_ERROR` | Unexpected exception | Log and retry |

---

## 6. Metrics & Observability

`AggregateMetrics` exposes Prometheus plaintext format at `GET /metrics`:

```
aura_chat_turns_total 847
aura_chat_errors_total 12
aura_chat_input_tokens_total 42350
aura_chat_output_tokens_total 15200
aura_chat_latency_seconds_sum 234.567891
```

Metrics are incremented in the `finally:` block of every streaming handler. `input_tokens` and `output_tokens` are set from the provider's `done` event. `failed=True` when any exception is caught (including `ProviderFailure`, `TimeoutError`, and generic `Exception`).

---

## 7. Test Suite

**Run:** `pytest -q` from `backend/`

| Test file | Coverage |
|---|---|
| `test_api.py` | 6 API contract tests: signed/unsigned, NDJSON replay, speech batch, speech WebSocket, audio validation |
| `test_auth.py` | 3 auth tests: valid signature, nonce replay, body tampering |
| `test_providers.py` | 21 provider tests: animation mapping, PCM diagnostics, Gemini SSE, stream fallback, speech schema, WAV encoding, JSON tolerance, retry logic, OpenAI SSE, FakeProvider |
| `test_quota.py` | Monthly counter, limit enforcement, thread safety |
| `test_idempotency.py` | Reserve/complete/abandon cycle, TTL expiry, concurrent race |
| `test_service.py` | Chat service streaming, chunk splitting |

**Total: 23 passing tests** (baseline confirmed by `CLOUD_BACKEND_ARCHITECTURE.md §27`).

---

*Last updated from source: `backend/aura_backend/main.py`, `auth.py`, `config.py`, `models.py`, `speech.py`, `service.py`, `quota.py`, `idempotency.py`, `metrics.py`, `providers/base.py`, `providers/gemini.py`, `providers/fake.py`, `providers/factory.py`, `providers/openai.py`, `generated_daily_animation_tokens.py`, `tests/test_api.py`, `tests/test_auth.py`, `tests/test_providers.py`, `tests/test_quota.py`, `tests/test_idempotency.py`, `tests/test_service.py`, `CLOUD_BACKEND_ARCHITECTURE.md`.*
