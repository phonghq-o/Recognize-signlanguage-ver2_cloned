#pragma once

#include <stdint.h>
#include "driver/gpio.h"
#include "driver/i2c.h"

struct ImuConfig {
    i2c_port_t i2c_port;
    uint8_t i2c_addr;
    gpio_num_t sda_pin;
    gpio_num_t scl_pin;
    uint32_t i2c_clk_hz;
};

struct ImuSample {
    float ax;
    float ay;
    float az;
    float gx;
    float gy;
    float gz;
    uint32_t timestamp;
    float temperature_c;
    bool data_ready;
};

bool imu_driver_init(const ImuConfig *cfg);
bool imu_driver_read(ImuSample *out);
