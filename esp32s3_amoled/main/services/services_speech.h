#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *backend_url;
    const char *device_secret;
    uint32_t sample_rate;
    uint32_t max_recording_ms;
    uint32_t request_timeout_ms;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
} SpeechServiceConfig;

typedef enum {
    SPEECH_RECORDING_STARTED = 0,
    SPEECH_RECORDING_UNAVAILABLE,
    SPEECH_RECORDING_BUSY,
    SPEECH_RECORDING_QUEUE_FULL,
} SpeechRecordingResult;

bool speech_service_start(const SpeechServiceConfig *cfg);
SpeechRecordingResult speech_service_begin_recording(void);
bool speech_service_finish_recording(void);
void speech_service_cancel(void);
bool speech_service_is_available(void);
bool speech_service_is_recording(void);
bool speech_service_is_busy(void);
bool speech_service_set_backend_url(const char *url);
bool speech_service_get_backend_url(char *out_url, size_t out_len);

#ifdef __cplusplus
}
#endif
