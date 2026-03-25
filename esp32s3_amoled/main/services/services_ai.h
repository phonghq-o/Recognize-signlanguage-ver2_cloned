#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AiServiceConfig {
    size_t tensor_arena_size;
    bool prefer_psram;
    uint32_t interval_ms;
    bool log_each_sample;
} AiServiceConfig;

typedef struct AiServiceStatus {
    bool architecture_ready;
    bool model_bound;
    bool tensors_allocated;
    size_t tensor_arena_size;
} AiServiceStatus;

bool ai_service_start(const AiServiceConfig *cfg);
bool ai_service_get_status(AiServiceStatus *out_status);

#ifdef __cplusplus
}
#endif
