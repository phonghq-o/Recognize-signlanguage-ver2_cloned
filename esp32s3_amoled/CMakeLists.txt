# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

set(AURA_FIRMWARE_PROFILE "assistive_core" CACHE STRING
    "AURA product image: gesture_ble or assistive_core")
set_property(CACHE AURA_FIRMWARE_PROFILE PROPERTY STRINGS
    gesture_ble assistive_core)

if(NOT AURA_FIRMWARE_PROFILE STREQUAL "gesture_ble" AND
   NOT AURA_FIRMWARE_PROFILE STREQUAL "assistive_core")
    message(FATAL_ERROR
        "Invalid AURA_FIRMWARE_PROFILE='${AURA_FIRMWARE_PROFILE}'. "
        "Use gesture_ble or assistive_core.")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp32s3_amoled)
