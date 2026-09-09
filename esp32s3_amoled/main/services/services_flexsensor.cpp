#include "services_flexsensor.h"

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs.h"
#include "hal.h"
#include "services_lcd.h"
#if CONFIG_AURA_PROFILE_GESTURE_BLE
#include "services_ble_gatt.h"
#include "services_ble_hid_mouse.h"
#endif

static const char *TAG = "FLEX_SENSOR";

#define FLEX_RANGE_MIN_SPAN 1
#define FLEX_RANGE_INVALID_OUTPUT 0.0f
#define SCALE 100.0f

#define FLEX_NVS_NS "flex_calib"
#define FLEX_NVS_KEY_MIN_VALUES "min_values"
#define FLEX_NVS_KEY_MAX_VALUES "max_values"
#define FLEX_NVS_KEY_HAS_MIN "has_min"
#define FLEX_NVS_KEY_HAS_MAX "has_max"
#define FLEX_NVS_KEY_CLICK_L_ON "click_l_on"
#define FLEX_NVS_KEY_CLICK_L_OFF "click_l_off"
#define FLEX_NVS_KEY_CLICK_R_ON "click_r_on"
#define FLEX_NVS_KEY_CLICK_R_OFF "click_r_off"

static constexpr uart_port_t FLEX_UART_PORT = UART_NUM_1;
static constexpr int FLEX_UART_TX_PIN = 42;
static constexpr int FLEX_UART_RX_PIN = 41;

static FlexUartServiceConfig s_cfg = {};
static uint16_t s_values[FLEX_SENSOR_COUNT] = {};
static uint16_t s_baseline[FLEX_SENSOR_COUNT] = {};
static bool s_has_baseline = false;
static uint16_t s_range_min[FLEX_SENSOR_COUNT] = {};
static uint16_t s_range_max[FLEX_SENSOR_COUNT] = {};
static bool s_has_range = false;
static bool s_nvs_range_checked = false;
#if CONFIG_AURA_PROFILE_GESTURE_BLE
static uint8_t s_mouse_buttons = 0;
static bool s_left_pressed = false;
static bool s_right_pressed = false;
#endif

static constexpr float FLEX_CLICK_THRESHOLD_MIN = 0.0f;
static constexpr float FLEX_CLICK_THRESHOLD_MAX = 100.0f;
static float s_flex_left_on = 65.0f;
static float s_flex_left_off = 70.0f;
static float s_flex_right_on = 70.0f;
static float s_flex_right_off = 75.0f;
static bool s_click_thresholds_nvs_checked = false;

static bool flexsensor_save_click_thresholds_to_nvs(void) {
    nvs_handle_t nvs_handle = 0;
    esp_err_t ret = nvs_open(FLEX_NVS_NS, NVS_READWRITE, &nvs_handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS open for click thresholds write failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = nvs_set_u32(nvs_handle, FLEX_NVS_KEY_CLICK_L_ON, (uint32_t)(s_flex_left_on * 10.0f + 0.5f));
    if (ret == ESP_OK) {
        ret = nvs_set_u32(nvs_handle, FLEX_NVS_KEY_CLICK_L_OFF, (uint32_t)(s_flex_left_off * 10.0f + 0.5f));
    }
    if (ret == ESP_OK) {
        ret = nvs_set_u32(nvs_handle, FLEX_NVS_KEY_CLICK_R_ON, (uint32_t)(s_flex_right_on * 10.0f + 0.5f));
    }
    if (ret == ESP_OK) {
        ret = nvs_set_u32(nvs_handle, FLEX_NVS_KEY_CLICK_R_OFF, (uint32_t)(s_flex_right_off * 10.0f + 0.5f));
    }
    if (ret == ESP_OK) {
        ret = nvs_commit(nvs_handle);
    }

    nvs_close(nvs_handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS write click thresholds failed: %s", esp_err_to_name(ret));
        return false;
    }

    return true;
}

static void flexsensor_try_load_click_thresholds_from_nvs(void) {
    if (s_click_thresholds_nvs_checked) {
        return;
    }
    s_click_thresholds_nvs_checked = true;

    nvs_handle_t nvs_handle = 0;
    esp_err_t ret = nvs_open(FLEX_NVS_NS, NVS_READONLY, &nvs_handle);
    if (ret != ESP_OK) {
        return;
    }

    uint32_t l_on_x10 = 0;
    uint32_t l_off_x10 = 0;
    uint32_t r_on_x10 = 0;
    uint32_t r_off_x10 = 0;

    ret = nvs_get_u32(nvs_handle, FLEX_NVS_KEY_CLICK_L_ON, &l_on_x10);
    if (ret == ESP_OK) {
        ret = nvs_get_u32(nvs_handle, FLEX_NVS_KEY_CLICK_L_OFF, &l_off_x10);
    }
    if (ret == ESP_OK) {
        ret = nvs_get_u32(nvs_handle, FLEX_NVS_KEY_CLICK_R_ON, &r_on_x10);
    }
    if (ret == ESP_OK) {
        ret = nvs_get_u32(nvs_handle, FLEX_NVS_KEY_CLICK_R_OFF, &r_off_x10);
    }
    nvs_close(nvs_handle);

    if (ret != ESP_OK) {
        return;
    }

    const float left_on = (float)l_on_x10 / 10.0f;
    const float left_off = (float)l_off_x10 / 10.0f;
    const float right_on = (float)r_on_x10 / 10.0f;
    const float right_off = (float)r_off_x10 / 10.0f;

    if (left_on < FLEX_CLICK_THRESHOLD_MIN || left_on > FLEX_CLICK_THRESHOLD_MAX ||
        left_off < FLEX_CLICK_THRESHOLD_MIN || left_off > FLEX_CLICK_THRESHOLD_MAX ||
        right_on < FLEX_CLICK_THRESHOLD_MIN || right_on > FLEX_CLICK_THRESHOLD_MAX ||
        right_off < FLEX_CLICK_THRESHOLD_MIN || right_off > FLEX_CLICK_THRESHOLD_MAX ||
        left_on >= left_off || right_on >= right_off) {
        ESP_LOGW(TAG, "Stored click thresholds invalid, using defaults");
        return;
    }

    s_flex_left_on = left_on;
    s_flex_left_off = left_off;
    s_flex_right_on = right_on;
    s_flex_right_off = right_off;
    ESP_LOGI(TAG,
             "Loaded click thresholds from NVS: L(on=%.1f off=%.1f), R(on=%.1f off=%.1f)",
             s_flex_left_on,
             s_flex_left_off,
             s_flex_right_on,
             s_flex_right_off);
}

class KalmanFilter1D {
private:
    float R;
    float Q;
    float P;
    float P_init;
    float X;
    bool initialized;

public:
    KalmanFilter1D(float r_measure, float q_process, float p_init = 3.0f)
        : R(r_measure), Q(q_process), P(p_init), P_init(p_init), X(0.0f), initialized(false) {}

    float update(float measurement) {
        if (!initialized) {
            X = measurement;
            initialized = true;
            return X;
        }

        P = P + Q;
        float K = P / (P + R);
        X = X + K * (measurement - X);
        P = (1.0f - K) * P;
        return X;
    }
};

static constexpr float FLEX_KALMAN_R = 5.0f;
static constexpr float FLEX_KALMAN_Q = 1.5f;
static constexpr float FLEX_KALMAN_P_INIT = 3.0f;

static KalmanFilter1D s_flex_kf_f1(FLEX_KALMAN_R, FLEX_KALMAN_Q, FLEX_KALMAN_P_INIT);
static KalmanFilter1D s_flex_kf_f2(FLEX_KALMAN_R, FLEX_KALMAN_Q, FLEX_KALMAN_P_INIT);
static KalmanFilter1D s_flex_kf_f3(FLEX_KALMAN_R, FLEX_KALMAN_Q, FLEX_KALMAN_P_INIT);
static KalmanFilter1D s_flex_kf_f4(FLEX_KALMAN_R, FLEX_KALMAN_Q, FLEX_KALMAN_P_INIT);
static KalmanFilter1D s_flex_kf_f5(FLEX_KALMAN_R, FLEX_KALMAN_Q, FLEX_KALMAN_P_INIT);

static KalmanFilter1D *const s_flex_kf[FLEX_SENSOR_COUNT] = {
    &s_flex_kf_f1,
    &s_flex_kf_f2,
    &s_flex_kf_f3,
    &s_flex_kf_f4,
    &s_flex_kf_f5,
};

static void flexsensor_filter_raw_values(const uint16_t *raw_values, uint16_t *filtered_values) {
    if (raw_values == nullptr || filtered_values == nullptr) {
        return;
    }

    for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
        float filtered = s_flex_kf[i]->update(static_cast<float>(raw_values[i]));
        if (filtered < 0.0f) {
            filtered = 0.0f;
        } else if (filtered > 65535.0f) {
            filtered = 65535.0f;
        }
        filtered_values[i] = static_cast<uint16_t>(filtered + 0.5f);
    }
}

static bool flexsensor_try_load_range_from_nvs(void) {
    if (s_has_range) {
        return true;
    }
    if (s_nvs_range_checked) {
        return false;
    }
    s_nvs_range_checked = true;

    nvs_handle_t nvs_handle = 0;
    esp_err_t ret = nvs_open(FLEX_NVS_NS, NVS_READONLY, &nvs_handle);
    if (ret != ESP_OK) {
        return false;
    }

    uint8_t has_min = 0;
    uint8_t has_max = 0;
    ret = nvs_get_u8(nvs_handle, FLEX_NVS_KEY_HAS_MIN, &has_min);
    if (ret != ESP_OK) {
        nvs_close(nvs_handle);
        return false;
    }
    ret = nvs_get_u8(nvs_handle, FLEX_NVS_KEY_HAS_MAX, &has_max);
    if (ret != ESP_OK || has_min == 0 || has_max == 0) {
        nvs_close(nvs_handle);
        return false;
    }

    size_t min_blob_size = sizeof(s_range_min);
    size_t max_blob_size = sizeof(s_range_max);
    ret = nvs_get_blob(nvs_handle, FLEX_NVS_KEY_MIN_VALUES, s_range_min, &min_blob_size);
    if (ret != ESP_OK || min_blob_size != sizeof(s_range_min)) {
        nvs_close(nvs_handle);
        return false;
    }
    ret = nvs_get_blob(nvs_handle, FLEX_NVS_KEY_MAX_VALUES, s_range_max, &max_blob_size);
    nvs_close(nvs_handle);
    if (ret != ESP_OK || max_blob_size != sizeof(s_range_max)) {
        return false;
    }

    for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
        if (s_range_max[i] <= s_range_min[i]) {
            s_range_max[i] = static_cast<uint16_t>(s_range_min[i] + FLEX_RANGE_MIN_SPAN);
        }
    }

    s_has_range = true;
    ESP_LOGI(TAG, "Flex normalize range loaded from NVS");
    return true;
}

bool get_latest_flex_values(uint16_t *values, size_t count) {
    if (values == nullptr || count < FLEX_SENSOR_COUNT) {
        return false;
    }

    memcpy(values, s_values, sizeof(s_values));
    return true;
}

bool flexsensor_calibrate_baseline(void) {
    memcpy(s_baseline, s_values, sizeof(s_baseline));
    s_has_baseline = true;
    ESP_LOGI(TAG, "Flex calibration: baseline updated");
    return true;
}


bool flexsensor_set_min_max_range(const uint16_t *min_values, const uint16_t *max_values, size_t count) {
    if (min_values == nullptr || max_values == nullptr || count != FLEX_SENSOR_COUNT) {
        return false;
    }

    for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
        uint16_t min_v = min_values[i];
        uint16_t max_v = max_values[i];
        if (max_v <= min_v) {
            max_v = static_cast<uint16_t>(min_v + 1);
        }
        s_range_min[i] = min_v;
        s_range_max[i] = max_v;
    }

    s_has_range = true;
    s_nvs_range_checked = true;
    ESP_LOGI(TAG,
             "Flex normalize range set: min=[%u,%u,%u,%u,%u], max=[%u,%u,%u,%u,%u]",
             s_range_min[0],
             s_range_min[1],
             s_range_min[2],
             s_range_min[3],
             s_range_min[4],
             s_range_max[0],
             s_range_max[1],
             s_range_max[2],
             s_range_max[3],
             s_range_max[4]);
    return true;
}

bool flexsensor_get_min_max_range(uint16_t *min_values, uint16_t *max_values, size_t count) {
    if (min_values == nullptr || max_values == nullptr || count < FLEX_SENSOR_COUNT) {
        return false;
    }

    if (!s_has_range && !flexsensor_try_load_range_from_nvs()) {
        return false;
    }

    memcpy(min_values, s_range_min, sizeof(s_range_min));
    memcpy(max_values, s_range_max, sizeof(s_range_max));
    return true;
}

bool get_latest_flex_values_normalized(float *values, size_t count) {
    if (values == nullptr || count < FLEX_SENSOR_COUNT) {
        return false;
    }

    if (!s_has_range && !flexsensor_try_load_range_from_nvs()) {
        return false;
    }

    for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
        const float raw = static_cast<float>(s_values[i]);
        const float min_v = static_cast<float>(s_range_min[i]);
        const float max_v = static_cast<float>(s_range_max[i]);
        float norm = ((raw - min_v) / (max_v - min_v)) * 100.0f;
        if (norm < 0.0f) {
            norm = 0.0f;
        } else if (norm > 100.0f) {
            norm = 100.0f;
        }
        values[i] = norm;
    }
    return true;
}

bool flexsensor_set_click_thresholds(float left_on, float left_off, float right_on, float right_off) {
    flexsensor_try_load_click_thresholds_from_nvs();

    if (left_on < FLEX_CLICK_THRESHOLD_MIN || left_on > FLEX_CLICK_THRESHOLD_MAX ||
        left_off < FLEX_CLICK_THRESHOLD_MIN || left_off > FLEX_CLICK_THRESHOLD_MAX ||
        right_on < FLEX_CLICK_THRESHOLD_MIN || right_on > FLEX_CLICK_THRESHOLD_MAX ||
        right_off < FLEX_CLICK_THRESHOLD_MIN || right_off > FLEX_CLICK_THRESHOLD_MAX) {
        return false;
    }

    if (left_on >= left_off || right_on >= right_off) {
        return false;
    }

    s_flex_left_on = left_on;
    s_flex_left_off = left_off;
    s_flex_right_on = right_on;
    s_flex_right_off = right_off;
    ESP_LOGI(TAG,
             "Flex click thresholds set: L(on=%.1f off=%.1f), R(on=%.1f off=%.1f)",
             s_flex_left_on,
             s_flex_left_off,
             s_flex_right_on,
             s_flex_right_off);
    return true;
}

bool flexsensor_get_click_thresholds(float *left_on, float *left_off, float *right_on, float *right_off) {
    flexsensor_try_load_click_thresholds_from_nvs();

    if (left_on == nullptr || left_off == nullptr || right_on == nullptr || right_off == nullptr) {
        return false;
    }

    *left_on = s_flex_left_on;
    *left_off = s_flex_left_off;
    *right_on = s_flex_right_on;
    *right_off = s_flex_right_off;
    return true;
}

bool flexsensor_save_click_thresholds(void) {
    flexsensor_try_load_click_thresholds_from_nvs();
    return flexsensor_save_click_thresholds_to_nvs();
}

#if CONFIG_AURA_PROFILE_GESTURE_BLE
static void update_mouse_buttons_from_flex(const float *values) {
    flexsensor_try_load_click_thresholds_from_nvs();

    if (values == nullptr || FLEX_SENSOR_COUNT < 4) {
        return;
    }

    const float left_value = values[1];
    const float right_value = values[2];

    const bool left_above = left_value <= s_flex_left_on;
    const bool left_below = left_value >= s_flex_left_off;
    const bool right_above = right_value <= s_flex_right_on;
    const bool right_below = right_value >= s_flex_right_off;

    bool next_left = s_left_pressed;
    bool next_right = s_right_pressed;

    if (!s_left_pressed && left_above) {
        next_left = true;
    } else if (s_left_pressed && left_below) {
        next_left = false;
    }

    if (!s_right_pressed && right_above) {
        next_right = true;
    } else if (s_right_pressed && right_below) {
        next_right = false;
    }

    if (next_left == s_left_pressed && next_right == s_right_pressed) {
        return;
    }

    s_left_pressed = next_left;
    s_right_pressed = next_right;

    uint8_t buttons = 0;
    if (s_left_pressed) {
        buttons |= 0x01;
    }
    if (s_right_pressed) {
        buttons |= 0x02;
    }

    s_mouse_buttons = buttons;
    if (ble_hid_mouse_is_enabled()) {
        ESP_LOGI(TAG, "Flex click: left=%d right=%d", s_left_pressed ? 1 : 0, s_right_pressed ? 1 : 0);
        ble_hid_mouse_set_buttons(s_mouse_buttons);
    }
}
#endif

static uint32_t s_request_sent_count = 0;
static uint32_t s_valid_frame_count = 0;
static uint32_t s_sample_fail_count = 0;
static volatile bool s_waiting_for_response = false;
static volatile bool s_response_received = false;
static constexpr BaseType_t FLEX_TASK_CORE = 0;

static uint16_t crc16_ccitt(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 0x8000) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

static bool uart_init() {
    HalUartConfig cfg = {};
    cfg.port = FLEX_UART_PORT;
    cfg.baud_rate = s_cfg.baud_rate;

    s_cfg.uart_port = FLEX_UART_PORT;

    if (!hal_uart_init(&cfg)) {
        return false;
    }

    if (uart_set_pin(FLEX_UART_PORT,
                     FLEX_UART_TX_PIN,
                     FLEX_UART_RX_PIN,
                     UART_PIN_NO_CHANGE,
                     UART_PIN_NO_CHANGE) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set UART pins: TX=%d RX=%d", FLEX_UART_TX_PIN, FLEX_UART_RX_PIN);
        return false;
    }

    ESP_LOGI(TAG, "UART configured: port=%d, TX=%d, RX=%d", (int)FLEX_UART_PORT, FLEX_UART_TX_PIN, FLEX_UART_RX_PIN);
    return true;
}


static void uart_tx_task(void *arg) {
    (void)arg;

    const uint8_t req_frame[5] = {0xAA, 0x55, 0x01, 0x55, 0xAA};

    const TickType_t req_interval = pdMS_TO_TICKS(s_cfg.interval_ms);
    const TickType_t resp_timeout = pdMS_TO_TICKS(5);
    const TickType_t stats_interval = pdMS_TO_TICKS(100);
    TickType_t last_req_tick = xTaskGetTickCount();
    TickType_t last_sample_tick = last_req_tick;
    TickType_t last_stats_tick = last_req_tick;
    uint8_t req_retry_count = 0;
    uint8_t logout_time = 0;
    ESP_LOGI(TAG, "uart_tx_task started");
    while (true) {
        TickType_t now = xTaskGetTickCount();
       
        if (!s_waiting_for_response && (now - last_sample_tick) >= req_interval) {
            hal_uart_write(s_cfg.uart_port, req_frame, sizeof(req_frame));
            s_request_sent_count++;
            last_req_tick = now;
            last_sample_tick = now;
            s_waiting_for_response = true;
            s_response_received = false;
            req_retry_count = 0;
        }

        if (s_waiting_for_response && s_response_received) {
            s_waiting_for_response = false;
            req_retry_count = 0;
        }

        if (s_waiting_for_response && (now - last_req_tick) > resp_timeout) {
            if (req_retry_count == 0) {
                hal_uart_write(s_cfg.uart_port, req_frame, sizeof(req_frame));
                last_req_tick = now;
                req_retry_count = 1;
            } else {
                s_waiting_for_response = false;
                s_response_received = false;
                req_retry_count = 0;
                s_sample_fail_count++;
            }
        }

        if ((now - last_stats_tick) >= stats_interval) {
            float frame_per_request_rate = 0.0f;
            if (s_request_sent_count > 0) {
                frame_per_request_rate = (100.0f * static_cast<float>(s_valid_frame_count)) /
                                         static_cast<float>(s_request_sent_count);
            }
            logout_time++;
            if(logout_time >= 100) {
               ESP_LOGI(TAG,
                    "UART stability: req_sent=%" PRIu32 ", rx_frames=%" PRIu32 ", frame_per_req=%.1f%%",
                    s_request_sent_count,
                    s_valid_frame_count,
                    frame_per_request_rate);
                    logout_time = 0;
            }
            lcd_service_set_flex_uart_stats(s_request_sent_count, s_valid_frame_count);
            last_stats_tick = now;
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

static void uart_rx_task(void *arg) {
    (void)arg;

    const size_t payload_len = 10;
    const size_t crc_len = 2;
    uint16_t raw_values[5] = {};
    uint16_t filtered_values[5] = {};
    float scaled_values[5] = {};
    uint8_t payload[payload_len] = {};
    uint8_t crc_bytes[crc_len] = {};
    size_t payload_index = 0;
    size_t crc_index = 0;

    const TickType_t resp_timeout = pdMS_TO_TICKS(5);
    TickType_t last_rx_tick = 0;

    enum ParseState {
        WAIT_START_0,
        WAIT_START_1,
        READ_PAYLOAD,
        READ_CRC,
        WAIT_END_0,
        WAIT_END_1,
    };

    ParseState state = WAIT_START_0;

    ESP_LOGI(TAG, "uart_rx_task started");
    while (true) {
        uint8_t rx_buf[32] = {};
        int len = hal_uart_read(s_cfg.uart_port, rx_buf, sizeof(rx_buf), pdMS_TO_TICKS(5));
        if (len <= 0) {
            continue;
        }

        TickType_t now = xTaskGetTickCount();
        for (int i = 0; i < len; ++i) {
            uint8_t rx_byte = rx_buf[i];

            if (last_rx_tick != 0 && (now - last_rx_tick) > resp_timeout) {
                state = WAIT_START_0;
                payload_index = 0;
                crc_index = 0;
            }
            last_rx_tick = now;

            switch (state) {
            case WAIT_START_0:
                if (rx_byte == 0x00) {
                    state = WAIT_START_1;
                }
                break;
            case WAIT_START_1:
                if (rx_byte == 0x00) {
                    payload_index = 0;
                    state = READ_PAYLOAD;
                } else {
                    state = WAIT_START_0;
                }
                break;
            case READ_PAYLOAD:
                if (payload_index < payload_len) {
                    payload[payload_index++] = rx_byte;
                } else {
                    state = WAIT_START_0;
                    break;
                }
                if (payload_index == payload_len) {
                    crc_index = 0;
                    state = READ_CRC;
                }
                break;
            case READ_CRC:
                if (crc_index < crc_len) {
                    crc_bytes[crc_index++] = rx_byte;
                } else {
                    state = WAIT_START_0;
                    break;
                }
                if (crc_index == crc_len) {
                    state = WAIT_END_0;
                }
                break;
            case WAIT_END_0:
                if (rx_byte == 0xFF) {
                    state = WAIT_END_1;
                } else {
                    state = WAIT_START_0;
                }
                break;
            case WAIT_END_1:
                if (rx_byte == 0xFF) {
                    uint16_t crc_rx = static_cast<uint16_t>(crc_bytes[0]) |
                                      (static_cast<uint16_t>(crc_bytes[1]) << 8);
                    uint16_t crc_calc = crc16_ccitt(payload, payload_len);

                    if (crc_rx != crc_calc) {
                        ESP_LOGW(TAG, "CRC mismatch: rx=%04X calc=%04X", crc_rx, crc_calc);
                        state = WAIT_START_0;
                        break;
                    }

                    for (size_t j = 0; j < FLEX_SENSOR_COUNT; ++j) {
                        raw_values[j] = static_cast<uint16_t>(payload[j * 2]) |
                                        (static_cast<uint16_t>(payload[j * 2 + 1]) << 8);
                    }
                    flexsensor_filter_raw_values(raw_values, filtered_values);
                    memcpy(s_values, filtered_values, sizeof(filtered_values));
                    const bool has_normalized_values =
                        get_latest_flex_values_normalized(scaled_values, FLEX_SENSOR_COUNT);
                    if (!has_normalized_values) {
                        memset(scaled_values, 0, sizeof(scaled_values));
                    }
                    lcd_service_set_flex_values(filtered_values, scaled_values, FLEX_SENSOR_COUNT);
#if CONFIG_AURA_PROFILE_GESTURE_BLE
                    if (has_normalized_values) {
                        ble_gatt_service_update_flex(scaled_values, FLEX_SENSOR_COUNT);
                        update_mouse_buttons_from_flex(scaled_values);
                    }
#endif
                    s_valid_frame_count++;
                    s_response_received = true;
                }
                state = WAIT_START_0;
                break;
            default:
                state = WAIT_START_0;
                break;
            }
        }
    }
}

bool flex_uart_service_start(const FlexUartServiceConfig *cfg) {
    if (cfg == nullptr) {
        return false;
    }

    s_cfg = *cfg;

    if (!uart_init()) {
        return false;
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        uart_tx_task,
        "flex_uart_tx",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        FLEX_TASK_CORE);

    if (ok != pdPASS) {
        return false;
    }

    ok = xTaskCreatePinnedToCore(
        uart_rx_task,
        "flex_uart_rx",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        FLEX_TASK_CORE);

    return ok == pdPASS;
}

bool flex_uart_service_update_values(const uint16_t *values, size_t count) {
    if (values == nullptr || count != FLEX_SENSOR_COUNT) {
        return false;
    }

    uint16_t filtered_values[FLEX_SENSOR_COUNT] = {};
    flexsensor_filter_raw_values(values, filtered_values);
    memcpy(s_values, filtered_values, sizeof(s_values));
    return true;
}
