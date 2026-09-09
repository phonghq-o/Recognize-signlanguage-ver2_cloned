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
#include "services_ai.h"
#include "services_calibration.h"

#if CONFIG_AURA_PROFILE_GESTURE_BLE
#include "services_ble_gatt.h"
#include "services_ble_mode.h"
#endif

#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
#include "services_utterance.h"
#include "services_wifi.h"
#include "services_chat.h"
#include "services_speech.h"
#include "services_ota.h"
#include "services_debug_console.h"
#include "sign_animation_player.h"
#endif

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

#if CONFIG_AURA_PROFILE_GESTURE_BLE
    ESP_LOGI("APP", "Firmware profile: GESTURE_BLE");
    BleGattServiceConfig ble_cfg = {};
    ble_cfg.device_name = "ESP32S3_GATT";
    ble_cfg.service_uuid = 0x00FF;
    ble_cfg.characteristic_uuid = 0xFF01;
    ble_cfg.local_mtu = 247;

    ble_mode_set_force_reinit(true);
    ble_mode_set_gatt_config(&ble_cfg);
#else
    ESP_LOGI("APP", "Firmware profile: ASSISTIVE_CORE");
#endif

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
    audio_cfg.voice_volume = 75;
    // *_MAX is the enum's exclusive upper-bound sentinel, not a gain setting.
    // Writing it to ES8311 ADC register 0x16 sets ADC_RAMCLR and produces silence.
    // The measured 18 dB capture was only -44 dBFS peak, so use the highest
    // valid scale (42 dB / enum value 7) for the small onboard microphone.
    audio_cfg.mic_gain = ES8311_MIC_GAIN_42DB;
    audio_cfg.enable_power_amp = true;
    audio_cfg.power_amp_pin = GPIO_NUM_46;

    if (!audio_codec_driver_init(&audio_cfg)) {
        ESP_LOGE("APP", "Audio codec init failed");
        vTaskDelete(nullptr);
    }

#if !CONFIG_AURA_SERIAL_CHAT_TEST
    ImuServiceConfig svc_cfg = {};
    svc_cfg.interval_ms = 33;
    svc_cfg.task_stack_bytes = 1024*8;
    svc_cfg.task_priority = 4;

    if (!imu_service_start(&svc_cfg)) {
        ESP_LOGE("APP", "IMU service start failed");
        vTaskDelete(nullptr);
    }
#else
    ESP_LOGW("APP", "Serial chat test: IMU sampling task disabled");
#endif

#if !CONFIG_AURA_SERIAL_CHAT_TEST
    FlexUartServiceConfig uart_cfg = {};
    uart_cfg.uart_port = UART_NUM_1;
    uart_cfg.baud_rate = 500000;
    uart_cfg.task_stack_bytes = 4096;
    uart_cfg.task_priority = 3;
    uart_cfg.interval_ms = 33;

    if (!flex_uart_service_start(&uart_cfg)) {
        ESP_LOGE("APP", "Flex UART service start failed");
        vTaskDelete(nullptr);
    }
#else
    ESP_LOGW("APP", "Serial chat test: flex UART sampling disabled");
#endif
        
#if !CONFIG_AURA_SERIAL_CHAT_TEST
    CalibrationServiceConfig calib_cfg = {};
    calib_cfg.button_gpio = GPIO_NUM_0;
    calib_cfg.active_low = true;
    calib_cfg.poll_interval_ms = 33;
    calib_cfg.debounce_ms = 60;
    calib_cfg.task_stack_bytes =1024*4;
    calib_cfg.task_priority = 3;

    if (!calibration_service_start(&calib_cfg)) {
        ESP_LOGE("APP", "Calibration service start failed");
        vTaskDelete(nullptr);
    }
#else
    ESP_LOGW("APP", "Serial chat test: calibration task disabled");
#endif

#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
    // Reserve the Wi-Fi driver's internal buffers before LVGL and TFLM consume
    // the remaining heap. The service stays disabled until conversation needs it.
    WifiServiceConfig wifi_cfg = {};
    wifi_cfg.portal_password = CONFIG_AURA_SETUP_PASSWORD;
    wifi_cfg.device_secret = CONFIG_AURA_DEVICE_SECRET;
    wifi_cfg.connect_timeout_ms = 15000;
    wifi_cfg.task_stack_bytes = 4096;
    wifi_cfg.task_priority = 4;

    if (!wifi_service_start(&wifi_cfg)) {
        ESP_LOGE("APP", "Wi-Fi service start failed");
        vTaskDelete(nullptr);
    }
#endif

    LcdServiceConfig lcd_cfg = {};
    lcd_cfg.task_stack_bytes = 4096;
    lcd_cfg.task_priority = 2;

    if (!lcd_service_start(&lcd_cfg)) {
        ESP_LOGE("APP", "LCD service start failed");
        vTaskDelete(nullptr);
    }

#if !CONFIG_AURA_SERIAL_CHAT_TEST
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
    rtc_service_cfg.task_priority = 11;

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
#else
    ESP_LOGW("APP", "Serial chat test: audio, RTC, and battery tasks disabled");
#endif

#if !CONFIG_AURA_SERIAL_CHAT_TEST
    AiServiceConfig ai_cfg = {};
    ai_cfg.tensor_arena_size = 4000 * 1024;
    ai_cfg.prefer_psram = true;
    ai_cfg.interval_ms = 20;
    ai_cfg.confidence_threshold = 0.98f;
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
    ai_cfg.chat_mode = true;
#else
    ai_cfg.chat_mode = false;
#endif

    if (!ai_service_start(&ai_cfg)) {
        ESP_LOGE("APP", "AI architecture service start failed");
        vTaskDelete(nullptr);
    }
#else
    ESP_LOGW("APP", "Serial chat test: TinyML inference disabled");
#endif

#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
    UtteranceServiceConfig utterance_cfg = {};
    utterance_cfg.endpoint_timeout_ms = 1000;
    utterance_cfg.stable_prediction_count = 2;
    utterance_cfg.max_words = AURA_MAX_UTTERANCE_WORDS;
    utterance_cfg.task_stack_bytes = 4096;
    utterance_cfg.task_priority = 3;

    if (!utterance_service_start(&utterance_cfg)) {
        ESP_LOGE("APP", "Utterance service start failed");
        vTaskDelete(nullptr);
    }

    ChatServiceConfig chat_cfg = {};
    chat_cfg.backend_url = CONFIG_AURA_BACKEND_URL;
    chat_cfg.device_secret = CONFIG_AURA_DEVICE_SECRET;
    chat_cfg.request_timeout_ms = 35000;
    chat_cfg.max_output_tokens = 180;
#if CONFIG_AURA_SERIAL_CHAT_TEST
    chat_cfg.task_stack_bytes = 12 * 1024;
#else
    chat_cfg.task_stack_bytes = 16 * 1024;
#endif
    chat_cfg.task_priority = 4;

    if (!chat_service_start(&chat_cfg)) {
        ESP_LOGE("APP", "Chat service start failed");
        vTaskDelete(nullptr);
    }

    SpeechServiceConfig speech_cfg = {};
    speech_cfg.backend_url = CONFIG_AURA_SPEECH_URL;
    speech_cfg.device_secret = CONFIG_AURA_DEVICE_SECRET;
    speech_cfg.sample_rate = 16000;
    speech_cfg.max_recording_ms = 10000;
    // Render's free tier can close or delay the first TLS connection while it
    // wakes. Keep the PCM for one retry and give each attempt enough time to
    // reach the backend's bounded provider call.
    speech_cfg.request_timeout_ms = 45000;
    speech_cfg.task_stack_bytes = 16 * 1024;
    speech_cfg.task_priority = 4;
    if (!speech_service_start(&speech_cfg)) {
        ESP_LOGE("APP", "Speech interpretation service start failed");
        vTaskDelete(nullptr);
    }

    // The speech task needs one contiguous 16 KiB internal stack. Reserve it
    // before the two smaller JPEG worker stacks, then start the animation
    // pipeline while the heap is still unfragmented by HTTPS/TLS activity.
    if (!sign_animation_player_prepare_pipeline()) {
        ESP_LOGE("APP", "JPEG animation pipeline reservation failed");
    }

    if (!ota_service_confirm_running_image()) {
        ESP_LOGW("APP", "Could not confirm OTA image state");
    }

#if CONFIG_AURA_SERIAL_CHAT_TEST || CONFIG_AURA_SERIAL_SD_UPLOAD
    if (!debug_console_service_start()) {
        ESP_LOGE("APP", "Development serial command console start failed");
    }
#endif
#endif

}
