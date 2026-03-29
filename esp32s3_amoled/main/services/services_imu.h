#pragma once

#include <stdint.h>
#include "freertos/FreeRTOS.h"

struct ImuServiceConfig {
    uint32_t interval_ms;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
};

bool imu_service_start(const ImuServiceConfig *cfg);

#ifdef __cplusplus
extern "C" {
#endif

void get_latest_gyro(float* gx, float* gy, float* gz);

#ifdef __cplusplus
}
#endif
