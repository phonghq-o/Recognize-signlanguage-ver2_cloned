#pragma once

#include <stdint.h>
#include <stddef.h>

#include "freertos/FreeRTOS.h"

struct AudioServiceConfig {
    uint32_t frame_bytes;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
    TickType_t io_timeout_ticks;
};

#define AUDIO_MAX_SEQUENCE_WORDS 32

bool audio_service_start(const AudioServiceConfig *cfg);
bool audio_service_play_index(int index);
bool audio_service_play_sequence(const uint8_t *indices, size_t count);
void audio_service_stop(void);
