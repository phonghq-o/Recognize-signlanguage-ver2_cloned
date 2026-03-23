#pragma once

#include <stdint.h>

#include "freertos/FreeRTOS.h"

struct RtcServiceConfig {
    uint32_t interval_ms;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
};

bool rtc_service_start(const RtcServiceConfig *cfg);
