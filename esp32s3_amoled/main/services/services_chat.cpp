#include "services_chat.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"
#include "services_audio.h"
#include "services_lcd.h"
#include "services_utterance.h"
#include "services_wifi.h"

namespace {

static const char *TAG = "AURA_CHAT";
static constexpr const char *CHAT_PATH = "/v1/chat/turn";
static constexpr uint32_t DEFAULT_TIMEOUT_MS = 20000;
static constexpr uint16_t DEFAULT_MAX_OUTPUT_TOKENS = 180;
static constexpr size_t HISTORY_MESSAGES = 8;
static constexpr size_t HISTORY_TEXT_MAX = 600;
static constexpr size_t STREAM_LINE_MAX = 768;
static constexpr size_t RETRY_QUEUE_LENGTH = 1;

typedef struct {
    bool user;
    char text[HISTORY_TEXT_MAX];
} HistoryMessage;

typedef struct {
    char line[STREAM_LINE_MAX];
    size_t line_len;
    bool acknowledged;
    bool done;
    bool cancelled;
    bool shortened;
    bool first_delta_seen;
    bool failed;
    bool error_reported;
    int64_t first_delta_us;
    uint32_t input_tokens;
    uint32_t output_tokens;
    char assistant_text[AURA_CHAT_ASSISTANT_MAX_CHARS + 1];
} StreamContext;

static ChatServiceConfig s_cfg = {};
static char s_backend_url[256] = {};
static char s_configured_secret[65] = {};
static TaskHandle_t s_task = nullptr;
static QueueHandle_t s_retry_queue = nullptr;
static SemaphoreHandle_t s_mutex = nullptr;
static HistoryMessage s_history[HISTORY_MESSAGES] = {};
static size_t s_history_count = 0;
static AiUtterance s_last_utterance = {};
static bool s_have_last_utterance = false;
static volatile bool s_cancel_requested = false;
static bool s_busy = false;
static ChatServiceMode s_mode = CHAT_SERVICE_DIRECT_COMMUNICATION;

static bool backend_url_is_valid(const char *url)
{
    if (url == nullptr || url[0] == '\0') {
        return false;
    }
    const bool supported_scheme = strncmp(url, "https://", 8) == 0 ||
                                  strncmp(url, "http://", 7) == 0;
    const size_t backend_len = strlen(url);
    const size_t path_len = strlen(CHAT_PATH);
    return supported_scheme && backend_len < sizeof(s_backend_url) &&
           backend_len >= path_len &&
           strcmp(url + backend_len - path_len, CHAT_PATH) == 0;
}

static void post_event(ChatUiEventType type,
                       ChatUiState state,
                       const char *text,
                       const char *request_id,
                       bool shortened)
{
    ChatUiEvent event = {};
    event.type = type;
    event.state = state;
    event.shortened = shortened;
    if (text != nullptr) {
        strlcpy(event.text, text, sizeof(event.text));
    }
    if (request_id != nullptr) {
        strlcpy(event.request_id, request_id, sizeof(event.request_id));
    }
    lcd_service_post_chat_event(&event);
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

static void sha256_hex(const char *text, char out[65])
{
    uint8_t digest[32] = {};
    mbedtls_sha256(reinterpret_cast<const unsigned char *>(text),
                   strlen(text),
                   digest,
                   0);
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

static void utterance_text(const AiUtterance &utterance, char *out, size_t out_len)
{
    size_t used = 0;
    for (size_t i = 0; i < utterance.word_count; ++i) {
        const int written = snprintf(out + used,
                                     out_len - used,
                                     "%s%s",
                                     i == 0 ? "" : " ",
                                     utterance.words[i].label);
        if (written < 0 || static_cast<size_t>(written) >= out_len - used) {
            break;
        }
        used += static_cast<size_t>(written);
    }
}

static void add_history_locked(bool user, const char *text)
{
    if (s_history_count == HISTORY_MESSAGES) {
        memmove(&s_history[0],
                &s_history[2],
                (HISTORY_MESSAGES - 2) * sizeof(s_history[0]));
        s_history_count -= 2;
    }
    s_history[s_history_count].user = user;
    strlcpy(s_history[s_history_count].text,
            text != nullptr ? text : "",
            sizeof(s_history[s_history_count].text));
    ++s_history_count;
}

static char *build_request_body(const AiUtterance &utterance,
                                const char *request_id,
                                const char *user_text)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "request_id", request_id);
    cJSON_AddStringToObject(root, "language", "en");
    cJSON *gestures = cJSON_AddArrayToObject(root, "gestures");
    for (size_t i = 0; i < utterance.word_count; ++i) {
        const AiUtteranceWord &word = utterance.words[i];
        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "id", word.id);
        cJSON_AddStringToObject(item, "label", word.label);
        cJSON_AddNumberToObject(item, "confidence", word.confidence);
        cJSON_AddNumberToObject(item, "timestamp_ms", static_cast<double>(word.timestamp_ms));
        cJSON_AddItemToArray(gestures, item);
    }

    cJSON *history = cJSON_AddArrayToObject(root, "history");
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    for (size_t i = 0; i < s_history_count; ++i) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "role", s_history[i].user ? "user" : "assistant");
        cJSON_AddStringToObject(item, "text", s_history[i].text);
        cJSON_AddItemToArray(history, item);
    }
    xSemaphoreGive(s_mutex);
    cJSON_AddNumberToObject(root, "max_output_tokens", s_cfg.max_output_tokens);

    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    (void)user_text;
    return body;
}

static void process_stream_line(StreamContext *context, const char *line, const char *request_id)
{
    if (line == nullptr || line[0] == '\0') {
        return;
    }
    cJSON *json = cJSON_Parse(line);
    if (json == nullptr) {
        ESP_LOGW(TAG, "Ignoring malformed NDJSON event");
        return;
    }
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(json, "type");
    if (!cJSON_IsString(type)) {
        cJSON_Delete(json);
        return;
    }
    if (strcmp(type->valuestring, "start") == 0) {
        context->acknowledged = true;
    } else if (strcmp(type->valuestring, "delta") == 0) {
        const cJSON *text = cJSON_GetObjectItemCaseSensitive(json, "text");
        if (cJSON_IsString(text) && text->valuestring != nullptr) {
            const size_t used = strlen(context->assistant_text);
            const size_t available = AURA_CHAT_ASSISTANT_MAX_CHARS - used;
            const size_t incoming = strlen(text->valuestring);
            if (available > 0) {
                size_t accepted = std::min(available, incoming);
                if (accepted < incoming) {
                    while (accepted > 0 &&
                           (static_cast<uint8_t>(text->valuestring[accepted]) & 0xc0) == 0x80) {
                        --accepted;
                    }
                }
                strncat(context->assistant_text, text->valuestring, accepted);
                char delta[AURA_CHAT_TEXT_MAX] = {};
                const size_t event_bytes = std::min(accepted, sizeof(delta) - 1);
                memcpy(delta, text->valuestring, event_bytes);
                delta[event_bytes] = '\0';
                if (event_bytes > 0) {
                    post_event(CHAT_UI_EVENT_ASSISTANT_DELTA,
                               CHAT_UI_STREAMING,
                               delta,
                               request_id,
                               false);
                }
            }
            if (incoming > available) {
                context->shortened = true;
            }
            context->first_delta_seen = true;
            if (context->first_delta_us == 0) {
                context->first_delta_us = esp_timer_get_time();
            }
        }
    } else if (strcmp(type->valuestring, "done") == 0) {
        const cJSON *input = cJSON_GetObjectItemCaseSensitive(json, "input_tokens");
        const cJSON *output = cJSON_GetObjectItemCaseSensitive(json, "output_tokens");
        context->input_tokens = cJSON_IsNumber(input) ? static_cast<uint32_t>(input->valuedouble) : 0;
        context->output_tokens = cJSON_IsNumber(output) ? static_cast<uint32_t>(output->valuedouble) : 0;
        context->done = true;
    } else if (strcmp(type->valuestring, "error") == 0) {
        const cJSON *code = cJSON_GetObjectItemCaseSensitive(json, "code");
        const cJSON *message = cJSON_GetObjectItemCaseSensitive(json, "message");
        char error_text[AURA_CHAT_TEXT_MAX] = {};
        snprintf(error_text,
                 sizeof(error_text),
                 "%s%s%s",
                 cJSON_IsString(code) ? code->valuestring : "INTERNAL_ERROR",
                 cJSON_IsString(message) ? ": " : "",
                 cJSON_IsString(message) ? message->valuestring : "");
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, error_text, request_id, false);
        context->failed = true;
        context->error_reported = true;
        context->done = true;
    }
    cJSON_Delete(json);
}

static esp_err_t http_event_handler(esp_http_client_event_t *event)
{
    auto *context = static_cast<StreamContext *>(event->user_data);
    if (context == nullptr) {
        return ESP_OK;
    }
    if (s_cancel_requested) {
        context->cancelled = true;
        return ESP_FAIL;
    }
    if (event->event_id != HTTP_EVENT_ON_DATA || event->data == nullptr || event->data_len <= 0) {
        return ESP_OK;
    }

    const char *data = static_cast<const char *>(event->data);
    for (int i = 0; i < event->data_len; ++i) {
        const char value = data[i];
        if (value == '\n') {
            context->line[context->line_len] = '\0';
            process_stream_line(context, context->line, nullptr);
            context->line_len = 0;
        } else if (value != '\r' && context->line_len < sizeof(context->line) - 1) {
            context->line[context->line_len++] = value;
        }
    }
    return ESP_OK;
}

static bool perform_request(const char *body,
                            const char *request_id,
                            StreamContext *context,
                            int64_t *request_started_us,
                            int64_t *first_text_us)
{
    char body_hash[65] = {};
    sha256_hex(body, body_hash);
    const time_t now = time(nullptr);
    char timestamp[24] = {};
    snprintf(timestamp, sizeof(timestamp), "%lld", static_cast<long long>(now));
    char nonce[33] = {};
    random_hex(nonce, 16);
    char canonical[256] = {};
    snprintf(canonical,
             sizeof(canonical),
             "POST\n%s\n%s\n%s\n%s",
             CHAT_PATH,
             timestamp,
             nonce,
             body_hash);
    const char *secret = s_configured_secret[0] != '\0'
                             ? s_configured_secret
                             : wifi_service_device_secret();
    char signature[65] = {};
    if (secret == nullptr || secret[0] == '\0' || !hmac_hex(secret, canonical, signature)) {
        return false;
    }
    char authorization[192] = {};
    snprintf(authorization,
             sizeof(authorization),
             "AURA-HMAC %s:%s:%s:%s",
             wifi_service_device_id(),
             timestamp,
             nonce,
             signature);

    esp_http_client_config_t config = {};
    config.url = s_backend_url;
    config.method = HTTP_METHOD_POST;
    config.timeout_ms = s_cfg.request_timeout_ms;
    config.event_handler = http_event_handler;
    config.user_data = context;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    // Render's proxy can reap idle keep-alive sockets. Each chat turn creates
    // a fresh client anyway, so a fresh TLS connection is more predictable.
    config.keep_alive_enable = false;
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == nullptr) {
        return false;
    }
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Accept", "application/x-ndjson");
    esp_http_client_set_header(client, "Authorization", authorization);
    esp_http_client_set_post_field(client, body, strlen(body));

    *request_started_us = esp_timer_get_time();
    const esp_err_t result = esp_http_client_perform(client);
    if (context->line_len > 0) {
        context->line[context->line_len] = '\0';
        process_stream_line(context, context->line, request_id);
        context->line_len = 0;
    }
    if (context->first_delta_us > 0 && *first_text_us == 0) {
        *first_text_us = context->first_delta_us;
    }
    const int status = esp_http_client_get_status_code(client);
    if (status > 0 && (status < 200 || status >= 300)) {
        context->failed = true;
    }
    ESP_LOGI(TAG,
             "Chat HTTP result=%s (0x%x) status=%d acknowledged=%d done=%d failed=%d",
             esp_err_to_name(result),
             (unsigned)result,
             status,
             (int)context->acknowledged,
             (int)context->done,
             (int)context->failed);
    esp_http_client_cleanup(client);
    return result == ESP_OK && status >= 200 && status < 300 && context->done && !context->failed;
}

static void handle_utterance(const AiUtterance &utterance)
{
    char user_text[AURA_CHAT_TEXT_MAX] = {};
    utterance_text(utterance, user_text, sizeof(user_text));

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const ChatServiceMode mode = s_mode;
    xSemaphoreGive(s_mutex);
    if (mode == CHAT_SERVICE_DIRECT_COMMUNICATION) {
        uint8_t audio_indices[AUDIO_MAX_SEQUENCE_WORDS] = {};
        size_t audio_count = 0;
        for (size_t i = 0;
             i < utterance.word_count && audio_count < AUDIO_MAX_SEQUENCE_WORDS;
             ++i) {
            const uint8_t id = utterance.words[i].id;
            if (id > 0 && id < 10) {
                audio_indices[audio_count++] = id;
            }
        }
        post_event(CHAT_UI_EVENT_USER_MESSAGE,
                   CHAT_UI_READY,
                   user_text,
                   nullptr,
                   false);
        post_event(CHAT_UI_EVENT_STATE, CHAT_UI_READY, nullptr, nullptr, false);
        if (audio_count > 0 &&
            !audio_service_play_sequence(audio_indices, audio_count)) {
            ESP_LOGW(TAG, "Sentence audio unavailable; text remains visible");
        }
        ESP_LOGI(TAG,
                 "Direct communication utterance: words=%u audio=%u",
                 (unsigned)utterance.word_count,
                 (unsigned)audio_count);
        return;
    }

    char request_id[37] = {};
    make_uuid(request_id);
    post_event(CHAT_UI_EVENT_USER_MESSAGE, CHAT_UI_SENDING, user_text, request_id, false);
    post_event(CHAT_UI_EVENT_ASSISTANT_START, CHAT_UI_THINKING, nullptr, request_id, false);

    if (!wifi_service_wait_connected(pdMS_TO_TICKS(15000))) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_OFFLINE,
                   "Connect Wi-Fi in AURA setup, then tap Retry.",
                   request_id,
                   false);
        return;
    }
    if (!wifi_service_wait_time_synced(pdMS_TO_TICKS(20000))) {
        post_event(CHAT_UI_EVENT_ERROR,
                   CHAT_UI_ERROR,
                   "Clock sync failed. Check internet access and retry.",
                   request_id,
                   false);
        return;
    }

    char *body = build_request_body(utterance, request_id, user_text);
    if (body == nullptr) {
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "Could not build request", request_id, false);
        return;
    }

    // Keep the streaming accumulator off the chat task stack. Together with
    // the HTTP/TLS call frames, this structure pushed the 12 KiB hardware-test
    // task past its safe stack margin and corrupted a neighbouring FreeRTOS
    // task control block. Prefer PSRAM and retain an internal-RAM fallback.
    StreamContext *context = static_cast<StreamContext *>(
        heap_caps_calloc(1, sizeof(StreamContext), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (context == nullptr) {
        context = static_cast<StreamContext *>(
            heap_caps_calloc(1, sizeof(StreamContext), MALLOC_CAP_8BIT));
    }
    if (context == nullptr) {
        cJSON_free(body);
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "Could not allocate response buffer", request_id, false);
        return;
    }

    bool success = false;
    int64_t request_started_us = 0;
    int64_t first_text_us = 0;
    for (int attempt = 0; attempt < 3 && !s_cancel_requested; ++attempt) {
        memset(context, 0, sizeof(*context));
        success = perform_request(body,
                                  request_id,
                                  context,
                                  &request_started_us,
                                  &first_text_us);
        if (success || context->acknowledged || context->cancelled || context->failed) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(250U << attempt));
    }
    cJSON_free(body);

    if (s_cancel_requested || context->cancelled) {
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_READY, "Generation stopped", request_id, false);
        heap_caps_free(context);
        return;
    }
    if (!success) {
        if (!context->error_reported) {
            post_event(CHAT_UI_EVENT_ERROR,
                       CHAT_UI_ERROR,
                       context->failed
                           ? "INTERNAL_ERROR: The backend rejected the request."
                           : "TIMEOUT: The assistant did not respond. Tap Retry.",
                       request_id,
                       false);
        }
        heap_caps_free(context);
        return;
    }

    post_event(CHAT_UI_EVENT_ASSISTANT_DONE,
               CHAT_UI_READY,
               nullptr,
               request_id,
               context->shortened);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    add_history_locked(true, user_text);
    add_history_locked(false, context->assistant_text);
    xSemaphoreGive(s_mutex);

    const int64_t completed_us = esp_timer_get_time();
    ESP_LOGI(TAG,
             "request=%s endpoint_to_send=%lldms first_text=%lldms complete=%lldms tokens=%u/%u",
             request_id,
             static_cast<long long>((request_started_us - utterance.completed_at_ms * 1000) / 1000),
             static_cast<long long>(first_text_us > 0 ? (first_text_us - request_started_us) / 1000 : -1),
             static_cast<long long>((completed_us - request_started_us) / 1000),
             (unsigned)context->input_tokens,
             (unsigned)context->output_tokens);
    heap_caps_free(context);
}

static void chat_task(void *)
{
    while (true) {
        AiUtterance utterance = {};
        bool received = xQueueReceive(s_retry_queue, &utterance, 0) == pdTRUE;
        if (!received) {
            received = utterance_service_receive_submission(&utterance, pdMS_TO_TICKS(100));
        }
        if (!received) {
            continue;
        }

        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_busy = true;
        s_cancel_requested = false;
        s_last_utterance = utterance;
        s_have_last_utterance = true;
        xSemaphoreGive(s_mutex);

        handle_utterance(utterance);

        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_busy = false;
        s_cancel_requested = false;
        xSemaphoreGive(s_mutex);
        utterance_service_set_busy(false);
    }
}

}  // namespace

bool chat_service_start(const ChatServiceConfig *cfg)
{
    if (s_task != nullptr) {
        return true;
    }
    if (cfg == nullptr || !backend_url_is_valid(cfg->backend_url)) {
        return false;
    }
    strlcpy(s_backend_url, cfg->backend_url, sizeof(s_backend_url));
    if (cfg->device_secret != nullptr) {
        strlcpy(s_configured_secret, cfg->device_secret, sizeof(s_configured_secret));
    }
    s_cfg.request_timeout_ms = cfg->request_timeout_ms > 0 ? cfg->request_timeout_ms : DEFAULT_TIMEOUT_MS;
    s_cfg.max_output_tokens = cfg->max_output_tokens > 0 ? cfg->max_output_tokens : DEFAULT_MAX_OUTPUT_TOKENS;
    s_cfg.task_stack_bytes = cfg->task_stack_bytes > 0 ? cfg->task_stack_bytes : 16384;
    s_cfg.task_priority = cfg->task_priority > 0 ? cfg->task_priority : 4;

    s_mutex = xSemaphoreCreateMutex();
    s_retry_queue = xQueueCreate(RETRY_QUEUE_LENGTH, sizeof(AiUtterance));
    if (s_mutex == nullptr || s_retry_queue == nullptr) {
        ESP_LOGE(TAG, "Could not allocate chat mutex/retry queue");
        return false;
    }
    const BaseType_t task_result = xTaskCreate(chat_task,
                                               "aura_chat",
                                               s_cfg.task_stack_bytes,
                                               nullptr,
                                               s_cfg.task_priority,
                                               &s_task);
    if (task_result != pdPASS) {
        ESP_LOGE(TAG, "Could not create chat task (stack=%u)",
                 static_cast<unsigned>(s_cfg.task_stack_bytes));
        return false;
    }
    return true;
}

bool chat_service_is_busy(void)
{
    if (s_mutex == nullptr) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool busy = s_busy;
    xSemaphoreGive(s_mutex);
    return busy;
}

void chat_service_cancel(void)
{
    s_cancel_requested = true;
}

bool chat_service_retry_last(void)
{
    if (s_mutex == nullptr || s_retry_queue == nullptr) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool can_retry = s_have_last_utterance && !s_busy;
    const AiUtterance utterance = s_last_utterance;
    xSemaphoreGive(s_mutex);
    if (!can_retry) {
        return false;
    }
    utterance_service_set_busy(true);
    return xQueueOverwrite(s_retry_queue, &utterance) == pdTRUE;
}

void chat_service_clear_history(void)
{
    if (s_mutex == nullptr) {
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    memset(s_history, 0, sizeof(s_history));
    s_history_count = 0;
    s_have_last_utterance = false;
    xSemaphoreGive(s_mutex);
}

bool chat_service_set_backend_url(const char *url)
{
    if (!backend_url_is_valid(url) || s_mutex == nullptr) {
        return false;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool can_change = !s_busy;
    if (can_change) {
        strlcpy(s_backend_url, url, sizeof(s_backend_url));
    }
    xSemaphoreGive(s_mutex);
    return can_change;
}

bool chat_service_get_backend_url(char *out_url, size_t out_len)
{
    if (out_url == nullptr || out_len == 0 || s_mutex == nullptr) {
        return false;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    strlcpy(out_url, s_backend_url, out_len);
    xSemaphoreGive(s_mutex);
    return true;
}

void chat_service_set_mode(ChatServiceMode mode)
{
    if (s_mutex == nullptr) {
        s_mode = mode;
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (!s_busy) {
        s_mode = mode;
    }
    xSemaphoreGive(s_mutex);
}

ChatServiceMode chat_service_get_mode(void)
{
    if (s_mutex == nullptr) {
        return s_mode;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const ChatServiceMode mode = s_mode;
    xSemaphoreGive(s_mutex);
    return mode;
}
