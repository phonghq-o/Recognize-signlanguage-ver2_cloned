#ifndef BLE_APP_H
#define BLE_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "services_ble_gatt.h"

typedef struct {
    int16_t screen_w;
    int16_t screen_h;
} BleAppConfig;

bool ble_app_create(lv_obj_t *home_screen, lv_obj_t *ble_screen, const BleAppConfig *cfg);

lv_obj_t *ble_app_get_screen(void);

void ble_app_request_close(void);

void ble_app_set_status(const BleGattStatus *status);

#endif /* BLE_APP_H */
