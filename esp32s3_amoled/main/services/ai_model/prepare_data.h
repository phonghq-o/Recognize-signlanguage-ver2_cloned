#pragma once

#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PREPARE_DATA_FRAME_COUNT 50
#define PREPARE_DATA_FEATURE_COUNT 11


bool prepare_data_push_latest(void);
void push_sample(float ax, float ay, float az, float gx, float gy, float gz, const float *flex, size_t flex_count);
bool prepare_data_is_ready(void);
bool prepare_data_get_window(float *out, size_t out_len);
bool is_gyro_moving(void);
void check_gyro_motion(void);
#ifdef __cplusplus
}
#endif
