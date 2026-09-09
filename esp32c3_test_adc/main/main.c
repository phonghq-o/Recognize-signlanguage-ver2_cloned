#include <stdio.h>

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define FLEX_SENSOR_COUNT 5
#define FLEX_SAMPLE_COUNT 16
#define FLEX_REPORT_PERIOD_MS 200

static const char *TAG = "FLEX_TEST";

/* ESP32-C3 ADC1 channels 0..4 are GPIO0..GPIO4 respectively. */
static const adc_channel_t FLEX_CHANNELS[FLEX_SENSOR_COUNT] = {
    ADC_CHANNEL_0,
    ADC_CHANNEL_1,
    ADC_CHANNEL_2,
    ADC_CHANNEL_3,
    ADC_CHANNEL_4,
};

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
    for (size_t sensor = 0; sensor < FLEX_SENSOR_COUNT; ++sensor) {
        ESP_ERROR_CHECK(adc_oneshot_config_channel(
            adc_handle, FLEX_CHANNELS[sensor], &channel_config));
    }

    adc_cali_handle_t calibration = NULL;
    const adc_cali_curve_fitting_config_t calibration_config = {
        .unit_id = ADC_UNIT_1,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    const bool calibrated =
        adc_cali_create_scheme_curve_fitting(&calibration_config, &calibration) == ESP_OK;

    ESP_LOGI(TAG, "Five-flex ADC test ready (3.3 V divider supply)");
    ESP_LOGI(TAG, "F1=GPIO0 F2=GPIO1 F3=GPIO2 F4=GPIO3 F5=GPIO4");
    ESP_LOGI(TAG, "Bend one sensor at a time and watch its column change");

    while (true) {
        int raw[FLEX_SENSOR_COUNT] = {};
        int millivolts[FLEX_SENSOR_COUNT] = {};

        for (size_t sensor = 0; sensor < FLEX_SENSOR_COUNT; ++sensor) {
            int sum = 0;
            int valid_samples = 0;
            for (size_t sample = 0; sample < FLEX_SAMPLE_COUNT; ++sample) {
                int reading = 0;
                if (adc_oneshot_read(adc_handle, FLEX_CHANNELS[sensor], &reading) == ESP_OK) {
                    sum += reading;
                    ++valid_samples;
                }
            }
            raw[sensor] = valid_samples > 0 ? sum / valid_samples : -1;
            if (calibrated && raw[sensor] >= 0) {
                if (adc_cali_raw_to_voltage(calibration, raw[sensor], &millivolts[sensor]) !=
                    ESP_OK) {
                    millivolts[sensor] = -1;
                }
            } else {
                millivolts[sensor] = -1;
            }
        }

        if (calibrated) {
            ESP_LOGI(TAG,
                     "raw [%4d %4d %4d %4d %4d]  mV [%4d %4d %4d %4d %4d]",
                     raw[0], raw[1], raw[2], raw[3], raw[4],
                     millivolts[0], millivolts[1], millivolts[2],
                     millivolts[3], millivolts[4]);
        } else {
            ESP_LOGI(TAG,
                     "raw [%4d %4d %4d %4d %4d]",
                     raw[0], raw[1], raw[2], raw[3], raw[4]);
        }

        vTaskDelay(pdMS_TO_TICKS(FLEX_REPORT_PERIOD_MS));
    }
}
