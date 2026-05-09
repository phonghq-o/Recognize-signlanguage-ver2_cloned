#include "prepare_data.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include "services_imu.h"
#include "services_flexsensor.h"

static portMUX_TYPE s_prepare_mux = portMUX_INITIALIZER_UNLOCKED;

static float s_window[PREPARE_DATA_FRAME_COUNT][PREPARE_DATA_FEATURE_COUNT] = {};
static size_t s_write_index = 0;
static bool s_filled = false;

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

	s_window[s_write_index][0] = ax;
	s_window[s_write_index][1] = ay;
	s_window[s_write_index][2] = az;
	s_window[s_write_index][3] = gx;
	s_window[s_write_index][4] = gy;
	s_window[s_write_index][5] = gz;
	s_window[s_write_index][6] = flex[0];
	s_window[s_write_index][7] = flex[1];
	s_window[s_write_index][8] = flex[2];
	s_window[s_write_index][9] = flex[3];
	s_window[s_write_index][10] = flex[4];

	s_write_index++;
	if (s_write_index >= PREPARE_DATA_FRAME_COUNT) {
		s_write_index = 0;
		s_filled = true;
	}
}

// void prepare_data_init(void)
// {
// 	portENTER_CRITICAL(&s_prepare_mux);
// 	memset(s_window, 0, sizeof(s_window));
// 	s_write_index = 0;
// 	s_filled = false;
// 	portEXIT_CRITICAL(&s_prepare_mux);
// }

// bool prepare_data_push_latest(void)
// {
// 	float ax = 0.0f;
// 	float ay = 0.0f;
// 	float az = 0.0f;
// 	float gx = 0.0f;
// 	float gy = 0.0f;
// 	float gz = 0.0f;
// 	float flex[FLEX_SENSOR_COUNT] = {};

// 	get_latest_imu(&ax, &ay, &az, &gx, &gy, &gz);
// 	if (!get_latest_flex_values_normalized(flex, FLEX_SENSOR_COUNT)) {
// 		uint16_t flex_raw[FLEX_SENSOR_COUNT] = {};
// 		if (!get_latest_flex_values(flex_raw, FLEX_SENSOR_COUNT)) {
// 			return false;
// 		}
// 		for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
// 			flex[i] = (float)flex_raw[i];
// 		}
// 	}

// 	portENTER_CRITICAL(&s_prepare_mux);
// 	push_sample(ax, ay, az, gx, gy, gz, flex, FLEX_SENSOR_COUNT);
// 	portEXIT_CRITICAL(&s_prepare_mux);
// 	return true;
// }

bool prepare_data_is_ready(void)
{
	return s_filled;
}

bool prepare_data_get_window(float *out, size_t out_len)
{
	if (out == NULL) {
		return false;
	}

	const size_t expected = PREPARE_DATA_FRAME_COUNT * PREPARE_DATA_FEATURE_COUNT;
	if (out_len < expected) {
		return false;
	}

	portENTER_CRITICAL(&s_prepare_mux);
	if (!s_filled) {
		portEXIT_CRITICAL(&s_prepare_mux);
		return false;
	}

	size_t out_index = 0;
	for (size_t i = 0; i < PREPARE_DATA_FRAME_COUNT; ++i) {
		size_t src_index = (s_write_index + i) % PREPARE_DATA_FRAME_COUNT;
		for (size_t j = 0; j < PREPARE_DATA_FEATURE_COUNT; ++j) {
			out[out_index++] = s_window[src_index][j];
		}
	}
	portEXIT_CRITICAL(&s_prepare_mux);
	return true;
}
