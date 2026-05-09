#include "services_ble_gatt.h"

#include <string.h>
#include <stdio.h>

#include "esp_bt.h"
#include "esp_bt_defs.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatt_common_api.h"
#include "esp_gatts_api.h"
#include "esp_log.h"
#include "esp_bt_device.h"
#include "nvs.h"
#include "esp_timer.h"
#include "ai_model/prepare_data.h"
static const char *TAG = "BLE_GATT_SERVICE";

namespace {

constexpr uint8_t PROFILE_NUM = 1;
constexpr uint8_t PROFILE_APP_ID = 0;
constexpr uint16_t GATTS_NUM_HANDLE = 4;
constexpr uint8_t ADV_CONFIG_FLAG = (1 << 0);
constexpr uint8_t SCAN_RSP_CONFIG_FLAG = (1 << 1);
constexpr uint16_t CHAR_VALUE_LEN_MAX = 0x200;
constexpr size_t JSON_BUF_SIZE = 256;
constexpr int64_t NOTIFY_INTERVAL_MS = 33;
constexpr const char *NVS_BLE_NS = "ble_gatt";
constexpr const char *NVS_KEY_BLE_EN = "ble_en";
constexpr const char *NVS_KEY_ADV_EN = "adv_en";

struct GattsProfile {
    esp_gatts_cb_t callback;
    esp_gatt_if_t gatts_if;
    uint16_t conn_id;
    uint16_t service_handle;
    esp_gatt_srvc_id_t service_id;
    uint16_t char_handle;
    esp_bt_uuid_t char_uuid;
    uint16_t descr_handle;
    esp_bt_uuid_t descr_uuid;
};

static void gatts_profile_event_handler(esp_gatts_cb_event_t event,
                                        esp_gatt_if_t gatts_if,
                                        esp_ble_gatts_cb_param_t *param);
static void gatts_event_handler(esp_gatts_cb_event_t event,
                                esp_gatt_if_t gatts_if,
                                esp_ble_gatts_cb_param_t *param);
static void gap_event_handler(esp_gap_ble_cb_event_t event,
                              esp_ble_gap_cb_param_t *param);

static uint8_t s_char_value[] = "{}";
static esp_attr_value_t s_char_attr = {
    .attr_max_len = CHAR_VALUE_LEN_MAX,
    .attr_len = sizeof(s_char_value) - 1,
    .attr_value = s_char_value,
};

static BleGattServiceConfig s_cfg = {
    .device_name = "ESP32S3_GATT",
    .service_uuid = 0x00FF,
    .characteristic_uuid = 0xFF01,
    .local_mtu = 247,
};

static bool s_started = false;
static bool s_ble_enabled = true;
static bool s_notify_enabled = false;
static uint8_t s_adv_config_done = 0;
static bool s_adv_ready = false;
static bool s_adv_start_pending = false;
static esp_gatt_char_prop_t s_property = 0;
static BleGattStatus s_status = {};
static int64_t s_timestamp_ms = 0;
static int64_t s_last_notify_ms = 0;
static float s_imu_values[6] = {0};
static float s_flex_values[5] = {0};
static float s_ypr_values[3] = {0};

static size_t build_sensor_json(char *out, size_t out_size) {
    if (out == nullptr || out_size == 0) {
        return 0;
    }

    int written = snprintf(out,
                           out_size,
                           "{\"timestamp\":%lld,\"imu\":{\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,\"gx\":%.3f,\"gy\":%.3f,\"gz\":%.3f},\"ypr\":{\"yaw\":%.3f,\"pitch\":%.3f,\"roll\":%.3f},\"flex\":{\"f1\":%.3f,\"f2\":%.3f,\"f3\":%.3f,\"f4\":%.3f,\"f5\":%.3f}}",
                           static_cast<long long>(s_timestamp_ms),
                           static_cast<double>(s_imu_values[0]),
                           static_cast<double>(s_imu_values[1]),
                           static_cast<double>(s_imu_values[2]),
                           static_cast<double>(s_imu_values[3]),
                           static_cast<double>(s_imu_values[4]),
                           static_cast<double>(s_imu_values[5]),
                           static_cast<double>(s_ypr_values[0]),
                           static_cast<double>(s_ypr_values[1]),
                           static_cast<double>(s_ypr_values[2]),
                           static_cast<double>(s_flex_values[0]),
                           static_cast<double>(s_flex_values[1]),
                           static_cast<double>(s_flex_values[2]),
                           static_cast<double>(s_flex_values[3]),
                           static_cast<double>(s_flex_values[4]));

    if (written < 0) {
        out[0] = '\0';
        return 0;
    }

    if (static_cast<size_t>(written) >= out_size) {
        return out_size - 1;
    }

    return static_cast<size_t>(written);
}

static void format_bda(char *dst, size_t dst_size, const uint8_t bda[6]) {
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

static void load_ble_enabled_from_nvs(void) {
    nvs_handle_t nvs_handle = 0;
    esp_err_t ret = nvs_open(NVS_BLE_NS, NVS_READONLY, &nvs_handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) {
        s_ble_enabled = true;
        return;
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS open for read failed: %s", esp_err_to_name(ret));
        s_ble_enabled = true;
        return;
    }

    uint8_t value = 1;
    ret = nvs_get_u8(nvs_handle, NVS_KEY_BLE_EN, &value);
    if (ret == ESP_OK) {
        s_ble_enabled = (value != 0);
    } else if (ret == ESP_ERR_NVS_NOT_FOUND) {
        ret = nvs_get_u8(nvs_handle, NVS_KEY_ADV_EN, &value);
        if (ret == ESP_OK) {
            s_ble_enabled = (value != 0);
        } else {
            s_ble_enabled = true;
        }
    } else {
        ESP_LOGW(TAG, "NVS read ble_en failed: %s", esp_err_to_name(ret));
        s_ble_enabled = true;
    }

    nvs_close(nvs_handle);
}

static void save_ble_enabled_to_nvs(bool enabled) {
    nvs_handle_t nvs_handle = 0;
    esp_err_t ret = nvs_open(NVS_BLE_NS, NVS_READWRITE, &nvs_handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS open for write failed: %s", esp_err_to_name(ret));
        return;
    }

    ret = nvs_set_u8(nvs_handle, NVS_KEY_BLE_EN, enabled ? 1 : 0);
    if (ret == ESP_OK) {
        ret = nvs_commit(nvs_handle);
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS write ble_en failed: %s", esp_err_to_name(ret));
    }

    nvs_close(nvs_handle);
}

static uint8_t s_adv_service_uuid128[16] = {
    0xfb, 0x34, 0x9b, 0x5f,
    0x80, 0x00, 0x00, 0x80,
    0x00, 0x10, 0x00, 0x00,
    0xff, 0x00, 0x00, 0x00,
};

static esp_ble_adv_data_t s_adv_data = {
    .set_scan_rsp = false,
    .include_name = true,
    .include_txpower = false,
    .min_interval = 0x0006,
    .max_interval = 0x0010,
    .appearance = 0x00,
    .manufacturer_len = 0,
    .p_manufacturer_data = nullptr,
    .service_data_len = 0,
    .p_service_data = nullptr,
    .service_uuid_len = sizeof(s_adv_service_uuid128),
    .p_service_uuid = s_adv_service_uuid128,
    .flag = (ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT),
};

static esp_ble_adv_data_t s_scan_rsp_data = {
    .set_scan_rsp = true,
    .include_name = true,
    .include_txpower = true,
    .min_interval = 0x0000,
    .max_interval = 0x0000,
    .appearance = 0x00,
    .manufacturer_len = 0,
    .p_manufacturer_data = nullptr,
    .service_data_len = 0,
    .p_service_data = nullptr,
    .service_uuid_len = sizeof(s_adv_service_uuid128),
    .p_service_uuid = s_adv_service_uuid128,
    .flag = (ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT),
};

static esp_ble_adv_params_t s_adv_params = {
    .adv_int_min = 0x20,
    .adv_int_max = 0x40,
    .adv_type = ADV_TYPE_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .peer_addr = {0},
    .peer_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

static GattsProfile s_profile_tab[PROFILE_NUM] = {
    {
        .callback = gatts_profile_event_handler,
        .gatts_if = ESP_GATT_IF_NONE,
        .conn_id = 0xFFFF,
        .service_handle = 0,
        .service_id = {},
        .char_handle = 0,
        .char_uuid = {},
        .descr_handle = 0,
        .descr_uuid = {},
    },
};

static void notify_sensor_json_if_enabled(void) {
    if (!s_started || !s_status.connected || !s_notify_enabled) {
        return;
    }

    int64_t now_ms = esp_timer_get_time() / 1000;
    if (s_last_notify_ms != 0 && (now_ms - s_last_notify_ms) < NOTIFY_INTERVAL_MS) {
        return;
    }

    char json[JSON_BUF_SIZE] = {0};
    size_t json_len = build_sensor_json(json, sizeof(json));
    if (json_len == 0) {
        return;
    }

    esp_ble_gatts_send_indicate(s_profile_tab[PROFILE_APP_ID].gatts_if,
                                s_profile_tab[PROFILE_APP_ID].conn_id,
                                s_profile_tab[PROFILE_APP_ID].char_handle,
                                static_cast<uint16_t>(json_len),
                                reinterpret_cast<uint8_t *>(json),
                                false);
    s_last_notify_ms = now_ms;
}

static void gap_event_handler(esp_gap_ble_cb_event_t event,
                              esp_ble_gap_cb_param_t *param) {
    switch (event) {
        case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT:
            s_adv_config_done &= (~ADV_CONFIG_FLAG);
            if (s_adv_config_done == 0) {
                s_adv_ready = true;
            }
            if (s_adv_ready && s_ble_enabled && !s_status.connected && !s_adv_start_pending) {
                esp_err_t start_ret = esp_ble_gap_start_advertising(&s_adv_params);
                if (start_ret != ESP_OK && start_ret != ESP_ERR_INVALID_STATE) {
                    ESP_LOGW(TAG, "Start advertising failed: %s", esp_err_to_name(start_ret));
                } else {
                    s_adv_start_pending = true;
                }
            }
            break;
        case ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT:
            s_adv_config_done &= (~SCAN_RSP_CONFIG_FLAG);
            if (s_adv_config_done == 0) {
                s_adv_ready = true;
            }
            if (s_adv_ready && s_ble_enabled && !s_status.connected && !s_adv_start_pending) {
                esp_err_t start_ret = esp_ble_gap_start_advertising(&s_adv_params);
                if (start_ret != ESP_OK && start_ret != ESP_ERR_INVALID_STATE) {
                    ESP_LOGW(TAG, "Start advertising failed: %s", esp_err_to_name(start_ret));
                } else {
                    s_adv_start_pending = true;
                }
            }
            break;
        case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
            if (param->adv_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
                ESP_LOGE(TAG, "Advertising start failed");
                s_status.advertising = false;
                s_adv_start_pending = false;
            } else {
                ESP_LOGI(TAG, "Advertising started");
                s_status.advertising = true;
                s_adv_start_pending = false;
            }
            break;
        case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT:
            if (param->adv_stop_cmpl.status != ESP_BT_STATUS_SUCCESS) {
                ESP_LOGE(TAG, "Advertising stop failed");
            } else {
                ESP_LOGI(TAG, "Advertising stopped");
                s_status.advertising = false;
                s_adv_start_pending = false;
            }
            break;

        // --- Pairing / security events (for hosts like macOS) ---
        case ESP_GAP_BLE_SEC_REQ_EVT:
            // Peer is requesting to pair/bond with us
            ESP_LOGI(TAG,
                     "GAP SEC_REQ (pairing request) from " ESP_BD_ADDR_STR,
                     ESP_BD_ADDR_HEX(param->ble_security.ble_req.bd_addr));
            // Accept the security request so pairing can proceed
            esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
            break;

        case ESP_GAP_BLE_AUTH_CMPL_EVT:
            if (!param->ble_security.auth_cmpl.success) {
                ESP_LOGE(TAG,
                         "GAP AUTH ERROR: 0x%x, peer=" ESP_BD_ADDR_STR,
                         param->ble_security.auth_cmpl.fail_reason,
                         ESP_BD_ADDR_HEX(param->ble_security.auth_cmpl.bd_addr));
            } else {
                ESP_LOGI(TAG,
                         "GAP AUTH SUCCESS, bonded peer=" ESP_BD_ADDR_STR,
                         ESP_BD_ADDR_HEX(param->ble_security.auth_cmpl.bd_addr));
            }
            break;

        case ESP_GAP_BLE_KEY_EVT:
            ESP_LOGI(TAG,
                     "GAP KEY type = %d",
                     param->ble_security.ble_key.key_type);
            break;

        case ESP_GAP_BLE_PASSKEY_NOTIF_EVT:
            ESP_LOGI(TAG,
                     "GAP PASSKEY_NOTIF passkey:%" PRIu32,
                     param->ble_security.key_notif.passkey);
            break;

        case ESP_GAP_BLE_NC_REQ_EVT:
            ESP_LOGI(TAG,
                     "GAP NC_REQ passkey:%" PRIu32,
                     param->ble_security.key_notif.passkey);
            esp_ble_confirm_reply(param->ble_security.key_notif.bd_addr, true);
            break;

        case ESP_GAP_BLE_PASSKEY_REQ_EVT:
            ESP_LOGI(TAG,
                     "GAP PASSKEY_REQ from " ESP_BD_ADDR_STR,
                     ESP_BD_ADDR_HEX(param->ble_security.ble_req.bd_addr));
            // Nếu muốn dùng passkey cố định, có thể gọi esp_ble_passkey_reply() ở đây.
            break;

        default:
            break;
    }
}

static void gatts_profile_event_handler(esp_gatts_cb_event_t event,
                                        esp_gatt_if_t gatts_if,
                                        esp_ble_gatts_cb_param_t *param) {
    switch (event) {
        case ESP_GATTS_REG_EVT: {
            ESP_LOGI(TAG, "GATTS_REG_EVT status=%d app_id=%d", param->reg.status, param->reg.app_id);

            s_profile_tab[PROFILE_APP_ID].service_id.is_primary = true;
            s_profile_tab[PROFILE_APP_ID].service_id.id.inst_id = 0x00;
            s_profile_tab[PROFILE_APP_ID].service_id.id.uuid.len = ESP_UUID_LEN_16;
            s_profile_tab[PROFILE_APP_ID].service_id.id.uuid.uuid.uuid16 = s_cfg.service_uuid;

            esp_err_t ret = esp_ble_gap_set_device_name(s_cfg.device_name);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "set device name failed: %s", esp_err_to_name(ret));
            }

            ret = esp_ble_gap_config_adv_data(&s_adv_data);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "config adv data failed: %s", esp_err_to_name(ret));
            }
            s_adv_config_done |= ADV_CONFIG_FLAG;
            s_adv_ready = false;

            ret = esp_ble_gap_config_adv_data(&s_scan_rsp_data);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "config scan rsp failed: %s", esp_err_to_name(ret));
            }
            s_adv_config_done |= SCAN_RSP_CONFIG_FLAG;
            s_adv_ready = false;

            esp_ble_gatts_create_service(gatts_if,
                                         &s_profile_tab[PROFILE_APP_ID].service_id,
                                         GATTS_NUM_HANDLE);
            break;
        }

        case ESP_GATTS_CREATE_EVT: {
            ESP_LOGI(TAG, "GATTS_CREATE_EVT status=%d handle=%d",
                     param->create.status,
                     param->create.service_handle);

            s_profile_tab[PROFILE_APP_ID].service_handle = param->create.service_handle;
            s_profile_tab[PROFILE_APP_ID].char_uuid.len = ESP_UUID_LEN_16;
            s_profile_tab[PROFILE_APP_ID].char_uuid.uuid.uuid16 = s_cfg.characteristic_uuid;

            esp_ble_gatts_start_service(s_profile_tab[PROFILE_APP_ID].service_handle);
            s_property = ESP_GATT_CHAR_PROP_BIT_READ |
                         ESP_GATT_CHAR_PROP_BIT_WRITE |
                         ESP_GATT_CHAR_PROP_BIT_NOTIFY;

            esp_err_t ret = esp_ble_gatts_add_char(s_profile_tab[PROFILE_APP_ID].service_handle,
                                                   &s_profile_tab[PROFILE_APP_ID].char_uuid,
                                                   ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE,
                                                   s_property,
                                                   &s_char_attr,
                                                   nullptr);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "add char failed: %s", esp_err_to_name(ret));
            }
            break;
        }

        case ESP_GATTS_ADD_CHAR_EVT: {
            s_profile_tab[PROFILE_APP_ID].char_handle = param->add_char.attr_handle;
            s_profile_tab[PROFILE_APP_ID].descr_uuid.len = ESP_UUID_LEN_16;
            s_profile_tab[PROFILE_APP_ID].descr_uuid.uuid.uuid16 = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;

            esp_err_t ret = esp_ble_gatts_add_char_descr(s_profile_tab[PROFILE_APP_ID].service_handle,
                                                         &s_profile_tab[PROFILE_APP_ID].descr_uuid,
                                                         ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE,
                                                         nullptr,
                                                         nullptr);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "add descriptor failed: %s", esp_err_to_name(ret));
            }
            break;
        }

        case ESP_GATTS_ADD_CHAR_DESCR_EVT:
            s_profile_tab[PROFILE_APP_ID].descr_handle = param->add_char_descr.attr_handle;
            break;

        case ESP_GATTS_READ_EVT: {
            esp_gatt_rsp_t rsp = {};
            rsp.attr_value.handle = param->read.handle;
            size_t json_len = build_sensor_json(reinterpret_cast<char *>(rsp.attr_value.value), sizeof(rsp.attr_value.value));
            rsp.attr_value.len = static_cast<uint16_t>(json_len);
            esp_ble_gatts_send_response(gatts_if,
                                        param->read.conn_id,
                                        param->read.trans_id,
                                        ESP_GATT_OK,
                                        &rsp);
            break;
        }

        case ESP_GATTS_WRITE_EVT: {
            if (!param->write.is_prep && param->write.need_rsp) {
                esp_ble_gatts_send_response(gatts_if,
                                            param->write.conn_id,
                                            param->write.trans_id,
                                            ESP_GATT_OK,
                                            nullptr);
            }

            if (param->write.is_prep) {
                break;
            }

            if (s_profile_tab[PROFILE_APP_ID].descr_handle == param->write.handle && param->write.len == 2) {
                uint16_t descr_value = (static_cast<uint16_t>(param->write.value[1]) << 8) |
                                       static_cast<uint16_t>(param->write.value[0]);
                if (descr_value == 0x0001 && (s_property & ESP_GATT_CHAR_PROP_BIT_NOTIFY)) {
                    s_notify_enabled = true;
                    s_last_notify_ms = 0;
                    notify_sensor_json_if_enabled();
                } else if (descr_value == 0x0000) {
                    s_notify_enabled = false;
                }
            }
            break;
        }

        case ESP_GATTS_CONNECT_EVT:
            s_profile_tab[PROFILE_APP_ID].conn_id = param->connect.conn_id;
            s_status.connected = true;
            s_status.conn_id = param->connect.conn_id;
            format_bda(s_status.remote_addr, sizeof(s_status.remote_addr), param->connect.remote_bda);
            if (s_ble_enabled) {
                esp_err_t adv_ret = esp_ble_gap_stop_advertising();
                if (adv_ret != ESP_OK && adv_ret != ESP_ERR_INVALID_STATE) {
                    ESP_LOGW(TAG, "Stop advertising on connect failed: %s", esp_err_to_name(adv_ret));
                }
            }
            ESP_LOGI(TAG,
                     "Client connected: %02x:%02x:%02x:%02x:%02x:%02x",
                     param->connect.remote_bda[0],
                     param->connect.remote_bda[1],
                     param->connect.remote_bda[2],
                     param->connect.remote_bda[3],
                     param->connect.remote_bda[4],
                     param->connect.remote_bda[5]);
            break;

        case ESP_GATTS_DISCONNECT_EVT:
            ESP_LOGI(TAG, "Client disconnected");
            s_status.connected = false;
            s_status.conn_id = 0xFFFF;
            s_notify_enabled = false;
            s_last_notify_ms = 0;
            memset(s_status.remote_addr, 0, sizeof(s_status.remote_addr));
            snprintf(s_status.remote_addr, sizeof(s_status.remote_addr), "--:--:--:--:--:--");
            if (s_ble_enabled) {
                esp_ble_gap_start_advertising(&s_adv_params);
            }
            break;

        default:
            break;
    }
}

static void gatts_event_handler(esp_gatts_cb_event_t event,
                                esp_gatt_if_t gatts_if,
                                esp_ble_gatts_cb_param_t *param) {
    if (event == ESP_GATTS_REG_EVT) {
        if (param->reg.status == ESP_GATT_OK) {
            s_profile_tab[param->reg.app_id].gatts_if = gatts_if;
        } else {
            ESP_LOGE(TAG,
                     "GATTS register app failed app_id=%d status=%d",
                     param->reg.app_id,
                     param->reg.status);
            return;
        }
    }

    for (int idx = 0; idx < PROFILE_NUM; idx++) {
        if (gatts_if == ESP_GATT_IF_NONE || gatts_if == s_profile_tab[idx].gatts_if) {
            if (s_profile_tab[idx].callback) {
                s_profile_tab[idx].callback(event, gatts_if, param);
            }
        }
    }
}

}  // namespace

bool ble_gatt_service_start(const BleGattServiceConfig *cfg) {
    if (s_started) {
        esp_bt_controller_status_t bt_status = esp_bt_controller_get_status();
        esp_bluedroid_status_t bd_status = esp_bluedroid_get_status();
        if (bt_status == ESP_BT_CONTROLLER_STATUS_ENABLED &&
            bd_status == ESP_BLUEDROID_STATUS_ENABLED) {
            return true;
        }

        s_started = false;
        s_notify_enabled = false;
        s_adv_config_done = 0;
        s_adv_ready = false;
        s_adv_start_pending = false;
        s_status.started = false;
        s_status.connected = false;
        s_status.advertising = false;
        s_status.conn_id = 0xFFFF;
        s_profile_tab[PROFILE_APP_ID].gatts_if = ESP_GATT_IF_NONE;
        s_profile_tab[PROFILE_APP_ID].conn_id = 0xFFFF;
        s_profile_tab[PROFILE_APP_ID].service_handle = 0;
        s_profile_tab[PROFILE_APP_ID].char_handle = 0;
        s_profile_tab[PROFILE_APP_ID].descr_handle = 0;
    }

    if (cfg != nullptr) {
        s_cfg = *cfg;
        if (s_cfg.device_name == nullptr || s_cfg.device_name[0] == '\0') {
            s_cfg.device_name = "ESP32S3_GATT";
        }
        if (s_cfg.service_uuid == 0) {
            s_cfg.service_uuid = 0x00FF;
        }
        if (s_cfg.characteristic_uuid == 0) {
            s_cfg.characteristic_uuid = 0xFF01;
        }
        if (s_cfg.local_mtu < 23) {
            s_cfg.local_mtu = 247;
        }
    }

    memset(&s_status, 0, sizeof(s_status));
    s_adv_config_done = 0;
    s_adv_ready = false;
    s_adv_start_pending = false;
    load_ble_enabled_from_nvs();
    s_status.service_uuid = s_cfg.service_uuid;
    s_status.characteristic_uuid = s_cfg.characteristic_uuid;
    s_status.mtu = s_cfg.local_mtu;
    s_status.ble_enabled = s_ble_enabled;
    s_status.advertising_enabled = s_ble_enabled;
    s_status.conn_id = 0xFFFF;
    snprintf(s_status.remote_addr, sizeof(s_status.remote_addr), "--:--:--:--:--:--");
    if (s_cfg.device_name != nullptr) {
        snprintf(s_status.device_name, sizeof(s_status.device_name), "%s", s_cfg.device_name);
    }

    esp_err_t ret = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Release BT classic memory failed: %s", esp_err_to_name(ret));
        return false;
    }

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ret = esp_bt_controller_init(&bt_cfg);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "BT controller init failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "BT controller enable failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = esp_bluedroid_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Bluedroid init failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = esp_bluedroid_enable();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Bluedroid enable failed: %s", esp_err_to_name(ret));
        return false;
    }

    const uint8_t *local_bda = esp_bt_dev_get_address();
    if (local_bda != nullptr) {
        format_bda(s_status.local_addr, sizeof(s_status.local_addr), local_bda);
    }

    ret = esp_ble_gatts_register_callback(gatts_event_handler);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "GATTS callback register failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = esp_ble_gap_register_callback(gap_event_handler);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "GAP callback register failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = esp_ble_gatts_app_register(PROFILE_APP_ID);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "GATTS app register failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = esp_ble_gatt_set_local_mtu(s_cfg.local_mtu);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Set local MTU failed: %s", esp_err_to_name(ret));
    }

    s_started = true;
    s_status.started = true;
    ESP_LOGI(TAG,
             "BLE GATT service started (name=%s, service_uuid=0x%04X, char_uuid=0x%04X)",
             s_cfg.device_name,
             s_cfg.service_uuid,
             s_cfg.characteristic_uuid);
    return true;
}

bool ble_gatt_service_is_running() {
    if (!s_started) {
        return false;
    }

    esp_bt_controller_status_t bt_status = esp_bt_controller_get_status();
    esp_bluedroid_status_t bd_status = esp_bluedroid_get_status();
    return (bt_status == ESP_BT_CONTROLLER_STATUS_ENABLED &&
            bd_status == ESP_BLUEDROID_STATUS_ENABLED);
}

bool ble_gatt_service_get_status(BleGattStatus *out_status) {
    if (out_status == nullptr) {
        return false;
    }
    *out_status = s_status;
    return true;
}

bool ble_gatt_service_set_enabled(bool enabled) {
    if (enabled == s_ble_enabled) {
        if (enabled && !s_status.connected && !s_status.advertising && s_adv_ready) {
            esp_err_t start_ret = esp_ble_gap_start_advertising(&s_adv_params);
            if (start_ret != ESP_OK && start_ret != ESP_ERR_INVALID_STATE) {
                ESP_LOGW(TAG, "Start advertising failed: %s", esp_err_to_name(start_ret));
                return false;
            }
            if (start_ret == ESP_OK) {
                s_status.advertising = true;
            }
        }
        return true;
    }

    s_ble_enabled = enabled;
    s_status.ble_enabled = enabled;
    s_status.advertising_enabled = enabled;
    save_ble_enabled_to_nvs(enabled);

    if (!s_started) {
        return true;
    }

    if (!enabled) {
        s_notify_enabled = false;
        if (s_status.connected) {
            esp_err_t close_ret = esp_ble_gatts_close(
                s_profile_tab[PROFILE_APP_ID].gatts_if,
                s_profile_tab[PROFILE_APP_ID].conn_id);
            if (close_ret != ESP_OK && close_ret != ESP_ERR_INVALID_STATE) {
                ESP_LOGW(TAG, "Close GATT connection failed: %s", esp_err_to_name(close_ret));
            }
        }

        esp_err_t stop_ret = esp_ble_gap_stop_advertising();
        if (stop_ret != ESP_OK && stop_ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "Stop advertising failed: %s", esp_err_to_name(stop_ret));
            return false;
        }
        s_status.advertising = false;
        return true;
    }

    s_notify_enabled = false;
    if (s_status.connected) {
        esp_err_t close_ret = esp_ble_gatts_close(
            s_profile_tab[PROFILE_APP_ID].gatts_if,
            s_profile_tab[PROFILE_APP_ID].conn_id);
        if (close_ret != ESP_OK && close_ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "Close GATT connection failed: %s", esp_err_to_name(close_ret));
        }
    }

    esp_err_t stop_ret = esp_ble_gap_stop_advertising();
    if (stop_ret != ESP_OK && stop_ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "Stop advertising failed: %s", esp_err_to_name(stop_ret));
    }

    if (!s_adv_ready && esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_ENABLED) {
        s_adv_config_done = 0;
        s_adv_ready = false;

        esp_err_t adv_ret = esp_ble_gap_config_adv_data(&s_adv_data);
        if (adv_ret == ESP_OK) {
            s_adv_config_done |= ADV_CONFIG_FLAG;
        } else if (adv_ret == ESP_ERR_INVALID_STATE) {
            s_adv_ready = true;
        } else {
            ESP_LOGW(TAG, "config adv data failed: %s", esp_err_to_name(adv_ret));
            return false;
        }

        esp_err_t scan_ret = esp_ble_gap_config_adv_data(&s_scan_rsp_data);
        if (scan_ret == ESP_OK) {
            s_adv_config_done |= SCAN_RSP_CONFIG_FLAG;
        } else if (scan_ret == ESP_ERR_INVALID_STATE) {
            s_adv_ready = true;
        } else {
            ESP_LOGW(TAG, "config scan rsp failed: %s", esp_err_to_name(scan_ret));
            return false;
        }
    }

    if (!s_status.connected && s_adv_ready) {
        esp_err_t start_ret = esp_ble_gap_start_advertising(&s_adv_params);
        if (start_ret != ESP_OK && start_ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "Start advertising failed: %s", esp_err_to_name(start_ret));
            return false;
        }
        if (start_ret == ESP_OK) {
            s_status.advertising = true;
        }
    }

    return true;
}

bool ble_gatt_service_get_enabled(void) {
    return s_ble_enabled;
}

bool ble_gatt_service_set_advertising_enabled(bool enabled) {
    return ble_gatt_service_set_enabled(enabled);
}

bool ble_gatt_service_get_advertising_enabled(void) {
    return s_ble_enabled;
}

void ble_gatt_service_update_imu(float ax, float ay, float az, float gx, float gy, float gz, float yaw, float pitch, float roll) {
    s_imu_values[0] = ax;
    s_imu_values[1] = ay;
    s_imu_values[2] = az;
    s_imu_values[3] = gx;
    s_imu_values[4] = gy;
    s_imu_values[5] = gz;
    s_ypr_values[0] = yaw;
    s_ypr_values[1] = pitch;
    s_ypr_values[2] = roll;
    s_timestamp_ms = esp_timer_get_time() / 1000;
    push_sample(s_imu_values[0], s_imu_values[1], s_imu_values[2],
                s_imu_values[3], s_imu_values[4], s_imu_values[5],
				s_flex_values, 5);
    notify_sensor_json_if_enabled();
}

void ble_gatt_service_update_flex(const float *values, size_t count) {
    if (values == nullptr || count < 5) {
        return;
    }

    memcpy(s_flex_values, values, sizeof(s_flex_values));
    s_timestamp_ms = esp_timer_get_time() / 1000;
}
