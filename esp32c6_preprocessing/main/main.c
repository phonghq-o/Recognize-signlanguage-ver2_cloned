/*
 * SPDX-FileCopyrightText: 2022-2023 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"

const static char *TAG = "ADC_APP";

/*---------------------------------------------------------------
    ADC General Macros
---------------------------------------------------------------*/

#define ADC_ATTEN_SETTING           ADC_ATTEN_DB_12
#define ADC_CHANNEL_COUNT           5

static const adc_channel_t adc1_channels[ADC_CHANNEL_COUNT] = {
    ADC_CHANNEL_1,
    ADC_CHANNEL_2,
    ADC_CHANNEL_3,
    ADC_CHANNEL_4,
    ADC_CHANNEL_5,
};

static int adc_raw[ADC_CHANNEL_COUNT];

void app_main(void)
{
    //-------------ADC1 Init---------------//
    adc_oneshot_unit_handle_t adc1_handle;
    adc_oneshot_unit_init_cfg_t init_config1 = {
        .unit_id = ADC_UNIT_1,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config1, &adc1_handle));

    //-------------ADC1 Config---------------//
    adc_oneshot_chan_cfg_t config = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_SETTING,
    };
    for (int i = 0; i < ADC_CHANNEL_COUNT; i++) {
        ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1_handle, adc1_channels[i], &config));
    }

    while (1) {
        for (int i = 0; i < ADC_CHANNEL_COUNT; i++) {
            ESP_ERROR_CHECK(adc_oneshot_read(adc1_handle, adc1_channels[i], &adc_raw[i]));
        }
        ESP_LOGI(TAG, "ADC1\t%d\t%d\t%d\t%d\t%d",
                 adc_raw[0], adc_raw[1], adc_raw[2], adc_raw[3], adc_raw[4]);
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    //Tear Down
    ESP_ERROR_CHECK(adc_oneshot_del_unit(adc1_handle));
}
