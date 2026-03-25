#include "hal.h"

#include "esp_log.h"

static const char *TAG = "HAL_UART";

struct I2cBusState {
    bool initialized;
    gpio_num_t sda;
    gpio_num_t scl;
    uint32_t clk_hz;
};

static I2cBusState s_i2c_bus_state[I2C_NUM_MAX] = {};

bool hal_i2c_master_init(i2c_port_t port, gpio_num_t sda, gpio_num_t scl, uint32_t clk_hz) {
    if (port < 0 || port >= I2C_NUM_MAX) {
        return false;
    }

    I2cBusState &bus_state = s_i2c_bus_state[port];
    if (bus_state.initialized) {
        if (bus_state.sda == sda && bus_state.scl == scl && bus_state.clk_hz == clk_hz) {
            return true;
        }

        ESP_LOGE(TAG,
                 "I2C port %d already initialized with different config (sda=%d scl=%d clk=%u)",
                 static_cast<int>(port),
                 static_cast<int>(bus_state.sda),
                 static_cast<int>(bus_state.scl),
                 static_cast<unsigned>(bus_state.clk_hz));
        return false;
    }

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

    esp_err_t i2c_install_ret = i2c_driver_install(port, conf.mode, 0, 0, 0);
    if (i2c_install_ret != ESP_OK && i2c_install_ret != ESP_ERR_INVALID_STATE && i2c_install_ret != ESP_FAIL) {
        return false;
    }

    bus_state.initialized = true;
    bus_state.sda = sda;
    bus_state.scl = scl;
    bus_state.clk_hz = clk_hz;

    return true;
}

bool hal_i2c_is_initialized(i2c_port_t port) {
    if (port < 0 || port >= I2C_NUM_MAX) {
        return false;
    }

    return s_i2c_bus_state[port].initialized;
}

bool hal_i2s_std_init(i2s_port_t port,
                      i2s_role_t role,
                      uint32_t sample_rate,
                      i2s_mclk_multiple_t mclk_multiple,
                      const HalI2sStdGpioConfig *gpio_cfg,
                      i2s_chan_handle_t *tx_handle,
                      i2s_chan_handle_t *rx_handle) {
    if (gpio_cfg == nullptr || tx_handle == nullptr || rx_handle == nullptr) {
        return false;
    }

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(port, role);
    chan_cfg.auto_clear = true;

    if (i2s_new_channel(&chan_cfg, tx_handle, rx_handle) != ESP_OK) {
        return false;
    }

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    std_cfg.gpio_cfg.mclk = gpio_cfg->mclk;
    std_cfg.gpio_cfg.bclk = gpio_cfg->bclk;
    std_cfg.gpio_cfg.ws = gpio_cfg->ws;
    std_cfg.gpio_cfg.dout = gpio_cfg->dout;
    std_cfg.gpio_cfg.din = gpio_cfg->din;
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv = false;
    std_cfg.clk_cfg.mclk_multiple = mclk_multiple;
    std_cfg.clk_cfg.ext_clk_freq_hz = 0;

    if (i2s_channel_init_std_mode(*tx_handle, &std_cfg) != ESP_OK) {
        return false;
    }

    if (i2s_channel_init_std_mode(*rx_handle, &std_cfg) != ESP_OK) {
        return false;
    }

    if (i2s_channel_enable(*tx_handle) != ESP_OK) {
        return false;
    }

    if (i2s_channel_enable(*rx_handle) != ESP_OK) {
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
