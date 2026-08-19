#include "services_utterance.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "services_ai.h"
#include "services_lcd.h"
#include "ai_model/prepare_data.h"

namespace {

static const char *TAG = "UTTERANCE";
static constexpr uint32_t DEFAULT_ENDPOINT_MS = 1000;
static constexpr uint8_t DEFAULT_STABLE_COUNT = 2;
static constexpr uint8_t DEFAULT_MAX_WORDS = AURA_MAX_UTTERANCE_WORDS;
static constexpr size_t SUBMISSION_QUEUE_LENGTH = 2;

static UtteranceServiceConfig s_cfg = {};
static QueueHandle_t s_submission_queue = nullptr;
static TaskHandle_t s_task = nullptr;
static SemaphoreHandle_t s_state_mutex = nullptr;
static AiUtterance s_current = {};
static uint8_t s_candidate_label = UINT8_MAX;
static uint8_t s_candidate_count = 0;
static uint8_t s_last_committed_label = UINT8_MAX;
static bool s_released_since_commit = true;
static bool s_busy = false;
static bool s_enabled = false;
static int64_t s_neutral_started_ms = 0;
static uint8_t s_last_progress = 0;

static void post_event(ChatUiEventType type, ChatUiState state, const char *text, uint8_t progress)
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

static void publish_composer_locked()
{
    char text[AURA_CHAT_TEXT_MAX] = {};
    size_t used = 0;
    for (size_t i = 0; i < s_current.word_count; ++i) {
        const char *label = s_current.words[i].label;
        const int written = snprintf(text + used,
                                     sizeof(text) - used,
                                     "%s%s",
                                     i == 0 ? "" : "\n",
                                     label);
        if (written < 0 || static_cast<size_t>(written) >= sizeof(text) - used) {
            break;
        }
        used += static_cast<size_t>(written);
    }
    post_event(CHAT_UI_EVENT_COMPOSER,
               s_current.word_count > 0 ? CHAT_UI_SIGNING : CHAT_UI_READY,
               text,
               0);
}

static bool submit_locked()
{
    if (s_busy || s_current.word_count == 0 || s_submission_queue == nullptr) {
        return false;
    }

    s_current.completed_at_ms = esp_timer_get_time() / 1000;
    if (xQueueSend(s_submission_queue, &s_current, 0) != pdTRUE) {
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "Request queue is busy", 0);
        return false;
    }

    ESP_LOGI(TAG, "Submitted utterance with %u words", (unsigned)s_current.word_count);
    memset(&s_current, 0, sizeof(s_current));
    s_candidate_label = UINT8_MAX;
    s_candidate_count = 0;
    s_last_committed_label = UINT8_MAX;
    s_released_since_commit = true;
    s_neutral_started_ms = 0;
    s_last_progress = 0;
    s_busy = true;
    post_event(CHAT_UI_EVENT_COMPOSER, CHAT_UI_SENDING, "", 0);
    post_event(CHAT_UI_EVENT_ENDPOINT_PROGRESS, CHAT_UI_SENDING, nullptr, 0);
    post_event(CHAT_UI_EVENT_STATE, CHAT_UI_SENDING, nullptr, 0);
    return true;
}

static void reset_endpoint_locked(ChatUiState state)
{
    if (s_neutral_started_ms != 0 || s_last_progress != 0) {
        post_event(CHAT_UI_EVENT_ENDPOINT_PROGRESS, state, nullptr, 0);
    }
    s_neutral_started_ms = 0;
    s_last_progress = 0;
}

static void process_prediction_locked(const AiPrediction &prediction)
{
    if (s_busy || !s_enabled) {
        return;
    }

    if (prediction.reason == AI_RESULT_NEUTRAL) {
        s_released_since_commit = true;
        s_candidate_label = UINT8_MAX;
        s_candidate_count = 0;
        return;
    }

    if (prediction.reason != AI_RESULT_VALID) {
        s_candidate_label = UINT8_MAX;
        s_candidate_count = 0;
        return;
    }

    post_event(CHAT_UI_EVENT_STATE, CHAT_UI_SIGNING, nullptr, 0);
    if (prediction.label_id == s_candidate_label) {
        if (s_candidate_count < UINT8_MAX) {
            ++s_candidate_count;
        }
    } else {
        s_candidate_label = prediction.label_id;
        s_candidate_count = 1;
    }

    if (s_candidate_count < s_cfg.stable_prediction_count) {
        return;
    }

    const bool duplicate_without_release =
        prediction.label_id == s_last_committed_label && !s_released_since_commit;
    if (!duplicate_without_release && s_current.word_count < s_cfg.max_words) {
        AiUtteranceWord &word = s_current.words[s_current.word_count++];
        word.id = prediction.label_id;
        word.confidence = prediction.confidence;
        word.timestamp_ms = prediction.timestamp_ms;
        strlcpy(word.label, ai_service_label_name(prediction.label_id), sizeof(word.label));
        s_last_committed_label = prediction.label_id;
        s_released_since_commit = false;
        publish_composer_locked();
        ESP_LOGI(TAG, "Committed word=%s confidence=%.3f", word.label, word.confidence);
    } else if (s_current.word_count >= s_cfg.max_words) {
        post_event(CHAT_UI_EVENT_ERROR, CHAT_UI_ERROR, "32-word prompt limit reached", 0);
    }

    s_candidate_label = UINT8_MAX;
    s_candidate_count = 0;
}

static void update_endpoint_locked()
{
    if (!s_enabled || s_busy || s_current.word_count == 0) {
        reset_endpoint_locked(s_busy ? CHAT_UI_SENDING : CHAT_UI_READY);
        return;
    }

    PrepareDataActivity activity = {};
    if (!prepare_data_get_activity(&activity) || !activity.neutral) {
        reset_endpoint_locked(CHAT_UI_SIGNING);
        return;
    }

    const int64_t now_ms = esp_timer_get_time() / 1000;
    if (s_neutral_started_ms == 0) {
        s_neutral_started_ms = now_ms;
        s_last_progress = 0;
        post_event(CHAT_UI_EVENT_STATE, CHAT_UI_FINISHING, nullptr, 0);
    }

    const int64_t elapsed = now_ms - s_neutral_started_ms;
    uint8_t progress = static_cast<uint8_t>(std::min<int64_t>(100, elapsed * 100 / s_cfg.endpoint_timeout_ms));
    if (progress >= static_cast<uint8_t>(s_last_progress + 5) || progress == 100) {
        s_last_progress = progress;
        post_event(CHAT_UI_EVENT_ENDPOINT_PROGRESS, CHAT_UI_FINISHING, nullptr, progress);
    }

    if (elapsed >= s_cfg.endpoint_timeout_ms) {
        submit_locked();
    }
}

static void utterance_task(void *)
{
    while (true) {
        AiPrediction prediction = {};
        const bool received = ai_service_receive_prediction(&prediction, pdMS_TO_TICKS(20));

        // In serial-chat test builds the AI service is intentionally not
        // started. Its receive function then returns immediately, so yield to
        // the idle task instead of busy-looping and tripping the watchdog.
        if (!received) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }

        xSemaphoreTake(s_state_mutex, portMAX_DELAY);
        if (received) {
            process_prediction_locked(prediction);
        }
        update_endpoint_locked();
        xSemaphoreGive(s_state_mutex);
    }
}

}  // namespace

bool utterance_service_start(const UtteranceServiceConfig *cfg)
{
    if (s_task != nullptr) {
        return true;
    }

    s_cfg.endpoint_timeout_ms =
        cfg != nullptr && cfg->endpoint_timeout_ms > 0 ? cfg->endpoint_timeout_ms : DEFAULT_ENDPOINT_MS;
    s_cfg.stable_prediction_count =
        cfg != nullptr && cfg->stable_prediction_count > 0 ? cfg->stable_prediction_count : DEFAULT_STABLE_COUNT;
    s_cfg.max_words =
        cfg != nullptr && cfg->max_words > 0
            ? std::min<uint8_t>(cfg->max_words, AURA_MAX_UTTERANCE_WORDS)
            : DEFAULT_MAX_WORDS;
    s_cfg.task_stack_bytes = cfg != nullptr && cfg->task_stack_bytes > 0 ? cfg->task_stack_bytes : 4096;
    s_cfg.task_priority = cfg != nullptr && cfg->task_priority > 0 ? cfg->task_priority : 3;

    s_submission_queue = xQueueCreate(SUBMISSION_QUEUE_LENGTH, sizeof(AiUtterance));
    s_state_mutex = xSemaphoreCreateMutex();
    if (s_submission_queue == nullptr || s_state_mutex == nullptr) {
        if (s_submission_queue != nullptr) {
            vQueueDelete(s_submission_queue);
            s_submission_queue = nullptr;
        }
        return false;
    }

    if (xTaskCreate(utterance_task,
                    "utterance_task",
                    s_cfg.task_stack_bytes,
                    nullptr,
                    s_cfg.task_priority,
                    &s_task) != pdPASS) {
        vQueueDelete(s_submission_queue);
        s_submission_queue = nullptr;
        vSemaphoreDelete(s_state_mutex);
        s_state_mutex = nullptr;
        return false;
    }
    return true;
}

bool utterance_service_receive_submission(AiUtterance *out_utterance, TickType_t timeout)
{
    return out_utterance != nullptr && s_submission_queue != nullptr &&
           xQueueReceive(s_submission_queue, out_utterance, timeout) == pdTRUE;
}

bool utterance_service_undo(void)
{
    bool changed = false;
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    if (!s_busy && s_current.word_count > 0) {
        --s_current.word_count;
        s_last_committed_label = s_current.word_count > 0
                                     ? s_current.words[s_current.word_count - 1].id
                                     : UINT8_MAX;
        s_released_since_commit = true;
        reset_endpoint_locked(s_current.word_count > 0 ? CHAT_UI_SIGNING : CHAT_UI_READY);
        publish_composer_locked();
        changed = true;
    }
    xSemaphoreGive(s_state_mutex);
    return changed;
}

void utterance_service_clear(void)
{
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    memset(&s_current, 0, sizeof(s_current));
    s_candidate_label = UINT8_MAX;
    s_candidate_count = 0;
    s_last_committed_label = UINT8_MAX;
    s_released_since_commit = true;
    reset_endpoint_locked(CHAT_UI_READY);
    publish_composer_locked();
    xSemaphoreGive(s_state_mutex);
}

bool utterance_service_submit_now(void)
{
    bool submitted = false;
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    submitted = submit_locked();
    xSemaphoreGive(s_state_mutex);
    return submitted;
}

bool utterance_service_submit_debug_text(const char *text)
{
    if (text == nullptr || s_state_mutex == nullptr) {
        return false;
    }

    struct DebugSubmissionScratch {
        AiUtterance utterance;
        char input[AURA_CHAT_TEXT_MAX];
    };

    // This path runs on the small development console task. Keeping the full
    // 32-word utterance on that task's stack can overwrite its FreeRTOS TCB
    // once queue and UI calls are nested below it.
    DebugSubmissionScratch *scratch = static_cast<DebugSubmissionScratch *>(
        heap_caps_calloc(1,
                         sizeof(DebugSubmissionScratch),
                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (scratch == nullptr) {
        return false;
    }

    AiUtterance &debug_utterance = scratch->utterance;
    strlcpy(scratch->input, text, sizeof(scratch->input));

    char *save = nullptr;
    char *token = strtok_r(scratch->input, " \t", &save);
    while (token != nullptr) {
        const size_t token_len = strlen(token);
        if (token_len == 0 || token_len >= sizeof(debug_utterance.words[0].label) ||
            debug_utterance.word_count >= AURA_MAX_UTTERANCE_WORDS) {
            heap_caps_free(scratch);
            return false;
        }

        AiUtteranceWord &word = debug_utterance.words[debug_utterance.word_count++];
        word.id = UINT8_MAX;
        word.confidence = 1.0f;
        word.timestamp_ms = esp_timer_get_time() / 1000;
        strlcpy(word.label, token, sizeof(word.label));
        token = strtok_r(nullptr, " \t", &save);
    }

    if (debug_utterance.word_count == 0) {
        heap_caps_free(scratch);
        return false;
    }

    bool submitted = false;
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    if (!s_busy) {
        s_current = debug_utterance;
        s_candidate_label = UINT8_MAX;
        s_candidate_count = 0;
        s_last_committed_label = UINT8_MAX;
        s_released_since_commit = true;
        reset_endpoint_locked(CHAT_UI_SIGNING);
        submitted = submit_locked();
    }
    xSemaphoreGive(s_state_mutex);
    heap_caps_free(scratch);
    return submitted;
}

void utterance_service_set_busy(bool busy)
{
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_busy = busy;
    if (!busy) {
        post_event(CHAT_UI_EVENT_STATE, CHAT_UI_READY, nullptr, 0);
    }
    xSemaphoreGive(s_state_mutex);
}

void utterance_service_set_enabled(bool enabled)
{
    if (s_state_mutex == nullptr) {
        return;
    }
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    s_enabled = enabled;
    if (!enabled) {
        memset(&s_current, 0, sizeof(s_current));
        s_candidate_label = UINT8_MAX;
        s_candidate_count = 0;
        s_last_committed_label = UINT8_MAX;
        s_released_since_commit = true;
        reset_endpoint_locked(CHAT_UI_READY);
        publish_composer_locked();
    } else if (!s_busy) {
        post_event(CHAT_UI_EVENT_STATE, CHAT_UI_READY, nullptr, 0);
    }
    xSemaphoreGive(s_state_mutex);
}

bool utterance_service_is_enabled(void)
{
    if (s_state_mutex == nullptr) {
        return false;
    }
    xSemaphoreTake(s_state_mutex, portMAX_DELAY);
    const bool enabled = s_enabled;
    xSemaphoreGive(s_state_mutex);
    return enabled;
}
