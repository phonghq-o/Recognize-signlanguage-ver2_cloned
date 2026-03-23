#include "drivers_pcf85063.h"

#include "esp_log.h"

#include "hal.h"

static const char *TAG = "PCF85063";

static i2c_port_t s_i2c_port = I2C_NUM_0;
static uint8_t s_i2c_addr = 0x51;
static bool s_initialized = false;

static uint8_t bcd_to_dec(uint8_t value) {
    return static_cast<uint8_t>(((value >> 4U) * 10U) + (value & 0x0FU));
}

static uint8_t dec_to_bcd(uint8_t value) {
    return static_cast<uint8_t>(((value / 10U) << 4U) | (value % 10U));
}

static bool rtc_read_reg(uint8_t reg_addr, uint8_t *data, size_t len) {
    if (data == nullptr || len == 0) {
        return false;
    }

    esp_err_t ret = i2c_master_write_read_device(
        s_i2c_port,
        s_i2c_addr,
        &reg_addr,
        1,
        data,
        len,
        pdMS_TO_TICKS(1000));

    return ret == ESP_OK;
}

static bool rtc_write_reg(uint8_t reg_addr, const uint8_t *data, size_t len) {
    if (data == nullptr || len == 0) {
        return false;
    }

    uint8_t tx_buffer[8] = {};
    if (len + 1 > sizeof(tx_buffer)) {
        return false;
    }

    tx_buffer[0] = reg_addr;
    for (size_t index = 0; index < len; ++index) {
        tx_buffer[index + 1] = data[index];
    }

    esp_err_t ret = i2c_master_write_to_device(
        s_i2c_port,
        s_i2c_addr,
        tx_buffer,
        len + 1,
        pdMS_TO_TICKS(1000));

    return ret == ESP_OK;
}

bool rtc_driver_init(const RtcConfig *cfg) {
    if (cfg == nullptr) {
        return false;
    }

    if (!hal_i2c_master_init(cfg->i2c_port, cfg->sda_pin, cfg->scl_pin, cfg->i2c_clk_hz)) {
        ESP_LOGE(TAG, "I2C init failed");
        return false;
    }

    s_i2c_port = cfg->i2c_port;
    s_i2c_addr = cfg->i2c_addr;
    s_initialized = true;

    return true;
}

bool rtc_driver_get_time(RtcDateTime *out) {
    if (!s_initialized || out == nullptr) {
        return false;
    }

    uint8_t data[7] = {};
    if (!rtc_read_reg(0x04, data, sizeof(data))) {
        ESP_LOGE(TAG, "Failed to read time registers");
        return false;
    }

    out->second = bcd_to_dec(static_cast<uint8_t>(data[0] & 0x7FU));
    out->minute = bcd_to_dec(data[1]);
    out->hour = bcd_to_dec(data[2]);
    out->day = bcd_to_dec(data[3]);
    out->weekday = bcd_to_dec(data[4]);
    out->month = bcd_to_dec(static_cast<uint8_t>(data[5] & 0x1FU));
    out->year = static_cast<uint16_t>(2000U + bcd_to_dec(data[6]));

    return true;
}

bool rtc_driver_set_time(const RtcDateTime *value) {
    if (!s_initialized || value == nullptr || value->year < 2000 || value->year > 2099) {
        return false;
    }

    uint8_t data[7] = {
        dec_to_bcd(value->second),
        dec_to_bcd(value->minute),
        dec_to_bcd(value->hour),
        dec_to_bcd(value->day),
        dec_to_bcd(value->weekday),
        dec_to_bcd(value->month),
        dec_to_bcd(static_cast<uint8_t>(value->year - 2000U)),
    };

    if (!rtc_write_reg(0x04, data, sizeof(data))) {
        ESP_LOGE(TAG, "Failed to set time registers");
        return false;
    }

    return true;
}
