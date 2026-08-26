# AURA gesture-chat backend

This service exposes the device protocol at `POST /v1/chat/turn` and streams
newline-delimited JSON. Provider choice is an environment setting; it never
appears in firmware.

For the complete Cloud Run pilot, production architecture, Firestore migration,
security, cost, CI/CD, and device-configuration guide, read
[CLOUD_BACKEND_ARCHITECTURE.md](../CLOUD_BACKEND_ARCHITECTURE.md).

## Local run

```powershell
py -3.12 -m venv .venv
.venv\Scripts\Activate.ps1
pip install -e ".[test]"
$env:AURA_PROVIDER = "fake"
$env:AURA_DEVICE_SECRETS = '{"AURA-001122334455":"test-device-secret"}'
uvicorn aura_backend.main:app --reload
```

The firmware-generated device ID and signing secret must be registered in
`AURA_DEVICE_SECRETS` for development. Production deployment should load the
registry and provider credentials from a managed secret/database service.

It also exposes `POST /v1/speech/interpret` for the two-way Conversation mode.
The endpoint accepts authenticated mono `pcm-s16le` audio at 16 kHz as an
`application/octet-stream` body. Required headers are `X-Request-ID`,
`X-Audio-Format: pcm-s16le`, `X-Sample-Rate: 16000`, and
`X-Animation-Pack: core-en-v1`. It returns the faithful transcript, a short
display version, and only locally supported animation tokens. Audio and
transcripts are not logged by the application.

Set `AURA_PROVIDER=gemini` with `AURA_GEMINI_API_KEY`, or
`AURA_PROVIDER=openai` with `AURA_OPENAI_API_KEY`, to switch the fleet adapter.
Prompt and response bodies are not logged by this application.

## Cloud Run pilot deployment

For the planned Singapore region, place `AURA_DEVICE_SECRETS` and the selected
provider key in Secret Manager, then deploy from this directory. The public
ingress is intentional because devices authenticate at the application layer
with HMAC; do not deploy without a populated device registry.

```bash
gcloud run deploy aura-gesture-backend \
  --source . \
  --region asia-southeast1 \
  --allow-unauthenticated \
  --min-instances 1 \
  --max-instances 1 \
  --concurrency 20 \
  --memory 512Mi \
  --set-env-vars AURA_PROVIDER=gemini \
  --set-secrets AURA_DEVICE_SECRETS=aura-device-secrets:1,AURA_GEMINI_API_KEY=aura-gemini-key:1
```

The in-process quota, nonce, metrics, and idempotency implementations are for a
single-instance pilot. Minimum instances does not prevent horizontal scaling,
so the pilot must also cap maximum instances at one. A restart can still reset
in-memory state. Replace these stores with a shared transactional implementation
before enabling horizontal scaling or treating quota and replay behavior as
commercial enforcement.
