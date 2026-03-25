#include "services_imu.h"

#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "drivers_qmi8658.h"
#include "services_lcd.h"
#include "services_ble_gatt.h"

static const char *TAG = "IMU_SERVICE";

static ImuServiceConfig s_cfg = {};

static void imu_task(void *arg) {
    (void)arg;

    ImuSample sample = {};
    const TickType_t delay_ticks = pdMS_TO_TICKS(s_cfg.interval_ms);

    while (true) {
        if (imu_driver_read(&sample)) {
            if (!sample.data_ready) {
                ESP_LOGW(TAG, "Data not ready yet");
                lcd_service_set_imu_values(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false);
            } else {
                lcd_service_set_imu_values(sample.ax,
                                           sample.ay,
                                           sample.az,
                                           sample.gx,
                                           sample.gy,
                                           sample.gz,
                                           true);
                ble_gatt_service_update_imu(sample.ax,
                                            sample.ay,
                                            sample.az,
                                            sample.gx,
                                            sample.gy,
                                            sample.gz);
                ;
                //ESP_LOGI(TAG, "ACCEL:\t%.5f\t%.5f\t%.5f\tGYRO:\t%.5f\t%.5f\t%.5f", sample.ax, sample.ay, sample.az, sample.gx/10, sample.gy/10, sample.gz/10);
            }
        } else {
            ESP_LOGE(TAG, "Failed to read IMU data");
        }

        vTaskDelay(delay_ticks);
    }
}

bool imu_service_start(const ImuServiceConfig *cfg) {
    if (cfg == nullptr || cfg->interval_ms == 0) {
        return false;
    }

    s_cfg = *cfg;

    BaseType_t ok = xTaskCreate(
        imu_task,
        "imu_service_task",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr);

    return ok == pdPASS;
}
