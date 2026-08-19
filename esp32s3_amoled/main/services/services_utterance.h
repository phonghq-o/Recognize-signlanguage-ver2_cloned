#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "chat_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t endpoint_timeout_ms;
    uint8_t stable_prediction_count;
    uint8_t max_words;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
} UtteranceServiceConfig;

bool utterance_service_start(const UtteranceServiceConfig *cfg);
bool utterance_service_receive_submission(AiUtterance *out_utterance, TickType_t timeout);
bool utterance_service_undo(void);
void utterance_service_clear(void);
bool utterance_service_submit_now(void);
bool utterance_service_submit_debug_text(const char *text);
void utterance_service_set_busy(bool busy);
void utterance_service_set_enabled(bool enabled);
bool utterance_service_is_enabled(void);

#ifdef __cplusplus
}
#endif
