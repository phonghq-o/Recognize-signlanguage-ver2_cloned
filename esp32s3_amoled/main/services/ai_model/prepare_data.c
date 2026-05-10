#include "prepare_data.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include "services_imu.h"
#include "services_flexsensor.h"

static portMUX_TYPE s_prepare_mux = portMUX_INITIALIZER_UNLOCKED;

static float s_window[PREPARE_DATA_FRAME_COUNT][PREPARE_DATA_FEATURE_COUNT] = {};
static size_t s_count = 0;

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

	size_t write_index = 0;
	if (s_count < PREPARE_DATA_FRAME_COUNT) {
		write_index = s_count;
		++s_count;
	} else {
		memmove(&s_window[0][0],
				&	s_window[1][0],
				(PREPARE_DATA_FRAME_COUNT - 1) * PREPARE_DATA_FEATURE_COUNT * sizeof(float));
		write_index = PREPARE_DATA_FRAME_COUNT - 1;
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



bool prepare_data_is_ready(void)
{
	return s_count >= PREPARE_DATA_FRAME_COUNT;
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
	portEXIT_CRITICAL(&s_prepare_mux);
	return true;
}
