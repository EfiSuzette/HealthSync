cmake_minimum_required(VERSION 3.16)

set(IDF_TARGET esp32s3)
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/components/waveshare__esp32_s3_touch_amoled_1_8"
    "${CMAKE_CURRENT_LIST_DIR}/../../examples/esp-idf/90_axp2101_pmu/components/XPowersLib"
)

set(PROJECT_VER "0.1.0")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(HealthSync)
