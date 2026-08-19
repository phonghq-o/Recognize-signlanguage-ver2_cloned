#include "prepare_data.h"

#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "services_flexsensor.h"

#define GYRO_WINDOW_MOTION_THRESHOLD 1000.0f
#define GYRO_SAMPLE_NEUTRAL_THRESHOLD 25.0f
#define FLEX_SAMPLE_NEUTRAL_THRESHOLD 0.015f

static portMUX_TYPE s_prepare_mux = portMUX_INITIALIZER_UNLOCKED;
static float s_window[PREPARE_DATA_FRAME_COUNT][PREPARE_DATA_FEATURE_COUNT] = {};
static size_t s_count = 0;
static size_t s_write_index = 0;
static size_t s_samples_since_window = 0;
static bool s_is_gyro_moving = false;
static float s_last_flex[FLEX_SENSOR_COUNT] = {};
static bool s_have_last_flex = false;
static PrepareDataActivity s_activity = {};

void push_sample(float ax,
                 float ay,
                 float az,
                 float gx,
                 float gy,
                 float gz,
                 const float *flex,
                 size_t flex_count)
{
    if (flex == NULL || flex_count < FLEX_SENSOR_COUNT) {
        return;
    }

    portENTER_CRITICAL(&s_prepare_mux);

    float *frame = s_window[s_write_index];
    frame[0] = ax;
    frame[1] = ay;
    frame[2] = az;
    frame[3] = gx;
    frame[4] = gy;
    frame[5] = gz;

    float max_flex_delta = 0.0f;
    for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
        frame[6 + i] = flex[i];
        if (s_have_last_flex) {
            float delta = flex[i] - s_last_flex[i];
            if (delta < 0.0f) {
                delta = -delta;
            }
            if (delta > max_flex_delta) {
                max_flex_delta = delta;
            }
        }
        s_last_flex[i] = flex[i];
    }
    s_have_last_flex = true;

    const float gyro_energy = gx * gx + gy * gy + gz * gz;
    s_activity.gyro_energy = gyro_energy;
    s_activity.max_flex_delta = max_flex_delta;
    s_activity.neutral = gyro_energy <= GYRO_SAMPLE_NEUTRAL_THRESHOLD &&
                         max_flex_delta <= FLEX_SAMPLE_NEUTRAL_THRESHOLD;
    s_activity.timestamp_ms = esp_timer_get_time() / 1000;

    s_write_index = (s_write_index + 1) % PREPARE_DATA_FRAME_COUNT;
    if (s_count < PREPARE_DATA_FRAME_COUNT) {
        ++s_count;
    }
    if (s_samples_since_window < PREPARE_DATA_FRAME_COUNT) {
        ++s_samples_since_window;
    }

    portEXIT_CRITICAL(&s_prepare_mux);
}

void check_gyro_motion(void)
{
    float sum_gx = 0.0f;
    float sum_gy = 0.0f;
    float sum_gz = 0.0f;
    size_t sample_count = 0;

    portENTER_CRITICAL(&s_prepare_mux);
    if (s_count < PREPARE_DATA_FRAME_COUNT) {
        portEXIT_CRITICAL(&s_prepare_mux);
        s_is_gyro_moving = false;
        return;
    }

    for (size_t offset = 24; offset < PREPARE_DATA_FRAME_COUNT; ++offset) {
        const size_t index = (s_write_index + offset) % PREPARE_DATA_FRAME_COUNT;
        sum_gx += s_window[index][3] * s_window[index][3];
        sum_gy += s_window[index][4] * s_window[index][4];
        sum_gz += s_window[index][5] * s_window[index][5];
        ++sample_count;
    }
    portEXIT_CRITICAL(&s_prepare_mux);

    const float total_gyro_motion = (sum_gx + sum_gy + sum_gz) / sample_count;
    s_is_gyro_moving = total_gyro_motion > GYRO_WINDOW_MOTION_THRESHOLD;
}

bool is_gyro_moving(void)
{
    return s_is_gyro_moving;
}

bool prepare_data_is_ready(void)
{
    bool ready = false;
    portENTER_CRITICAL(&s_prepare_mux);
    ready = s_count >= PREPARE_DATA_FRAME_COUNT &&
            s_samples_since_window >= PREPARE_DATA_WINDOW_STEP;
    portEXIT_CRITICAL(&s_prepare_mux);
    return ready;
}

bool prepare_data_get_window(float *out, size_t out_len)
{
    const size_t expected = PREPARE_DATA_FRAME_COUNT * PREPARE_DATA_FEATURE_COUNT;
    if (out == NULL || out_len < expected) {
        return false;
    }

    portENTER_CRITICAL(&s_prepare_mux);
    if (s_count < PREPARE_DATA_FRAME_COUNT ||
        s_samples_since_window < PREPARE_DATA_WINDOW_STEP) {
        portEXIT_CRITICAL(&s_prepare_mux);
        return false;
    }

    for (size_t i = 0; i < PREPARE_DATA_FRAME_COUNT; ++i) {
        const size_t index = (s_write_index + i) % PREPARE_DATA_FRAME_COUNT;
        memcpy(&out[i * PREPARE_DATA_FEATURE_COUNT],
               s_window[index],
               PREPARE_DATA_FEATURE_COUNT * sizeof(float));
    }
    s_samples_since_window = 0;
    portEXIT_CRITICAL(&s_prepare_mux);
    return true;
}

bool prepare_data_get_activity(PrepareDataActivity *out_activity)
{
    if (out_activity == NULL) {
        return false;
    }

    portENTER_CRITICAL(&s_prepare_mux);
    *out_activity = s_activity;
    const bool valid = s_activity.timestamp_ms > 0;
    portEXIT_CRITICAL(&s_prepare_mux);
    return valid;
}
