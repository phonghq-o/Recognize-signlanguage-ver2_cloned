#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"

struct CalibrationServiceConfig {
    gpio_num_t button_gpio;
    bool active_low;
    uint32_t poll_interval_ms;
    uint32_t debounce_ms;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
};

#ifdef __cplusplus
extern "C" {
#endif

bool calibration_service_start(const CalibrationServiceConfig *cfg);

#ifdef __cplusplus
}
#endif
