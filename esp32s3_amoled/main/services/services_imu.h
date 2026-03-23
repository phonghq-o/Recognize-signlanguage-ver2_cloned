#pragma once

#include <stdint.h>
#include "freertos/FreeRTOS.h"

struct ImuServiceConfig {
    uint32_t interval_ms;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
};

bool imu_service_start(const ImuServiceConfig *cfg);
