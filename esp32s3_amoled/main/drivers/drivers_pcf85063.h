#pragma once

#include <stdint.h>

#include "driver/gpio.h"
#include "driver/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RtcConfig {
    i2c_port_t i2c_port;
    uint8_t i2c_addr;
    gpio_num_t sda_pin;
    gpio_num_t scl_pin;
    uint32_t i2c_clk_hz;
} RtcConfig;

typedef struct RtcDateTime {
    uint8_t second;
    uint8_t minute;
    uint8_t hour;
    uint8_t day;
    uint8_t weekday;
    uint8_t month;
    uint16_t year;
} RtcDateTime;

bool rtc_driver_init(const RtcConfig *cfg);
bool rtc_driver_get_time(RtcDateTime *out);
bool rtc_driver_set_time(const RtcDateTime *value);

#ifdef __cplusplus
}
#endif
