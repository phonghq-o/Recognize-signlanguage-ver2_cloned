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
    uint32_t request_timeout_ms;
    uint16_t max_output_tokens;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
} ChatServiceConfig;

typedef enum {
    CHAT_SERVICE_ASSISTANT,
    CHAT_SERVICE_DIRECT_COMMUNICATION
} ChatServiceMode;

bool chat_service_start(const ChatServiceConfig *cfg);
bool chat_service_is_busy(void);
void chat_service_cancel(void);
bool chat_service_retry_last(void);
void chat_service_clear_history(void);
bool chat_service_set_backend_url(const char *url);
bool chat_service_get_backend_url(char *out_url, size_t out_len);
void chat_service_set_mode(ChatServiceMode mode);
ChatServiceMode chat_service_get_mode(void);

#ifdef __cplusplus
}
#endif
