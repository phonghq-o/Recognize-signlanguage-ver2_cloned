#pragma once

#include <stdint.h>

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct LcdServiceConfig {
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
} LcdServiceConfig;

bool lcd_service_start(const LcdServiceConfig *cfg);

#ifdef __cplusplus
}
#endif
