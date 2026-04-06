#include "services_calibration.h"

#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "services_flexsensor.h"
#include "services_imu.h"

static const char *TAG = "CALIB";
static CalibrationServiceConfig s_cfg = {};

static uint16_t s_flex_max[FLEX_SENSOR_COUNT] = {};
static uint16_t s_flex_min[FLEX_SENSOR_COUNT] = {};
static bool s_has_flex_max = false;
static bool s_has_flex_min = false;

enum class FlexCaptureKind {
    None,
    CaptureMax,
    CaptureMin,
};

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

    bool pos_trigger_armed = true;
    bool neg_trigger_armed = true;
    FlexCaptureKind pending_capture = FlexCaptureKind::None;
    TickType_t capture_due_tick = 0;
    TickType_t capture_window_start_tick = 0;
    bool capture_window_active = false;
    uint32_t flex_accum[FLEX_SENSOR_COUNT] = {};
    uint32_t flex_sample_count = 0;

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
                imu_service_request_calibration();
                ESP_LOGI(TAG, "Boot button pressed: flex+imu calibration requested");
            }
        }

        if (pending_capture == FlexCaptureKind::None) {
            if (pos_trigger_armed && ax > AX_POS_TRIGGER) {
                pending_capture = FlexCaptureKind::CaptureMax;
                capture_due_tick = now_ticks + FLEX_CAPTURE_DELAY_TICKS;
                capture_window_active = false;
                pos_trigger_armed = false;
                ESP_LOGI(TAG, "AX trigger +: ax=%.2f, start flex MAX average after 1s", ax);
            } else if (neg_trigger_armed && ax < AX_NEG_TRIGGER) {
                pending_capture = FlexCaptureKind::CaptureMin;
                capture_due_tick = now_ticks + FLEX_CAPTURE_DELAY_TICKS;
                capture_window_active = false;
                neg_trigger_armed = false;
                ESP_LOGI(TAG, "AX trigger -: ax=%.2f, start flex MIN average after 1s", ax);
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
                for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                    flex_accum[i] = 0;
                }
                ESP_LOGI(TAG,
                         "Flex %s averaging started (3s)",
                         pending_capture == FlexCaptureKind::CaptureMax ? "MAX" : "MIN");
            }

            uint16_t flex_values[FLEX_SENSOR_COUNT] = {};
            if (get_latest_flex_values(flex_values, FLEX_SENSOR_COUNT)) {
                for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                    flex_accum[i] += flex_values[i];
                }
                flex_sample_count++;
            }

            if (capture_window_active &&
                static_cast<int32_t>(now_ticks - capture_window_start_tick) >=
                    static_cast<int32_t>(FLEX_CAPTURE_AVG_WINDOW_TICKS)) {
                if (flex_sample_count > 0) {
                    if (pending_capture == FlexCaptureKind::CaptureMax) {
                        for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                            s_flex_max[i] = static_cast<uint16_t>(flex_accum[i] / flex_sample_count);
                        }
                        s_has_flex_max = true;
                        ESP_LOGI(TAG,
                                 "Flex MAX avg (3s, %" PRIu32 " samples): [%" PRIu16 ", %" PRIu16 ", %" PRIu16 ", %" PRIu16 ", %" PRIu16 "]",
                                 flex_sample_count,
                                 s_flex_max[0],
                                 s_flex_max[1],
                                 s_flex_max[2],
                                 s_flex_max[3],
                                 s_flex_max[4]);
                        if (s_has_flex_min) {
                            if (!flexsensor_set_min_max_range(s_flex_min, s_flex_max, FLEX_SENSOR_COUNT)) {
                                ESP_LOGW(TAG, "Failed to apply flex min/max normalize range");
                            }
                        }
                    } else {
                        for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                            s_flex_min[i] = static_cast<uint16_t>(flex_accum[i] / flex_sample_count);
                        }
                        s_has_flex_min = true;
                        ESP_LOGI(TAG,
                                 "Flex MIN avg (3s, %" PRIu32 " samples): [%" PRIu16 ", %" PRIu16 ", %" PRIu16 ", %" PRIu16 ", %" PRIu16 "]",
                                 flex_sample_count,
                                 s_flex_min[0],
                                 s_flex_min[1],
                                 s_flex_min[2],
                                 s_flex_min[3],
                                 s_flex_min[4]);
                        if (s_has_flex_max) {
                            if (!flexsensor_set_min_max_range(s_flex_min, s_flex_max, FLEX_SENSOR_COUNT)) {
                                ESP_LOGW(TAG, "Failed to apply flex min/max normalize range");
                            }
                        }
                    }
                } else {
                    ESP_LOGW(TAG, "Flex averaging failed: no valid samples in 3s window");
                }

                pending_capture = FlexCaptureKind::None;
                capture_due_tick = 0;
                capture_window_start_tick = 0;
                capture_window_active = false;
                flex_sample_count = 0;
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
