#pragma once

#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/i2s_std.h"
#include "driver/spi_master.h"
#include "driver/uart.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HalUartConfig {
    uart_port_t port;
    int baud_rate;
} HalUartConfig;

typedef struct HalI2sStdGpioConfig {
    gpio_num_t mclk;
    gpio_num_t bclk;
    gpio_num_t ws;
    gpio_num_t dout;
    gpio_num_t din;
} HalI2sStdGpioConfig;

bool hal_i2c_master_init(i2c_port_t port, gpio_num_t sda, gpio_num_t scl, uint32_t clk_hz);
bool hal_i2c_is_initialized(i2c_port_t port);
bool hal_i2s_std_init(i2s_port_t port,
                      i2s_role_t role,
                      uint32_t sample_rate,
                      i2s_mclk_multiple_t mclk_multiple,
                      const HalI2sStdGpioConfig *gpio_cfg,
                      i2s_chan_handle_t *tx_handle,
                      i2s_chan_handle_t *rx_handle);
bool hal_spi_bus_init(spi_host_device_t host, const spi_bus_config_t *cfg, spi_dma_chan_t dma_chan);
bool hal_uart_init(const HalUartConfig *cfg);
int hal_uart_read(uart_port_t port, uint8_t *data, size_t len, TickType_t timeout_ticks);
int hal_uart_write(uart_port_t port, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
