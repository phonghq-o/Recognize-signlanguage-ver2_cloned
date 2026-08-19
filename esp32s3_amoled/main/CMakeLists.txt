idf_component_register(SRCS
                    "app_main.cpp"
                    "hal/hal.cpp"
                    "drivers/drivers_qmi8658.cpp"
                    "drivers/drivers_es8311.cpp"
                    "drivers/drivers_pcf85063.cpp"
                    "drivers/drivers_axp2101.cpp"
                    "services/services_imu.cpp"
                    "services/services_flexsensor.cpp"
                    "services/services_calibration.cpp"
                    "services/services_audio.cpp"
                    "services/services_ble_gatt.cpp"
                    "services/services_ai.cpp"
                    "services/services_utterance.cpp"
                    "services/services_wifi.cpp"
                    "services/services_chat.cpp"
                    "services/services_speech.cpp"
                    "services/services_radio_mode.cpp"
                    "services/services_ota.cpp"
                    "services/services_debug_console.cpp"
                    "services/ai_model/prepare_data.c"
                    "services/services_battery.cpp"
                    "services/services_rtc.cpp"
                    "services/services_lcd.c"
                    "services/services_ble_hid_mouse.cpp"
                    "services/esp_hid_gap.c"
                    "services/services_ble_mode.cpp"
                    "app/log_app.c"
                    "app/ble_app.c"
                    "app/air_mouse_app.c"
                    "app/resource_app.c"
                    "app/ai_app.c"
                    "app/sign_animation_player.c"
                    "app/setting_app.c"
                    INCLUDE_DIRS "." "hal" "drivers" "services" "app"
                    REQUIRES XPowersLib SensorLib nvs_flash bt esp-tflite-micro esp-nn esp_hid
                    PRIV_REQUIRES app_update esp_psram spiffs esp_wifi esp_event esp_netif
                                  esp_http_client esp_http_server esp_https_ota esp-tls mbedtls json lwip
                    EMBED_FILES "services/audio/0_Free.pcm" 
                                "services/audio/1_Hold.pcm"
                                "services/audio/2_Happy.pcm"
                                "services/audio/3_Hello.pcm"
                                "services/audio/4_I.pcm"
                                "services/audio/5_Meet.pcm"
                                "services/audio/6_Name.pcm"
                                "services/audio/7_You.pcm"
                                "services/audio/8_Thank_you.pcm"
                                "services/audio/9_Good_bye.pcm"
                                )   

target_add_binary_data(${COMPONENT_LIB}
                       "../spiffs/model_qat.tflite"
                       BINARY
                       RENAME_TO aura_model_qat)
                    
set_source_files_properties(
    ${LV_DEMOS_SOURCES}
    PROPERTIES COMPILE_OPTIONS
    -DLV_LVGL_H_INCLUDE_SIMPLE)

