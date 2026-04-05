#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "drivers_qmi8658.h"
#include "drivers_es8311.h"
#include "drivers_pcf85063.h"
#include "drivers_axp2101.h"
#include "services_imu.h"
#include "services_flexsensor.h"
#include "services_lcd.h"
#include "services_audio.h"
#include "services_rtc.h"
#include "services_battery.h"
#include "services_ble_gatt.h"
#include "services_ble_mode.h"
#include "services_ai.h"
#include "services_calibration.h"

extern "C" void app_main() {
    esp_err_t nvs_ret = nvs_flash_init();
    if (nvs_ret == ESP_ERR_NVS_NO_FREE_PAGES || nvs_ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_ret = nvs_flash_init();
    }
    if (nvs_ret != ESP_OK) {
        ESP_LOGE("APP", "NVS init failed: %s", esp_err_to_name(nvs_ret));
        vTaskDelete(nullptr);
    }

    BleGattServiceConfig ble_cfg = {};
    ble_cfg.device_name = "ESP32S3_GATT";
    ble_cfg.service_uuid = 0x00FF;
    ble_cfg.characteristic_uuid = 0xFF01;
    ble_cfg.local_mtu = 247;

    ble_mode_set_force_reinit(true);
    ble_mode_set_gatt_config(&ble_cfg);


    ImuConfig imu_cfg = {};
    imu_cfg.i2c_port = I2C_NUM_0;
    imu_cfg.i2c_addr = 0x6B;
    imu_cfg.sda_pin = GPIO_NUM_15;
    imu_cfg.scl_pin = GPIO_NUM_14;
    imu_cfg.i2c_clk_hz = 100000;

    if (!imu_driver_init(&imu_cfg)) {
        ESP_LOGE("APP", "IMU init failed");
        vTaskDelete(nullptr);
    }

    RtcConfig rtc_cfg = {};
    rtc_cfg.i2c_port = I2C_NUM_0;
    rtc_cfg.i2c_addr = 0x51;
    rtc_cfg.sda_pin = GPIO_NUM_15;
    rtc_cfg.scl_pin = GPIO_NUM_14;
    rtc_cfg.i2c_clk_hz = 100000;

    if (!rtc_driver_init(&rtc_cfg)) {
        ESP_LOGE("APP", "RTC init failed");
        vTaskDelete(nullptr);
    }

    PmuConfig pmu_cfg = {};
    pmu_cfg.i2c_port = I2C_NUM_0;
    pmu_cfg.i2c_addr = 0x34;
    pmu_cfg.sda_pin = GPIO_NUM_15;
    pmu_cfg.scl_pin = GPIO_NUM_14;
    pmu_cfg.i2c_clk_hz = 100000;

    if (!pmu_driver_init(&pmu_cfg)) {
        ESP_LOGE("APP", "PMU init failed");
        vTaskDelete(nullptr);
    }

    AudioCodecConfig audio_cfg = {};
    audio_cfg.i2c_port = I2C_NUM_0;
    audio_cfg.i2c_addr = ES8311_ADDRRES_0;
    audio_cfg.i2c_sda_pin = GPIO_NUM_15;
    audio_cfg.i2c_scl_pin = GPIO_NUM_14;
    audio_cfg.i2s_port = I2S_NUM_0;
    audio_cfg.i2s_mclk_pin = GPIO_NUM_16;
    audio_cfg.i2s_bclk_pin = GPIO_NUM_9;
    audio_cfg.i2s_ws_pin = GPIO_NUM_45;
    audio_cfg.i2s_dout_pin = GPIO_NUM_8;
    audio_cfg.i2s_din_pin = GPIO_NUM_10;
    audio_cfg.sample_rate = 16000;
    audio_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_384;
    audio_cfg.voice_volume = 50;
    audio_cfg.mic_gain = ES8311_MIC_GAIN_18DB;
    audio_cfg.enable_power_amp = true;
    audio_cfg.power_amp_pin = GPIO_NUM_46;

    if (!audio_codec_driver_init(&audio_cfg)) {
        ESP_LOGE("APP", "Audio codec init failed");
        vTaskDelete(nullptr);
    }

    ImuServiceConfig svc_cfg = {};
    svc_cfg.interval_ms = 33;
    svc_cfg.task_stack_bytes = 1024*8;
    svc_cfg.task_priority = 10;

    if (!imu_service_start(&svc_cfg)) {
        ESP_LOGE("APP", "IMU service start failed");
        vTaskDelete(nullptr);
    }

    FlexUartServiceConfig uart_cfg = {};
    uart_cfg.uart_port = UART_NUM_1;
    uart_cfg.baud_rate = 500000;
    uart_cfg.task_stack_bytes = 4096;
    uart_cfg.task_priority = 3;
    uart_cfg.interval_ms = 50;

    if (!flex_uart_service_start(&uart_cfg)) {
        ESP_LOGE("APP", "Flex UART service start failed");
        vTaskDelete(nullptr);
    }
        
    CalibrationServiceConfig calib_cfg = {};
    calib_cfg.button_gpio = GPIO_NUM_0;
    calib_cfg.active_low = true;
    calib_cfg.poll_interval_ms = 20;
    calib_cfg.debounce_ms = 60;
    calib_cfg.task_stack_bytes =1024*4;
    calib_cfg.task_priority = 3;

    if (!calibration_service_start(&calib_cfg)) {
        ESP_LOGE("APP", "Calibration service start failed");
        vTaskDelete(nullptr);
    }

    LcdServiceConfig lcd_cfg = {};
    lcd_cfg.task_stack_bytes = 4096;
    lcd_cfg.task_priority = 2;

    if (!lcd_service_start(&lcd_cfg)) {
        ESP_LOGE("APP", "LCD service start failed");
        vTaskDelete(nullptr);
    }

    AudioServiceConfig audio_svc_cfg = {};
    audio_svc_cfg.frame_bytes = 2400;
    audio_svc_cfg.task_stack_bytes = 4096;
    audio_svc_cfg.task_priority = 6;
    audio_svc_cfg.io_timeout_ticks = pdMS_TO_TICKS(1000);

    if (!audio_service_start(&audio_svc_cfg)) {
        ESP_LOGE("APP", "Audio service start failed");
        vTaskDelete(nullptr);
    }

    RtcServiceConfig rtc_service_cfg = {};
    rtc_service_cfg.interval_ms = 1000;
    rtc_service_cfg.task_stack_bytes = 3072;
    rtc_service_cfg.task_priority = 4;

    if (!rtc_service_start(&rtc_service_cfg)) {
        ESP_LOGE("APP", "RTC service start failed");
        vTaskDelete(nullptr);
    }

    BatteryServiceConfig battery_cfg = {};
    battery_cfg.interval_ms = 10000;
    battery_cfg.task_stack_bytes = 1024*3;
    battery_cfg.task_priority = 10;

    if (!battery_service_start(&battery_cfg)) {
        ESP_LOGE("APP", "Battery service start failed");
        vTaskDelete(nullptr);
    }

    AiServiceConfig ai_cfg = {};
    ai_cfg.tensor_arena_size = 4000 * 1024;
    ai_cfg.prefer_psram = true;

    if (!ai_service_start(&ai_cfg)) {
        ESP_LOGE("APP", "AI architecture service start failed");
        vTaskDelete(nullptr);
    }

}
