#pragma once

#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "driver/uart.h"

#define FLEX_SENSOR_COUNT 5

typedef struct FlexUartServiceConfig {
    uart_port_t uart_port;
    int baud_rate;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
    uint32_t interval_ms;
} FlexUartServiceConfig;

#ifdef __cplusplus
extern "C" {
#endif

bool flex_uart_service_start(const FlexUartServiceConfig *cfg);
bool flex_uart_service_update_values(const uint16_t *values, size_t count);
bool get_latest_flex_values(uint16_t *values, size_t count);
bool flexsensor_calibrate_baseline(void);
bool flexsensor_set_min_max_range(const uint16_t *min_values, const uint16_t *max_values, size_t count);
bool flexsensor_get_min_max_range(uint16_t *min_values, uint16_t *max_values, size_t count);
bool get_latest_flex_values_normalized(float *values, size_t count);
bool flexsensor_set_click_thresholds(float left_on, float left_off, float right_on, float right_off);
bool flexsensor_get_click_thresholds(float *left_on, float *left_off, float *right_on, float *right_off);
bool flexsensor_save_click_thresholds(void);

#ifdef __cplusplus
}
#endif
