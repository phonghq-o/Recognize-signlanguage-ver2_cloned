from __future__ import annotations

import json
import logging
import time
from collections.abc import AsyncIterator
from uuid import UUID

from fastapi import FastAPI, Request
from fastapi.responses import JSONResponse, PlainTextResponse, Response, StreamingResponse
from pydantic import ValidationError

from .auth import AuthFailure, DeviceAuthenticator, NonceStore
from .config import Settings
from .idempotency import InMemoryRequestRegistry
from .metrics import AggregateMetrics
from .models import ChatTurnRequest, StreamEvent
from .providers import ProviderFailure
from .providers.factory import create_provider
from .quota import InMemoryMonthlyQuota, QuotaExceeded
from .service import GestureChatService
from .speech import SpeechInterpretService, pcm_s16le_diagnostics

logger = logging.getLogger("aura_backend")
settings = Settings.from_env()
authenticator = DeviceAuthenticator(
    settings.device_secrets,
    clock_skew_seconds=settings.auth_clock_skew_seconds,
    nonce_store=NonceStore(settings.nonce_ttl_seconds),
)
quota = InMemoryMonthlyQuota(settings.monthly_turn_limit)
requests = InMemoryRequestRegistry()
metrics = AggregateMetrics()
provider = create_provider(settings)
chat = GestureChatService(provider)
speech = SpeechInterpretService(provider)

app = FastAPI(title="AURA Gesture Chat", version="0.1.0")


def error_response(code: str, message: str, status_code: int) -> JSONResponse:
    return JSONResponse(
        status_code=status_code,
        content={"type": "error", "code": code, "message": message},
    )


@app.get("/healthz")
async def health() -> dict[str, str]:
    result = {"status": "ok", "provider": settings.provider}
    if settings.provider == "gemini":
        result["model"] = settings.gemini_model
    elif settings.provider == "openai":
        result["model"] = settings.openai_model
    return result


@app.get("/metrics", response_class=PlainTextResponse)
async def metric_snapshot() -> str:
    return metrics.prometheus()


@app.post("/v1/chat/turn")
async def chat_turn(request: Request):
    body = await request.body()
    try:
        device_id = authenticator.authenticate(
            request.headers.get("authorization"),
            body,
            method=request.method,
            path=request.url.path,
        )
    except AuthFailure as exc:
        return error_response(exc.code, exc.message, 401)

    try:
        turn = ChatTurnRequest.model_validate_json(body)
    except ValidationError:
        return error_response("INTERNAL_ERROR", "Invalid request body", 400)

    request_state, cached_events = requests.reserve(device_id, turn.request_id)
    if request_state == "cached":
        async def replay() -> AsyncIterator[bytes]:
            for event in cached_events:
                yield event

        return StreamingResponse(replay(), media_type="application/x-ndjson")
    if request_state == "in_progress":
        return error_response("PROVIDER_BUSY", "Request is already running", 409)

    try:
        quota.reserve(device_id)
    except QuotaExceeded:
        requests.abandon(device_id, turn.request_id)
        return error_response("QUOTA_EXCEEDED", "Monthly turn limit reached", 429)

    async def ndjson() -> AsyncIterator[bytes]:
        emitted: list[bytes] = []
        started_at = time.perf_counter()
        input_tokens = 0
        output_tokens = 0
        failed = False
        try:
            async for event in chat.stream(turn):
                if event.type == "done":
                    input_tokens = event.input_tokens or 0
                    output_tokens = event.output_tokens or 0
                payload = event.model_dump(exclude_none=True)
                encoded = (json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8")
                emitted.append(encoded)
                yield encoded
        except ProviderFailure as exc:
            failed = True
            event = StreamEvent(type="error", code=exc.code, message=exc.message)
            encoded = (event.model_dump_json(exclude_none=True) + "\n").encode("utf-8")
            emitted.append(encoded)
            yield encoded
        except TimeoutError:
            failed = True
            event = StreamEvent(type="error", code="TIMEOUT", message="Provider timed out")
            encoded = (event.model_dump_json(exclude_none=True) + "\n").encode("utf-8")
            emitted.append(encoded)
            yield encoded
        except Exception:
            failed = True
            logger.exception("Chat turn failed for device=%s request=%s", device_id, turn.request_id)
            event = StreamEvent(
                type="error", code="INTERNAL_ERROR", message="Request failed"
            )
            encoded = (event.model_dump_json(exclude_none=True) + "\n").encode("utf-8")
            emitted.append(encoded)
            yield encoded
        finally:
            metrics.record(
                latency_seconds=time.perf_counter() - started_at,
                input_tokens=input_tokens,
                output_tokens=output_tokens,
                failed=failed,
            )
            if emitted:
                requests.complete(device_id, turn.request_id, emitted)
            else:
                requests.abandon(device_id, turn.request_id)

    return StreamingResponse(ndjson(), media_type="application/x-ndjson")


@app.post("/v1/speech/interpret")
async def speech_interpret(request: Request):
    body = await request.body()
    try:
        device_id = authenticator.authenticate(
            request.headers.get("authorization"),
            body,
            method=request.method,
            path=request.url.path,
        )
    except AuthFailure as exc:
        return error_response(exc.code, exc.message, 401)

    request_id = request.headers.get("x-request-id", "").strip()
    try:
        UUID(request_id)
    except ValueError:
        return error_response("INVALID_AUDIO", "Invalid or missing request ID", 400)
    if request.headers.get("content-type", "").split(";", 1)[0].strip().lower() != "application/octet-stream":
        return error_response("INVALID_AUDIO", "Expected application/octet-stream", 415)
    if request.headers.get("x-audio-format", "").strip().lower() != "pcm-s16le":
        return error_response("INVALID_AUDIO", "Expected pcm-s16le audio", 400)
    if request.headers.get("x-sample-rate", "").strip() != "16000":
        return error_response("INVALID_AUDIO", "Expected 16000 Hz audio", 400)
    if request.headers.get("x-animation-pack", "core-en-v1").strip() != "core-en-v1":
        return error_response("INVALID_AUDIO", "Unsupported animation pack", 400)
    if len(body) < 3_200 or len(body) > 640_000 or len(body) % 2 != 0:
        return error_response(
            "INVALID_AUDIO", "Audio must contain 0.1 to 20 seconds of mono PCM", 400
        )

    signal = pcm_s16le_diagnostics(body, 16_000)
    logger.warning(
        "Speech capture metrics device=%s request=%s duration=%.2fs peak=%d "
        "rms=%.1f active=%.2f%% dc=%.1f",
        device_id,
        request_id,
        signal["duration_seconds"],
        signal["peak"],
        signal["rms"],
        signal["active_percent"],
        signal["dc_offset"],
    )

    cache_key = f"speech:{request_id}"
    request_state, cached = requests.reserve(device_id, cache_key)
    if request_state == "cached":
        return Response(content=cached[0], media_type="application/json")
    if request_state == "in_progress":
        return error_response("PROVIDER_BUSY", "Request is already running", 409)

    try:
        quota.reserve(device_id)
    except QuotaExceeded:
        requests.abandon(device_id, cache_key)
        return error_response("QUOTA_EXCEEDED", "Monthly turn limit reached", 429)

    started_at = time.perf_counter()
    failed = False
    try:
        result = await speech.interpret(
            request_id=request_id,
            audio_pcm=body,
            sample_rate=16_000,
        )
        encoded = result.model_dump_json(exclude_none=True).encode("utf-8")
        requests.complete(device_id, cache_key, [encoded])
        return Response(content=encoded, media_type="application/json")
    except ProviderFailure as exc:
        failed = True
        requests.abandon(device_id, cache_key)
        logger.warning(
            "Speech provider failure device=%s request=%s code=%s message=%s",
            device_id,
            request_id,
            exc.code,
            exc.message,
        )
        status = 429 if exc.code == "QUOTA_EXCEEDED" else 503
        public_message = exc.message
        if exc.code == "PROVIDER_BUSY":
            public_message = "Speech recognition failed. Check the backend log and retry."
        return error_response(exc.code, public_message, status)
    except TimeoutError:
        failed = True
        requests.abandon(device_id, cache_key)
        return error_response("TIMEOUT", "Speech provider timed out", 504)
    except Exception:
        failed = True
        requests.abandon(device_id, cache_key)
        logger.exception("Speech interpretation failed for device=%s", device_id)
        return error_response("INTERNAL_ERROR", "Speech interpretation failed", 500)
    finally:
        metrics.record(
            latency_seconds=time.perf_counter() - started_at,
            input_tokens=0,
            output_tokens=0,
            failed=failed,
        )
