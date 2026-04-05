#pragma once

#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PREPARE_DATA_FRAME_COUNT 30
#define PREPARE_DATA_FEATURE_COUNT 11

void prepare_data_init(void);
bool prepare_data_push_latest(void);
bool prepare_data_is_ready(void);
bool prepare_data_get_window(float *out, size_t out_len);

#ifdef __cplusplus
}
#endif
