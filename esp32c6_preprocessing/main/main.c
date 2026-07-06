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
#include "driver/uart.h"
#include "led_strip.h"
const static char *TAG = "ADC_APP";
\\\ DOWNLOAD ALL NECESSARY COMPONENTS FROM ESPRESSIF GITHUB REPO AND ADD THEM TO THE PROJECT
/*---------------------------------------------------------------
    ADC General Macros
---------------------------------------------------------------*/

#define ADC_ATTEN_SETTING           ADC_ATTEN_DB_12
#define ADC_CHANNEL_COUNT           5

#define UART_PORT_NUM               UART_NUM_0
#define UART_BAUD_RATE              500000
#define UART_TX_BUF_SIZE            256
#define UART_RX_BUF_SIZE            256

#define FRAME_START_0               0xAA
#define FRAME_START_1               0x55
#define FRAME_END_0                 0x55
#define FRAME_END_1                 0xAA

#define REQ_CMD_READ_ADC            0x01

#define LED_STRIP_GPIO 8
#define LED_STRIP_NUM_LEDS 1
static led_strip_handle_t led_strip = NULL;

void blink_led_strip_task(void *pvParameters) {
    led_strip_config_t strip_config = {
        .strip_gpio_num = LED_STRIP_GPIO,
        .max_leds = LED_STRIP_NUM_LEDS,
    };
#if CONFIG_BLINK_LED_STRIP_BACKEND_RMT || 1
    led_strip_rmt_config_t rmt_config = {
        .resolution_hz = 10 * 1000 * 1000,
        .flags.with_dma = false,
    };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_config, &rmt_config, &led_strip));
#elif CONFIG_BLINK_LED_STRIP_BACKEND_SPI
    led_strip_spi_config_t spi_config = {
        .spi_bus = SPI2_HOST,
        .flags.with_dma = true,
    };
    ESP_ERROR_CHECK(led_strip_new_spi_device(&strip_config, &spi_config, &led_strip));
#endif
    ESP_ERROR_CHECK(led_strip_clear(led_strip));
    uint8_t s_led_state = 0;
    while (1) {
        if (s_led_state) {
            led_strip_set_pixel(led_strip, 0, 20, 20, 1); // Đỏ
            led_strip_refresh(led_strip);
        } else {
            led_strip_clear(led_strip);
        }
        s_led_state = !s_led_state;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
static const adc_channel_t adc1_channels[ADC_CHANNEL_COUNT] = {
    ADC_CHANNEL_1,
    ADC_CHANNEL_2,
    ADC_CHANNEL_3,
    ADC_CHANNEL_4,
    ADC_CHANNEL_5,
};

static int adc_raw[ADC_CHANNEL_COUNT];
static adc_oneshot_unit_handle_t adc1_handle;

static const uint8_t k_req_pattern[] = {0xAA, 0x55, 0x01, 0x55, 0xAA};

static uint16_t crc16_ccitt(const uint8_t *data, size_t length)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < length; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x8000) {
                crc = (uint16_t)((crc << 1) ^ 0x1021);
            } else {
                crc <<= 1;
            }
        }
    }
    return crc;
}

static bool uart_request_ready(uint8_t byte)
{
    static size_t req_index = 0;

    if (byte == k_req_pattern[req_index]) {
        req_index++;
    } else {
        req_index = (byte == k_req_pattern[0]) ? 1 : 0;
    }

    if (req_index == sizeof(k_req_pattern)) {
        req_index = 0;
        return true;
    }

    return false;
}

static void read_adc_values(uint16_t *values, size_t count)
{
    if (values == NULL || count < ADC_CHANNEL_COUNT) {
        return;
    }

    for (int i = 0; i < ADC_CHANNEL_COUNT; i++) {
        int raw = 0;
        if (adc_oneshot_read(adc1_handle, adc1_channels[i], &raw) == ESP_OK) {
            values[i] = (uint16_t)raw;
        } else {
            values[i] = 0;
        }
    }
}

static void build_response_frame(uint8_t *frame, size_t frame_len, const uint16_t *values)
{
    if (frame == NULL || frame_len < 16 || values == NULL) {
        return;
    }

    uint8_t payload[ADC_CHANNEL_COUNT * 2] = { 0 };
    for (int i = 0; i < ADC_CHANNEL_COUNT; i++) {
        uint16_t value = values[i];
        payload[i * 2] = (uint8_t)(value & 0xFF);
        payload[i * 2 + 1] = (uint8_t)((value >> 8) & 0xFF);
    }

    uint16_t crc = crc16_ccitt(payload, sizeof(payload));

    frame[0] = 0x00;
    frame[1] = 0x00;
    memcpy(&frame[2], payload, sizeof(payload));
    frame[2 + sizeof(payload)] = (uint8_t)(crc & 0xFF);
    frame[3 + sizeof(payload)] = (uint8_t)((crc >> 8) & 0xFF);
    frame[4 + sizeof(payload)] = 0xFF;
    frame[5 + sizeof(payload)] = 0xFF;
}

static void adc_log_task(void *pvParameters)
{
    (void)pvParameters;
    while (1) {
        for (int i = 0; i < ADC_CHANNEL_COUNT; i++) {
            ESP_ERROR_CHECK(adc_oneshot_read(adc1_handle, adc1_channels[i], &adc_raw[i]));
        }
        ESP_LOGI(TAG, "ADC1\t%d\t%d\t%d\t%d\t%d",
                 adc_raw[0], adc_raw[1], adc_raw[2], adc_raw[3], adc_raw[4]);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void log_hex_bytes(const char *label, const uint8_t *data, int len)
{
    if (data == NULL || len <= 0) {
        return;
    }

    char buf[3 * 32 + 1] = { 0 };
    int offset = 0;
    int max_len = len;
    if (max_len > 32) {
        max_len = 32;
    }

    for (int i = 0; i < max_len; i++) {
        int written = snprintf(&buf[offset], sizeof(buf) - offset, "%02X ", data[i]);
        if (written <= 0) {
            break;
        }
        offset += written;
        if (offset >= (int)sizeof(buf)) {
            break;
        }
    }
    ESP_LOGI(TAG, "%s (%dB): %s", label, len, buf);
}

static void uart_request_task(void *pvParameters)
{
    (void)pvParameters;
    while (1) {
        uint8_t rx_buf[32] = { 0 };
        int rx_len = uart_read_bytes(UART_PORT_NUM, rx_buf, sizeof(rx_buf), pdMS_TO_TICKS(20));
        if (rx_len > 0) {
            log_hex_bytes("UART RX", rx_buf, rx_len);
        }
        bool request = false;
        for (int i = 0; i < rx_len; i++) {
           // ESP_LOGI(TAG, "UART RX byte: 0x%02X", rx_buf[i]);
            if (uart_request_ready(rx_buf[i])) {
                request = true;
            }
        }
        if (!request) {
            continue;
        }

        uint16_t values[ADC_CHANNEL_COUNT] = { 0 };
        read_adc_values(values, ADC_CHANNEL_COUNT);

        uint8_t frame[16] = { 0 };
        build_response_frame(frame, sizeof(frame), values);
        log_hex_bytes("UART TX", frame, sizeof(frame));
        uart_write_bytes(UART_PORT_NUM, frame, sizeof(frame));
    }
}

void app_main(void)
{
    //-------------UART0 Init---------------//
    uart_config_t uart_config = {
        .baud_rate = UART_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(UART_PORT_NUM, UART_TX_BUF_SIZE, UART_RX_BUF_SIZE, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_PORT_NUM, &uart_config));

    //-------------ADC1 Init---------------//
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

    xTaskCreate(adc_log_task, "adc_log_task", 2048, NULL, 1, NULL);
    xTaskCreate(uart_request_task, "uart_request_task", 2048, NULL, 2, NULL);
    xTaskCreate(blink_led_strip_task, "blink_led_strip_task", 2048, NULL, 3, NULL);

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

    //Tear Down
    ESP_ERROR_CHECK(adc_oneshot_del_unit(adc1_handle));
}
