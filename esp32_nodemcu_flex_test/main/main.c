#include <limits.h>
#include <stdio.h>

#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define FLEX_ADC_CHANNEL ADC_CHANNEL_6 /* ESP32 ADC1_CH6 = GPIO34 */
#define FLEX_SAMPLE_COUNT 32
#define FLEX_REPORT_PERIOD_MS 100

static const char *TAG = "FLEX_SINGLE";

void app_main(void)
{
    adc_oneshot_unit_handle_t adc_handle = NULL;
    const adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = ADC_UNIT_1,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_config, &adc_handle));

    const adc_oneshot_chan_cfg_t channel_config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(
        adc_handle, FLEX_ADC_CHANNEL, &channel_config));

    int observed_min = INT_MAX;
    int observed_max = INT_MIN;

    ESP_LOGI(TAG, "ESP32 NodeMCU-32S individual flex-sensor tester");
    ESP_LOGI(TAG, "Signal=GPIO34 (ADC1_CH6), supply=3.3 V, fixed resistor=22 kOhm");
    ESP_LOGI(TAG, "Press EN after changing sensors to reset min/max statistics");

    while (true) {
        int sum = 0;
        int valid_samples = 0;
        for (size_t sample = 0; sample < FLEX_SAMPLE_COUNT; ++sample) {
            int reading = 0;
            if (adc_oneshot_read(adc_handle, FLEX_ADC_CHANNEL, &reading) == ESP_OK) {
                sum += reading;
                ++valid_samples;
            }
        }

        if (valid_samples > 0) {
            const int raw = sum / valid_samples;
            if (raw < observed_min) {
                observed_min = raw;
            }
            if (raw > observed_max) {
                observed_max = raw;
            }
            ESP_LOGI(TAG,
                     "GPIO34 raw=%4d  min=%4d  max=%4d  span=%4d",
                     raw,
                     observed_min,
                     observed_max,
                     observed_max - observed_min);
        } else {
            ESP_LOGE(TAG, "ADC read failed");
        }

        vTaskDelay(pdMS_TO_TICKS(FLEX_REPORT_PERIOD_MS));
    }
}
