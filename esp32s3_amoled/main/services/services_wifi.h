#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WIFI_SERVICE_DISABLED,
    WIFI_SERVICE_CONNECTING,
    WIFI_SERVICE_CONNECTED,
    WIFI_SERVICE_PROVISIONING,
    WIFI_SERVICE_ERROR
} WifiServiceState;

typedef struct {
    const char *portal_password;
    const char *device_secret;
    uint32_t connect_timeout_ms;
    uint32_t task_stack_bytes;
    UBaseType_t task_priority;
} WifiServiceConfig;

typedef struct {
    WifiServiceState state;
    int8_t rssi;
    char ssid[33];
    char ip[16];
    char setup_ssid[33];
} WifiServiceStatus;

bool wifi_service_start(const WifiServiceConfig *cfg);
bool wifi_service_set_enabled(bool enabled);
bool wifi_service_wait_connected(TickType_t timeout);
bool wifi_service_wait_time_synced(TickType_t timeout);
bool wifi_service_get_status(WifiServiceStatus *out_status);
// Best-effort serial snapshot; counters are cumulative for this boot.
void wifi_service_print_diagnostics(void);
bool wifi_service_reconnect(void);
bool wifi_service_forget_network(void);
bool wifi_service_start_provisioning(void);
// Explicit open-AP entry point retained for serial recovery/testing.
bool wifi_service_start_open_provisioning(void);
const char *wifi_service_device_id(void);
const char *wifi_service_device_secret(void);
bool wifi_service_time_is_synced(void);

#ifdef __cplusplus
}
#endif
