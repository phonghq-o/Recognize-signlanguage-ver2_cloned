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
bool ble_hid_mouse_set_buttons(uint8_t buttons);
bool ble_hid_mouse_send_scroll(int8_t wheel);
void ble_hid_mouse_update_from_gyro(float gyro_x, float gyro_y, float gyro_z);
bool ble_hid_mouse_set_sensitivity_scale(float scale);
bool ble_hid_mouse_get_sensitivity_scale(float *out_scale);
bool ble_hid_mouse_save_sensitivity_scale(void);

typedef struct {
	const char *device_name;
	bool enabled;
	bool connected;
	bool advertising;
	uint8_t buttons;
	char remote_addr[18];
} BleHidMouseStatus;

bool ble_hid_mouse_set_enabled(bool enabled);
bool ble_hid_mouse_get_status(BleHidMouseStatus *out_status);
bool ble_hid_mouse_deinit(void);
bool ble_hid_mouse_is_enabled(void);

#ifdef __cplusplus
}
#endif

#endif // SERVICES_BLE_HID_MOUSE_H
