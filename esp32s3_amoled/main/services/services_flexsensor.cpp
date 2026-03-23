#include "services_flexsensor.h"

#include <inttypes.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "hal.h"
#include "services_lcd.h"

static const char *TAG = "FLEX_SENSOR";

static FlexUartServiceConfig s_cfg = {};
static uint16_t s_values[FLEX_SENSOR_COUNT] = {};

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
    cfg.port = s_cfg.uart_port;
    cfg.baud_rate = s_cfg.baud_rate;

    return hal_uart_init(&cfg);
}


static void uart_task(void *arg) {
    (void)arg;

    const uint8_t req_frame[5] = {0xAA, 0x55, 0x01, 0x55, 0xAA};
    const size_t payload_len = 10;
    const size_t crc_len = 2;
    uint16_t values[5] = {};
    uint8_t payload[payload_len] = {};
    uint8_t crc_bytes[crc_len] = {};
    size_t payload_index = 0;
    size_t crc_index = 0;

    const TickType_t req_interval = pdMS_TO_TICKS(s_cfg.interval_ms);
    const TickType_t resp_timeout = pdMS_TO_TICKS(30);
    TickType_t last_req_tick = xTaskGetTickCount();
    TickType_t last_rx_tick = 0;
    bool waiting_for_response = false;

    enum ParseState {
        WAIT_START_0,
        WAIT_START_1,
        READ_PAYLOAD,
        READ_CRC,
        WAIT_END_0,
        WAIT_END_1,
    };

    ParseState state = WAIT_START_0;

    ESP_LOGI(TAG, "uart_task started, reading stream...");
    while (true) {
        TickType_t now = xTaskGetTickCount();
        if ((now - last_req_tick) >= req_interval) {
            hal_uart_write(s_cfg.uart_port, req_frame, sizeof(req_frame));
            last_req_tick = now;
            waiting_for_response = true;
        }

        if (waiting_for_response && (now - last_req_tick) > resp_timeout) {
            state = WAIT_START_0;
            payload_index = 0;
            crc_index = 0;
            waiting_for_response = false;
        }

        uint8_t rx_buf[32] = {};
        int len = hal_uart_read(s_cfg.uart_port, rx_buf, sizeof(rx_buf), pdMS_TO_TICKS(5));
        if (len <= 0) {
            continue;
        }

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
                    waiting_for_response = false;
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

    BaseType_t ok = xTaskCreate(
        uart_task,
        "flex_uart_task",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr);

    return ok == pdPASS;
}

bool flex_uart_service_update_values(const uint16_t *values, size_t count) {
    if (values == nullptr || count != FLEX_SENSOR_COUNT) {
        return false;
    }

    memcpy(s_values, values, sizeof(s_values));
    return true;
}
