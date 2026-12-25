cmake_minimum_required(VERSION 3.20.0)
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
option(MESH_NATIVE_S113 "Link for a matched S113 7.2.0 OTAFIX bench loader" OFF)
if(MESH_NATIVE_S113)
  list(APPEND DTS_EXTRA_CPPFLAGS -DMESH_NATIVE_S113=1)
endif()
set(CONF_FILE "../prj.conf;../companion/ble.conf;../companion/nvs.conf;radio/radio.conf;recovery/recovery.conf;prj.conf" CACHE STRING "Native Companion config" FORCE)
if(BOARD MATCHES "^mesh_t096(/|$)")
  list(APPEND EXTRA_DTC_OVERLAY_FILE "${CMAKE_CURRENT_SOURCE_DIR}/t096/gnss.overlay")
  list(APPEND EXTRA_CONF_FILE "${CMAKE_CURRENT_SOURCE_DIR}/t096/gnss.conf")
endif()
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(meshcore_native)
if(MESH_NATIVE_S113)
  target_compile_definitions(app PRIVATE MESH_NATIVE_S113=1)
endif()
if(NOT CONFIG_BOARD_MESH_T096 AND NOT CONFIG_BOARD_MESH_RAK3401 AND
   NOT CONFIG_BOARD_MESH_GAT562_30S AND NOT CONFIG_BOARD_MESH_TOWER_V2)
  message(FATAL_ERROR "Unsupported native Companion radio")
endif()
option(MESH_NATIVE_TRIAL "Bench only: report startup over CDC and return to USB after six minutes" OFF)
if(MESH_NATIVE_TRIAL)
  set(native_version "v1.19-zephyr-trial")
else()
  set(native_version "v1.19-zephyr-dev")
endif()
string(TIMESTAMP native_date "%Y-%m-%d" UTC)
target_compile_definitions(app PRIVATE FIRMWARE_VERSION="${native_version}" FIRMWARE_BUILD_DATE="${native_date}")
get_filename_component(MESH "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(ADA_ROOT "$ENV{HOME}/.platformio/packages/framework-arduinoadafruitnrf52" CACHE PATH "Adafruit Arduino nRF52 framework")
set(DEPS "${MESH}/.pio/libdeps/RAK_3401_companion_radio_ble" CACHE PATH "PlatformIO libraries")
set(APP "${MESH}/examples/companion_radio")
set(HELPERS "${MESH}/src/helpers")
set(LS "${ADA_ROOT}/libraries/Adafruit_LittleFS/src")
set(CORE "${ADA_ROOT}/cores/nRF5")

target_include_directories(app PRIVATE compat . ../companion "${MESH}/src" "${APP}"
  "${MESH}/lib/ed25519" "${DEPS}/Crypto" "${DEPS}/CayenneLPP/src"
  "${DEPS}/base64/src" "${DEPS}/ArduinoJson/src" "${LS}" "${CORE}")
target_compile_definitions(app PRIVATE NRF52_PLATFORM=1 ED25519_NO_SEED=1 MAX_LORA_TX_POWER=22 LORA_TX_POWER=2 MAX_CONTACTS=350 OFFLINE_QUEUE_SIZE=256 MAX_GROUP_CHANNELS=40
  ED25519_USE_CRYPTO_SHA512=1 MESH_ZEPHYR_NATIVE=1 ENABLE_USB_INTERFACE=1 BLE_PIN_CODE=123456)
if(CONFIG_BOARD_MESH_RAK3401)
  # Match the RAK3401 Full settings schema, including the peripheral mode
  # footer before TXR. Without it the reader refuses a valid 252-byte file.
  target_compile_definitions(app PRIVATE RAK_3401=1 GPS_RAIL_POWER_CONTROL=1)
elseif(CONFIG_BOARD_MESH_GAT562_30S)
  # The stock GAT562 30S Companion uses the RAK4631 preferences layout.
  # Keep its peripheral mode footer. Radio pins still come from the GAT DTS/HAL.
  target_compile_definitions(app PRIVATE RAK_4631=1)
endif()
if(CONFIG_BOARD_MESH_T096)
  target_compile_definitions(app PRIVATE ENV_INCLUDE_GPS=1)
  target_include_directories(app PRIVATE "${DEPS}/MicroNMEA/src" "${DEPS}/Adafruit GFX Library/src")
  target_sources(app PRIVATE t096/Position.cpp t096/Display.cpp "${DEPS}/MicroNMEA/src/MicroNMEA.cpp")
endif()
include(radio/radio.cmake)
target_sources(app PRIVATE ../companion/mc_ble.c main.cpp)
foreach(source IN ITEMS Dispatcher Identity Mesh Packet Utils helpers/BaseChatMesh
    helpers/StaticPoolPacketManager helpers/IdentityStore)
  target_sources(app PRIVATE "${MESH}/src/${source}.cpp")
endforeach()
foreach(source IN ITEMS MyMesh DataStore)
  target_sources(app PRIVATE "${APP}/${source}.cpp")
endforeach()
foreach(source IN ITEMS AES128 AESCommon BigNumberUtil BlockCipher Cipher Crypto Curve25519 Ed25519 Hash SHA256 SHA512)
  target_sources(app PRIVATE "${DEPS}/Crypto/${source}.cpp")
endforeach()
foreach(source IN ITEMS fe ge key_exchange keypair sc sign verify)
  target_sources(app PRIVATE "${MESH}/lib/ed25519/${source}.c")
endforeach()
target_sources(app PRIVATE "${MESH}/lib/ed25519/ed_sha512_crypto.cpp" "${DEPS}/CayenneLPP/src/CayenneLPP.cpp")
# Give framework sources our Zephyr integration header instead of Arduino's BSP.
foreach(source IN ITEMS Print.cpp Stream.cpp WString.cpp itoa.c avr/dtostrf.c)
  configure_file("${CORE}/${source}" "${CMAKE_CURRENT_BINARY_DIR}/compat/${source}" COPYONLY)
  target_sources(app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/compat/${source}")
endforeach()
target_sources(app PRIVATE storage/locked_lfs.c "${LS}/littlefs/lfs_util.c"
 "${LS}/Adafruit_LittleFS.cpp" "${LS}/Adafruit_LittleFS_File.cpp")
add_subdirectory(recovery)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/compat/avr/dtostrf.c" PROPERTIES COMPILE_DEFINITIONS "asm=__asm__")
foreach(source IN ITEMS ArduinoSerialInterface ContactInfo AGCSettings AdvertDataHelpers TxtDataHelpers AtomicFileWriter BatteryCalibrationStore
    BeaconFrames BeaconManager BrowserRadioDefaults CommonRadioPrefs CompanionDelayedReplies CompanionNotificationPolicy
    ConfigSerializer DynamicConfigSerializer FleetCommand FloodAdvertLimiter IdlePollSettings LedSettings MorseSettings
    RadioPresetCLI RadioProfileCLI RegulatorSettings RegulatorPlatform SensorManager StorageLayout TransportKeyStore UsbDataLock
    UsbLoggingWatchdog MeshtextChat LedPolicy radiolib/RXPowerSavingCLI ui/DisplayPowerSettings)
  target_sources(app PRIVATE "${HELPERS}/${source}.cpp")
endforeach()
target_sources(app PRIVATE "${MESH}/src/DispatcherBeacon.cpp" "${MESH}/src/MeshBeacon.cpp"
    "${APP}/BeaconCompanion.cpp" "${APP}/Notifications.cpp" "${APP}/CompanionTelemetryTerminal.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/compat/CayenneLPPPolyline.cpp")
add_subdirectory(storage)
target_sources(app PRIVATE Platform.cpp usb/NativeUsb.cpp)
# Use size_t for vector sizing on 32-bit Newlib. Keep the cached source unchanged.
file(READ "${DEPS}/CayenneLPP/src/CayenneLPPPolyline.cpp" polyline)
string(REPLACE "std::max(m_buffer.size(), 8UL)" "std::max(m_buffer.size(), size_t(8))" polyline "${polyline}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/compat/CayenneLPPPolyline.cpp" CONTENT "#include <stdint.h>\n${polyline}")
set_source_files_properties("${HELPERS}/SensorManager.cpp" PROPERTIES COMPILE_OPTIONS "-include;Arduino.h")
# The diagnostic build retains paths removed by LTO. Supply their dependencies
# without changing the optimized binaries pinned in recovery test packages.
if(NOT CONFIG_LTO)
  target_sources(app PRIVATE "${DEPS}/Crypto/AES256.cpp")
  # The native board does not use the Arduino NRF52Board reset record.
  set_source_files_properties("${HELPERS}/RegulatorPlatform.cpp" PROPERTIES COMPILE_OPTIONS "-UNRF52_PLATFORM")
endif()
set_source_files_properties("${HELPERS}/UsbLoggingWatchdog.cpp" PROPERTIES COMPILE_DEFINITIONS "ARDUINO=10819")
zephyr_linker_sources(SECTIONS compat/flash.ld)
if(MESH_NATIVE_TRIAL)
  target_compile_definitions(app PRIVATE MESH_NATIVE_TRIAL=1)
  target_sources(app PRIVATE Trial.c)
endif()

# Diagnostic builds without LTO need this space for the unoptimized recovery paths.
option(MESH_NATIVE_SEEDER "Serve a host mOTA folder over LoRa" "${CONFIG_LTO}")
if(MESH_NATIVE_SEEDER)
  # The Legacy ZIP does not contain the EndF trailer of a self-serving app.
  target_sources(app PRIVATE usb/NoSelfImage.cpp)
  target_sources(app PRIVATE "${HELPERS}/ota/OtaTinf.c")
  target_compile_definitions(app PRIVATE ENABLE_OTA=1 OTA_SEEDER_ONLY=1 MOTA_TARGET_ID=0
    OTA_FOLDER_SERIAL=1 OTA_TARGET_NAME_TABLE=0 COMPANION_FEATURE_USB_MOTA_SOURCE=1
    COMPANION_FEATURE_TEMP_RADIO=1 COMPANION_FEATURE_OTA_CLI=1 COMPANION_FEATURE_DIRECT_OTA_ADMIN=0)
  foreach(source IN ITEMS MerkleTree MotaContainer FirmwareInfo MotaSourceSerial FolderMotaStore
      OtaProtocol OtaManager OtaContext OtaDeflate OtaCli OtaSpeedConfig OtaVerify CompanionOtaConfig)
    target_sources(app PRIVATE "${HELPERS}/ota/${source}.cpp")
  endforeach()
endif()
