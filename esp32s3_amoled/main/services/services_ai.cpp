#include "services_ai.h"

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_psram.h"
#include "esp_timer.h"

#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"

#include "ai_model/dummy_data.h"
#include "services_lcd.h"

extern const unsigned char lstm_model_int8_tflite[];

static const char *TAG = "AI_SERVICE";
static constexpr size_t DEFAULT_TENSOR_ARENA_SIZE = (1000 * 1024);
static constexpr BaseType_t AI_TASK_CORE = 1;
static constexpr UBaseType_t AI_TASK_INIT_PRIORITY = tskIDLE_PRIORITY;
static constexpr UBaseType_t AI_TASK_RUN_PRIORITY = 1;
static constexpr uint32_t DEFAULT_INTERVAL_MS = 100;

namespace {
const tflite::Model *s_model = nullptr;
tflite::MicroInterpreter *s_interpreter = nullptr;
TfLiteTensor *s_input = nullptr;
TfLiteTensor *s_output = nullptr;
uint8_t *s_tensor_arena = nullptr;
size_t s_tensor_arena_size = 0;

using ResolverType = tflite::MicroMutableOpResolver<16>;
static ResolverType s_resolver;
static AiServiceConfig s_cfg = {};
static bool s_resolver_initialized = false;
static bool s_architecture_ready = false;
static bool s_model_bound = false;
static bool s_tensors_allocated = false;
static bool s_task_started = false;
static int s_inference_count = 0;

static void init_resolver_if_needed()
{
    if (s_resolver_initialized) {
        return;
    }

    s_resolver.AddAdd();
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

    const tflite::Model *candidate_model = tflite::GetModel(lstm_model_int8_tflite);
    if (candidate_model == nullptr) {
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

    int correct = 0;
    int64_t total_infer_us = 0;

    for (int sample_id = 0; sample_id < TEST_SAMPLES; ++sample_id) {
        int index = 0;
        for (int i = 0; i < 128; ++i) {
            for (int j = 0; j < 9; ++j) {
                s_input->data.f[index++] = test_samples[sample_id][i][j];
            }
        }

        int64_t start_time = esp_timer_get_time();
        //ESP_LOGI(TAG, "Running inference for sample=%d", sample_id);
        TfLiteStatus invoke_status = s_interpreter->Invoke();
        int64_t end_time = esp_timer_get_time();

        if (invoke_status != kTfLiteOk) {
            ESP_LOGE(TAG, "Invoke failed at sample=%d", sample_id);
            return false;
        }

        int64_t infer_us = end_time - start_time;
        total_infer_us += infer_us;

        float *y_pred = s_output->data.f;
        int predicted_label = 0;
        float max_val = y_pred[0];
        for (int i = 1; i < NUM_CLASSES; ++i) {
            if (y_pred[i] > max_val) {
                max_val = y_pred[i];
                predicted_label = i;
            }
        }

        if (predicted_label == test_labels[sample_id]) {
            ++correct;
        }

        lcd_service_set_ai_inference(sample_id,
                                     predicted_label,
                                     test_labels[sample_id],
                                     infer_us);

        // ESP_LOGI(TAG,
        //              "sample=%d predicted=%d actual=%d infer=%" PRId64 "us",
        //              sample_id,
        //              predicted_label,
        //              test_labels[sample_id],
        //              infer_us);
        vTaskDelay(pdMS_TO_TICKS(10));  // Small delay to allow other tasks to run
    }
    ++s_inference_count;
    float accuracy = (float)correct / (float)TEST_SAMPLES;
    int64_t avg_us = total_infer_us / TEST_SAMPLES;
    ESP_LOGI(TAG,
             "run=%d accuracy=%.2f%% avg_infer=%" PRId64 "us samples=%d",
             s_inference_count,
             (double)(accuracy * 100.0f),
             avg_us,
             TEST_SAMPLES);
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

    // vTaskPrioritySet(nullptr, AI_TASK_RUN_PRIORITY);
    // ESP_LOGI(TAG, "AI task priority switched to %u", (unsigned)AI_TASK_RUN_PRIORITY);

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
    return true;
}
