#include "services_flexsensor.h"

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "hal.h"
#include "services_lcd.h"
#include "services_ble_gatt.h"

static const char *TAG = "FLEX_SENSOR";

static constexpr uart_port_t FLEX_UART_PORT = UART_NUM_1;
static constexpr int FLEX_UART_TX_PIN = 42;
static constexpr int FLEX_UART_RX_PIN = 41;

static FlexUartServiceConfig s_cfg = {};
static uint16_t s_values[FLEX_SENSOR_COUNT] = {};

static uint32_t s_request_sent_count = 0;
static uint32_t s_valid_frame_count = 0;
static uint32_t s_sample_fail_count = 0;
static volatile bool s_waiting_for_response = false;
static volatile bool s_response_received = false;
static constexpr BaseType_t FLEX_TASK_CORE = 0;

static uint16_t crc16_ccitt(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 0x8000) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

static bool uart_init() {
    HalUartConfig cfg = {};
    cfg.port = FLEX_UART_PORT;
    cfg.baud_rate = s_cfg.baud_rate;

    s_cfg.uart_port = FLEX_UART_PORT;

    if (!hal_uart_init(&cfg)) {
        return false;
    }

    if (uart_set_pin(FLEX_UART_PORT,
                     FLEX_UART_TX_PIN,
                     FLEX_UART_RX_PIN,
                     UART_PIN_NO_CHANGE,
                     UART_PIN_NO_CHANGE) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set UART pins: TX=%d RX=%d", FLEX_UART_TX_PIN, FLEX_UART_RX_PIN);
        return false;
    }

    ESP_LOGI(TAG, "UART configured: port=%d, TX=%d, RX=%d", (int)FLEX_UART_PORT, FLEX_UART_TX_PIN, FLEX_UART_RX_PIN);
    return true;
}


static void uart_tx_task(void *arg) {
    (void)arg;

    const uint8_t req_frame[5] = {0xAA, 0x55, 0x01, 0x55, 0xAA};

    const TickType_t req_interval = pdMS_TO_TICKS(s_cfg.interval_ms);
    const TickType_t resp_timeout = pdMS_TO_TICKS(5);
    const TickType_t stats_interval = pdMS_TO_TICKS(100);
    TickType_t last_req_tick = xTaskGetTickCount();
    TickType_t last_sample_tick = last_req_tick;
    TickType_t last_stats_tick = last_req_tick;
    uint8_t req_retry_count = 0;
    uint8_t logout_time = 0;
    ESP_LOGI(TAG, "uart_tx_task started");
    while (true) {
        TickType_t now = xTaskGetTickCount();
       
        if (!s_waiting_for_response && (now - last_sample_tick) >= req_interval) {
            hal_uart_write(s_cfg.uart_port, req_frame, sizeof(req_frame));
            s_request_sent_count++;
            last_req_tick = now;
            last_sample_tick = now;
            s_waiting_for_response = true;
            s_response_received = false;
            req_retry_count = 0;
        }

        if (s_waiting_for_response && s_response_received) {
            s_waiting_for_response = false;
            req_retry_count = 0;
        }

        if (s_waiting_for_response && (now - last_req_tick) > resp_timeout) {
            if (req_retry_count == 0) {
                hal_uart_write(s_cfg.uart_port, req_frame, sizeof(req_frame));
                last_req_tick = now;
                req_retry_count = 1;
            } else {
                s_waiting_for_response = false;
                s_response_received = false;
                req_retry_count = 0;
                s_sample_fail_count++;
            }
        }

        if ((now - last_stats_tick) >= stats_interval) {
            float frame_per_request_rate = 0.0f;
            if (s_request_sent_count > 0) {
                frame_per_request_rate = (100.0f * static_cast<float>(s_valid_frame_count)) /
                                         static_cast<float>(s_request_sent_count);
            }
            logout_time++;
            if(logout_time >= 100) {
            //    ESP_LOGI(TAG,
            //         "UART stability: req_sent=%" PRIu32 ", rx_frames=%" PRIu32 ", frame_per_req=%.1f%%",
            //         s_request_sent_count,
            //         s_valid_frame_count,
            //         frame_per_request_rate);
                    logout_time = 0;
            }
            lcd_service_set_flex_uart_stats(s_request_sent_count, s_valid_frame_count);
            last_stats_tick = now;
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

static void uart_rx_task(void *arg) {
    (void)arg;

    const size_t payload_len = 10;
    const size_t crc_len = 2;
    uint16_t values[5] = {};
    uint8_t payload[payload_len] = {};
    uint8_t crc_bytes[crc_len] = {};
    size_t payload_index = 0;
    size_t crc_index = 0;

    const TickType_t resp_timeout = pdMS_TO_TICKS(5);
    TickType_t last_rx_tick = 0;

    enum ParseState {
        WAIT_START_0,
        WAIT_START_1,
        READ_PAYLOAD,
        READ_CRC,
        WAIT_END_0,
        WAIT_END_1,
    };

    ParseState state = WAIT_START_0;

    ESP_LOGI(TAG, "uart_rx_task started");
    while (true) {
        uint8_t rx_buf[32] = {};
        int len = hal_uart_read(s_cfg.uart_port, rx_buf, sizeof(rx_buf), pdMS_TO_TICKS(5));
        if (len <= 0) {
            continue;
        }

        TickType_t now = xTaskGetTickCount();
        for (int i = 0; i < len; ++i) {
            uint8_t rx_byte = rx_buf[i];

            if (last_rx_tick != 0 && (now - last_rx_tick) > resp_timeout) {
                state = WAIT_START_0;
                payload_index = 0;
                crc_index = 0;
            }
            last_rx_tick = now;

            switch (state) {
            case WAIT_START_0:
                if (rx_byte == 0x00) {
                    state = WAIT_START_1;
                }
                break;
            case WAIT_START_1:
                if (rx_byte == 0x00) {
                    payload_index = 0;
                    state = READ_PAYLOAD;
                } else {
                    state = WAIT_START_0;
                }
                break;
            case READ_PAYLOAD:
                if (payload_index < payload_len) {
                    payload[payload_index++] = rx_byte;
                } else {
                    state = WAIT_START_0;
                    break;
                }
                if (payload_index == payload_len) {
                    crc_index = 0;
                    state = READ_CRC;
                }
                break;
            case READ_CRC:
                if (crc_index < crc_len) {
                    crc_bytes[crc_index++] = rx_byte;
                } else {
                    state = WAIT_START_0;
                    break;
                }
                if (crc_index == crc_len) {
                    state = WAIT_END_0;
                }
                break;
            case WAIT_END_0:
                if (rx_byte == 0xFF) {
                    state = WAIT_END_1;
                } else {
                    state = WAIT_START_0;
                }
                break;
            case WAIT_END_1:
                if (rx_byte == 0xFF) {
                    uint16_t crc_rx = static_cast<uint16_t>(crc_bytes[0]) |
                                      (static_cast<uint16_t>(crc_bytes[1]) << 8);
                    uint16_t crc_calc = crc16_ccitt(payload, payload_len);

                    if (crc_rx != crc_calc) {
                        ESP_LOGW(TAG, "CRC mismatch: rx=%04X calc=%04X", crc_rx, crc_calc);
                        state = WAIT_START_0;
                        break;
                    }

                    for (size_t j = 0; j < FLEX_SENSOR_COUNT; ++j) {
                        values[j] = static_cast<uint16_t>(payload[j * 2]) |
                                    (static_cast<uint16_t>(payload[j * 2 + 1]) << 8);
                    }
                    memcpy(s_values, values, sizeof(values));
                    lcd_service_set_flex_values(values, FLEX_SENSOR_COUNT);
                    ble_gatt_service_update_flex(values, FLEX_SENSOR_COUNT);
                    s_valid_frame_count++;
                    s_response_received = true;
                }
                state = WAIT_START_0;
                break;
            default:
                state = WAIT_START_0;
                break;
            }
        }
    }
}

bool flex_uart_service_start(const FlexUartServiceConfig *cfg) {
    if (cfg == nullptr) {
        return false;
    }

    s_cfg = *cfg;

    if (!uart_init()) {
        return false;
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        uart_tx_task,
        "flex_uart_tx",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        FLEX_TASK_CORE);

    if (ok != pdPASS) {
        return false;
    }

    ok = xTaskCreatePinnedToCore(
        uart_rx_task,
        "flex_uart_rx",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        FLEX_TASK_CORE);

    return ok == pdPASS;
}

bool flex_uart_service_update_values(const uint16_t *values, size_t count) {
    if (values == nullptr || count != FLEX_SENSOR_COUNT) {
        return false;
    }

    memcpy(s_values, values, sizeof(s_values));
    return true;
}
