set(AURA_COMMON_SOURCES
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
    "services/services_ai.cpp"
    "services/ai_model/prepare_data.c"
    "services/services_battery.cpp"
    "services/services_rtc.cpp"
    "services/services_lcd.c"
    "app/setting_app.c")

set(AURA_PRIVATE_INCLUDE_DIRS)

if(AURA_FIRMWARE_PROFILE STREQUAL "gesture_ble")
    list(APPEND AURA_COMMON_SOURCES
        "services/services_ble_gatt.cpp"
        "services/services_ble_hid_mouse.cpp"
        "services/esp_hid_gap.c"
        "services/services_ble_mode.cpp"
        "app/log_app.c"
        "app/ble_app.c"
        "app/air_mouse_app.c"
        "app/resource_app.c")
    # ESP-IDF 5.2 reuses the ESP32-C3 Bluetooth controller interface headers
    # for ESP32-S3. The target-specific path is not exported transitively.
    foreach(AURA_BT_INCLUDE_PATH
            "$ENV{IDF_PATH}/components/bt/include/esp32c3/include"
            "$ENV{IDF_PATH}/components/bt/common/api/include/api"
            "$ENV{IDF_PATH}/components/bt/host/bluedroid/api/include/api"
            "$ENV{IDF_PATH}/components/esp_hid/include"
            "$ENV{IDF_PATH}/components/esp_event/include")
        cmake_path(CONVERT "${AURA_BT_INCLUDE_PATH}"
            TO_CMAKE_PATH_LIST AURA_BT_INCLUDE_PATH_NORMALIZED)
        list(APPEND AURA_PRIVATE_INCLUDE_DIRS ${AURA_BT_INCLUDE_PATH_NORMALIZED})
    endforeach()
    message(STATUS "AURA profile: gesture_ble (offline gesture + BLE/HID)")
elseif(AURA_FIRMWARE_PROFILE STREQUAL "assistive_core")
    list(APPEND AURA_COMMON_SOURCES
        "services/services_utterance.cpp"
        "services/services_wifi.cpp"
        "services/services_chat.cpp"
        "services/services_speech.cpp"
        "services/services_radio_mode.cpp"
        "services/services_ota.cpp"
        "services/services_sd_animation_assets.c"
         "services/services_debug_console.cpp"
         "app/ai_app.c"
         "app/sign_animation_player.c"
         "app/sign_animation_pipeline.c")
    message(STATUS "AURA profile: assistive_core (AI Chat + two-way conversation)")
endif()

if(AURA_FIRMWARE_PROFILE STREQUAL "gesture_ble")
    idf_component_register(
        SRCS ${AURA_COMMON_SOURCES}
        INCLUDE_DIRS "." "hal" "drivers" "services" "app"
        PRIV_INCLUDE_DIRS ${AURA_PRIVATE_INCLUDE_DIRS}
        REQUIRES XPowersLib SensorLib nvs_flash bt esp-tflite-micro esp-nn esp_hid
        PRIV_REQUIRES app_update esp_psram spiffs
        EMBED_FILES "services/audio/0_Free.pcm" "services/audio/1_Hold.pcm"
                    "services/audio/2_Happy.pcm" "services/audio/3_Hello.pcm"
                    "services/audio/4_I.pcm" "services/audio/5_Meet.pcm"
                    "services/audio/6_Name.pcm" "services/audio/7_You.pcm"
                    "services/audio/8_Thank_you.pcm" "services/audio/9_Good_bye.pcm")
else()
    idf_component_register(
        SRCS ${AURA_COMMON_SOURCES}
        INCLUDE_DIRS "." "hal" "drivers" "services" "app"
        REQUIRES XPowersLib SensorLib nvs_flash esp-tflite-micro esp-nn
         PRIV_REQUIRES app_update esp_psram spiffs esp_wifi esp_event esp_netif
                       fatfs sdmmc esp_http_client esp_http_server esp_https_ota
                       esp-tls espressif__esp_new_jpeg
                       mbedtls json lwip driver vfs
        EMBED_FILES "services/audio/0_Free.pcm" "services/audio/1_Hold.pcm"
                    "services/audio/2_Happy.pcm" "services/audio/3_Hello.pcm"
                    "services/audio/4_I.pcm" "services/audio/5_Meet.pcm"
                    "services/audio/6_Name.pcm" "services/audio/7_You.pcm"
                    "services/audio/8_Thank_you.pcm" "services/audio/9_Good_bye.pcm")
endif()

if(AURA_FIRMWARE_PROFILE STREQUAL "gesture_ble")
    # Keep the dependency edge explicit because ESP-IDF's source scanner runs
    # before the profile-selected source list is fully resolved.
    target_link_libraries(${COMPONENT_LIB} PUBLIC idf::bt idf::esp_hid)
endif()

target_add_binary_data(${COMPONENT_LIB}
                       "../spiffs/model_qat.tflite"
                       BINARY
                       RENAME_TO aura_model_qat)
                    
set_source_files_properties(
    ${LV_DEMOS_SOURCES}
    PROPERTIES COMPILE_OPTIONS
    -DLV_LVGL_H_INCLUDE_SIMPLE)

