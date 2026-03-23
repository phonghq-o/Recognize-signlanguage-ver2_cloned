#include "hal.h"

#include "esp_log.h"

static const char *TAG = "HAL_UART";

bool hal_i2c_master_init(i2c_port_t port, gpio_num_t sda, gpio_num_t scl, uint32_t clk_hz) {
    i2c_config_t conf = {};
    conf.mode = I2C_MODE_MASTER;
    conf.sda_io_num = sda;
    conf.sda_pullup_en = GPIO_PULLUP_ENABLE;
    conf.scl_io_num = scl;
    conf.scl_pullup_en = GPIO_PULLUP_ENABLE;
    conf.master.clk_speed = clk_hz;

    if (i2c_param_config(port, &conf) != ESP_OK) {
        return false;
    }

    if (i2c_driver_install(port, conf.mode, 0, 0, 0) != ESP_OK) {
        return false;
    }

    return true;
}

bool hal_uart_init(const HalUartConfig *cfg) {
    if (cfg == nullptr) {
        return false;
    }

    uart_config_t uart_cfg = {};
    uart_cfg.baud_rate = cfg->baud_rate;
    uart_cfg.data_bits = UART_DATA_8_BITS;
    uart_cfg.parity = UART_PARITY_DISABLE;
    uart_cfg.stop_bits = UART_STOP_BITS_1;
    uart_cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    uart_cfg.source_clk = UART_SCLK_DEFAULT;

    if (uart_driver_install(cfg->port, 1024, 0, 0, nullptr, 0) != ESP_OK) {
        ESP_LOGE(TAG, "UART driver install failed");
        return false;
    }

    if (uart_param_config(cfg->port, &uart_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "UART param config failed");
        return false;
    }

    if (uart_set_pin(cfg->port, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        ESP_LOGE(TAG, "UART set pin failed");
        return false;
    }

    return true;
}

int hal_uart_read(uart_port_t port, uint8_t *data, size_t len, TickType_t timeout_ticks) {
    if (data == nullptr || len == 0) {
        return 0;
    }

    return uart_read_bytes(port, data, len, timeout_ticks);
}

int hal_uart_write(uart_port_t port, const uint8_t *data, size_t len) {
    if (data == nullptr || len == 0) {
        return 0;
    }

    return uart_write_bytes(port, reinterpret_cast<const char *>(data), len);
}

bool hal_spi_bus_init(spi_host_device_t host, const spi_bus_config_t *cfg, spi_dma_chan_t dma_chan) {
    if (cfg == nullptr) {
        return false;
    }

    return spi_bus_initialize(host, cfg, dma_chan) == ESP_OK;
}
