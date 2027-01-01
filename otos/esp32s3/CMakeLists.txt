# otos on Waveshare's ESP32-S3-Touch-LCD-7, built with ESP-IDF 5.5. Build and
# flash it with `just esp32s3-build` and `just esp32s3-flash` in otos/.
cmake_minimum_required(VERSION 3.22)
set(EXTRA_COMPONENT_DIRS runtime ui net)
# Only what main asks for, and what that needs.
set(COMPONENTS main)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
include(deps.cmake)
list(APPEND EXTRA_COMPONENT_DIRS ${OTOS_DEPS}/littlefs)
project(otos)
