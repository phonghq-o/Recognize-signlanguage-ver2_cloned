#ifndef LOG_APP_H
#define LOG_APP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

typedef struct {
    int16_t screen_w;
    int16_t screen_h;
} LogAppConfig;

bool log_app_create(lv_obj_t *home_screen, lv_obj_t *log_screen, const LogAppConfig *cfg);

lv_obj_t *log_app_get_screen(void);

void log_app_request_close(void);

void log_app_set_flex_values(const uint16_t *raw_values, const float *normalized_values, size_t count);

void log_app_set_flex_uart_stats(uint32_t req_sent, uint32_t rx_frames);

void log_app_set_imu_values(float ax,
                            float ay,
                            float az,
                            float gx,
                            float gy,
                            float gz,
                            float temperature_c,
                            bool data_ready);

#endif /* LOG_APP_H */
