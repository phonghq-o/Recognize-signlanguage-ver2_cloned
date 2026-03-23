#pragma once

#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2c.h"

struct PmuConfig {
    i2c_port_t i2c_port;
    uint8_t i2c_addr;
    gpio_num_t sda_pin;
    gpio_num_t scl_pin;
    uint32_t i2c_clk_hz;
};

bool pmu_driver_init(const PmuConfig *cfg);
bool pmu_driver_get_battery_percent(int *percent_out);
bool pmu_driver_get_battery_voltage_mv(uint16_t *millivolt_out);
