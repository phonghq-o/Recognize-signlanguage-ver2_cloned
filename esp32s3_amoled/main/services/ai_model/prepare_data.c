#include "prepare_data.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "services_imu.h"
#include "services_flexsensor.h"
#include "esp_log.h"
#define GYRO_MOTION_THRESHOLD 1000.0f
#define SLIDE_WINDOW_STEP 25 // Định nghĩa bước dịch chuyển là 25

static portMUX_TYPE s_prepare_mux = portMUX_INITIALIZER_UNLOCKED;

static float s_window[PREPARE_DATA_FRAME_COUNT][PREPARE_DATA_FEATURE_COUNT] = {};
static size_t s_count = 0;
static bool s_is_data_read = false; 
static bool s_is_gyro_moving = false;
static float total_gyro_motion = 0.0f;
void IRAM_ATTR push_sample(float ax,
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

    size_t write_index = 0;
    
    
    if (s_count < PREPARE_DATA_FRAME_COUNT) {
        write_index = s_count;
        ++s_count;
    } else {
        if (s_is_data_read) {
            memmove(&s_window[0][0],
                    &s_window[SLIDE_WINDOW_STEP][0],
                    (PREPARE_DATA_FRAME_COUNT - SLIDE_WINDOW_STEP) * PREPARE_DATA_FEATURE_COUNT * sizeof(float));
            s_count = PREPARE_DATA_FRAME_COUNT - SLIDE_WINDOW_STEP; 
            s_is_data_read = false; 
        } else {
            // Auto slide if not read (to avoid overflow and keep recording)
            memmove(&s_window[0][0],
                    &s_window[SLIDE_WINDOW_STEP][0],
                    (PREPARE_DATA_FRAME_COUNT - SLIDE_WINDOW_STEP) * PREPARE_DATA_FEATURE_COUNT * sizeof(float));
            s_count = PREPARE_DATA_FRAME_COUNT - SLIDE_WINDOW_STEP;
        }

        write_index = s_count;
        ++s_count; 
    }

    s_window[write_index][0] = ax;
    s_window[write_index][1] = ay;
    s_window[write_index][2] = az;
    s_window[write_index][3] = gx;
    s_window[write_index][4] = gy;
    s_window[write_index][5] = gz;
    s_window[write_index][6] = flex[0];
    s_window[write_index][7] = flex[1];
    s_window[write_index][8] = flex[2];
    s_window[write_index][9] = flex[3];
    s_window[write_index][10] = flex[4];
    portEXIT_CRITICAL(&s_prepare_mux);
}

void check_gyro_motion(void)
{
    // portENTER_CRITICAL(&s_prepare_mux);
    // if (s_count < PREPARE_DATA_FRAME_COUNT) {
    //     portEXIT_CRITICAL(&s_prepare_mux);
    //     return;
    // }
    // portEXIT_CRITICAL(&s_prepare_mux);

    float sum_abs_gx = 0, sum_abs_gy = 0, sum_abs_gz = 0;
    for (size_t i = 24; i < PREPARE_DATA_FRAME_COUNT; i++) {
        sum_abs_gx += s_window[i][3] * s_window[i][3]; // gx
        sum_abs_gy += s_window[i][4] * s_window[i][4]; // gy
        sum_abs_gz += s_window[i][5] * s_window[i][5]; // gz
    }
    float mean_abs_gx = sum_abs_gx / PREPARE_DATA_FRAME_COUNT;
    float mean_abs_gy = sum_abs_gy / PREPARE_DATA_FRAME_COUNT;
    float mean_abs_gz = sum_abs_gz / PREPARE_DATA_FRAME_COUNT;
    total_gyro_motion = mean_abs_gx + mean_abs_gy + mean_abs_gz;
    if (total_gyro_motion > GYRO_MOTION_THRESHOLD) {
        s_is_gyro_moving = true;
    } else {
        s_is_gyro_moving = false;
    }
    ESP_LOGI("PREPARE_DATA", "Gyro motion check: gx=%.2f gy=%.2f gz=%.2f total=%.2f moving=%d",
             mean_abs_gx, mean_abs_gy, mean_abs_gz, total_gyro_motion, s_is_gyro_moving);
}

bool is_gyro_moving(void)
{
	return s_is_gyro_moving;
}
bool prepare_data_is_ready(void)
{

    return (s_count >= PREPARE_DATA_FRAME_COUNT);
}

bool prepare_data_get_window(float *out, size_t out_len)
{
    if (s_count < PREPARE_DATA_FRAME_COUNT) {
        return false;
    }
    
    if (out == NULL) {
        return false;
    }
	
    const size_t expected = PREPARE_DATA_FRAME_COUNT * PREPARE_DATA_FEATURE_COUNT;
    if (out_len < expected) {
        return false;
    }

    portENTER_CRITICAL(&s_prepare_mux);
    if (s_count < PREPARE_DATA_FRAME_COUNT) {
        portEXIT_CRITICAL(&s_prepare_mux);
        return false;
    }

    memcpy(out, s_window, sizeof(s_window));
    s_is_data_read = true; 
    
    portEXIT_CRITICAL(&s_prepare_mux);
    return true;
}