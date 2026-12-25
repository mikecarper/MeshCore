cmake_minimum_required(VERSION 3.20.0)
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(CONF_FILE ../prj.conf prj.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(otafix_dfu_link_test)

option(SHIM_BASELINE "Measure the same Zephyr build without the DFU service" OFF)
set(OTAFIX "" CACHE PATH "Adafruit_nRF52_Bootloader_OTAFIX checkout")
target_sources(app PRIVATE main.c)
if(NOT SHIM_BASELINE)
  if(NOT EXISTS "${OTAFIX}/src/secure_dfu.c")
    message(FATAL_ERROR "Set OTAFIX to the bootloader checkout")
  endif()
  target_sources(app PRIVATE service.c ${OTAFIX}/src/secure_dfu.c
                 ${OTAFIX}/src/usb/uf2/bootloader_image.c)
  # Zephyr owns nrfx_glue.h. Do not shadow it with the loader's platform glue.
  target_compile_options(app PRIVATE "-idirafter${OTAFIX}/src")
  # Synthetic protocol fixture matching OTAFIX test/secure_dfu_test.py.
  target_compile_definitions(app PRIVATE SECURE_DFU_HW_VERSION=0x3401)
endif()
