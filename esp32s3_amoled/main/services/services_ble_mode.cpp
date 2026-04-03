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

bool ble_mode_switch_to_gatt(void) {
    ble_hid_mouse_set_enabled(false);
    if (s_force_reinit) {
        ble_hid_mouse_deinit();
        // ble_gatt_service_deinit();
        ble_stack_full_reset();
    }

    if (!ble_gatt_service_is_running()) {
        if (!ble_gatt_service_start(nullptr)) {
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
