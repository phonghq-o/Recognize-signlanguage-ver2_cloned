# AURA Project AI Index & Architecture Map

> **Note for AI Coding Assistants (OpenCode, Claude, ChatGPT):**
> To conserve context window and prevent exceeding API Tokens Per Minute (TPM) limits:
> - **DO NOT** scan the whole repository or run open-ended searches across `tools/`, datasets, or `.venv`.
> - Use the table below to jump directly to the specific file required for your task.

---

## 1. System Specifications & Product Architecture
- Location: `Recognize-signlanguage-ver2/docs/system_spec/`
  - `01_executive_overview.md`: Project purpose, hardware topology, assistive sign language goals.
  - `02_embedded_firmware_architecture.md`: ESP32-S3 AMOLED + ESP32-C6 glove subsystem architecture.
  - `03_cloud_backend_architecture.md`: FastAPI, OpenAI GPT-4o, HMAC authentication, WebSockets.
  - `04_machine_learning_pipeline.md`: 1D-CNN + LSTM / TFLite Micro model, quantization, 11-feature window.
  - `05_two_way_communication_ux.md`: "I Sign" local phrase composer vs "AI Assist" vs "Listen".
  - `06_security_privacy_deployment.md`: Secrets, offline local mode, OTA updates.
  - `07_verification_testing_matrix.md`: Hardware test plans, latency budgets, validation scripts.
  - `08_glossary_quick_reference.md`: Key terms, pinouts, command cheatsheet.

---

## 2. Embedded Firmware (ESP32-S3 AMOLED)
- Root: `Recognize-signlanguage-ver2/esp32s3_amoled/main/`
  - `app_main.cpp`: Hardware initialization, power amplifier (GPIO 46), FreeRTOS task spawns.
  - `services/services_imu.cpp`: QMI8658 6-axis IMU polling (50Hz), Kalman filtering, calls `push_sample()`.
  - `services/services_flexsensor.cpp`: UART1 receiver (TX=42, RX=41) for glove ADC flex values.
  - `services/ai_model/prepare_data.c`: 50-frame x 11-feature sliding window buffer, neutral activity detection.
  - `services/services_ai.cpp`: TensorFlow Lite Micro inference loop (~90ms), label classification (0-9).
  - `services/services_utterance.cpp`: Sentence composer (stable prediction count=2, 1.0s neutral release endpoint).
  - `services/services_chat.cpp`: Handles local speech (`CHAT_SERVICE_DIRECT_COMMUNICATION`) and cloud assistant.
  - `services/services_audio.cpp` & `drivers/drivers_es8311.cpp`: ES8311 I2S audio codec driver and PCM playback.
  - `services/services_debug_console.cpp`: USB serial CLI (`audio play <id>`, `audio vol <val>`, `audio status`).
  - `app/ai_app.c`: LVGL AMOLED touch UI (I Sign, Listen, AI Chat tabs).

---

## 3. Glove Sensor Firmware (ESP32-C6 Preprocessing)
- Root: `Recognize-signlanguage-ver2/esp32c6_preprocessing/main/`
  - `main.c`: 5-channel ADC polling (GPIO 1-5), CRC16 checksum, binary packet transmission over UART at 115200 / 500000 baud.

---

## 4. Cloud Backend (FastAPI + AI Service)
- Root: `Recognize-signlanguage-ver2/backend/aura_backend/`
  - `main.py`: FastAPI application entrypoint, CORS, exception handlers.
  - `routes/`:
    - `chat.py`: `POST /v1/chat/turn` (HMAC authentication, conversation LLM).
    - `speech.py`: `POST /v1/speech/interpret` (Audio transcription, animation token generator).
    - `health.py`: `GET /healthz`.
  - `services/`:
    - `provider.py`: OpenAI / Fake LLM provider wrapper.
    - `auth.py`: HMAC-SHA256 signature verification.
    - `token_budget.py`: Token usage tracker.

---

## 5. Machine Learning & Models
- Root: `Recognize-signlanguage-ver2/Machine_learning_model/Tiny_ML_QAT/`
  - Model: 1D-CNN + LSTM quantized to INT8 / FP32 (`model_qat_64.tflite`).
  - Input: 50 time steps x 11 features (ax, ay, az, gx, gy, gz, flex1..flex5).
  - Output: 10 classes (`0: Free`, `1: Hold`, `2: Happy`, `3: Hello`, `4: I`, `5: Meet`, `6: Name`, `7: You`, `8: Thank you`, `9: Good bye`).
