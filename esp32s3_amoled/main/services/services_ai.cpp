#include "services_ai.h"

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_timer.h"

#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"
#include "services_lcd.h"
#include "ai_model/prepare_data.h"
#include "services_audio.h"
#define USE_TEST_DATA 0

#if USE_TEST_DATA
    #include "ai_model/dummy_data.h"
#endif

static const char *TAG = "AI_SERVICE";
static constexpr size_t DEFAULT_TENSOR_ARENA_SIZE = (1000 * 1024);
static constexpr BaseType_t AI_TASK_CORE = 1;
static constexpr UBaseType_t AI_TASK_INIT_PRIORITY = tskIDLE_PRIORITY;
static constexpr UBaseType_t AI_TASK_RUN_PRIORITY = 1;
static constexpr uint32_t DEFAULT_INTERVAL_MS = 20;
static constexpr float DEFAULT_CONFIDENCE_THRESHOLD = 0.98f;
static constexpr size_t PREDICTION_QUEUE_LENGTH = 8;

namespace {
const tflite::Model *s_model = nullptr;
tflite::MicroInterpreter *s_interpreter = nullptr;
TfLiteTensor *s_input = nullptr;
TfLiteTensor *s_output = nullptr;
uint8_t *s_tensor_arena = nullptr;
size_t s_tensor_arena_size = 0;

extern const uint8_t _binary_aura_model_qat_start[] asm("_binary_aura_model_qat_start");
extern const uint8_t _binary_aura_model_qat_end[] asm("_binary_aura_model_qat_end");

using ResolverType = tflite::MicroMutableOpResolver<25>;
static ResolverType s_resolver;
static AiServiceConfig s_cfg = {};
static bool s_resolver_initialized = false;
static bool s_architecture_ready = false;
static bool s_model_bound = false;
static bool s_tensors_allocated = false;
static bool s_task_started = false;
static int s_inference_count = 0;
static int64_t s_last_inference_us = 0;
static QueueHandle_t s_prediction_queue = nullptr;
static bool s_chat_mode = true;
static const char *const s_label_names[] = {
    "Free", "Hold", "Happy", "Hello", "I",
    "Meet", "Name", "You", "Thank you", "Good bye",
};

#if USE_TEST_DATA
    static int s_correct_count = 0;
    static int s_total_count = 0;
#endif

static void init_resolver_if_needed()
{
    if (s_resolver_initialized) {
        return;
    }

    s_resolver.AddAdd();
    s_resolver.AddConv2D();
    s_resolver.AddMaxPool2D();
    s_resolver.AddReshape();
    s_resolver.AddDequantize();
    s_resolver.AddFill();
    s_resolver.AddFullyConnected();
    s_resolver.AddLogistic();
    s_resolver.AddMul();
    s_resolver.AddPack();
    s_resolver.AddQuantize();
    s_resolver.AddShape();
    s_resolver.AddSoftmax();
    s_resolver.AddSplit();
    s_resolver.AddStridedSlice();
    s_resolver.AddTanh();
    s_resolver.AddTranspose();
    s_resolver.AddUnpack();
    s_resolver.AddRound();
    s_resolver.AddSub();
    s_resolver.AddMinimum();
    s_resolver.AddMaximum();
    s_resolver.AddSelectV2();
    s_resolver.AddLessEqual();
    s_resolver.AddRelu();

    s_resolver_initialized = true;
}

static bool allocate_tensor_arena(size_t arena_size, bool prefer_psram)
{
    if (s_tensor_arena != nullptr) {
        return true;
    }

    uint32_t caps = MALLOC_CAP_8BIT;
    if (prefer_psram && esp_psram_is_initialized()) {
        caps |= MALLOC_CAP_SPIRAM;
        ESP_LOGI(TAG,
                 "Available PSRAM before allocation: %u bytes",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    } else {
        caps |= MALLOC_CAP_INTERNAL;
    }

    s_tensor_arena = static_cast<uint8_t *>(heap_caps_calloc(1, arena_size, caps));
    if (s_tensor_arena == nullptr && (caps & MALLOC_CAP_SPIRAM)) {
        ESP_LOGW(TAG, "PSRAM allocation failed, fallback to internal RAM");
        s_tensor_arena = static_cast<uint8_t *>(heap_caps_calloc(1, arena_size, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL));
    }

    if (s_tensor_arena == nullptr) {
        ESP_LOGE(TAG, "Tensor arena allocation failed (%u bytes)", (unsigned)arena_size);
        return false;
    }

    s_tensor_arena_size = arena_size;
    return true;
}

static bool bind_default_model()
{
    if (s_tensor_arena == nullptr) {
        return false;
    }

    const size_t model_size = static_cast<size_t>(_binary_aura_model_qat_end -
                                                   _binary_aura_model_qat_start);
    const tflite::Model *candidate_model = tflite::GetModel(_binary_aura_model_qat_start);
    ESP_LOGI(TAG, "Model loaded from signed firmware image: %u bytes", (unsigned)model_size);

    if (candidate_model == nullptr) {
        ESP_LOGE(TAG, "Embedded model parse failed");
        return false;
    }

    if (candidate_model->version() != TFLITE_SCHEMA_VERSION) {
        ESP_LOGE(TAG,
                 "Model schema mismatch: got=%" PRIu32 " expected=%" PRIu32,
                 static_cast<uint32_t>(candidate_model->version()),
                 static_cast<uint32_t>(TFLITE_SCHEMA_VERSION));
        return false;
    }

    static tflite::MicroInterpreter static_interpreter(
        candidate_model,
        s_resolver,
        s_tensor_arena,
        s_tensor_arena_size);

    s_interpreter = &static_interpreter;
    if (s_interpreter->AllocateTensors() != kTfLiteOk) {
        ESP_LOGE(TAG, "AllocateTensors failed");
        return false;
    }

    s_model = candidate_model;
    s_input = s_interpreter->input(0);
    s_output = s_interpreter->output(0);
    s_model_bound = true;
    s_tensors_allocated = true;
    ESP_LOGI(TAG, "AI model bound successfully");
    return true;
}

static bool run_inference_once()
{
    if (!s_tensors_allocated || s_input == nullptr || s_output == nullptr || s_interpreter == nullptr) {
        return false;
    }

    if (s_input->type != kTfLiteFloat32) {
        ESP_LOGE(TAG, "Dummy input expects FLOAT32 tensor");
        return false;
    }
    if (s_input->dims == nullptr || s_input->dims->size != 4) {
        ESP_LOGE(TAG, "Dummy input expects 4D tensor, got dims=%d",
                 s_input->dims ? s_input->dims->size : -1);
        return false;
    }

    const int batch = s_input->dims->data[0];
    const int height = s_input->dims->data[1];
    const int width = s_input->dims->data[2];
    const int channels = s_input->dims->data[3];
    const size_t required = (size_t)height * (size_t)width * (size_t)channels;
    if ((s_input->bytes / sizeof(float)) < required) {
        ESP_LOGE(TAG,
                 "Input tensor too small: have=%u need=%u",
                 (unsigned)s_input->bytes,
                 (unsigned)(required * sizeof(float)));
        return false;
    }
    ESP_LOGD(TAG, "Input shape : got [%d,%d,%d,%d]",batch, height, width, channels);

#if USE_TEST_DATA
    const int sample_index = s_inference_count % TEST_SAMPLES;
    const float *sample = &test_samples[sample_index][0][0];
    size_t out_index = 0;
    for (int h = 0; h < height; ++h) {
        for (int w = 0; w < width; ++w) {
            for (int c = 0; c < channels; ++c) {
                float value = 0.0f;
                if (h < 50 && w < 11 && c == 0) {
                    value = sample[h * 11 + w];
                }
                s_input->data.f[out_index++] = value;
            }
        }
    }
#else
    float sensor_data[PREPARE_DATA_FRAME_COUNT * PREPARE_DATA_FEATURE_COUNT] = {};
    if (!prepare_data_get_window(sensor_data, PREPARE_DATA_FRAME_COUNT * PREPARE_DATA_FEATURE_COUNT)) {
        ESP_LOGD(TAG, "Not enough sensor data for inference, waiting for next sample");
        return false;
    }
    int out_index = 0;
    for (int h = 0; h < height; ++h) {
        for (int w = 0; w < width; ++w) {
            for (int c = 0; c < channels; ++c) {
                float value = 0.0f;
                if (h < PREPARE_DATA_FRAME_COUNT && w < PREPARE_DATA_FEATURE_COUNT && c == 0) {
                    value = sensor_data[h * PREPARE_DATA_FEATURE_COUNT + w];
                }
                s_input->data.f[out_index++] = value;
            }
        }
    }
#endif
    int64_t start_time = esp_timer_get_time();
    TfLiteStatus invoke_status = s_interpreter->Invoke();
    int64_t end_time = esp_timer_get_time();

    if (invoke_status != kTfLiteOk) {
        ESP_LOGE(TAG, "Invoke failed");
        return false;
    }

    int64_t infer_us = end_time - start_time;
    float *y_pred = s_output->data.f;
    int num_classes = (int)(s_output->bytes / sizeof(float));
    int predicted_label = 0;
    float max_val = 0.0f;
    if (num_classes > 0) {
        max_val = y_pred[0];
        for (int i = 1; i < num_classes; ++i) {
            if (y_pred[i] > max_val) {
                max_val = y_pred[i];
                predicted_label = i;
            }
        }
    }
    ESP_LOGD(TAG, "predicted_label=%d max_val=%.4f", predicted_label, max_val);
    check_gyro_motion();
    const bool moving = is_gyro_moving();
    if (!moving || max_val < s_cfg.confidence_threshold) {
        predicted_label = 0;
    }

    AiPrediction prediction = {
        .label_id = static_cast<uint8_t>(predicted_label),
        .confidence = max_val,
        .reason = (predicted_label == 0) ? AI_RESULT_NEUTRAL : AI_RESULT_VALID,
        .timestamp_ms = esp_timer_get_time() / 1000,
    };
    if (max_val < s_cfg.confidence_threshold) {
        prediction.reason = AI_RESULT_LOW_CONFIDENCE;
    } else if (predicted_label == 0) {
        prediction.reason = AI_RESULT_NEUTRAL;
    }

    if (s_prediction_queue != nullptr) {
        if (xQueueSend(s_prediction_queue, &prediction, 0) != pdTRUE) {
            AiPrediction discarded = {};
            xQueueReceive(s_prediction_queue, &discarded, 0);
            xQueueSend(s_prediction_queue, &prediction, 0);
        }
    }

    if (!s_chat_mode && prediction.reason == AI_RESULT_VALID) {
        audio_service_play_index(predicted_label);
    }

#if USE_TEST_DATA
    const int expected_label = test_labels[sample_index];
    ++s_total_count;
    if (predicted_label == expected_label) {
        ++s_correct_count;
    }
    const float accuracy = (s_total_count > 0)
                               ? (static_cast<float>(s_correct_count) / static_cast<float>(s_total_count))
                               : 0.0f;
#else
    const int expected_label = -1;
#endif

    lcd_service_set_ai_inference(s_inference_count,
                                 predicted_label,
                                 expected_label,
                                 infer_us);

#if USE_TEST_DATA
    if (s_inference_count % 1 == 0 || s_cfg.log_each_sample) {
        ESP_LOGI(TAG,
                 "run=%d predicted=%d expected=%d acc=%.4f infer=%" PRId64 "us",
                 s_inference_count,
                 predicted_label,
                 expected_label,
                 accuracy,
                 infer_us);
    }
#else
    if (s_cfg.log_each_sample || prediction.reason == AI_RESULT_VALID) {
        ESP_LOGI(TAG,
                 "run=%d pred=%d (%s) conf=%.3f reason=%d infer=%" PRId64 "us",
                 s_inference_count,
                 predicted_label,
                 ai_service_label_name(predicted_label),
                 max_val,
                 (int)prediction.reason,
                 infer_us);
    }
#endif
    ++s_inference_count;
    s_last_inference_us = infer_us;
    return true;
}

static void ai_task(void *arg)
{
    (void)arg;

    init_resolver_if_needed();

    if (!allocate_tensor_arena(s_cfg.tensor_arena_size, s_cfg.prefer_psram)) {
        ESP_LOGE(TAG, "Tensor arena init failed");
        vTaskDelete(nullptr);
        return;
    }

    s_architecture_ready = true;
    ESP_LOGI(TAG, "AI architecture ready (arena=%u bytes)", (unsigned)s_cfg.tensor_arena_size);

    if (!bind_default_model()) {
        ESP_LOGE(TAG, "Default model bind failed");
        vTaskDelete(nullptr);
        return;
    }

    vTaskPrioritySet(nullptr, AI_TASK_RUN_PRIORITY);
    ESP_LOGI(TAG, "AI task priority switched to %u", (unsigned)AI_TASK_RUN_PRIORITY);

    while (true) {
        run_inference_once();
        vTaskDelay(pdMS_TO_TICKS(s_cfg.interval_ms));
    }
}
}  // namespace

bool ai_service_start(const AiServiceConfig *cfg)
{
    if (s_task_started) {
        return true;
    }

    s_cfg.tensor_arena_size =
        (cfg != nullptr && cfg->tensor_arena_size > 0) ? cfg->tensor_arena_size : DEFAULT_TENSOR_ARENA_SIZE;
    s_cfg.prefer_psram = (cfg != nullptr) ? cfg->prefer_psram : true;
    s_cfg.interval_ms =
        (cfg != nullptr && cfg->interval_ms > 0) ? cfg->interval_ms : DEFAULT_INTERVAL_MS;
    s_cfg.log_each_sample = (cfg != nullptr) ? cfg->log_each_sample : false;
    s_cfg.confidence_threshold =
        (cfg != nullptr && cfg->confidence_threshold > 0.0f)
            ? cfg->confidence_threshold
            : DEFAULT_CONFIDENCE_THRESHOLD;
    s_cfg.chat_mode = (cfg != nullptr) ? cfg->chat_mode : true;
    s_chat_mode = s_cfg.chat_mode;

    if (s_prediction_queue == nullptr) {
        s_prediction_queue = xQueueCreate(PREDICTION_QUEUE_LENGTH, sizeof(AiPrediction));
        if (s_prediction_queue == nullptr) {
            ESP_LOGE(TAG, "Create prediction queue failed");
            return false;
        }
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        ai_task,
        "ai_service_task",
        1024*10,
        nullptr,
        AI_TASK_INIT_PRIORITY,
        nullptr,
        AI_TASK_CORE);

    if (ok != pdPASS) {
        ESP_LOGE(TAG, "Create AI task failed");
        return false;
    }

    s_task_started = true;
    ESP_LOGI(TAG,
             "AI service started (interval=%" PRIu32 "ms, core=%d)",
             s_cfg.interval_ms,
             (int)AI_TASK_CORE);
    return true;
}

bool ai_service_get_status(AiServiceStatus *out_status)
{
    if (out_status == nullptr) {
        return false;
    }

    out_status->architecture_ready = s_architecture_ready;
    out_status->model_bound = s_model_bound;
    out_status->tensors_allocated = s_tensors_allocated;
    out_status->tensor_arena_size = s_tensor_arena_size;
    out_status->last_inference_us = s_last_inference_us;
    out_status->inference_count = static_cast<uint32_t>(s_inference_count);
    return true;
}

bool ai_service_receive_prediction(AiPrediction *out_prediction, TickType_t timeout)
{
    if (out_prediction == nullptr || s_prediction_queue == nullptr) {
        return false;
    }
    return xQueueReceive(s_prediction_queue, out_prediction, timeout) == pdTRUE;
}

void ai_service_set_chat_mode(bool chat_mode)
{
    s_chat_mode = chat_mode;
}

const char *ai_service_label_name(uint8_t label_id)
{
    const size_t count = sizeof(s_label_names) / sizeof(s_label_names[0]);
    return label_id < count ? s_label_names[label_id] : "Unknown";
}
