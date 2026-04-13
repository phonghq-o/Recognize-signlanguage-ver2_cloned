#include "services_ble_hid_mouse.h"

#include <cmath>
#include <cstdint>
#include <inttypes.h>
#include <stdio.h>

#include "esp_bt.h"
#include "esp_bt_defs.h"
#include "esp_bt_main.h"
#include "esp_err.h"
#include "esp_gap_ble_api.h"
#include "esp_hid_common.h"
#include "esp_hid_gap.h"
#include "esp_hidd.h"
#include "esp_hidd_gatts.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "services_flexsensor.h"

#if CONFIG_BT_BLE_ENABLED
#include "esp_gatts_api.h"
#endif

namespace {

static const char *TAG = "BLE_HID_MOUSE";
static const char *TAG_GAP = "HID_GAP";

static esp_hidd_dev_t *s_hid_dev = nullptr;
static bool s_inited = false;
static bool s_enabled = false;
static bool s_advertising = false;
static uint8_t s_buttons = 0;
static bool s_gap_inited = false;
static float scale_sen = 0.05f;
static constexpr float SCALE_SEN_MIN = 0.001f;
static constexpr float SCALE_SEN_MAX = 0.1f;
static bool s_scale_nvs_checked = false;
static constexpr const char *HID_NVS_NS = "hid_mouse";
static constexpr const char *HID_NVS_KEY_SCALE = "scale_sen";
static char s_remote_addr[18] = "--:--:--:--:--:--";
//static int64_t s_last_report_ms = 0;

static bool ble_hid_mouse_save_scale_to_nvs(void) {
    nvs_handle_t handle = 0;
    esp_err_t err = nvs_open(HID_NVS_NS, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS open write scale failed: %s", esp_err_to_name(err));
        return false;
    }

    uint32_t scale_x1000 = (uint32_t)(scale_sen * 1000.0f + 0.5f);
    err = nvs_set_u32(handle, HID_NVS_KEY_SCALE, scale_x1000);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS save scale failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

static void ble_hid_mouse_try_load_scale_from_nvs(void) {
    if (s_scale_nvs_checked) {
        return;
    }
    s_scale_nvs_checked = true;

    nvs_handle_t handle = 0;
    esp_err_t err = nvs_open(HID_NVS_NS, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return;
    }

    uint32_t scale_x1000 = 0;
    err = nvs_get_u32(handle, HID_NVS_KEY_SCALE, &scale_x1000);
    nvs_close(handle);
    if (err != ESP_OK) {
        return;
    }

    float loaded = (float)scale_x1000 / 1000.0f;
    if (loaded < SCALE_SEN_MIN || loaded > SCALE_SEN_MAX) {
        ESP_LOGW(TAG, "Stored scale invalid: %.2f, keep default %.2f", loaded, scale_sen);
        return;
    }

    scale_sen = loaded;
    ESP_LOGI(TAG, "Loaded sensitivity scale from NVS: %.2f", scale_sen);
}

static void hid_format_bda(char *dst, size_t dst_size, const uint8_t bda[6]) {
    if (dst == nullptr || dst_size < 18 || bda == nullptr) {
        return;
    }
    snprintf(dst,
             dst_size,
             "%02X:%02X:%02X:%02X:%02X:%02X",
             bda[0],
             bda[1],
             bda[2],
             bda[3],
             bda[4],
             bda[5]);
}

// Configure BLE security and keys so that hosts like macOS
// can discover and bond with the HID device reliably.
static void ble_hid_config_security(void) {
    esp_ble_auth_req_t auth_req = ESP_LE_AUTH_REQ_SC_BOND;
    esp_ble_io_cap_t iocap = ESP_IO_CAP_NONE;  // Just Works pairing, no PIN
    uint8_t key_size = 16;
    uint8_t init_key = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    uint8_t rsp_key  = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;

    esp_err_t ret;

    ret = esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth_req, sizeof(auth_req));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG_GAP, "set auth_req failed: %s", esp_err_to_name(ret));
    }

    ret = esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &iocap, sizeof(iocap));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG_GAP, "set iocap failed: %s", esp_err_to_name(ret));
    }

    ret = esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, sizeof(key_size));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG_GAP, "set key_size failed: %s", esp_err_to_name(ret));
    }

    ret = esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &init_key, sizeof(init_key));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG_GAP, "set init_key failed: %s", esp_err_to_name(ret));
    }

    ret = esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &rsp_key, sizeof(rsp_key));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG_GAP, "set rsp_key failed: %s", esp_err_to_name(ret));
    }
}


static const uint8_t kMouseReportMap[] = {
    0x05, 0x01,                    // USAGE_PAGE (Generic Desktop)
    0x09, 0x02,                    // USAGE (Mouse)
    0xA1, 0x01,                    // COLLECTION (Application)

    0x09, 0x01,                    //   USAGE (Pointer)
    0xA1, 0x00,                    //   COLLECTION (Physical)

    0x05, 0x09,                    //     USAGE_PAGE (Button)
    0x19, 0x01,                    //     USAGE_MINIMUM (Button 1)
    0x29, 0x03,                    //     USAGE_MAXIMUM (Button 3)
    0x15, 0x00,                    //     LOGICAL_MINIMUM (0)
    0x25, 0x01,                    //     LOGICAL_MAXIMUM (1)
    0x95, 0x03,                    //     REPORT_COUNT (3)
    0x75, 0x01,                    //     REPORT_SIZE (1)
    0x81, 0x02,                    //     INPUT (Data,Var,Abs)
    0x95, 0x01,                    //     REPORT_COUNT (1)
    0x75, 0x05,                    //     REPORT_SIZE (5)
    0x81, 0x03,                    //     INPUT (Cnst,Var,Abs)

    0x05, 0x01,                    //     USAGE_PAGE (Generic Desktop)
    0x09, 0x30,                    //     USAGE (X)
    0x09, 0x31,                    //     USAGE (Y)
    0x09, 0x38,                    //     USAGE (Wheel)
    0x15, 0x81,                    //     LOGICAL_MINIMUM (-127)
    0x25, 0x7F,                    //     LOGICAL_MAXIMUM (127)
    0x75, 0x08,                    //     REPORT_SIZE (8)
    0x95, 0x03,                    //     REPORT_COUNT (3)
    0x81, 0x06,                    //     INPUT (Data,Var,Rel)

    0xC0,                          //   END_COLLECTION
    0xC0                           // END_COLLECTION
};

static esp_hid_raw_report_map_t s_report_maps[] = {
    {
        .data = kMouseReportMap,
        .len = sizeof(kMouseReportMap),
    },
};

static esp_hid_device_config_t s_hid_config = {
    .vendor_id = 0x16C0,
    .product_id = 0x05DF,
    .version = 0x0100,
    .device_name = "air mouse",
    .manufacturer_name = "Espressif",
    .serial_number = "1234567890",
    .report_maps = s_report_maps,
    .report_maps_len = 1,
};

static inline int clamp_i32(int value, int min_val, int max_val) {
    if (value < min_val) {
        return min_val;
    }
    if (value > max_val) {
        return max_val;
    }
    return value;
}

static inline float clamp_f32(float value, float min_val, float max_val) {
    if (value < min_val) {
        return min_val;
    }
    if (value > max_val) {
        return max_val;
    }
    return value;
}

static void ble_hid_mouse_send_report(int8_t dx, int8_t dy, int8_t wheel, uint8_t buttons) {
    if (!s_enabled || s_hid_dev == nullptr || !esp_hidd_dev_connected(s_hid_dev)) {
        return;
    }

    ESP_LOGD(TAG, "HID report dx=%d dy=%d wheel=%d buttons=0x%02X",
             (int)dx, (int)dy, (int)wheel, (unsigned)buttons);

    uint8_t report[4] = {
        buttons,
        static_cast<uint8_t>(dx),
        static_cast<uint8_t>(dy),
        static_cast<uint8_t>(wheel),
    };

    esp_hidd_dev_input_set(s_hid_dev, 0, 0, report, sizeof(report));
}

static void ble_hid_event_callback(void *handler_args, esp_event_base_t base, int32_t id, void *event_data) {
    (void)handler_args;
    (void)base;

    esp_hidd_event_t event = static_cast<esp_hidd_event_t>(id);
    auto *param = static_cast<esp_hidd_event_data_t *>(event_data);

    switch (event) {
        case ESP_HIDD_START_EVENT:
            ESP_LOGI(TAG, "HID start");
            if (esp_hid_ble_gap_adv_start() != ESP_OK) {
                ESP_LOGW(TAG, "HID start: adv_start failed");
            }
            break;
        case ESP_HIDD_CONNECT_EVENT:
            ESP_LOGI(TAG, "HID connect");
            s_advertising = false;
            break;
        case ESP_HIDD_DISCONNECT_EVENT:
            ESP_LOGI(TAG, "HID disconnect");
            if (esp_hid_ble_gap_adv_start() != ESP_OK) {
                ESP_LOGW(TAG, "HID disconnect: adv_start failed");
            }
            break;
        case ESP_HIDD_CONTROL_EVENT:
            if (param != nullptr && param->control.control == 0) {
                ESP_LOGI(TAG, "HID suspend");
            }
            break;
        default:
            break;
    }
}

static void hid_gatts_event_handler(esp_gatts_cb_event_t event,
                                    esp_gatt_if_t gatts_if,
                                    esp_ble_gatts_cb_param_t *param) {
    esp_hidd_gatts_event_handler(event, gatts_if, param);

    switch (event) {
        case ESP_GATTS_CONNECT_EVT:
            hid_format_bda(s_remote_addr, sizeof(s_remote_addr), param->connect.remote_bda);
            break;
        case ESP_GATTS_DISCONNECT_EVT:
            snprintf(s_remote_addr, sizeof(s_remote_addr), "--:--:--:--:--:--");
            break;
        default:
            break;
    }
}

} // namespace

extern "C" void ble_hid_task_start_up(void) {
    // No demo task in this app.
}

extern "C" void ble_hid_task_shut_down(void) {
    // No demo task in this app.
}

void ble_hid_mouse_init(void) {
    if (s_inited) {
        return;
    }

    snprintf(s_remote_addr, sizeof(s_remote_addr), "--:--:--:--:--:--");
    ble_hid_mouse_try_load_scale_from_nvs();

    esp_err_t ret = ESP_OK;
    if (!s_gap_inited) {
        ret = esp_hid_gap_init(ESP_BT_MODE_BLE);
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "esp_hid_gap_init failed: %s", esp_err_to_name(ret));
            return;
        }
        s_gap_inited = true;
    }

    // Ensure the advertised device name is set so that
    // hosts like macOS can see a proper name in scan lists.
    ret = esp_ble_gap_set_device_name(s_hid_config.device_name);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG_GAP, "set_device_name failed: %s", esp_err_to_name(ret));
    }

    // Configure BLE security / bonding parameters suitable for
    // macOS and other desktop OSes.
    ble_hid_config_security();

    ret = esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_MOUSE, s_hid_config.device_name);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_hid_ble_gap_adv_init failed: %s", esp_err_to_name(ret));
        return;
    }

#if CONFIG_BT_BLE_ENABLED
    ret = esp_ble_gatts_register_callback(hid_gatts_event_handler);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "esp_ble_gatts_register_callback failed: %s", esp_err_to_name(ret));
        return;
    }
#endif

    ret = esp_hidd_dev_init(&s_hid_config, ESP_HID_TRANSPORT_BLE, ble_hid_event_callback, &s_hid_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_hidd_dev_init failed: %s", esp_err_to_name(ret));
        return;
    }

    s_inited = true;
    if (s_enabled) {
        esp_hid_ble_gap_adv_start();
        s_advertising = true;
    }
}


bool ble_hid_mouse_set_buttons(uint8_t buttons) {
    if (!s_enabled || s_hid_dev == nullptr) {
        s_buttons = buttons;
        return false;
    }

    s_buttons = buttons;
    ble_hid_mouse_send_report(0, 0, 0, s_buttons);
    return true;
}

bool ble_hid_mouse_send_scroll(int8_t wheel) {
    if (!s_enabled || s_hid_dev == nullptr) {
        return false;
    }

    ble_hid_mouse_send_report(0, 0, wheel, s_buttons);
    return true;
}

void ble_hid_mouse_update_from_gyro(float gyro_x, float gyro_y, float gyro_z) {
    if (!s_enabled || s_hid_dev == nullptr || !esp_hidd_dev_connected(s_hid_dev)) {
        return;
    }
    if(std::abs(gyro_x) < 5.0f && std::abs(gyro_y) < 5.0f && std::abs(gyro_z) < 5.0f) {
        return;
    }


    float flex_values[FLEX_SENSOR_COUNT] = {};
    float f1 = 0.0f;
    bool all_flex_below_scroll_threshold = false;
    if (get_latest_flex_values_normalized(flex_values, FLEX_SENSOR_COUNT)) {
        f1 = flex_values[0];
        static constexpr float FLEX_SCROLL_THRESHOLD = 30.0f;
        all_flex_below_scroll_threshold = true;
            if (flex_values[4] >= FLEX_SCROLL_THRESHOLD) {
                all_flex_below_scroll_threshold = false;
            }
        
    }

    if (all_flex_below_scroll_threshold) {
        static constexpr float WHEEL_SENSITIVITY = 0.2f;
        int wheel = (int)(gyro_y * WHEEL_SENSITIVITY);
        wheel = clamp_i32(wheel, -127, 127);
        if (wheel != 0) {
            ble_hid_mouse_send_report(0, 0, (int8_t)wheel, s_buttons);
        }
        return;
    }

    float sensitivity = ((f1-70.0f)/30.0f)*100.f * scale_sen;
    float idle = sensitivity;
    if (sensitivity < 0.5f) {
        
        sensitivity = 0.5f;
        if(idle<0.1){
            idle = 0.0f;
        }
        sensitivity = idle;
    } 
    //const float wheel_sensitivity = 0.5f;
    int dz = (int)(gyro_z * sensitivity);
    int dy = (int)(-gyro_y * sensitivity);
    //int wheel = (int)(gyro_y * wheel_sensitivity);

    dz = clamp_i32(dz, -127, 127);
    dy = clamp_i32(dy, -127, 127);
    //wheel = clamp_i32(wheel, -127, 127);

    if (dz != 0 || dy != 0) {
        ble_hid_mouse_send_report((int8_t)dz, (int8_t)dy, 0, s_buttons);
    }

    //s_last_report_ms = now_ms;
}

bool ble_hid_mouse_set_sensitivity_scale(float scale) {
    ble_hid_mouse_try_load_scale_from_nvs();

    if (scale < SCALE_SEN_MIN || scale > SCALE_SEN_MAX) {
        return false;
    }
    scale_sen = scale;
    return true;
}

bool ble_hid_mouse_get_sensitivity_scale(float *out_scale) {
    ble_hid_mouse_try_load_scale_from_nvs();

    if (out_scale == nullptr) {
        return false;
    }
    *out_scale = scale_sen;
    return true;
}

bool ble_hid_mouse_save_sensitivity_scale(void) {
    ble_hid_mouse_try_load_scale_from_nvs();
    return ble_hid_mouse_save_scale_to_nvs();
}

bool ble_hid_mouse_set_enabled(bool enabled) {
    if (enabled == s_enabled) {
        return true;
    }

    ESP_LOGI(TAG, "HID %s", enabled ? "enable" : "disable");

    s_enabled = enabled;
    if (!s_inited) {
        if (enabled) {
            ble_hid_mouse_init();
        }
        return s_inited == enabled;
    }

    if (!enabled) {
        esp_err_t ret = esp_ble_gap_stop_advertising();
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "stop advertising failed: %s", esp_err_to_name(ret));
            return false;
        }
        s_advertising = false;
        return true;
    }

    // Re-apply device name and security settings whenever we
    // (re-)enable HID, so hosts like macOS always see a
    // consistent configuration and can pair reliably.
    esp_err_t ret = esp_ble_gap_set_device_name(s_hid_config.device_name);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG_GAP, "set_device_name (enable) failed: %s", esp_err_to_name(ret));
    }

    ble_hid_config_security();

    ret = esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_MOUSE, s_hid_config.device_name);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "adv init failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = esp_hid_ble_gap_adv_start();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "start advertising failed: %s", esp_err_to_name(ret));
        return false;
    }
    s_advertising = true;
    return true;
}

bool ble_hid_mouse_get_status(BleHidMouseStatus *out_status) {
    if (out_status == nullptr) {
        return false;
    }

    out_status->device_name = s_hid_config.device_name;
    out_status->enabled = s_enabled;
    out_status->connected = (s_hid_dev != nullptr && esp_hidd_dev_connected(s_hid_dev));
    out_status->advertising = s_advertising;
    out_status->buttons = s_buttons;
    snprintf(out_status->remote_addr, sizeof(out_status->remote_addr), "%s", s_remote_addr);
    return true;
}

bool ble_hid_mouse_is_enabled(void) {
    return s_enabled && s_inited;
}

bool ble_hid_mouse_deinit(void) {
    s_enabled = false;
    s_advertising = false;
    esp_err_t ret = esp_ble_gap_stop_advertising();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "stop advertising failed: %s", esp_err_to_name(ret));
    }
    if (s_hid_dev != nullptr) {
        esp_hidd_dev_deinit(s_hid_dev);
        s_hid_dev = nullptr;
    }
    esp_hid_gap_deinit();
    s_inited = false;
    s_gap_inited = false;
    snprintf(s_remote_addr, sizeof(s_remote_addr), "--:--:--:--:--:--");
    return true;
}

