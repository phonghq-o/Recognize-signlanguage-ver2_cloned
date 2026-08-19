#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PREPARE_DATA_FRAME_COUNT 50
#define PREPARE_DATA_FEATURE_COUNT 11
#define PREPARE_DATA_WINDOW_STEP 10

typedef struct {
    bool neutral;
    float gyro_energy;
    float max_flex_delta;
    int64_t timestamp_ms;
} PrepareDataActivity;


bool prepare_data_push_latest(void);
void push_sample(float ax, float ay, float az, float gx, float gy, float gz, const float *flex, size_t flex_count);
bool prepare_data_is_ready(void);
bool prepare_data_get_window(float *out, size_t out_len);
bool prepare_data_get_activity(PrepareDataActivity *out_activity);
bool is_gyro_moving(void);
void check_gyro_motion(void);
#ifdef __cplusplus
}
#endif
