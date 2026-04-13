#pragma once

#include <stdint.h>
#include "freertos/FreeRTOS.h"

typedef struct ImuServiceConfig {
    uint32_t interval_ms;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
} ImuServiceConfig;

#ifdef __cplusplus
extern "C" {
#endif

bool imu_service_start(const ImuServiceConfig *cfg);
void get_latest_gyro(float* gx, float* gy, float* gz);
void get_latest_imu(float* ax, float* ay, float* az, float* gx, float* gy, float* gz);
bool imu_service_request_calibration(void);
bool imu_service_is_calibrating(void);
uint32_t imu_service_get_calibration_done_count(void);

#ifdef __cplusplus
}
#endif
