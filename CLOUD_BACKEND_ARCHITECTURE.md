# AURA Cloud Backend Architecture and Deployment Guide

Last verified: 2026-08-19

Repository branch used for this guide: feature/two-way-conversation

Related system handoff: [ANTIGRAVITY_HANDOFF.md](ANTIGRAVITY_HANDOFF.md)

### Navigation

- Sections 1-8: outcome, current workflows, architecture, technology choices, and pilot limits.
- Sections 9-15: exact Cloud Shell deployment, secrets, ESP32 configuration, verification, and pilot operations.
- Sections 16-18: production architecture, Firestore data model, and backend refactor.
- Sections 19-24: security, provider, privacy, observability, scaling, and CI/CD.
- Sections 25-28: cost, recovery, testing, and phased implementation.
- Sections 29-33: immediate actions, troubleshooting, completion criteria, references, and maintenance.

## 1. Outcome

This guide explains how to remove the development laptop from AURA's normal runtime.

After cloud deployment:

1. The ESP32-S3 joins any provisioned 2.4 GHz Wi-Fi network.
2. It sends signed HTTPS requests directly to a permanent Cloud Run URL.
3. Cloud Run authenticates the device.
4. The backend calls Gemini.
5. Text or speech interpretation is returned to the ESP32-S3.
6. The AMOLED shows text and plays supported local animations.
7. The laptop can be powered off.

The recommended first cloud target is Google Cloud Run in Singapore, region asia-southeast1. The current backend already has a Dockerfile, listens on the Cloud Run PORT variable, and stores the Gemini key outside firmware. Singapore is an official Cloud Run region and is geographically appropriate for the current Vietnam-based prototype.

There are two distinct architectures in this document:

- **Pilot:** deploy the existing backend with Cloud Run, Secret Manager, one maximum instance, and the current in-memory state. This can be running today, but restarts reset quota, nonce, metrics, and idempotency data.
- **Production:** replace in-memory state with Firestore transactions, build a real device registry, harden ingress and observability, and allow Cloud Run to scale.

Do not call the pilot architecture production-ready.

## 2. What is and is not cloud-hosted

Cloud-hosted:

- FastAPI application.
- Gemini provider credentials.
- Device registry for the pilot.
- Device authentication and quota decisions.
- Gemini chat requests.
- Gemini speech interpretation requests.
- Operational logs, metrics, alerts, and deployments.
- Production device, nonce, quota, and idempotency state after Firestore is implemented.

Still on the device:

- Flex and IMU sampling.
- TinyML gesture inference.
- Utterance stabilization and endpoint detection.
- Microphone capture.
- HMAC request signing.
- LVGL interface.
- Text rendering.
- PCM sign-to-speech assets.
- Five procedural animation concepts.
- Recent chat UI state in RAM.

External provider:

- Gemini processing occurs through Google's Gemini API. The provider key remains cloud-side.

No laptop component is needed after deployment. A laptop or Cloud Shell is only needed to deploy new backend revisions, register pilot devices, or flash new firmware.

## 3. Current product workflow

The current Conversation UI exposes two directions.

### 3.1 I Sign

I Sign is local:

~~~text
Flex controller + IMU
        |
        v
ESP32-S3 TinyML
        |
        v
Utterance stabilization
        |
        +--> AMOLED text
        |
        +--> Embedded PCM speech
~~~

No cloud request occurs in current I Sign direct-communication mode.

### 3.2 Listen

Listen uses the backend:

~~~text
Onboard microphone
        |
        v
ESP32-S3 records mono PCM in PSRAM
        |
        v
HTTPS POST /v1/speech/interpret
        |
        v
Cloud Run FastAPI service
        |
        v
Gemini speech interpretation
        |
        v
Transcript + display text + animation tokens
        |
        v
AMOLED text + local animation player
~~~

### 3.3 AI chat

The repository contains /v1/chat/turn, Gemini chat streaming, OpenAI chat streaming, HMAC transport, and an NDJSON parser. The current UI sets DIRECT_COMMUNICATION and does not restore ASSISTANT mode. Add a separate AI Chat entry point before claiming this workflow is user-accessible.

Cloud deployment does not automatically expose a missing firmware UI mode.

## 4. Complete target architecture

~~~mermaid
flowchart LR
    subgraph Device["AURA ESP32-S3"]
        Sensors["Flex + IMU"]
        TinyML["TinyML inference"]
        Mic["ES8311 microphone"]
        HMAC["HMAC-SHA256 signer"]
        UI["368 x 448 AMOLED UI"]
        Anim["Local PCM + animations"]
        Sensors --> TinyML
        TinyML --> UI
        Mic --> HMAC
    end

    Internet["2.4 GHz Wi-Fi + Internet"]

    subgraph Edge["Production edge"]
        DNS["api.aura domain"]
        LB["External HTTPS Load Balancer"]
        Armor["Cloud Armor rate limiting"]
        DNS --> LB --> Armor
    end

    subgraph GCP["Google Cloud Singapore"]
        Run["Cloud Run FastAPI"]
        Secrets["Secret Manager"]
        Firestore["Firestore device/state store"]
        KMS["Cloud KMS"]
        Logs["Cloud Logging + Monitoring"]
        Build["Cloud Build + Artifact Registry"]
        Secrets --> Run
        Firestore --> Run
        KMS --> Run
        Run --> Logs
        Build --> Run
    end

    Gemini["Gemini API"]
    GitHub["GitHub repository"]

    HMAC --> Internet
    Internet --> DNS
    Armor --> Run
    Run --> Gemini
    Gemini --> Run
    Run --> Internet
    Internet --> UI
    UI --> Anim
    GitHub --> Build
~~~

The pilot omits the custom domain, load balancer, Cloud Armor, Firestore, and KMS. The ESP32 calls the generated HTTPS run.app service URL directly.

## 5. Recommended technology choices

| Requirement | Use now | Production evolution | Reason |
|---|---|---|---|
| Container compute | Cloud Run | Cloud Run | Existing Dockerfile, HTTPS, autoscaling, managed TLS |
| Region | asia-southeast1 | asia-southeast1, then multi-region only if required | Singapore latency and current official availability |
| AI provider | Gemini Developer API | Keep or add a Vertex AI adapter | Current adapter already works |
| Provider secret | Secret Manager | Secret Manager with pinned versions | No provider key in firmware or source |
| Pilot device registry | One JSON Secret Manager value | Firestore devices collection | JSON is simple but does not scale |
| Replay protection | In-memory NonceStore | Firestore atomic nonce claims | Correct across restarts and instances |
| Monthly quota | In-memory counter | Firestore transaction | Atomic fleet-wide enforcement |
| Idempotency | In-memory registry | Firestore state and short TTL | Prevent duplicate provider charges |
| Secret encryption | Google-managed at rest | KMS envelope encryption for device keys | Defense in depth for HMAC secrets |
| Container builds | Cloud Run source deployment | Cloud Build trigger + Artifact Registry | Reproducible releases |
| Logs | Cloud Logging | Structured content-free logs | Native Cloud Run integration |
| Metrics and alerts | Cloud Monitoring | Custom metrics and SLO alerts | Availability, latency, error, cost visibility |
| Cost control | max-instances and provider quota | Budgets, alerts, fleet spend limits | Avoid unexpected bills |
| Public edge | Direct run.app URL | HTTPS Load Balancer + Cloud Armor | WAF, rate limits, branded domain |
| Infrastructure definition | Commands for pilot | Terraform | Reviewable, repeatable infrastructure |

Do not introduce Kubernetes for this workload. It adds operational cost without solving a current requirement.

## 6. Current backend: what already works

The current backend provides:

- Python 3.12 and FastAPI.
- Non-root Docker container.
- PORT-compatible Uvicorn entry point.
- GET /healthz.
- GET /metrics.
- POST /v1/chat/turn with NDJSON streaming.
- POST /v1/speech/interpret with raw PCM upload.
- HMAC-SHA256 device authentication.
- Five-minute clock-skew window.
- Ten-minute nonce replay window.
- Fifteen-minute idempotency window.
- Monthly per-device turn counter.
- Fake, Gemini, and OpenAI provider adapters.
- Gemini speech interpretation.
- No prompt, response, transcript, or audio logging by default.
- Twenty-three automated tests.

The current Dockerfile is directly usable by Cloud Run source deployment.

## 7. Current backend: what blocks production scaling

These objects live only in one Python process:

- Device secret dictionary loaded at startup.
- NonceStore.
- InMemoryMonthlyQuota.
- InMemoryRequestRegistry.
- AggregateMetrics.

Consequences:

- A container restart forgets all used nonces.
- A restart resets monthly quotas.
- A restart loses cached idempotent results.
- Multiple instances can accept the same nonce.
- Multiple instances can each allow the full quota.
- Metrics describe only one process.
- Updating a pilot device requires a new secret version and service revision.

Cloud Run may restart an instance even when maximum instances is one. Therefore max-instances=1 prevents cross-instance disagreement during normal scaling, but does not make in-memory state durable.

Other production gaps:

- The complete request body is read before authentication or size rejection.
- /healthz checks configuration, not Gemini or state readiness.
- /metrics, /docs, /redoc, and /openapi.json are public.
- There is no shared rate limiter.
- No automatic device onboarding or revocation workflow exists.
- Speech metadata headers are not covered by the HMAC signature.
- The current Gemini key and device registry enter the container as environment variables.
- The backend dependency versions have ranges but no resolved lock file.
- No CI/CD configuration exists.
- There is no staging environment.

## 8. Pilot architecture

~~~mermaid
flowchart LR
    ESP["ESP32-S3"] -->|"HTTPS + AURA-HMAC"| Run["Cloud Run: max 1 instance"]
    Secrets["Secret Manager"] --> Run
    Run --> Gemini["Gemini API"]
    Run --> Logging["Cloud Logging"]
    Monitoring["Cloud Monitoring"] --> Run
~~~

Pilot settings:

| Setting | Cost-first pilot | Demonstration pilot |
|---|---:|---:|
| Minimum instances | 0 | 1 |
| Maximum instances | 1 | 1 |
| CPU | 1 | 1 |
| Memory | 512 MiB | 512 MiB |
| Concurrency | 20 | 20 |
| Cloud Run timeout | 60 seconds | 60 seconds |
| Backend provider timeout | 20 seconds | 20 seconds |
| Provider | Gemini | Gemini |

Minimum zero is cheaper but can add a cold start. Minimum one improves demonstration latency but creates continuous baseline Cloud Run cost. It still does not guarantee that the process never restarts.

## 9. Pilot prerequisites

Required:

- Google account.
- Google Cloud project with billing enabled.
- Gemini API key that can access the configured model.
- Device ID and 64-hex development secret from the firmware auth command.
- Current code pushed to GitHub.
- Ability to flash or configure the ESP32 endpoint.

Recommended cloud project split:

- aura-dev for experiments.
- aura-staging for release candidates.
- aura-prod for manufactured devices.

For the first deployment, one aura-dev project is acceptable. Never reuse production provider or device secrets in development.

Official references:

- [Deploy Cloud Run from source](https://cloud.google.com/run/docs/deploying-source-code)
- [Cloud Run regions](https://cloud.google.com/run/docs/locations)
- [Use Secret Manager with Cloud Run](https://cloud.google.com/run/docs/configuring/services/secrets)
- [Secret Manager best practices](https://cloud.google.com/secret-manager/docs/best-practices)

## 10. Deploy from browser-based Cloud Shell

Cloud Shell is the easiest remote path. The commands execute in Google's browser terminal. Your laptop does not become the host.

### 10.1 Create and select the project

Create a project and attach billing in the Google Cloud Console. Then open Cloud Shell.

Set values:

~~~bash
export PROJECT_ID="replace-with-your-project-id"
export REGION="asia-southeast1"
export SERVICE="aura-gesture-backend"
export RUNTIME_SA_NAME="aura-backend-runtime"
export RUNTIME_SA="$RUNTIME_SA_NAME@$PROJECT_ID.iam.gserviceaccount.com"

gcloud config set project "$PROJECT_ID"
gcloud config set run/region "$REGION"
~~~

Confirm:

~~~bash
gcloud config list
gcloud auth list
~~~

### 10.2 Enable required APIs

~~~bash
gcloud services enable run.googleapis.com
gcloud services enable cloudbuild.googleapis.com
gcloud services enable artifactregistry.googleapis.com
gcloud services enable secretmanager.googleapis.com
~~~

Firestore and KMS are not required for the one-instance pilot.

### 10.3 Create a dedicated runtime service account

~~~bash
gcloud iam service-accounts create "$RUNTIME_SA_NAME" --display-name="AURA Cloud Run runtime"
~~~

Do not use a downloaded service-account JSON key. Cloud Run attaches this service account directly.

### 10.4 Clone the backend

~~~bash
git clone https://github.com/phonghq-o/Recognize-signlanguage-ver2_cloned.git
cd Recognize-signlanguage-ver2_cloned
git checkout feature/two-way-conversation
cd backend
~~~

If the repository becomes private, connect Cloud Shell to GitHub securely rather than placing a personal token in a command.

## 11. Create cloud secrets

### 11.1 Obtain the device credentials

On a serial-test firmware build:

~~~text
auth
~~~

Record:

- Device ID, such as AURA-FC012CD93ABC.
- Device secret, a private 64-character hexadecimal string.

The secret persists in device NVS until flash is erased. Never put the real value in Git, this document, a screenshot, or a support message.

### 11.2 Create the Gemini key secret

In Google Cloud Console:

1. Open Secret Manager.
2. Create a secret named aura-gemini-key.
3. Paste the Gemini API key as version 1.
4. Keep the value private.

### 11.3 Create the pilot device registry secret

Create aura-device-secrets with version 1 containing one valid JSON object:

~~~json
{
  "AURA-REPLACE-WITH-REAL-ID": "REPLACE-WITH-REAL-DEVICE-SECRET"
}
~~~

Use exact uppercase device IDs. JSON syntax errors prevent the backend from starting.

For several pilot devices:

~~~json
{
  "AURA-FIRST-DEVICE": "FIRST-PRIVATE-SECRET",
  "AURA-SECOND-DEVICE": "SECOND-PRIVATE-SECRET"
}
~~~

Do not use one shared secret for the fleet.

### 11.4 Grant only the runtime service account access

Back in Cloud Shell:

~~~bash
gcloud secrets add-iam-policy-binding aura-gemini-key \
  --member="serviceAccount:$RUNTIME_SA" \
  --role="roles/secretmanager.secretAccessor"

gcloud secrets add-iam-policy-binding aura-device-secrets \
  --member="serviceAccount:$RUNTIME_SA" \
  --role="roles/secretmanager.secretAccessor"
~~~

The Cloud Run runtime service account needs Secret Manager Secret Accessor. It does not need Secret Manager Admin.

Secret Manager environment-variable values are resolved when an instance starts. Pin production deployments to a numbered secret version instead of latest so a bad rotation can be rolled back.

## 12. Deploy the existing backend

Run from the repository's backend directory in Cloud Shell.

### 12.1 Cost-first pilot

~~~bash
gcloud run deploy "$SERVICE" \
  --source . \
  --region "$REGION" \
  --allow-unauthenticated \
  --service-account "$RUNTIME_SA" \
  --cpu 1 \
  --memory 512Mi \
  --concurrency 20 \
  --timeout 60s \
  --min-instances 0 \
  --max-instances 1 \
  --set-env-vars "AURA_PROVIDER=gemini,AURA_GEMINI_MODEL=gemini-3.5-flash-lite,AURA_MONTHLY_TURN_LIMIT=1000,AURA_PROVIDER_TIMEOUT_SECONDS=20" \
  --set-secrets "AURA_GEMINI_API_KEY=aura-gemini-key:1,AURA_DEVICE_SECRETS=aura-device-secrets:1"
~~~

### 12.2 Lower-latency demonstration pilot

Use the same command with:

~~~text
--min-instances 1
~~~

This reduces cold-start risk but adds idle cost.

Why allow unauthenticated Cloud Run invocation:

- ESP32 firmware does not have a Google IAM identity token.
- The application authenticates every feature request using AURA-HMAC.
- /healthz remains public.

This is acceptable for a controlled pilot. Production edge controls are described later.

Cloud Run source deployment detects the existing Dockerfile, builds it through Cloud Build, stores the image in Artifact Registry, creates a revision, and sends traffic to it.

### 12.3 Get the permanent service URL

~~~bash
export SERVICE_URL="$(gcloud run services describe "$SERVICE" \
  --region "$REGION" \
  --format='value(status.url)')"

printf '%s\n' "$SERVICE_URL"
~~~

The value resembles:

~~~text
https://aura-gesture-backend-xxxxxxxxxx-as.a.run.app
~~~

This HTTPS URL remains hosted when Cloud Shell, the browser, and the laptop are closed.

### 12.4 Basic health check

~~~bash
curl "$SERVICE_URL/healthz"
~~~

Expected shape:

~~~json
{
  "status": "ok",
  "provider": "gemini",
  "model": "gemini-3.5-flash-lite"
}
~~~

This proves that the container started and read its configuration. It does not prove the Gemini key, device registry, model access, or HMAC request.

### 12.5 Read cloud logs

~~~bash
gcloud run services logs read "$SERVICE" \
  --region "$REGION" \
  --limit 50
~~~

Cloud Run automatically sends request, container, and platform logs to Cloud Logging. The AURA app must continue to avoid prompt, transcript, response, audio, Wi-Fi, and secret content in logs.

## 13. Point the ESP32 at Cloud Run

The exact paths are:

~~~text
Chat:   https://YOUR-RUN-URL/v1/chat/turn
Speech: https://YOUR-RUN-URL/v1/speech/interpret
~~~

### 13.1 One-boot serial test

On serial-test firmware:

~~~text
backend https://YOUR-RUN-URL/v1/chat/turn
speech-backend https://YOUR-RUN-URL/v1/speech/interpret
wifi reconnect
status
~~~

Runtime URL changes disappear after reboot.

### 13.2 Persistent development firmware

Load ESP-IDF and open menuconfig:

~~~powershell
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass
. 'C:\Espressif\frameworks\esp-idf-v5.2\export.ps1'
cd D:\BKI26\Recognize-signlanguage-ver2\esp32s3_amoled
idf.py -B build-codex menuconfig
~~~

Under **AURA Gesture Chat**, set:

- AURA chat endpoint to the full Cloud Run /v1/chat/turn URL.
- AURA speech interpretation endpoint to the full Cloud Run /v1/speech/interpret URL.

Then:

~~~powershell
idf.py -B build-codex build
idf.py -B build-codex -p COM9 flash monitor
~~~

Replace COM9.

### 13.3 Production firmware

For manufactured firmware:

- Bake the approved HTTPS endpoint into the signed firmware configuration, or store a separately signed endpoint configuration in encrypted NVS.
- Do not leave a production fleet dependent on a serial boot override.
- Keep esp_crt_bundle_attach enabled.
- Do not disable TLS certificate verification.
- Keep the provider key off the device.
- Provision one random HMAC secret per device.
- Disable CONFIG_AURA_SERIAL_CHAT_TEST.
- Enable secure boot and flash encryption only through the controlled manufacturing security process.

The generated run.app certificate is publicly trusted by the ESP-IDF certificate bundle.

## 14. Verify that the laptop is no longer required

End-to-end checklist:

1. Cloud Run /healthz responds.
2. Cloud Run shows a configured Gemini provider.
3. The device ID and secret match aura-device-secrets version 1.
4. ESP32 Wi-Fi connects.
5. ESP32 SNTP clock synchronizes.
6. Speech endpoint uses the exact HTTPS URL and path.
7. Open Conversation and choose Listen.
8. Hold the microphone control and speak.
9. Release it.
10. Cloud logs show POST /v1/speech/interpret.
11. AMOLED shows transcript/display text.
12. Supported concepts animate.
13. Close Cloud Shell.
14. Turn off the development laptop.
15. Repeat the device request.

If step 15 succeeds, normal runtime is cloud-based.

## 15. Pilot operations

### 15.1 Deploy a code update

Push the reviewed code to GitHub. In Cloud Shell:

~~~bash
cd Recognize-signlanguage-ver2_cloned
git pull
cd backend

gcloud run deploy "$SERVICE" \
  --source . \
  --region "$REGION"
~~~

Cloud Run retains the service configuration unless flags explicitly replace it, but always inspect the new revision before relying on inherited security settings.

### 15.2 Add or revoke a pilot device

1. Create a new numbered version of aura-device-secrets in Secret Manager.
2. Edit the JSON registry.
3. Remove revoked device IDs.
4. Validate the JSON locally.
5. Deploy a new Cloud Run revision pinned to the new version.

Example after creating version 2:

~~~bash
gcloud run services update "$SERVICE" \
  --region "$REGION" \
  --update-secrets "AURA_DEVICE_SECRETS=aura-device-secrets:2"
~~~

Existing instances are replaced by the new revision. Do not use latest in production.

### 15.3 Rotate the Gemini key

1. Create and test a new provider key.
2. Add it as a new aura-gemini-key version.
3. Deploy a revision pinned to the new version.
4. Verify real requests.
5. Disable the old version.
6. Wait through a safe rollback window.
7. Destroy the old version only after confidence is high.

### 15.4 Roll back

List revisions:

~~~bash
gcloud run revisions list \
  --service "$SERVICE" \
  --region "$REGION"
~~~

Route all traffic to a known-good revision:

~~~bash
gcloud run services update-traffic "$SERVICE" \
  --region "$REGION" \
  --to-revisions "REPLACE_WITH_GOOD_REVISION=100"
~~~

Cloud Run supports gradual traffic splits, but the current in-memory state makes split traffic unsafe. Use full rollback during the pilot.

### 15.5 Stop idle baseline cost

For a service that should remain available but may cold start:

~~~bash
gcloud run services update "$SERVICE" \
  --region "$REGION" \
  --min-instances 0
~~~

Do not delete the service merely to stop a local terminal. Closing Cloud Shell does not stop Cloud Run.

## 16. Production architecture

The production backend should be stateless at the Cloud Run process level.

~~~mermaid
flowchart TB
    Device["ESP32-S3 fleet"] --> Edge["HTTPS Load Balancer + Cloud Armor"]
    Edge --> RunA["Cloud Run instance A"]
    Edge --> RunB["Cloud Run instance B"]
    RunA --> State["Firestore"]
    RunB --> State
    RunA --> Secrets["Secret Manager + Cloud KMS"]
    RunB --> Secrets
    RunA --> Gemini["Gemini"]
    RunB --> Gemini
    RunA --> Obs["Logging + Monitoring"]
    RunB --> Obs
~~~

Cloud Run instances may start, stop, or overlap without losing correctness because all security and billing decisions use shared state.

Recommended production configuration after the state migration:

| Setting | Starting value | Tune from evidence |
|---|---:|---|
| Minimum instances | 1 | Latency and budget |
| Maximum instances | 3 | Load, quota, provider capacity |
| Concurrency | 20 | Load test at 5, 10, 20, 40 |
| CPU | 1 | CPU profiling |
| Memory | 512 MiB | Speech concurrency and OOM metrics |
| Cloud Run timeout | 60 seconds | Client/app deadline |
| Backend overall deadline | 35 seconds or lower | ESP32 client deadline |
| Device speech timeout | At least 45 seconds | UX acceptance |

The current firmware speech timeout is 25 seconds and chat timeout is 20 seconds. Align all three layers before depending on a Gemini retry:

~~~text
Provider attempt deadline
    <
Backend overall request deadline
    <
ESP32 request deadline
    <
Cloud Run request timeout
~~~

## 17. Firestore state design

Use Firestore in Native mode, preferably in the closest supported location to the Cloud Run service. Use Application Default Credentials through the attached runtime service account; do not download a service-account key.

Firestore transactions retry concurrent edits and apply all writes atomically. This fits quota and idempotency reservations.

### 17.1 Collections

#### devices/{device_id}

~~~text
status: active | suspended | revoked
secret_ciphertext: bytes or encoded ciphertext
secret_key_version: integer
previous_secret_ciphertext: optional
previous_secret_expires_at: optional timestamp
plan: pilot | basic | premium
monthly_limit: integer
created_at: timestamp
last_seen_at: sampled timestamp
firmware_min_version: string
vocabulary_version: string
notes: non-sensitive operational text
~~~

Never store prompts, speech, Wi-Fi credentials, or a plaintext provider key here.

The backend must reject suspended/revoked devices before spending provider tokens.

#### nonces/{nonce_hash}

~~~text
device_id: string
seen_at: timestamp
expires_at: timestamp
~~~

Use a document ID derived from SHA-256 of device ID and nonce. Claim it atomically. A duplicate unexpired document is a replay.

Firestore TTL deletion is asynchronous. Always check expires_at in application logic; TTL is cleanup, not the security decision.

#### quotas/{device_id_yyyy_mm}

~~~text
device_id: string
period: YYYY-MM
count: integer
limit: integer
updated_at: timestamp
~~~

Use a transaction:

1. Read the quota document.
2. Resolve the device plan limit.
3. Reject when count is at limit.
4. Increment once.
5. Commit atomically.

Define whether provider failures consume quota. Current behavior consumes it and does not refund. Keep that rule unless the product team approves a different billing policy.

#### requests/{request_key_hash}

~~~text
device_id: string
request_id: string
request_kind: chat | speech
body_hash: string
status: in_progress | completed | failed
owner_token: random string
created_at: timestamp
updated_at: timestamp
expires_at: timestamp
response_ciphertext: optional
error_code: optional
input_tokens: optional integer
output_tokens: optional integer
~~~

Reserve in a transaction before calling Gemini. A second worker must observe in_progress or completed and never call the provider again.

### 17.2 Idempotency privacy decision

Choose and document one policy:

- **Reliable replay:** store the encrypted response for about 15 minutes, then delete by TTL. This prevents a lost network response from causing a second provider call.
- **Strict minimal retention:** store only completed status and response hash. A retry can be told that the request completed, but the exact response cannot be replayed.

Do not claim zero response retention if reliable replay is enabled.

### 17.3 Device secret protection

Firestore is encrypted at rest by Google, but per-device HMAC keys are high-value credentials. Production options:

1. Store the secret encrypted with a Cloud KMS key.
2. Use Tink envelope encryption with a unique data-encryption key per record and a KMS key-encryption key.
3. Cache decrypted keys briefly in process memory with a strict size and TTL.
4. Grant the runtime service account only CryptoKey Decrypter and required Firestore access.

Never store only a one-way password hash and assume HMAC verification will work. The server needs a verification key capable of recomputing HMAC.

## 18. Required backend refactor

Do not replace the working in-memory classes in one large untested patch. Add interfaces and keep memory implementations for tests.

### 18.1 New abstractions

Create:

~~~text
aura_backend/stores/base.py
aura_backend/stores/memory.py
aura_backend/stores/firestore.py
aura_backend/device_registry.py
aura_backend/readiness.py
~~~

Interfaces:

~~~text
DeviceRegistry.get_verification_keys(device_id)
DeviceRegistry.record_seen(device_id)
NonceStore.claim(device_id, nonce, seen_at, expires_at)
QuotaStore.reserve(device_id, period)
RequestRegistry.reserve(device_id, request_id, body_hash, kind)
RequestRegistry.complete(device_id, request_id, result)
RequestRegistry.abandon(device_id, request_id, error_code)
MetricsSink.record(event)
~~~

### 18.2 Application lifecycle

Current objects are created when aura_backend.main is imported. Refactor to FastAPI lifespan:

1. Load validated settings.
2. Create Firestore/Secret/KMS clients.
3. Create provider.
4. Create store implementations.
5. Run a lightweight dependency check.
6. Place the services in app.state.
7. Close HTTP clients cleanly on shutdown.

This improves tests, readiness, configuration failures, and revision startup.

### 18.3 Configuration

Add settings:

~~~text
AURA_ENVIRONMENT=dev|staging|prod
AURA_STATE_BACKEND=memory|firestore
AURA_GCP_PROJECT=<project>
AURA_FIRESTORE_DATABASE=(default)
AURA_KMS_KEY=<full resource name>
AURA_IDEMPOTENCY_TTL_SECONDS=900
AURA_BODY_LIMIT_CHAT_BYTES=<small validated limit>
AURA_BODY_LIMIT_SPEECH_BYTES=640000
AURA_LOG_LEVEL=INFO
AURA_ENABLE_DOCS=false
~~~

Validate positive ranges and required combinations at startup.

### 18.4 Dependencies

Add and lock:

~~~text
google-cloud-firestore
google-cloud-kms
cryptography or Tink
~~~

Use a resolved dependency lock or hash-pinned requirements for repeatable containers.

### 18.5 Authentication flow

Production request sequence:

1. Validate route-specific Content-Length when present.
2. Stream the body into a bounded buffer while computing SHA-256.
3. Reject immediately when the configured cap is crossed.
4. Parse the AURA-HMAC fields.
5. Read active/current and optional previous device verification keys.
6. Check timestamp.
7. Compute and compare HMAC in constant time.
8. Atomically claim nonce in Firestore.
9. Check device status and minimum firmware policy.
10. Continue to schema/audio validation and quota reservation.

HMAC requires the body hash, but it does not require accepting an unbounded body.

### 18.6 Readiness and diagnostics

Keep:

~~~text
GET /healthz
~~~

Add:

~~~text
GET /readyz
~~~

/healthz should prove only that the process event loop responds.

/readyz should confirm:

- Configuration loaded.
- State store reachable.
- Required secret/key material was loaded.
- Provider adapter is configured.

Do not make every readiness probe call Gemini; that spends quota and creates dependency flapping. Use a separate scheduled synthetic provider check.

Disable public FastAPI docs in production or place them behind an administrative identity. Protect or remove /metrics when Cloud Monitoring is the metric source.

## 19. Security architecture

### 19.1 Layered request protection

Use all layers:

1. TLS from ESP32 to the public endpoint.
2. Cloud Armor and Load Balancer for network abuse in production.
3. Route-specific body-size limit.
4. AURA-HMAC device authentication.
5. Timestamp freshness.
6. Shared nonce replay protection.
7. Device active/revoked state.
8. Per-device rate and monthly quota.
9. Idempotency reservation before provider spend.
10. Provider-level spend quota.

No one layer replaces the others.

### 19.2 Production edge

For the pilot, use the run.app URL directly.

For commercial public exposure:

1. Create a global external HTTPS Load Balancer.
2. Point a serverless network endpoint group at Cloud Run.
3. Attach a Cloud Armor policy.
4. Add throttle and rate-based-ban rules.
5. Add a managed TLS certificate.
6. Point api.your-domain.example to the load balancer.
7. Restrict Cloud Run ingress to internal and Cloud Load Balancing traffic.
8. Verify that the default Cloud Run URL cannot bypass the policy.

Cloud Armor supports serverless NEG backends, but the Cloud Run default URL can bypass the load balancer unless ingress is restricted. Test this explicitly.

Cloud Armor IP limits protect against floods, but many devices can share one public NAT address. The authoritative commercial limit remains the authenticated device quota in Firestore.

### 19.3 Device HMAC contract

Current authorization:

~~~text
Authorization: AURA-HMAC <device-id>:<timestamp>:<nonce>:<signature>
~~~

Canonical string:

~~~text
POST
<exact endpoint path>
<unix timestamp>
<32-character nonce>
<lowercase SHA-256 hex of exact body>
~~~

Use HMAC-SHA256 with the device secret.

Production protocol improvements to version deliberately:

- Add a protocol version.
- Cover speech format, sample rate, animation pack, and request ID in the signature.
- Add a key version or support current and previous keys server-side.
- Return a stable UPGRADE_REQUIRED code for obsolete firmware.
- Define canonical header normalization once and test it in C++ and Python.

Do not change canonicalization on only one side.

### 19.4 Manufacturing onboarding

Pilot onboarding through the auth serial command must not become the factory process.

Production flow:

1. Secure manufacturing station reads the device hardware identity.
2. It generates 32 cryptographically random bytes.
3. It provisions the secret into encrypted device storage.
4. It creates the Firestore device record with an encrypted server copy.
5. It records hardware, firmware, model, and vocabulary versions.
6. It verifies one signed challenge.
7. It disables the development serial-secret command.
8. It marks the device active.
9. It prints only a non-secret serial/QR identifier.

Required lifecycle operations:

- Activate.
- Suspend.
- Revoke.
- Replace under warranty.
- Rotate secret.
- Transfer ownership without exposing the secret.
- Retire and erase.

### 19.5 Runtime IAM

Create one dedicated Cloud Run runtime service account. Grant only:

- Secret Manager Secret Accessor for exact provider/config secrets.
- Firestore access limited to the required database.
- KMS Decrypter for the exact device-secret key.
- Metric writing only if custom API metrics are used.

Do not grant Owner, Editor, Secret Manager Admin, Cloud Run Admin, or deployment permissions to the runtime identity.

Use a separate build/deploy identity.

## 20. Provider architecture

### 20.1 Current choice

Use Gemini Developer API with gemini-3.5-flash-lite for the first cloud deployment because the current adapter and speech structured-output handling already target it.

The current backend sends:

- Chat text/history to Gemini for /v1/chat/turn.
- An in-memory WAV representation of microphone PCM for /v1/speech/interpret.

The ESP32 never contacts Gemini directly.

### 20.2 Provider key handling

- Store the key in Secret Manager.
- Pin a numbered secret version.
- Restrict the API key to the intended API and project where supported.
- Apply provider quotas.
- Rotate after exposure.
- Never print it.
- Never put it in firmware.
- Never commit it in .env.

### 20.3 Vertex AI option

Later, add a separate Vertex AI provider adapter if the business requires IAM-based provider access, enterprise governance, or different regional controls.

Advantages:

- Cloud Run can use its attached service account and Application Default Credentials.
- No long-lived Gemini API key is required by the container.
- IAM and Google Cloud audit controls are unified.

Migration requirements:

- Confirm the chosen model is available in the required Vertex location.
- Preserve the provider-neutral service contract.
- Add chat and speech contract tests.
- Compare structured output and thinking behavior.
- Re-measure latency and cost.
- Roll out as a new revision.

Do not replace the working Gemini Developer API adapter without testing feature parity.

### 20.4 Provider selection

Provider selection should remain fleet configuration, not a firmware option.

Current capabilities:

| Provider | Chat | Listen speech |
|---|---:|---:|
| Fake | Yes | Yes, deterministic |
| Gemini | Yes | Yes |
| OpenAI | Yes | No |

Do not automatically fail over to a more expensive provider. Operations can switch a tested provider manually during an outage.

## 21. Privacy and logging

### 21.1 Content that must not be logged

- Chat prompt.
- Chat response.
- Transcript.
- Display text.
- Audio bytes or base64.
- Wi-Fi credentials.
- Device secret.
- Provider key.
- Raw Authorization header.
- Full request or response body.

### 21.2 Safe structured log fields

~~~json
{
  "severity": "INFO",
  "event": "speech_completed",
  "request_id": "uuid",
  "device_hash": "short-pseudonymous-hash",
  "revision": "git-sha",
  "provider": "gemini",
  "model": "gemini-3.5-flash-lite",
  "status_code": 200,
  "latency_ms": 1830,
  "provider_latency_ms": 1420,
  "audio_duration_ms": 3360,
  "audio_peak": 3637,
  "audio_rms_bucket": "healthy",
  "input_tokens": 0,
  "output_tokens": 0,
  "error_code": null
}
~~~

Hash or pseudonymize device IDs in routine logs. Keep any mapping outside log storage.

### 21.3 Retention

Define separate policies:

- Cloud request logs.
- Application logs.
- Security audit logs.
- Firestore idempotency results.
- Aggregate metrics.
- Device status/history.

Short-lived encrypted idempotency response storage is still retention and must be disclosed.

Cloud Run automatically creates request logs. Use Logging exclusions and retention settings deliberately; do not assume application no-content logging disables platform request logs.

### 21.4 Provider disclosure

Users must be told that cloud features send:

- Gesture prompt text for AI Chat, when enabled.
- Microphone audio for Listen.
- Recent chat history when chat is enabled.

The provider's data-use terms depend on account tier and service. Revalidate them before a pilot or sale.

## 22. Observability and SLOs

Cloud Run integrates with Cloud Logging, Cloud Monitoring, Error Reporting, and platform metrics.

### 22.1 Metrics

Record without content:

- Requests by endpoint and result.
- HMAC failures.
- Nonce replays.
- Revoked-device attempts.
- Quota rejections.
- Provider calls and errors.
- Provider latency.
- Total backend latency.
- Time to first chat delta.
- Speech audio duration and non-sensitive signal quality buckets.
- Input and output tokens.
- Estimated provider cost.
- Active Cloud Run instances.
- Cold starts.
- Firestore transaction retries/errors.
- Idempotency hits.
- Response truncation.
- Cancellation.

Use distribution/histogram metrics for latency, not only a sum.

### 22.2 Starting objectives

| Objective | Pilot target | Production target |
|---|---:|---:|
| Backend availability excluding provider | 99.5 percent | 99.9 percent |
| Chat first visible text from gesture finish | p50 at most 2.5 s | p50 at most 2.5 s, p95 at most 5 s |
| Short chat completion | p50 at most 6 s | p50 at most 6 s |
| Speech result after release | Measure first | p50 at most 4 s, p95 at most 10 s |
| Backend internal 5xx | Below 2 percent | Below 1 percent |
| Duplicate provider charges for one request ID | Zero | Zero |
| Replay acceptance | Zero | Zero |

Provider outage time must be reported separately from backend availability.

### 22.3 Alerts

Create alerts for:

- Uptime check failure.
- 5xx above 5 percent for five minutes.
- p95 latency above the UX threshold.
- Container startup failures.
- No healthy instances.
- Provider 401/403, likely invalid key.
- Provider 429/quota.
- Firestore transaction or permission errors.
- Memory above 80 percent or OOM restarts.
- Maximum instance saturation.
- Sudden authentication-failure spike.
- Daily provider spend anomaly.

/healthz alone is insufficient. Add an external signed synthetic request using the fake provider in staging and a low-rate real provider check in production.

## 23. Scaling, concurrency, and latency

Cloud Run can process concurrent requests in one instance. The platform default of 80 is not automatically the correct application value.

Why start at 20:

- A speech request can hold up to 640000 input bytes.
- Gemini speech conversion creates WAV/base64 and provider response buffers.
- Chat streaming holds a request slot until completion.
- Firestore and provider HTTP pools need bounds.
- Lower concurrency limits noisy-neighbor latency.

Load test at concurrency 5, 10, 20, and 40. Measure:

- p50/p95/p99 latency.
- Memory peak.
- Event-loop delay.
- Provider rate errors.
- Firestore contention.
- Connection pool exhaustion.
- Stream disconnects.
- Cost per successful request.

Do not increase maximum instances above one until Firestore state is live.

### 23.1 Firestore versus Redis

| Property | Firestore | Memorystore Redis |
|---|---|---|
| Idle cost | Usage-based | Baseline instance cost |
| VPC requirement | No for normal client API | Yes |
| Transactions | Yes | Atomic commands/scripts |
| TTL cleanup | Yes, asynchronous | Native precise expiry |
| Device registry | Good | Poor as source of truth |
| Nonce/idempotency speed | Adequate for pilot/commercial start | Better at high throughput |
| Operational complexity | Low | Higher |

Start with Firestore. Add Redis only after measured Firestore latency/contention justifies it. Firestore remains the durable device/quota source even if Redis becomes the short-lived nonce/cache layer.

### 23.2 Streaming

/v1/chat/turn uses chunked NDJSON. Preserve:

- One start event.
- UTF-8-safe delta events.
- One done or error terminal event.
- Proxy buffering disabled where applicable.
- Cancellation propagation to the provider.
- No automatic resubmit after acknowledgement.

Cloud Run supports long requests and streaming mechanisms, but the device and application deadlines are much shorter and should remain the controlling UX limits.

## 24. CI/CD and release management

Recommended pipeline:

~~~mermaid
flowchart LR
    PR["GitHub pull request"] --> Tests["pytest + lint + security checks"]
    Tests --> Review["Human review"]
    Review --> Merge["Protected deployment branch"]
    Merge --> Build["Cloud Build"]
    Build --> Image["Artifact Registry image by commit SHA"]
    Image --> Stage["Cloud Run staging revision"]
    Stage --> Smoke["Signed smoke + load sample"]
    Smoke --> Approve["Manual production approval"]
    Approve --> Prod["Cloud Run production revision"]
    Prod --> Observe["Metrics + rollback gate"]
~~~

### 24.1 Use Cloud Build GitHub triggers

Connect the GitHub repository through the Cloud Build GitHub App.

Trigger policy:

- Pull request: tests only.
- feature branch: optional development service.
- release/staging branch: deploy staging.
- signed release tag or manual approval: deploy production.

Cloud Build should:

1. Build the backend test image.
2. Run pytest.
3. Run dependency and secret scanning.
4. Build the runtime Docker image.
5. Push an immutable image tagged with commit SHA.
6. Deploy a no-traffic or staging revision.
7. Run health and signed smoke tests.
8. Shift traffic after approval.

### 24.2 Identities

Use separate least-privilege identities:

- Runtime service account.
- Build service account.
- Production deploy service account.
- Human administrators.

If GitHub Actions is used instead, authenticate with Workload Identity Federation and short-lived OIDC credentials. Never store a Google service-account JSON key in GitHub Secrets.

### 24.3 Release metadata

Attach:

- Git commit SHA.
- Backend semantic version.
- Provider adapter version.
- Firestore schema version.
- Protocol version.
- Deployment timestamp.
- Container image digest.

Expose non-sensitive version metadata in /healthz or /version.

### 24.4 Rollout

With shared state:

1. Deploy revision with no traffic.
2. Run smoke tests against a revision tag.
3. Send 1 to 5 percent traffic.
4. Observe errors and latency.
5. Increase gradually.
6. Roll back immediately on auth, state, or provider regression.

Cloud Run supports revision traffic splitting and rollback. Do not split traffic while state remains process-local.

## 25. Cost model and controls

Prices change. Values below were verified on 2026-08-19 and must be rechecked before launch.

### 25.1 Gemini chat

Gemini 3.5 Flash-Lite standard paid pricing at verification:

- Input: USD 0.30 per million tokens.
- Output including thinking: USD 2.50 per million tokens.

For 800 input and 120 output tokens:

~~~text
Input  = 800 / 1,000,000 x $0.30 = $0.00024
Output = 120 / 1,000,000 x $2.50 = $0.00030
Total  = approximately $0.00054 per chat turn
~~~

This excludes Cloud Run, Firestore, logging, networking, and any speech audio tokenization.

Speech cost must be measured with real request token usage. Do not reuse the text-only estimate.

### 25.2 Cloud Run

- Minimum zero: mostly request-driven cost and possible cold starts.
- Minimum one: idle baseline cost and steadier first-request latency.
- Singapore uses region-specific pricing.
- Maximum instances limits blast radius but may reject requests when all capacity is busy.

Use the official Cloud Run pricing calculator with actual CPU, memory, region, min instances, request duration, and traffic.

### 25.3 Secret Manager

At verification, the first six active versions and first 10000 access operations per billing account per month were free. Cloud Run environment-variable secrets are fetched at instance startup, not once per feature request.

Keep only necessary active versions and pin versions.

### 25.4 Firestore

Firestore charges for document reads, writes, deletes, storage, and network. The default database has a daily free quota, including 50000 reads and 20000 writes at verification. TTL deletes are billed.

One authenticated request can cause several operations:

- Device read.
- Nonce write.
- Quota transaction read/write.
- Idempotency reservation read/write.
- Completion update.

Estimate from real traces, not only number of user turns.

### 25.5 Cloud Armor and load balancer

Cloud Armor, policy rules, requests, and the external load balancer add cost. Add them when public abuse risk and commercial reliability justify the fixed complexity. Do not expose a commercial fleet indefinitely without edge protection.

### 25.6 Budget controls

Create:

- Monthly project budget.
- Alerts at 50, 80, 100, and forecasted 100 percent.
- Gemini API quota.
- Cloud Run max instances.
- Per-device monthly turn quota.
- Fleet-wide daily provider-spend limit.
- Alert on spend anomalies.

A Google Cloud budget alert is not an automatic spending cap. Use programmatic notifications or explicit service/provider limits for enforcement.

## 26. Backup, recovery, and availability

### 26.1 What must be recoverable

- Infrastructure configuration.
- Cloud Run deployment configuration.
- Secret version references.
- Device registry.
- Revocation/status data.
- Quota policy.
- Firestore schema/indexes/TTL policy.
- KMS key references.
- CI/CD configuration.

Prompts, transcripts, and audio should not be added to backups by accident.

### 26.2 Recovery strategy

- Store infrastructure in Terraform.
- Keep container images by immutable digest.
- Keep at least one known-good Cloud Run revision.
- Pin secret versions.
- Enable appropriate Firestore backup or point-in-time recovery after privacy review.
- Test restoration in staging.
- Document who can roll back and revoke devices.

### 26.3 Starting objectives

Suggested:

- Pilot RTO: four hours.
- Production RTO: one hour.
- Device registry RPO: near zero with managed transactional writes.
- Idempotency RPO: temporary state may be lost only according to documented retry behavior.

### 26.4 Regional outage

Start single-region. A second region introduces:

- Global load balancing.
- Multi-region or replicated state design.
- Provider and secret regional considerations.
- Higher cost.
- More complicated consistency and rollout.

Add it only after a business availability requirement, not by default.

## 27. Test plan

### 27.1 Existing tests

Run:

~~~powershell
cd D:\BKI26\Recognize-signlanguage-ver2\backend
.\.venv\Scripts\python.exe -m pytest -q
~~~

Current baseline: 23 passing tests.

### 27.2 Add before Firestore rollout

- Device registry active/suspended/revoked.
- Encrypted-key decrypt and failure.
- Atomic nonce duplicate race.
- Expired nonce before TTL deletion.
- Atomic quota at the exact limit with concurrent workers.
- Idempotency race across two backend instances.
- Same request ID with different body hash.
- Completed response replay or strict-retention response.
- Firestore transient failure.
- KMS permission failure.
- Startup/readiness dependency failure.

Use the Firestore emulator for most automated tests and a dedicated staging database for integration tests.

### 27.3 Cloud integration

- Source build succeeds from a clean checkout.
- Container runs as non-root.
- Required secret version missing prevents startup.
- /healthz and /readyz behavior.
- Valid signed chat.
- Valid signed speech.
- Invalid signature.
- Stale timestamp.
- Replayed nonce.
- Oversized chunked body.
- Cancelled streaming client.
- Provider timeout.
- Provider 429.
- Revision rollback.
- Scale from zero.
- Two or more instances with shared idempotency.

### 27.4 Hardware-cloud

- ESP32 trusts run.app/custom certificate.
- SNTP after captive portal.
- Cloud endpoint persists through laptop shutdown.
- Weak Wi-Fi request behavior.
- Chat NDJSON split UTF-8.
- Speech response at maximum JSON size.
- VPN/router variants.
- Device reboot during request.
- Cloud revision switch during request.
- Revoked device rejection.

### 27.5 Load

Use k6 or Locust from a controlled environment with synthetic device credentials and fake provider first.

Stages:

1. 10 concurrent requests.
2. 100 concurrent requests.
3. 1000 concurrent streaming turns only after shared state.

Never load-test the real paid provider accidentally. Separate the backend capacity test from the provider capacity test.

## 28. Implementation roadmap

### Phase 0: documentation and billing safety

- Review this guide.
- Rotate any exposed Gemini key.
- Create cloud project and budget.
- Decide dev/staging/prod naming.
- Confirm current source branch.

Exit: no secret is in Git and budget alerts exist.

### Phase 1: cloud pilot with current code

- Create runtime service account.
- Create pinned Secret Manager versions.
- Deploy max-instances one.
- Configure Cloud Run URL on device.
- Verify Listen after laptop shutdown.
- Record latency and errors.

Exit: at least twenty successful device-to-cloud turns without a local server.

### Phase 2: basic hardening

- Add bounded body streaming.
- Add /readyz.
- Disable public docs/metrics.
- Add structured content-free logs.
- Align timeouts.
- Lock dependencies.
- Add Cloud Build tests.

Exit: repeatable staging deployment and safe diagnostics.

### Phase 3: shared production state

- Implement Firestore device registry.
- Implement atomic nonce, quota, and request stores.
- Add KMS encryption for device keys.
- Add TTL policies.
- Test multi-instance races.
- Increase max instances to three only after passing.

Exit: restarts and two instances preserve auth, quota, and idempotency correctness.

### Phase 4: manufacturing and edge

- Build onboarding/revocation service.
- Remove serial secret exposure from production.
- Add HTTPS load balancer and Cloud Armor.
- Restrict Cloud Run ingress.
- Add custom domain.
- Add signed firmware endpoint configuration.

Exit: pilot devices can be provisioned, revoked, and operated without developer secrets.

### Phase 5: commercial operations

- Accessibility pilot.
- Privacy and provider review.
- SLO alerts.
- Incident and rollback runbooks.
- Backups and recovery test.
- Cost forecast and subscription policy.
- Signed OTA rollout process.

Exit: launch gate is approved by engineering, security, accessibility, and product owners.

## 29. Immediate next actions

Do these in order:

1. Create a Google Cloud development project with billing.
2. Create a small monthly budget and alerts.
3. Open Cloud Shell.
4. Clone the feature/two-way-conversation branch.
5. Enable Cloud Run, Cloud Build, Artifact Registry, and Secret Manager.
6. Create the dedicated runtime service account.
7. Rotate the Gemini key if it has ever appeared in a screenshot.
8. Store the new key and pilot device JSON in Secret Manager version 1.
9. Grant the runtime service account access to only those secrets.
10. Deploy min zero/max one first.
11. Set the cloud speech endpoint through the serial console.
12. Verify Listen.
13. Turn off the laptop and verify again.
14. Switch min instances to one only if cold-start latency harms the demonstration.
15. Begin Phase 2 rather than increasing max instances.

## 30. Troubleshooting

### Cloud Run builds but will not start

- Check Cloud Run revision logs.
- Confirm Secret Manager permission for the runtime service account.
- Confirm pinned secret versions exist and are enabled.
- Validate AURA_DEVICE_SECRETS JSON.
- Confirm Dockerfile sees PORT.
- Confirm provider value is fake, gemini, or openai.

### /healthz works but Listen returns 401

- Health does not test HMAC.
- Confirm the exact device ID and NVS secret.
- Confirm the correct device registry secret version is deployed.
- Confirm ESP32 time is synchronized.
- Confirm /v1/speech/interpret is the signed path.
- Confirm body is unchanged after hashing.

### /healthz works but Listen returns 503

- Confirm Gemini key validity.
- Confirm model availability for that API project.
- Confirm AURA_PROVIDER=gemini.
- Open Cloud Logging for the sanitized provider detail.
- OpenAI does not support current speech interpretation.

### Device cannot connect

- Use the HTTPS status.url from Cloud Run.
- Include the complete endpoint path.
- Confirm public pilot invocation is enabled.
- Confirm ESP32 has Internet, DNS, and time.
- Confirm TLS verification remains enabled.
- Do not use a Cloud Shell preview URL.

### First request is slow

- Minimum zero may cold start.
- Test minimum one.
- Keep the image small.
- Avoid network initialization at first request.
- Measure provider time separately from container start.

### Requests disappear after deployment

- Inspect revision traffic.
- Confirm the latest revision receives traffic.
- Check readiness/startup failure.
- Check secret permissions.
- Roll back to a known-good revision.

### Quota resets unexpectedly

- This is expected with current in-memory pilot state after a restart.
- Implement Firestore before treating quota as commercial enforcement.

### Duplicate provider calls

- One-instance in-memory idempotency cannot survive restart.
- Confirm device reuses request ID but generates a fresh nonce.
- Implement Firestore transactional reservation.

### Cloud bill is larger than expected

- Check minimum instances.
- Check request duration and concurrency.
- Check Cloud Logging ingestion/retention.
- Check provider token/audio usage.
- Check Cloud Armor/load balancer resources.
- Check Firestore operations and TTL deletes.
- Review billing anomalies and max-instances.

## 31. Definition of completely cloud-based

The system is operationally cloud-based when:

- No local Uvicorn process is running.
- No port 8000 LAN address is configured.
- ESP32 uses a permanent HTTPS Cloud Run or custom-domain URL.
- Provider secrets exist only in cloud secret storage.
- Device authentication succeeds against the cloud registry.
- Cloud logs and metrics are visible.
- A request succeeds after every development PC is shut down.

The system is production cloud-ready only when:

- Shared state survives restarts and scales across instances.
- Device onboarding, revocation, and key rotation exist.
- Body and rate limits protect the service.
- Public diagnostics are hardened.
- CI/CD, rollback, monitoring, budgets, and recovery are tested.
- Privacy and accessibility reviews are complete.

## 32. Official references

Google Cloud:

- [Deploy Cloud Run services from source](https://cloud.google.com/run/docs/deploying-source-code)
- [gcloud run deploy reference](https://cloud.google.com/sdk/gcloud/reference/run/deploy)
- [Cloud Run locations](https://cloud.google.com/run/docs/locations)
- [Cloud Run configuration](https://cloud.google.com/run/docs/configuring)
- [Cloud Run quotas and limits](https://cloud.google.com/run/quotas)
- [Cloud Run concurrency guidance](https://cloud.google.com/run/docs/tips/general)
- [Cloud Run secrets](https://cloud.google.com/run/docs/configuring/services/secrets)
- [Cloud Run health checks](https://cloud.google.com/run/docs/configuring/healthchecks)
- [Cloud Run logging](https://cloud.google.com/run/docs/logging)
- [Cloud Run monitoring](https://cloud.google.com/run/docs/monitoring)
- [Cloud Run revision rollout and rollback](https://cloud.google.com/run/docs/rollouts-rollbacks-traffic-migration)
- [Cloud Run pricing](https://cloud.google.com/run/pricing)
- [Secret Manager best practices](https://cloud.google.com/secret-manager/docs/best-practices)
- [Secret Manager pricing](https://cloud.google.com/secret-manager/pricing)
- [Firestore transactions](https://cloud.google.com/firestore/docs/manage-data/transactions)
- [Firestore TTL](https://cloud.google.com/firestore/docs/ttl)
- [Firestore pricing](https://cloud.google.com/firestore/pricing)
- [Cloud KMS envelope encryption](https://cloud.google.com/kms/docs/envelope-encryption)
- [Cloud Armor with Cloud Run](https://cloud.google.com/armor/docs/integrating-cloud-armor)
- [Cloud Armor rate limiting](https://cloud.google.com/armor/docs/rate-limiting-overview)
- [Cloud Billing budgets](https://cloud.google.com/billing/docs/how-to/budgets)
- [Cloud Build GitHub automation](https://cloud.google.com/build/docs/automate-builds)
- [Cloud Build deployment to Cloud Run](https://cloud.google.com/build/docs/deploying-builds/deploy-cloud-run)
- [Workload Identity Federation for deployment pipelines](https://cloud.google.com/iam/docs/workload-identity-federation-with-deployment-pipelines)

Gemini:

- [Gemini API pricing](https://ai.google.dev/gemini-api/docs/pricing)

Project:

- **ANTIGRAVITY_HANDOFF.md**
- **backend/README.md**
- **backend/Dockerfile**
- **backend/aura_backend/main.py**
- **backend/aura_backend/config.py**
- **backend/aura_backend/auth.py**
- **esp32s3_amoled/main/Kconfig.projbuild**
- **esp32s3_amoled/docs/TWO_WAY_CONVERSATION.md**

## 33. Maintenance rule

Update this guide whenever any of these change:

- Cloud provider or region.
- Service URL strategy.
- Endpoint path or HMAC canonicalization.
- Provider model or pricing.
- Secret version policy.
- State-store implementation.
- Device onboarding.
- Quota semantics.
- Data retention.
- Cloud Run scaling, timeout, CPU, or memory.
- CI/CD release process.
- Firmware timeout or TLS behavior.

Recheck every external price and CLI command immediately before a production launch.
