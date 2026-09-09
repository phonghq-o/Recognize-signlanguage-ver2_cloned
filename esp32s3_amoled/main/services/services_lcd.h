#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "chat_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct LcdServiceConfig {
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
} LcdServiceConfig;

bool lcd_service_start(const LcdServiceConfig *cfg);
void lcd_service_set_battery_percent(int percent);
void lcd_service_set_time(uint8_t hour, uint8_t minute, uint8_t second);
void lcd_service_set_flex_values(const uint16_t *raw_values, const float *normalized_values, size_t count);
void lcd_service_set_flex_uart_stats(uint32_t req_sent, uint32_t rx_frames);
void lcd_service_set_imu_values(float ax,
                                float ay,
                                float az,
                                float gx,
                                float gy,
                                float gz,
                                float temperature_c,
                                bool data_ready);
void lcd_service_set_ai_inference(int sample_id,
                                  int predicted_label,
                                  int actual_label,
                                  int64_t infer_us);
void lcd_service_show_message(const char *message);
bool lcd_service_post_chat_event(const ChatUiEvent *event);

#ifdef __cplusplus
}
#endif
