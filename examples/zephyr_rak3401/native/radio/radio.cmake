# Include after project(). RADIOLIB_DIR is a local RadioLib 7.8.1 checkout.
get_filename_component(_mesh_root "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
if(NOT DEFINED DEPS)
  set(DEPS "${_mesh_root}/.pio/libdeps/RAK_3401_companion_radio_ble")
endif()
set(RADIOLIB_DIR "${DEPS}/RadioLib"
    CACHE PATH "RadioLib source tree (root with library.json and src)")
if(NOT EXISTS "${RADIOLIB_DIR}/src/modules/SX126x/SX126x_config.cpp")
  message(FATAL_ERROR "Point RADIOLIB_DIR at the cached RadioLib 7.8.1 source tree")
endif()
set(_rl "${RADIOLIB_DIR}/src")
target_sources(app PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/NativeRadio.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/NativeBattery.cpp"
    "${_rl}/Hal.cpp"
    "${_rl}/Module.cpp"
    "${_rl}/protocols/PhysicalLayer/PhysicalLayer.cpp"
    "${_rl}/modules/SX126x/SX1262.cpp"
    "${_rl}/modules/SX126x/SX126x.cpp"
    "${_rl}/modules/SX126x/SX126x_commands.cpp"
    "${_rl}/modules/SX126x/SX126x_config.cpp"
    "${_rl}/modules/SX126x/SX126x_LR_FHSS.cpp"
    "${_rl}/utils/CRC.cpp"
    "${_rl}/utils/ConvCode.cpp"
    "${_rl}/utils/Utils.cpp")
target_include_directories(app PRIVATE "${_rl}" "${_mesh_root}/src")
target_compile_definitions(app PRIVATE RADIOLIB_STATIC_ONLY=1 RADIOLIB_LOW_LEVEL=1
    USE_SX1262=1 MC_TCXO_DELAY_US=5000 SX126X_DIO3_TCXO_VOLTAGE=1.8f)
