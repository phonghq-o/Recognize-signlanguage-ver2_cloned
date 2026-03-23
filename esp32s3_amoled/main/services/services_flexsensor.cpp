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
    uint16_t values[5] = {};
    uint8_t payload[10] = {};
    uint8_t crc_bytes[2] = {};
    uint8_t rx_byte = 0;
    size_t payload_index = 0;
    size_t crc_index = 0;

    const TickType_t req_interval = pdMS_TO_TICKS(s_cfg.interval_ms);
    TickType_t last_req_tick = xTaskGetTickCount();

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
        }

        int len = hal_uart_read(s_cfg.uart_port, &rx_byte, 1, pdMS_TO_TICKS(10));
        if (len <= 0) {
            continue;
        }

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
            payload[payload_index++] = rx_byte;
            if (payload_index == sizeof(payload)) {
                crc_index = 0;
                state = READ_CRC;
            }
            break;
        case READ_CRC:
            crc_bytes[crc_index++] = rx_byte;
            if (crc_index == sizeof(crc_bytes)) {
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
                uint16_t crc_calc = crc16_ccitt(payload, sizeof(payload));

                if (crc_rx != crc_calc) {
                    ESP_LOGW(TAG, "CRC mismatch: rx=%04X calc=%04X", crc_rx, crc_calc);
                    state = WAIT_START_0;
                    break;
                }

                for (size_t i = 0; i < FLEX_SENSOR_COUNT; ++i) {
                    values[i] = static_cast<uint16_t>(payload[i * 2]) |
                                (static_cast<uint16_t>(payload[i * 2 + 1]) << 8);
                }
                memcpy(s_values, values, sizeof(values));
                lcd_service_set_flex_values(values, FLEX_SENSOR_COUNT);
                ESP_LOGI(TAG, "\t%" PRIu16 "\t%" PRIu16 "\t%" PRIu16 "\t%" PRIu16 "\t%" PRIu16,
                         values[0], values[1], values[2], values[3], values[4]);
            }
            state = WAIT_START_0;
            break;
        default:
            state = WAIT_START_0;
            break;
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
