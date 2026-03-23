idf_component_register(SRCS
                    "app_main.cpp"
                    "hal/hal.cpp"
                    "drivers/drivers_qmi8658.cpp"
                    "services/services_imu.cpp"
                    "services/services_flexsensor.cpp"
                    "services/services_lcd.c"
                    INCLUDE_DIRS "." "hal" "drivers" "services")
                    
set_source_files_properties(
    ${LV_DEMOS_SOURCES}
    PROPERTIES COMPILE_OPTIONS
    -DLV_LVGL_H_INCLUDE_SIMPLE)

