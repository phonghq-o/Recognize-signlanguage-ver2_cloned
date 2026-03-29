// services_ble_hid_mouse.h
// BLE HID Mouse Service for ESP32S3 using gyro sensor

#ifndef SERVICES_BLE_HID_MOUSE_H
#define SERVICES_BLE_HID_MOUSE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void ble_hid_mouse_init(void);
void ble_hid_mouse_send_movement(int8_t dx, int8_t dy, uint8_t buttons);
void ble_hid_mouse_update_from_gyro(float gyro_x, float gyro_y, float gyro_z);

#ifdef __cplusplus
}
#endif

#endif // SERVICES_BLE_HID_MOUSE_H
