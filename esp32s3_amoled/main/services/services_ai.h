#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AiServiceConfig {
    size_t tensor_arena_size;
    bool prefer_psram;
    uint32_t interval_ms;
    bool log_each_sample;
    float confidence_threshold;
    bool chat_mode;
} AiServiceConfig;

typedef enum {
    AI_RESULT_VALID,
    AI_RESULT_NEUTRAL,
    AI_RESULT_LOW_CONFIDENCE
} AiResultReason;

typedef struct {
    uint8_t label_id;
    float confidence;
    AiResultReason reason;
    int64_t timestamp_ms;
} AiPrediction;

typedef struct AiServiceStatus {
    bool architecture_ready;
    bool model_bound;
    bool tensors_allocated;
    size_t tensor_arena_size;
    int64_t last_inference_us;
    uint32_t inference_count;
} AiServiceStatus;

bool ai_service_start(const AiServiceConfig *cfg);
bool ai_service_get_status(AiServiceStatus *out_status);
bool ai_service_receive_prediction(AiPrediction *out_prediction, TickType_t timeout);
void ai_service_set_chat_mode(bool chat_mode);
const char *ai_service_label_name(uint8_t label_id);

#ifdef __cplusplus
}
#endif
