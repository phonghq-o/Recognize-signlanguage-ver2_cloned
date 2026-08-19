#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    RADIO_MODE_IDLE,
    RADIO_MODE_BLE_GATT,
    RADIO_MODE_BLE_HID,
    RADIO_MODE_WIFI_CHAT
} RadioMode;

bool radio_mode_enter_chat(void);
void radio_mode_leave_chat(void);
RadioMode radio_mode_get(void);

#ifdef __cplusplus
}
#endif
