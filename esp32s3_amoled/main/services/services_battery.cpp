#include "services_battery.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "drivers_axp2101.h"
#include "services_lcd.h"

static const char *TAG = "BAT_SERVICE";

#if (portNUM_PROCESSORS > 1)
static constexpr BaseType_t BATTERY_TASK_CORE = 1;
#else
static constexpr BaseType_t BATTERY_TASK_CORE = 0;
#endif

static BatteryServiceConfig s_cfg = {};

static void battery_task(void *arg) {
    (void)arg;

    const TickType_t delay_ticks = pdMS_TO_TICKS(s_cfg.interval_ms);

    while (true) {
        int percent = -1;
        uint16_t batt_mv = 0;

        bool percent_ok = pmu_driver_get_battery_percent(&percent);
        bool volt_ok = pmu_driver_get_battery_voltage_mv(&batt_mv);

        if (!percent_ok || !volt_ok) {
            ESP_LOGW(TAG, "Read battery info failed");
        } else if (percent < 0) {
            ESP_LOGI(TAG, "Battery not connected");
        } else {
            //ESP_LOGI(TAG, "Battery: %d%% (%u mV)", percent, static_cast<unsigned>(batt_mv));
            ;
        }

        lcd_service_set_battery_percent(percent);

        vTaskDelay(delay_ticks);
    }
}

bool battery_service_start(const BatteryServiceConfig *cfg) {
    if (cfg == nullptr || cfg->interval_ms == 0) {
        return false;
    }

    s_cfg = *cfg;

    BaseType_t ok = xTaskCreatePinnedToCore(
        battery_task,
        "battery_service_task",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        BATTERY_TASK_CORE);

    return ok == pdPASS;
}
