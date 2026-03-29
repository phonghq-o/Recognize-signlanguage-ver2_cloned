#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BleGattServiceConfig {
    const char *device_name;
    uint16_t service_uuid;
    uint16_t characteristic_uuid;
    uint16_t local_mtu;
} BleGattServiceConfig;

typedef struct BleGattStatus {
    bool started;
    bool ble_enabled;
    bool advertising;
    bool advertising_enabled;
    bool connected;
    uint16_t conn_id;
    uint16_t service_uuid;
    uint16_t characteristic_uuid;
    uint16_t mtu;
    char device_name[32];
    char local_addr[18];
    char remote_addr[18];
} BleGattStatus;

bool ble_gatt_service_start(const BleGattServiceConfig *cfg);
bool ble_gatt_service_is_running();
bool ble_gatt_service_get_status(BleGattStatus *out_status);
bool ble_gatt_service_set_enabled(bool enabled);
bool ble_gatt_service_get_enabled(void);
bool ble_gatt_service_set_advertising_enabled(bool enabled);
bool ble_gatt_service_get_advertising_enabled(void);
void ble_gatt_service_update_imu(float ax, float ay, float az, float gx, float gy, float gz, float yaw, float pitch, float roll);
void ble_gatt_service_update_flex(const uint16_t *values, size_t count);
void ble_gatt_service_update_ypr(float yaw, float pitch, float roll);
#ifdef __cplusplus
}
#endif
