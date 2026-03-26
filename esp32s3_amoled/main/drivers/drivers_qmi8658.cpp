#include "drivers_qmi8658.h"

#include "esp_log.h"
#include "SensorLib.h"
#include "SensorQMI8658.hpp"

#include "hal.h"

static const char *TAG = "QMI8658";

static SensorQMI8658 s_qmi;
static IMUdata s_acc;
static IMUdata s_gyr;
static bool s_initialized = false;
static constexpr float ACCEL_SCALE_FACTOR = 10.0f;

bool imu_driver_init(const ImuConfig *cfg) {
    if (cfg == nullptr) {
        return false;
    }

    if (!hal_i2c_master_init(cfg->i2c_port, cfg->sda_pin, cfg->scl_pin, cfg->i2c_clk_hz)) {
        ESP_LOGE(TAG, "I2C init failed");
        return false;
    }

    if (!s_qmi.begin(cfg->i2c_port, cfg->i2c_addr, cfg->sda_pin, cfg->scl_pin)) {
        ESP_LOGE(TAG, "Failed to find QMI8658 - check wiring");
        return false;
    }

    ESP_LOGI(TAG, "Device ID: %x", s_qmi.getChipID());

    s_qmi.configAccelerometer(
        SensorQMI8658::ACC_RANGE_16G,
        SensorQMI8658::ACC_ODR_1000Hz,
        SensorQMI8658::LPF_MODE_0,
        true);

    s_qmi.configGyroscope(
        SensorQMI8658::GYR_RANGE_1024DPS,
        SensorQMI8658::GYR_ODR_7174_4Hz,
        SensorQMI8658::LPF_MODE_3,
        true);

    s_qmi.enableGyroscope();
    s_qmi.enableAccelerometer();

    s_initialized = true;
    return true;
}

bool imu_driver_read(ImuSample *out) {
    if (out == nullptr || !s_initialized) {
        return false;
    }

    out->data_ready = s_qmi.getDataReady();
    if (!out->data_ready) {
        return true;
    }

    bool acc_ok = s_qmi.getAccelerometer(s_acc.x, s_acc.y, s_acc.z);
    bool gyr_ok = s_qmi.getGyroscope(s_gyr.x, s_gyr.y, s_gyr.z);

    if (!acc_ok || !gyr_ok) {
        return false;
    }

    out->ax = s_acc.x * ACCEL_SCALE_FACTOR;
    out->ay = s_acc.y * ACCEL_SCALE_FACTOR;
    out->az = s_acc.z * ACCEL_SCALE_FACTOR;
    out->gx = s_gyr.x;
    out->gy = s_gyr.y;
    out->gz = s_gyr.z;

    out->timestamp = static_cast<uint32_t>(s_qmi.getTimestamp());
    out->temperature_c = s_qmi.getTemperature_C();

    return true;
}
