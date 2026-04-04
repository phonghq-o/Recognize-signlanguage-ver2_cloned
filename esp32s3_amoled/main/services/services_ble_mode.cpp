#include "services_ble_mode.h"

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_err.h"
#include "esp_gap_ble_api.h"
#include "esp_log.h"

#include "services_ble_gatt.h"
#include "services_ble_hid_mouse.h"

namespace {

static const char *TAG = "BLE_MODE";
static bool s_force_reinit = false;
static BleGattServiceConfig s_gatt_cfg = {
    .device_name = "ESP32S3_GATT",
    .service_uuid = 0x00FF,
    .characteristic_uuid = 0xFF01,
    .local_mtu = 247,
};
static bool s_has_custom_gatt_cfg = false;

static esp_err_t ignore_invalid_state(esp_err_t ret, const char *what) {
    if (ret == ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "%s already in desired state", what);
        return ESP_OK;
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "%s failed: %d", what, ret);
    }
    return ret;
}

static void ble_stack_full_reset(void) {
    esp_ble_gap_stop_advertising();

    ignore_invalid_state(esp_bluedroid_disable(), "esp_bluedroid_disable");
    ignore_invalid_state(esp_bluedroid_deinit(), "esp_bluedroid_deinit");

    ignore_invalid_state(esp_bt_controller_disable(), "esp_bt_controller_disable");
    ignore_invalid_state(esp_bt_controller_deinit(), "esp_bt_controller_deinit");
}

} // namespace

void ble_mode_set_force_reinit(bool enable) {
    s_force_reinit = enable;
}

void ble_mode_set_gatt_config(const BleGattServiceConfig *cfg) {
    if (cfg == nullptr) {
        s_has_custom_gatt_cfg = false;
        s_gatt_cfg.device_name = "ESP32S3_GATT";
        s_gatt_cfg.service_uuid = 0x00FF;
        s_gatt_cfg.characteristic_uuid = 0xFF01;
        s_gatt_cfg.local_mtu = 247;
        return;
    }

    s_gatt_cfg = *cfg;
    if (s_gatt_cfg.device_name == nullptr || s_gatt_cfg.device_name[0] == '\0') {
        s_gatt_cfg.device_name = "ESP32S3_GATT";
    }
    if (s_gatt_cfg.service_uuid == 0) {
        s_gatt_cfg.service_uuid = 0x00FF;
    }
    if (s_gatt_cfg.characteristic_uuid == 0) {
        s_gatt_cfg.characteristic_uuid = 0xFF01;
    }
    if (s_gatt_cfg.local_mtu < 23) {
        s_gatt_cfg.local_mtu = 247;
    }
    s_has_custom_gatt_cfg = true;
}

bool ble_mode_switch_to_gatt(void) {
    ble_hid_mouse_set_enabled(false);
    if (s_force_reinit) {
        ble_hid_mouse_deinit();
        // ble_gatt_service_deinit();
        ble_stack_full_reset();
    }

    if (!ble_gatt_service_is_running()) {
        const BleGattServiceConfig *start_cfg = s_has_custom_gatt_cfg ? &s_gatt_cfg : nullptr;
        if (!ble_gatt_service_start(start_cfg)) {
            ESP_LOGE(TAG, "GATT start failed");
            return false;
        }
    }

    if (!ble_gatt_service_set_enabled(true)) {
        ESP_LOGE(TAG, "GATT enable failed");
        return false;
    }
    return true;
}

bool ble_mode_switch_to_hid(void) {
    ble_gatt_service_set_enabled(false);
    if (s_force_reinit) {
        // ble_gatt_service_deinit();
        ble_hid_mouse_deinit();
        ble_stack_full_reset();
    }

    if (!ble_hid_mouse_set_enabled(true)) {
        ESP_LOGE(TAG, "HID enable failed");
        return false;
    }
    return true;
}
