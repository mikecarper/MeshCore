cmake_minimum_required(VERSION 3.20.0)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
list(APPEND BOARD_ROOT ${ROOT})
set(CONF_FILE ${ROOT}/prj.conf ${ROOT}/companion/ble.conf
    ${ROOT}/companion/nvs.conf ${ROOT}/compact.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(companion_ble_link_test)
target_sources(app PRIVATE ../mc_ble.c main.c)
