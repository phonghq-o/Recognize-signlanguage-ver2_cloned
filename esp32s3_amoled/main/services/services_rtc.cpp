#include "services_rtc.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "drivers_pcf85063.h"
#include "services_lcd.h"

static const char *TAG = "RTC_SERVICE";

#if (portNUM_PROCESSORS > 1)
static constexpr BaseType_t RTC_TASK_CORE = 1;
#else
static constexpr BaseType_t RTC_TASK_CORE = 0;
#endif

static RtcServiceConfig s_cfg = {};

static void rtc_task(void *arg) {
    (void)arg;

    RtcDateTime rtc_value = {};
    TickType_t delay_ticks = pdMS_TO_TICKS(s_cfg.interval_ms);

    while (true) {
        if (!rtc_driver_get_time(&rtc_value)) {
            ESP_LOGE(TAG, "Failed to read RTC time");
        } else {
            // ESP_LOGI(TAG,
            //          "RTC: %02u:%02u:%02u %02u/%02u/%04u",
            //          static_cast<unsigned>(rtc_value.hour),
            //          static_cast<unsigned>(rtc_value.minute),
            //          static_cast<unsigned>(rtc_value.second),
            //          static_cast<unsigned>(rtc_value.day),
            //          static_cast<unsigned>(rtc_value.month),
            //          static_cast<unsigned>(rtc_value.year));

            lcd_service_set_time(rtc_value.hour, rtc_value.minute, rtc_value.second);
        }

        vTaskDelay(delay_ticks);
    }
}

bool rtc_service_start(const RtcServiceConfig *cfg) {
    if (cfg == nullptr || cfg->interval_ms == 0) {
        return false;
    }

    s_cfg = *cfg;

    BaseType_t ok = xTaskCreatePinnedToCore(
        rtc_task,
        "rtc_service_task",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        RTC_TASK_CORE);

    return ok == pdPASS;
}
