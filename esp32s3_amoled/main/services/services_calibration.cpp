#include "services_calibration.h"

#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs.h"

#include "services_flexsensor.h"
#include "services_imu.h"
#include "services_lcd.h"

static const char *TAG = "CALIB";
static CalibrationServiceConfig s_cfg = {};

static constexpr const char *NVS_CALIB_NS = "flex_calib";
static constexpr const char *NVS_KEY_MIN_VALUES = "min_values";
static constexpr const char *NVS_KEY_MAX_VALUES = "max_values";
static constexpr const char *NVS_KEY_HAS_MIN = "has_min";
static constexpr const char *NVS_KEY_HAS_MAX = "has_max";

#define FLEX_F1_MAX_TRIGGER 2200
#define FLEX_F2_MAX_TRIGGER 2300
#define FLEX_F3_MAX_TRIGGER 2000
#define FLEX_F4_MAX_TRIGGER 1800
#define FLEX_F5_MAX_TRIGGER 2700

#define FLEX_F1_MIN_TRIGGER 2200
#define FLEX_F2_MIN_TRIGGER 2300
#define FLEX_F3_MIN_TRIGGER 2000
#define FLEX_F4_MIN_TRIGGER 1800
#define FLEX_F5_MIN_TRIGGER 2700

static uint16_t s_flex_max[FLEX_SENSOR_COUNT] = {};
static uint16_t s_flex_min[FLEX_SENSOR_COUNT] = {};
static bool s_has_flex_max = false;
static bool s_has_flex_min = false;

enum class FlexCaptureKind {
    None,
    CaptureMax,
    CaptureMin,
};

enum class CalibrationPhase {
    Idle,
    ImuGyroCalibrating,
    FlexMinMaxCalibrating,
};

static void save_flex_calibration_to_nvs(void)
{
    nvs_handle_t nvs_handle = 0;
    esp_err_t ret = nvs_open(NVS_CALIB_NS, NVS_READWRITE, &nvs_handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS open for flex calib write failed: %s", esp_err_to_name(ret));
        return;
    }

    ret = nvs_set_u8(nvs_handle, NVS_KEY_HAS_MIN, s_has_flex_min ? 1 : 0);
    if (ret == ESP_OK) {
        if (s_has_flex_min) {
            ret = nvs_set_blob(nvs_handle, NVS_KEY_MIN_VALUES, s_flex_min, sizeof(s_flex_min));
        } else {
            ret = nvs_erase_key(nvs_handle, NVS_KEY_MIN_VALUES);
            if (ret == ESP_ERR_NVS_NOT_FOUND) {
                ret = ESP_OK;
            }
        }
    }

    if (ret == ESP_OK) {
        ret = nvs_set_u8(nvs_handle, NVS_KEY_HAS_MAX, s_has_flex_max ? 1 : 0);
    }
    if (ret == ESP_OK) {
        if (s_has_flex_max) {
            ret = nvs_set_blob(nvs_handle, NVS_KEY_MAX_VALUES, s_flex_max, sizeof(s_flex_max));
        } else {
            ret = nvs_erase_key(nvs_handle, NVS_KEY_MAX_VALUES);
            if (ret == ESP_ERR_NVS_NOT_FOUND) {
                ret = ESP_OK;
            }
        }
    }

    if (ret == ESP_OK) {
        ret = nvs_commit(nvs_handle);
    }

    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS write flex calib failed: %s", esp_err_to_name(ret));
    }

    nvs_close(nvs_handle);
}

static void load_flex_calibration_from_nvs(void)
{
    s_has_flex_min = false;
    s_has_flex_max = false;

    if (flexsensor_get_min_max_range(s_flex_min, s_flex_max, FLEX_SENSOR_COUNT)) {
        s_has_flex_min = true;
        s_has_flex_max = true;
        ESP_LOGI(TAG, "Loaded flex min/max from flexsensor runtime (NVS-backed)");
    }
}

static void calibration_task(void *arg)
{
    (void)arg;

    gpio_config_t io_cfg = {};
    io_cfg.intr_type = GPIO_INTR_DISABLE;
    io_cfg.mode = GPIO_MODE_INPUT;
    io_cfg.pin_bit_mask = (1ULL << s_cfg.button_gpio);
    io_cfg.pull_up_en = s_cfg.active_low ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    io_cfg.pull_down_en = s_cfg.active_low ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE;
    gpio_config(&io_cfg);

    const TickType_t poll_ticks = pdMS_TO_TICKS(s_cfg.poll_interval_ms);
    const uint32_t debounce_ticks = (s_cfg.debounce_ms / s_cfg.poll_interval_ms) + 1;
    uint32_t stable_count = 0;
    bool last_state = false;
    bool pressed_state = false;

    static constexpr float AX_POS_TRIGGER = 8.0f;
    static constexpr float AX_NEG_TRIGGER = -8.0f;
    static constexpr float AX_POS_REARM = 6.0f;
    static constexpr float AX_NEG_REARM = -6.0f;
    static constexpr TickType_t FLEX_CAPTURE_DELAY_TICKS = pdMS_TO_TICKS(1000);
    static constexpr TickType_t FLEX_CAPTURE_AVG_WINDOW_TICKS = pdMS_TO_TICKS(3000);
    static constexpr float FLEX_MAX_STABILITY_PCT = 10.0f;
    static constexpr TickType_t FLEX_TRIGGER_WAIT_TIMEOUT_TICKS = pdMS_TO_TICKS(5000);
    bool pos_trigger_armed = true;
    bool neg_trigger_armed = true;
    FlexCaptureKind pending_capture = FlexCaptureKind::None;
    TickType_t capture_due_tick = 0;
    TickType_t capture_window_start_tick = 0;
    bool capture_window_active = false;
    uint32_t flex_accum[FLEX_SENSOR_COUNT] = {};
    uint32_t flex_sample_count = 0;
    uint16_t flex_window_min[FLEX_SENSOR_COUNT] = {};
    uint16_t flex_window_max[FLEX_SENSOR_COUNT] = {};
    bool flex_window_has_sample = false;

    CalibrationPhase calib_phase = CalibrationPhase::Idle;
    uint32_t imu_calib_target_done_count = 0;
    bool session_max_done = false;
    bool session_min_done = false;
    TickType_t flex_trigger_wait_deadline_tick = 0;

    while (true) {
        int level = gpio_get_level(s_cfg.button_gpio);
        bool is_pressed = s_cfg.active_low ? (level == 0) : (level != 0);
        TickType_t now_ticks = xTaskGetTickCount();

        float ax = 0.0f;
        float ay = 0.0f;
        float az = 0.0f;
        float gx = 0.0f;
        float gy = 0.0f;
        float gz = 0.0f;
        get_latest_imu(&ax, &ay, &az, &gx, &gy, &gz);

        if (is_pressed == last_state) {
            if (stable_count < debounce_ticks) {
                stable_count++;
            }
        } else {
            stable_count = 0;
        }

        if (stable_count >= debounce_ticks && is_pressed != pressed_state) {
            pressed_state = is_pressed;
            if (pressed_state) {
                flexsensor_calibrate_baseline();
                uint32_t current_done = imu_service_get_calibration_done_count();
                imu_service_request_calibration();
                calib_phase = CalibrationPhase::ImuGyroCalibrating;
                imu_calib_target_done_count = current_done + 1;

                pending_capture = FlexCaptureKind::None;
                capture_due_tick = 0;
                capture_window_start_tick = 0;
                capture_window_active = false;
                flex_sample_count = 0;
                pos_trigger_armed = true;
                neg_trigger_armed = true;
                session_max_done = false;
                session_min_done = false;

                lcd_service_show_message("Calibrating IMU gyro... waiting until finished.");
                ESP_LOGI(TAG, "Boot button pressed: start IMU gyro calibration, then flex MIN/MAX calibration");
            }
        }

        if (calib_phase == CalibrationPhase::ImuGyroCalibrating &&
            imu_service_get_calibration_done_count() >= imu_calib_target_done_count) {
            calib_phase = CalibrationPhase::FlexMinMaxCalibrating;
            flex_trigger_wait_deadline_tick = now_ticks + FLEX_TRIGGER_WAIT_TIMEOUT_TICKS;
            lcd_service_show_message("IMU gyro calibration done (saved to NVS). Flex: AX>8 MAX, AX<-8 MIN. Wait 1s then average 3s.");
            ESP_LOGI(TAG, "IMU gyro calibration finished (saved to NVS); continue with flex MIN/MAX capture");
        }

        if (calib_phase == CalibrationPhase::FlexMinMaxCalibrating &&
            pending_capture == FlexCaptureKind::None &&
            !session_max_done &&
            !session_min_done &&
            static_cast<int32_t>(now_ticks - flex_trigger_wait_deadline_tick) >= 0) {
            lcd_service_show_message("");
            calib_phase = CalibrationPhase::Idle;
            ESP_LOGI(TAG,
                     "No flex trigger (AX>8 or AX<-8) within 5s after gyro calibration; exit flex calibration and keep existing min/max");
        }

        if (calib_phase == CalibrationPhase::FlexMinMaxCalibrating && pending_capture == FlexCaptureKind::None) {
            uint16_t flex_now[FLEX_SENSOR_COUNT] = {};
            bool has_flex_now = get_latest_flex_values(flex_now, FLEX_SENSOR_COUNT);
            bool max_flex_condition = has_flex_now &&
                                      flex_now[0] > FLEX_F1_MAX_TRIGGER &&
                                      flex_now[1] > FLEX_F2_MAX_TRIGGER &&
                                      flex_now[2] > FLEX_F3_MAX_TRIGGER &&
                                      flex_now[3] > FLEX_F4_MAX_TRIGGER &&
                                      flex_now[4] > FLEX_F5_MAX_TRIGGER;
            bool min_flex_condition = has_flex_now &&
                                      flex_now[0] < FLEX_F1_MIN_TRIGGER &&
                                      flex_now[1] < FLEX_F2_MIN_TRIGGER &&
                                      flex_now[2] < FLEX_F3_MIN_TRIGGER &&
                                      flex_now[3] < FLEX_F4_MIN_TRIGGER &&
                                      flex_now[4] < FLEX_F5_MIN_TRIGGER;

            if (pos_trigger_armed && ax > AX_POS_TRIGGER && max_flex_condition) {
                pending_capture = FlexCaptureKind::CaptureMax;
                capture_due_tick = now_ticks + FLEX_CAPTURE_DELAY_TICKS;
                capture_window_active = false;
                pos_trigger_armed = false;
                ESP_LOGI(TAG,
                         "MAX trigger matched (AX+F1..F5): ax=%.2f, wait 1s then start MAX averaging (3s)",
                         ax);
            } else if (neg_trigger_armed && ax < AX_NEG_TRIGGER && min_flex_condition) {
                pending_capture = FlexCaptureKind::CaptureMin;
                capture_due_tick = now_ticks + FLEX_CAPTURE_DELAY_TICKS;
                capture_window_active = false;
                neg_trigger_armed = false;
                ESP_LOGI(TAG,
                         "MIN trigger matched (AX+F1..F5): ax=%.2f, wait 1s then start MIN averaging (3s)",
                         ax);
            }
        }

        if (!pos_trigger_armed && ax < AX_POS_REARM) {
            pos_trigger_armed = true;
        }
        if (!neg_trigger_armed && ax > AX_NEG_REARM) {
            neg_trigger_armed = true;
        }

        if (pending_capture != FlexCaptureKind::None &&
            static_cast<int32_t>(now_ticks - capture_due_tick) >= 0) {
            if (!capture_window_active) {
                capture_window_active = true;
                capture_window_start_tick = now_ticks;
                flex_sample_count = 0;
                flex_window_has_sample = false;
                for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                    flex_accum[i] = 0;
                    flex_window_min[i] = 0;
                    flex_window_max[i] = 0;
                }
                ESP_LOGI(TAG,
                         "Flex %s averaging started (3s)",
                         pending_capture == FlexCaptureKind::CaptureMax ? "MAX" : "MIN");
            }

            uint16_t flex_values[FLEX_SENSOR_COUNT] = {};
            if (get_latest_flex_values(flex_values, FLEX_SENSOR_COUNT)) {
                for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                    flex_accum[i] += flex_values[i];
                    if (!flex_window_has_sample) {
                        flex_window_min[i] = flex_values[i];
                        flex_window_max[i] = flex_values[i];
                    } else {
                        if (flex_values[i] < flex_window_min[i]) {
                            flex_window_min[i] = flex_values[i];
                        }
                        if (flex_values[i] > flex_window_max[i]) {
                            flex_window_max[i] = flex_values[i];
                        }
                    }
                }
                flex_window_has_sample = true;
                flex_sample_count++;
            }

            if (capture_window_active &&
                static_cast<int32_t>(now_ticks - capture_window_start_tick) >=
                    static_cast<int32_t>(FLEX_CAPTURE_AVG_WINDOW_TICKS)) {
                bool restart_same_capture = false;
                if (flex_sample_count > 0) {
                    bool stable = true;
                    float worst_pct = 0.0f;
                    size_t worst_idx = 0;

                    for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                        const float avg_value = static_cast<float>(flex_accum[i]) /
                                                static_cast<float>(flex_sample_count);
                        const float span = static_cast<float>(flex_window_max[i] - flex_window_min[i]);
                        const float denom = (avg_value > 1.0f) ? avg_value : 1.0f;
                        const float pct = (span * 100.0f) / denom;
                        if (pct > worst_pct) {
                            worst_pct = pct;
                            worst_idx = i;
                        }
                        if (pct > FLEX_MAX_STABILITY_PCT) {
                            stable = false;
                        }
                    }

                    if (!stable) {
                        ESP_LOGW(TAG,
                                 "Flex %s unstable: fluctuation too high (worst F%u=%.2f%% > %.2f%%), auto-restart next 3s",
                                 pending_capture == FlexCaptureKind::CaptureMax ? "MAX" : "MIN",
                                 (unsigned)(worst_idx + 1),
                                 worst_pct,
                                 FLEX_MAX_STABILITY_PCT);
                        lcd_service_show_message("Flex unstable (>10%). Auto retry next 3s...");
                        restart_same_capture = true;
                    } else if (pending_capture == FlexCaptureKind::CaptureMax) {
                        for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                            s_flex_max[i] = static_cast<uint16_t>(flex_accum[i] / flex_sample_count);
                        }
                        s_has_flex_max = true;
                        session_max_done = true;
                        ESP_LOGI(TAG,
                                 "Flex MAX avg (3s, %" PRIu32 " samples): [%" PRIu16 ", %" PRIu16 ", %" PRIu16 ", %" PRIu16 ", %" PRIu16 "]",
                                 flex_sample_count,
                                 s_flex_max[0],
                                 s_flex_max[1],
                                 s_flex_max[2],
                                 s_flex_max[3],
                                 s_flex_max[4]);
                        save_flex_calibration_to_nvs();
                        if (s_has_flex_min) {
                            if (!flexsensor_set_min_max_range(s_flex_min, s_flex_max, FLEX_SENSOR_COUNT)) {
                                ESP_LOGW(TAG, "Failed to apply flex min/max normalize range");
                            }
                        }
                        if (!session_min_done) {
                            lcd_service_show_message("MAX calibration done. Please perform MIN calibration.");
                        }
                    } else {
                        for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                            s_flex_min[i] = static_cast<uint16_t>(flex_accum[i] / flex_sample_count);
                        }
                        s_has_flex_min = true;
                        session_min_done = true;
                        ESP_LOGI(TAG,
                                 "Flex MIN avg (3s, %" PRIu32 " samples): [%" PRIu16 ", %" PRIu16 ", %" PRIu16 ", %" PRIu16 ", %" PRIu16 "]",
                                 flex_sample_count,
                                 s_flex_min[0],
                                 s_flex_min[1],
                                 s_flex_min[2],
                                 s_flex_min[3],
                                 s_flex_min[4]);
                        save_flex_calibration_to_nvs();
                        if (s_has_flex_max) {
                            if (!flexsensor_set_min_max_range(s_flex_min, s_flex_max, FLEX_SENSOR_COUNT)) {
                                ESP_LOGW(TAG, "Failed to apply flex min/max normalize range");
                            }
                        }
                        if (!session_max_done) {
                            lcd_service_show_message("MIN calibration done. Please perform MAX calibration.");
                        }
                    }
                } else {
                    ESP_LOGW(TAG, "Flex %s averaging failed: no valid samples in 3s window, auto-restart next 3s",
                             pending_capture == FlexCaptureKind::CaptureMax ? "MAX" : "MIN");
                    restart_same_capture = true;
                }

                capture_window_start_tick = 0;
                capture_window_active = false;
                flex_sample_count = 0;
                flex_window_has_sample = false;

                if (restart_same_capture) {
                    capture_due_tick = now_ticks;
                    continue;
                }

                pending_capture = FlexCaptureKind::None;
                capture_due_tick = 0;

                if (calib_phase == CalibrationPhase::FlexMinMaxCalibrating && session_max_done && session_min_done) {
                    lcd_service_show_message("");
                    calib_phase = CalibrationPhase::Idle;
                    ESP_LOGI(TAG, "Flex MIN/MAX calibration completed; hide calibration message");
                }
            }
        }

        if (s_has_flex_max && s_has_flex_min) {
            // Both sets captured; values are intentionally kept for later use.
        }

        last_state = is_pressed;
        vTaskDelay(poll_ticks);
    }
}

bool calibration_service_start(const CalibrationServiceConfig *cfg)
{
    if (cfg == nullptr) {
        return false;
    }

    s_cfg = *cfg;
    load_flex_calibration_from_nvs();

    BaseType_t ok = xTaskCreatePinnedToCore(
        calibration_task,
        "calibration_task",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        0);

    return ok == pdPASS;
}
