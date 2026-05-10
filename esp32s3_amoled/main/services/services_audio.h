#pragma once

#include <stdint.h>

#include "freertos/FreeRTOS.h"

struct AudioServiceConfig {
    uint32_t frame_bytes;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
    TickType_t io_timeout_ticks;
};

bool audio_service_start(const AudioServiceConfig *cfg);
bool audio_service_play_index(int index);
