#include "drivers_axp2101.h"

#include "esp_log.h"

#define XPOWERS_CHIP_AXP2101
#include "XPowersLib.h"

#include "hal.h"

static const char *TAG = "AXP2101_DRV";

static XPowersPMU s_pmu;
static bool s_initialized = false;
static i2c_port_t s_i2c_port = I2C_NUM_0;
static uint8_t s_i2c_addr = AXP2101_SLAVE_ADDRESS;

static int pmu_register_read(uint8_t dev_addr, uint8_t reg_addr, uint8_t *data, uint8_t len) {
    if (data == nullptr || len == 0) {
        return -1;
    }

    esp_err_t ret = i2c_master_write_read_device(
        s_i2c_port,
        dev_addr,
        &reg_addr,
        1,
        data,
        len,
        pdMS_TO_TICKS(1000));

    return (ret == ESP_OK) ? 0 : -1;
}

static int pmu_register_write_byte(uint8_t dev_addr, uint8_t reg_addr, uint8_t *data, uint8_t len) {
    if (data == nullptr || len == 0) {
        return -1;
    }

    uint8_t tx_buffer[33] = {};
    if (len + 1 > sizeof(tx_buffer)) {
        return -1;
    }

    tx_buffer[0] = reg_addr;
    for (uint8_t i = 0; i < len; ++i) {
        tx_buffer[i + 1] = data[i];
    }

    esp_err_t ret = i2c_master_write_to_device(
        s_i2c_port,
        dev_addr,
        tx_buffer,
        len + 1,
        pdMS_TO_TICKS(1000));

    return (ret == ESP_OK) ? 0 : -1;
}

bool pmu_driver_init(const PmuConfig *cfg) {
    if (cfg == nullptr) {
        return false;
    }

    if (!hal_i2c_master_init(cfg->i2c_port, cfg->sda_pin, cfg->scl_pin, cfg->i2c_clk_hz)) {
        ESP_LOGE(TAG, "I2C init failed");
        return false;
    }

    s_i2c_port = cfg->i2c_port;
    s_i2c_addr = cfg->i2c_addr;

    if (!s_pmu.begin(s_i2c_addr, pmu_register_read, pmu_register_write_byte)) {
        ESP_LOGE(TAG, "PMU init failed");
        return false;
    }

    s_pmu.enableVbusVoltageMeasure();
    s_pmu.enableBattVoltageMeasure();
    s_pmu.enableSystemVoltageMeasure();
    s_pmu.enableTemperatureMeasure();
    s_pmu.disableTSPinMeasure();

    s_pmu.setBLDO2Voltage(3300);
    s_pmu.enableBLDO2();
    s_pmu.setBLDO1Voltage(3300);
    s_pmu.enableBLDO1();

    ESP_LOGI(TAG,
             "PMU audio rails: BLDO1=%s %u mV, BLDO2=%s %u mV",
             s_pmu.isEnableBLDO1() ? "ON" : "OFF",
             (unsigned)s_pmu.getBLDO1Voltage(),
             s_pmu.isEnableBLDO2() ? "ON" : "OFF",
             (unsigned)s_pmu.getBLDO2Voltage());

    s_initialized = true;

    ESP_LOGI(TAG, "PMU init success");
    return true;
}

bool pmu_driver_get_battery_percent(int *percent_out) {
    if (!s_initialized || percent_out == nullptr) {
        return false;
    }

    if (!s_pmu.isBatteryConnect()) {
        *percent_out = -1;
        return true;
    }

    *percent_out = s_pmu.getBatteryPercent();
    return true;
}

bool pmu_driver_get_battery_voltage_mv(uint16_t *millivolt_out) {
    if (!s_initialized || millivolt_out == nullptr) {
        return false;
    }

    if (!s_pmu.isBatteryConnect()) {
        *millivolt_out = 0;
        return true;
    }

    *millivolt_out = s_pmu.getBattVoltage();
    return true;
}
