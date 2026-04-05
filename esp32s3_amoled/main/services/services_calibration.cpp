#include "services_calibration.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "services_flexsensor.h"
#include "services_imu.h"

static const char *TAG = "CALIB";
static CalibrationServiceConfig s_cfg = {};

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

    while (true) {
        int level = gpio_get_level(s_cfg.button_gpio);
        bool is_pressed = s_cfg.active_low ? (level == 0) : (level != 0);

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
