#ifndef SERVICES_BLE_MODE_H
#define SERVICES_BLE_MODE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void ble_mode_set_force_reinit(bool enable);
bool ble_mode_switch_to_gatt(void);
bool ble_mode_switch_to_hid(void);

#ifdef __cplusplus
}
#endif

#endif
