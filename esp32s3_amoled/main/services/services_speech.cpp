#include "services_speech.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "cJSON.h"
#include "drivers_es8311.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "services_audio.h"
#include "services_lcd.h"
#include "services_wifi.h"

namespace {

static const char *TAG = "AURA_SPEECH";
static constexpr const char *SPEECH_PATH = "/v1/speech/interpret";
static constexpr uint32_t DEFAULT_SAMPLE_RATE = 16000;
static constexpr uint32_t DEFAULT_MAX_RECORDING_MS = 10000;
static constexpr uint32_t DEFAULT_TIMEOUT_MS = 25000;
static constexpr size_t STEREO_READ_BYTES = 2048;
// A successful speech response carries both transcript and display text.
// Each may contain up to 600 UTF-8 characters, so a 3 KiB transport buffer
// can overflow on perfectly valid non-ASCII output before the UI's own text
// cap applies. This context is allocated from PSRAM during upload.
static constexpr size_t RESPONSE_BYTES = 8192;
static constexpr size_t MIN_PCM_BYTES = 8000;
static constexpr unsigned SPEECH_HTTP_ATTEMPTS = 2;
static constexpr uint32_t SPEECH_RETRY_DELAY_MS = 1200;

enum class SpeechCommand : uint8_t {
    Start,
    Stop,
    Cancel,
};

typedef struct {
    char body[RESPONSE_BYTES];
    size_t length;
    bool overflow;
    bool connected;
    bool headers_sent;
    esp_err_t tls_error;
    int mbedtls_error;
    int tls_flags;
} SpeechHttpContext;

static SpeechServiceConfig s_cfg = {};
static char s_backend_url[256] = {};
static char s_configured_secret[65] = {};
static TaskHandle_t s_task = nullptr;
static QueueHandle_t s_command_queue = nullptr;
static SemaphoreHandle_t s_mutex = nullptr;
static bool s_busy = false;
static bool s_recording = false;
static volatile bool s_cancel_requested = false;

static void log_startup_heap(const char *stage)
{
    ESP_LOGI(TAG,
             "%s: internal_free=%u internal_largest=%u psram_free=%u psram_largest=%u",
             stage,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

static void post_event(ChatUiEventType type,
                       ChatUiState state,
                       const char *text,
                       uint8_t progress = 0)
{
    ChatUiEvent event = {};
    event.type = type;
    event.state = state;
    event.progress_percent = progress;
    if (text != nullptr) {
        strlcpy(event.text, text, sizeof(event.text));
    }
    lcd_service_post_chat_event(&event);
}

static bool backend_url_is_valid(const char *url)
{
    if (url == nullptr || url[0] == '\0') {
        return false;
    }
    const bool scheme = strncmp(url, "https://", 8) == 0 ||
                        strncmp(url, "http://", 7) == 0;
    const size_t url_len = strlen(url);
    const size_t path_len = strlen(SPEECH_PATH);
    return scheme && url_len < sizeof(s_backend_url) && url_len >= path_len &&
           strcmp(url + url_len - path_len, SPEECH_PATH) == 0;
}

static void random_hex(char *out, size_t byte_count)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < byte_count; ++i) {
        const uint8_t value = static_cast<uint8_t>(esp_random());
        out[i * 2] = hex[value >> 4];
        out[i * 2 + 1] = hex[value & 0x0f];
    }
    out[byte_count * 2] = '\0';
}

static void make_uuid(char out[37])
{
    uint8_t bytes[16] = {};
    esp_fill_random(bytes, sizeof(bytes));
    bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0f) | 0x40);
    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3f) | 0x80);
    snprintf(out,
             37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             bytes[0], bytes[1], bytes[2], bytes[3],
             bytes[4], bytes[5], bytes[6], bytes[7],
             bytes[8], bytes[9], bytes[10], bytes[11],
             bytes[12], bytes[13], bytes[14], bytes[15]);
}

static void sha256_hex(const uint8_t *data, size_t length, char out[65])
{
    uint8_t digest[32] = {};
    mbedtls_sha256(data, length, digest, 0);
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(digest); ++i) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    out[64] = '\0';
}

static bool hmac_hex(const char *secret, const char *message, char out[65])
{
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (info == nullptr) {
        return false;
    }
    uint8_t digest[32] = {};
    if (mbedtls_md_hmac(info,
                        reinterpret_cast<const unsigned char *>(secret),
                        strlen(secret),
                        reinterpret_cast<const unsigned char *>(message),
                        strlen(message),
                        digest) != 0) {
        return false;
    }
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(digest); ++i) {
        out[i * 2] = hex[digest[i] >> 4];
        out[i * 2 + 1] = hex[digest[i] & 0x0f];
    }
    out[64] = '\0';
    return true;
}

static bool make_authorization(const char *method,
                               const char *path,
                               const uint8_t *body,
                               size_t body_length,
                               char request_id[37],
                               char authorization[192])
{
    if (request_id[0] == '\0') {
        make_uuid(request_id);
    }
    const uint8_t empty = 0;
    char body_hash[65] = {};
    sha256_hex(body != nullptr ? body : &empty, body_length, body_hash);
    const time_t now = time(nullptr);
    char timestamp[24] = {};
    snprintf(timestamp, sizeof(timestamp), "%lld", static_cast<long long>(now));
    char nonce[33] = {};
    random_hex(nonce, 16);
    char canonical[320] = {};
    snprintf(canonical,
             sizeof(canonical),
             "%s\n%s\n%s\n%s\n%s",
             method,
             path,
             timestamp,
             nonce,
             body_hash);
    const char *secret = s_configured_secret[0] != '\0'
                             ? s_configured_secret
                             : wifi_service_device_secret();
    char signature[65] = {};
    if (secret == nullptr || secret[0] == '\0' ||
        !hmac_hex(secret, canonical, signature)) {
        return false;
    }
    snprintf(authorization,
             192,
             "AURA-HMAC %s:%s:%s:%s",
             wifi_service_device_id(),
             timestamp,
             nonce,
             signature);
    return true;
}

static esp_err_t http_event_handler(esp_http_client_event_t *event)
{
    auto *context = static_cast<SpeechHttpContext *>(event->user_data);
    if (context != nullptr) {
        if (event->event_id == HTTP_EVENT_ON_CONNECTED) {
            context->connected = true;
        } else if (event->event_id == HTTP_EVENT_HEADERS_SENT) {
            context->headers_sent = true;
        } else if (event->event_id == HTTP_EVENT_DISCONNECTED && event->data != nullptr) {
            context->tls_error = esp_tls_get_and_clear_last_error(
                static_cast<esp_tls_error_handle_t>(event->data),
                &context->mbedtls_error,
                &context->tls_flags);
        }
    }
    if (s_cancel_requested) {
        return ESP_FAIL;
    }
    if (context == nullptr || event->event_id != HTTP_EVENT_ON_DATA ||
        event->data == nullptr || event->data_len <= 0) {
        return ESP_OK;
    }
    const size_t available = sizeof(context->body) - 1 - context->length;
    const size_t incoming = static_cast<size_t>(event->data_len);
    const size_t accepted = std::min(available, incoming);
    if (accepted > 0) {
        memcpy(context->body + context->length, event->data, accepted);
        context->length += accepted;
        context->body[context->length] = '\0';
    }
    if (accepted < incoming) {
        context->overflow = true;
    }
    return ESP_OK;
}

static bool speech_http_status_is_retriable(int status)
{
    return status == 408 || status == 425 || status == 429 || status >= 500;
}

static void post_final_transport_error(esp_err_t result,
                                       const SpeechHttpContext &context)
{
    if (s_cancel_requested) {
        return;
    }
    if (result == ESP_ERR_TIMEOUT) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_ERROR,
                   "Speech service timed out. Please try again.");
    } else if (context.mbedtls_error == MBEDTLS_ERR_SSL_CONN_EOF) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_ERROR,
                   "Speech server closed the connection. Please try again.");
    } else {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_ERROR,
                   "Speech network connection failed. Please try again.");
    }
}

static bool process_response(const SpeechHttpContext &context)
{
    if (context.length == 0 || context.overflow) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_ERROR,
                   context.overflow ? "Speech response was too large" : "Speech response was empty");
        return false;
    }
    cJSON *root = cJSON_ParseWithLength(context.body, context.length);
    if (root == nullptr) {
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "Speech response was invalid");
        return false;
    }
    const cJSON *error_code = cJSON_GetObjectItemCaseSensitive(root, "code");
    if (cJSON_IsString(error_code)) {
        const cJSON *message = cJSON_GetObjectItemCaseSensitive(root, "message");
        char error[AURA_CHAT_TEXT_MAX] = {};
        snprintf(error,
                 sizeof(error),
                 "%s%s%s",
                 error_code->valuestring,
                 cJSON_IsString(message) ? ": " : "",
                 cJSON_IsString(message) ? message->valuestring : "");
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, error);
        cJSON_Delete(root);
        return false;
    }

    const cJSON *transcript = cJSON_GetObjectItemCaseSensitive(root, "transcript");
    const cJSON *display = cJSON_GetObjectItemCaseSensitive(root, "display_text");
    const cJSON *tokens = cJSON_GetObjectItemCaseSensitive(root, "animation_tokens");
    if (!cJSON_IsString(transcript) || transcript->valuestring == nullptr) {
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "No speech was recognized");
        cJSON_Delete(root);
        return false;
    }
    post_event(CHAT_UI_EVENT_SPEECH_TRANSCRIPT,
               CHAT_UI_TRANSCRIBING,
               transcript->valuestring);
    post_event(CHAT_UI_EVENT_SPEECH_DISPLAY,
               CHAT_UI_READY,
               cJSON_IsString(display) && display->valuestring != nullptr
                   ? display->valuestring
                   : transcript->valuestring);

    char animation_text[AURA_CHAT_TEXT_MAX] = {};
    if (cJSON_IsArray(tokens)) {
        const cJSON *token = nullptr;
        cJSON_ArrayForEach(token, tokens) {
            if (!cJSON_IsString(token) || token->valuestring == nullptr) {
                continue;
            }
            if (animation_text[0] != '\0') {
                strlcat(animation_text, " ", sizeof(animation_text));
            }
            strlcat(animation_text, token->valuestring, sizeof(animation_text));
        }
    }
    if (animation_text[0] != '\0') {
        post_event(CHAT_UI_EVENT_PLAY_ANIMATION,
                   CHAT_UI_ANIMATING,
                   animation_text);
    } else {
        post_event(CHAT_UI_EVENT_STATE,
                   CHAT_UI_READY,
                   "No matching animation; read the transcript");
    }
    cJSON_Delete(root);
    return true;
}

static bool upload_audio(const uint8_t *pcm, size_t pcm_bytes)
{
    if (!wifi_service_wait_connected(pdMS_TO_TICKS(15000))) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_OFFLINE,
                   "Connect Wi-Fi, then try Listen again");
        return false;
    }
    if (!wifi_service_wait_time_synced(pdMS_TO_TICKS(20000))) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_ERROR,
                   "Clock sync failed. Check internet access");
        return false;
    }

    auto *context = static_cast<SpeechHttpContext *>(
        heap_caps_calloc(1, sizeof(SpeechHttpContext), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (context == nullptr) {
        context = static_cast<SpeechHttpContext *>(
            heap_caps_calloc(1, sizeof(SpeechHttpContext), MALLOC_CAP_8BIT));
    }
    if (context == nullptr) {
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "No memory for speech response");
        return false;
    }

    char request_id[37] = {};
    char sample_rate[16] = {};
    snprintf(sample_rate, sizeof(sample_rate), "%u", (unsigned)s_cfg.sample_rate);
    bool success = false;
    for (unsigned attempt = 1; attempt <= SPEECH_HTTP_ATTEMPTS; ++attempt) {
        memset(context, 0, sizeof(*context));
        char authorization[192] = {};
        if (!make_authorization("POST",
                                SPEECH_PATH,
                                pcm,
                                pcm_bytes,
                                request_id,
                                authorization)) {
            post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "Device authentication unavailable");
            break;
        }

        esp_http_client_config_t config = {};
        config.url = s_backend_url;
        config.method = HTTP_METHOD_POST;
        config.timeout_ms = s_cfg.request_timeout_ms;
        config.event_handler = http_event_handler;
        config.user_data = context;
        config.crt_bundle_attach = esp_crt_bundle_attach;
        config.keep_alive_enable = false;
        config.buffer_size_tx = 1024;
        ESP_LOGI(TAG,
                 "Speech HTTPS attempt %u/%u: bytes=%u timeout=%ums internal_free=%u "
                 "internal_largest=%u psram_free=%u psram_largest=%u",
                 attempt,
                 SPEECH_HTTP_ATTEMPTS,
                 (unsigned)pcm_bytes,
                 (unsigned)s_cfg.request_timeout_ms,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (client == nullptr) {
            ESP_LOGE(TAG, "Could not create speech HTTP client on attempt %u", attempt);
            if (attempt == SPEECH_HTTP_ATTEMPTS) {
                post_event(CHAT_UI_EVENT_ERROR,
                           CHAT_UI_ERROR,
                           "Could not create speech request. Restart device.");
            }
        } else {
            esp_http_client_set_header(client, "Content-Type", "application/octet-stream");
            esp_http_client_set_header(client, "Accept", "application/json");
            esp_http_client_set_header(client, "Authorization", authorization);
            esp_http_client_set_header(client, "X-Request-ID", request_id);
            esp_http_client_set_header(client, "X-Audio-Format", "pcm-s16le");
            esp_http_client_set_header(client, "X-Sample-Rate", sample_rate);
            esp_http_client_set_header(
                client, "X-Animation-Pack", "sd-jpeg-en-real-pitch-v1");
            esp_http_client_set_post_field(
                client, reinterpret_cast<const char *>(pcm), static_cast<int>(pcm_bytes));

            post_event(CHAT_UI_EVENT_STATE,
                       CHAT_UI_TRANSCRIBING,
                       attempt == 1 ? "Recognizing speech..." : "Retrying speech service...");
            const int64_t started_us = esp_timer_get_time();
            const esp_err_t result = esp_http_client_perform(client);
            const int status = esp_http_client_get_status_code(client);
            const int64_t elapsed_ms = (esp_timer_get_time() - started_us) / 1000;
            esp_http_client_cleanup(client);
            ESP_LOGI(TAG,
                     "Speech HTTPS attempt %u: result=%s (0x%x) status=%d elapsed=%lldms "
                     "connected=%d headers_sent=%d tls_esp=0x%x mbedtls=-0x%x flags=0x%x",
                     attempt,
                     esp_err_to_name(result),
                     (unsigned)result,
                     status,
                     static_cast<long long>(elapsed_ms),
                     (int)context->connected,
                     (int)context->headers_sent,
                     (unsigned)context->tls_error,
                     (unsigned)(context->mbedtls_error < 0
                                    ? -context->mbedtls_error
                                    : context->mbedtls_error),
                     (unsigned)context->tls_flags);

            if (result == ESP_OK && status >= 200 && status < 300) {
                success = process_response(*context);
                break;
            }

            const bool retriable = result != ESP_OK || speech_http_status_is_retriable(status);
            if (!retriable || attempt == SPEECH_HTTP_ATTEMPTS || s_cancel_requested) {
                if (result == ESP_OK) {
                    (void)process_response(*context);
                } else {
                    post_final_transport_error(result, *context);
                }
                break;
            }
        }

        if (attempt < SPEECH_HTTP_ATTEMPTS && !s_cancel_requested) {
            post_event(CHAT_UI_EVENT_STATE,
                       CHAT_UI_UPLOADING,
                       "Connection interrupted. Retrying...");
            vTaskDelay(pdMS_TO_TICKS(SPEECH_RETRY_DELAY_MS));
            if (!wifi_service_wait_connected(pdMS_TO_TICKS(10000))) {
                post_event(CHAT_UI_EVENT_ERROR,
                           CHAT_UI_OFFLINE,
                           "Wi-Fi disconnected during speech retry.");
                break;
            }
        }
    }

    heap_caps_free(context);
    return success;
}

static bool command_pending(SpeechCommand *command)
{
    return xQueueReceive(s_command_queue, command, 0) == pdTRUE;
}

static void capture_once()
{
    const size_t max_pcm_bytes =
        static_cast<size_t>(s_cfg.sample_rate) * 2U * s_cfg.max_recording_ms / 1000U;
    uint8_t *pcm = static_cast<uint8_t *>(
        heap_caps_malloc(max_pcm_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (pcm == nullptr) {
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "No PSRAM for microphone recording");
        return;
    }

    audio_service_stop();
    post_event(CHAT_UI_EVENT_STATE, CHAT_UI_RECORDING, "Listening...");
    uint8_t stereo[STEREO_READ_BYTES] = {};
    size_t pcm_bytes = 0;
    uint64_t capture_sum_squares = 0;
    size_t capture_sample_count = 0;
    size_t capture_active_sample_count = 0;
    int32_t capture_peak = 0;
    int64_t last_level_us = 0;
    bool should_upload = true;
    bool capture_failed = false;
    unsigned consecutive_read_failures = 0;

    while (pcm_bytes < max_pcm_bytes) {
        SpeechCommand command = SpeechCommand::Start;
        if (command_pending(&command)) {
            if (command == SpeechCommand::Stop) {
                break;
            }
            if (command == SpeechCommand::Cancel) {
                should_upload = false;
                break;
            }
        }

        size_t bytes_read = 0;
        if (!audio_codec_driver_read_pcm(stereo,
                                         sizeof(stereo),
                                         &bytes_read,
                                         pdMS_TO_TICKS(120))) {
            if (++consecutive_read_failures >= 25) {
                ESP_LOGE(TAG, "Microphone produced no PCM for 25 consecutive reads");
                post_event(CHAT_UI_EVENT_ERROR,
                           CHAT_UI_ERROR,
                           "Microphone stopped responding. Restart device.");
                capture_failed = true;
                should_upload = false;
                break;
            }
            continue;
        }
        consecutive_read_failures = 0;
        const size_t stereo_frames = bytes_read / (sizeof(int16_t) * 2U);
        const int16_t *input = reinterpret_cast<const int16_t *>(stereo);
        int16_t *output = reinterpret_cast<int16_t *>(pcm + pcm_bytes);
        const size_t output_capacity = (max_pcm_bytes - pcm_bytes) / sizeof(int16_t);
        const size_t frames = std::min(stereo_frames, output_capacity);
        int32_t peak = 0;
        for (size_t i = 0; i < frames; ++i) {
            const int16_t left = input[i * 2];
            const int16_t right = input[i * 2 + 1];
            const int32_t left_abs = left < 0 ? -static_cast<int32_t>(left) : left;
            const int32_t right_abs = right < 0 ? -static_cast<int32_t>(right) : right;
            const int16_t selected = right_abs > left_abs ? right : left;
            output[i] = selected;
            peak = std::max(peak, std::max(left_abs, right_abs));
            capture_peak = std::max(capture_peak, std::max(left_abs, right_abs));
            const int32_t selected_32 = selected;
            capture_sum_squares += static_cast<uint64_t>(selected_32 * selected_32);
            if (selected_32 >= 128 || selected_32 <= -128) {
                ++capture_active_sample_count;
            }
            ++capture_sample_count;
        }
        pcm_bytes += frames * sizeof(int16_t);
        const int64_t now_us = esp_timer_get_time();
        if (now_us - last_level_us >= 100000) {
            const uint8_t level = static_cast<uint8_t>(
                std::min<int32_t>(100, peak * 100 / 12000));
            post_event(CHAT_UI_EVENT_SPEECH_LEVEL, CHAT_UI_RECORDING, nullptr, level);
            last_level_us = now_us;
        }
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_recording = false;
    xSemaphoreGive(s_mutex);

    const double capture_rms = capture_sample_count > 0
                                   ? std::sqrt(static_cast<double>(capture_sum_squares) /
                                               capture_sample_count)
                                    : 0.0;
    const double active_percent = capture_sample_count > 0
                                      ? 100.0 * capture_active_sample_count /
                                            capture_sample_count
                                      : 0.0;
    ESP_LOGI(TAG,
             "Microphone capture: bytes=%u duration=%ums peak=%ld rms=%.1f active=%.1f%%",
             static_cast<unsigned>(pcm_bytes),
             static_cast<unsigned>(pcm_bytes * 1000U /
                                    (s_cfg.sample_rate * sizeof(int16_t))),
             static_cast<long>(capture_peak),
             capture_rms,
             active_percent);
    if (capture_peak >= 32700) {
        ESP_LOGW(TAG, "Microphone capture clipped; move farther from the microphone");
    }

    const bool speech_detected = capture_peak >= 256 && active_percent >= 1.0;
    if (capture_failed) {
        // The detailed capture error was already posted above.
    } else if (should_upload && !s_cancel_requested && pcm_bytes >= MIN_PCM_BYTES &&
               !speech_detected) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_ERROR,
                   "No speech detected. Speak closer and try again.");
    } else if (should_upload && !s_cancel_requested && pcm_bytes >= MIN_PCM_BYTES) {
        post_event(CHAT_UI_EVENT_STATE, CHAT_UI_UPLOADING, "Sending audio...");
        upload_audio(pcm, pcm_bytes);
    } else if (should_upload && !s_cancel_requested) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_ERROR,
                   "Hold the microphone button a little longer");
    } else {
        post_event(CHAT_UI_EVENT_STATE, CHAT_UI_READY, "Listening cancelled");
    }
    heap_caps_free(pcm);
}

static void speech_task(void *)
{
    while (true) {
        SpeechCommand command = SpeechCommand::Cancel;
        if (xQueueReceive(s_command_queue, &command, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (command != SpeechCommand::Start) {
            continue;
        }
        capture_once();
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_busy = false;
        s_recording = false;
        s_cancel_requested = false;
        xSemaphoreGive(s_mutex);
    }
}

}  // namespace

bool speech_service_start(const SpeechServiceConfig *cfg)
{
    if (s_task != nullptr) {
        return true;
    }
    if (cfg == nullptr || !backend_url_is_valid(cfg->backend_url)) {
        ESP_LOGE(TAG,
                 "Speech service configuration invalid: cfg=%p backend_url=%s",
                 (const void *)cfg,
                 cfg != nullptr && cfg->backend_url != nullptr ? cfg->backend_url : "<null>");
        return false;
    }
    log_startup_heap("Speech startup before allocations");
    s_cfg = *cfg;
    s_cfg.sample_rate = cfg->sample_rate > 0 ? cfg->sample_rate : DEFAULT_SAMPLE_RATE;
    s_cfg.max_recording_ms = cfg->max_recording_ms > 0
                                 ? cfg->max_recording_ms
                                 : DEFAULT_MAX_RECORDING_MS;
    s_cfg.request_timeout_ms = cfg->request_timeout_ms > 0
                                   ? cfg->request_timeout_ms
                                   : DEFAULT_TIMEOUT_MS;
    s_cfg.task_stack_bytes = cfg->task_stack_bytes > 0 ? cfg->task_stack_bytes : 16384;
    s_cfg.task_priority = cfg->task_priority > 0 ? cfg->task_priority : 4;
    strlcpy(s_backend_url, cfg->backend_url, sizeof(s_backend_url));
    if (cfg->device_secret != nullptr) {
        strlcpy(s_configured_secret, cfg->device_secret, sizeof(s_configured_secret));
    }

    s_command_queue = xQueueCreate(4, sizeof(SpeechCommand));
    s_mutex = xSemaphoreCreateMutex();
    if (s_command_queue == nullptr || s_mutex == nullptr) {
        ESP_LOGE(TAG,
                 "Speech startup queue/mutex allocation failed: queue=%p mutex=%p",
                 (void *)s_command_queue,
                 (void *)s_mutex);
        if (s_command_queue != nullptr) {
            vQueueDelete(s_command_queue);
            s_command_queue = nullptr;
        }
        if (s_mutex != nullptr) {
            vSemaphoreDelete(s_mutex);
            s_mutex = nullptr;
        }
        log_startup_heap("Speech startup after queue/mutex failure");
        return false;
    }
    log_startup_heap("Speech startup after queue/mutex");
    if (xTaskCreate(speech_task,
                    "aura_speech",
                    s_cfg.task_stack_bytes,
                    nullptr,
                    s_cfg.task_priority,
                    &s_task) != pdPASS) {
        ESP_LOGE(TAG,
                 "Speech task allocation failed: stack=%u priority=%u",
                 (unsigned)s_cfg.task_stack_bytes,
                 (unsigned)s_cfg.task_priority);
        s_task = nullptr;
        vQueueDelete(s_command_queue);
        vSemaphoreDelete(s_mutex);
        s_command_queue = nullptr;
        s_mutex = nullptr;
        log_startup_heap("Speech startup after task failure");
        return false;
    }
    log_startup_heap("Speech startup ready");
    return true;
}

SpeechRecordingResult speech_service_begin_recording(void)
{
    if (s_mutex == nullptr || s_command_queue == nullptr) {
        return SPEECH_RECORDING_UNAVAILABLE;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool can_start = !s_busy;
    if (can_start) {
        s_busy = true;
        s_recording = true;
        s_cancel_requested = false;
    }
    xSemaphoreGive(s_mutex);
    if (!can_start) {
        return SPEECH_RECORDING_BUSY;
    }
    const SpeechCommand command = SpeechCommand::Start;
    if (xQueueSend(s_command_queue, &command, 0) != pdTRUE) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_busy = false;
        s_recording = false;
        xSemaphoreGive(s_mutex);
        return SPEECH_RECORDING_QUEUE_FULL;
    }
    return SPEECH_RECORDING_STARTED;
}

bool speech_service_finish_recording(void)
{
    if (!speech_service_is_recording() || s_command_queue == nullptr) {
        return false;
    }
    const SpeechCommand command = SpeechCommand::Stop;
    return xQueueSend(s_command_queue, &command, 0) == pdTRUE;
}

void speech_service_cancel(void)
{
    s_cancel_requested = true;
    if (s_command_queue != nullptr) {
        const SpeechCommand command = SpeechCommand::Cancel;
        xQueueSend(s_command_queue, &command, 0);
    }
}

bool speech_service_is_available(void)
{
    return s_task != nullptr && s_mutex != nullptr && s_command_queue != nullptr;
}

bool speech_service_is_recording(void)
{
    if (s_mutex == nullptr) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool recording = s_recording;
    xSemaphoreGive(s_mutex);
    return recording;
}

bool speech_service_is_busy(void)
{
    if (s_mutex == nullptr) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool busy = s_busy;
    xSemaphoreGive(s_mutex);
    return busy;
}

bool speech_service_set_backend_url(const char *url)
{
    if (!backend_url_is_valid(url) || s_mutex == nullptr) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool can_set = !s_busy;
    if (can_set) {
        strlcpy(s_backend_url, url, sizeof(s_backend_url));
    }
    xSemaphoreGive(s_mutex);
    return can_set;
}

bool speech_service_get_backend_url(char *out_url, size_t out_len)
{
    if (out_url == nullptr || out_len == 0 || s_mutex == nullptr) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    strlcpy(out_url, s_backend_url, out_len);
    xSemaphoreGive(s_mutex);
    return true;
}
