#pragma once

#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/spi_master.h"
#include "driver/uart.h"

struct HalUartConfig {
    uart_port_t port;
    int baud_rate;
};

bool hal_i2c_master_init(i2c_port_t port, gpio_num_t sda, gpio_num_t scl, uint32_t clk_hz);
bool hal_spi_bus_init(spi_host_device_t host, const spi_bus_config_t *cfg, spi_dma_chan_t dma_chan);
bool hal_uart_init(const HalUartConfig *cfg);
int hal_uart_read(uart_port_t port, uint8_t *data, size_t len, TickType_t timeout_ticks);
int hal_uart_write(uart_port_t port, const uint8_t *data, size_t len);
