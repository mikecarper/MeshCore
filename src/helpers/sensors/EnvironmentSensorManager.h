#pragma once

#include <Mesh.h>
#include <helpers/SensorManager.h>
#include <helpers/sensors/LocationProvider.h>
#ifndef MESH_SENSOR_DESCRIPTOR_INDEX
#define MESH_SENSOR_DESCRIPTOR_INDEX 0
#endif
#if MESH_SENSOR_DESCRIPTOR_INDEX != 0 && MESH_SENSOR_DESCRIPTOR_INDEX != 1
#error "MESH_SENSOR_DESCRIPTOR_INDEX must be 0 or 1"
#endif
#if defined(RAK_BOARD) && !defined(RAK_WISMESH_TAG) && !defined(GAT562_SERIAL_GPS)
#include "WisBlockSharedPowerPolicy.h"
#endif

class EnvironmentSensorManager : public SensorManager {
protected:
  static const int MAX_ACTIVE_SENSORS = 16;

  // Initialized driver reference + sub-channel index (for sensors like INA3221).
  // Sub-channel is 0 for all single-output sensors.
  struct ActiveSensor {
#if MESH_SENSOR_DESCRIPTOR_INDEX
    // The immutable descriptor table already owns both callback pointers.
    // Retain its index rather than duplicating the pointers in every slot.
    uint8_t   descriptor_index;
#else
    void    (*query)(uint8_t channel, uint8_t sub_channel, CayenneLPP& telemetry);
    bool    (*query_voltage)(uint8_t sub_channel, float& voltage);
#endif
    uint8_t   sub_channel;
  };
#if MESH_SENSOR_DESCRIPTOR_INDEX
  static_assert(sizeof(ActiveSensor) == 2, "Descriptor references must retain all 16 sensor slots in 32 bytes");
#endif

  ActiveSensor _active_sensors[MAX_ACTIVE_SENSORS];
  int          _active_sensor_count = 0;
  uint8_t      next_available_channel = TELEM_CHANNEL_SELF + 1;

  bool     gps_detected = false;
  bool     gps_active = false;
  bool     gps_serial_transport = false;
  bool     gps_serial_transport_blocked = false;
  bool     gps_serial_open = false;
#if defined(RAK_BOARD) && !defined(RAK_WISMESH_TAG) && !defined(GAT562_SERIAL_GPS)
  mesh::gps::WisBlockSharedPowerPolicy _wisblock_power;
  bool _wisblock_discovery_completed = false;
  void applyWisBlockRailPower();
  uint8_t detectWisBlockStorageHolds();
#endif
  bool finishSensorDiscovery() {
#if defined(RAK_BOARD) && !defined(RAK_WISMESH_TAG) && !defined(GAT562_SERIAL_GPS)
#if ENV_INCLUDE_GPS
    // A repeated probe must not override the loaded manual preference or an
    // established telemetry demand. Initial boot waits for preference load.
    if (_wisblock_discovery_completed && _wisblock_power.isConfigured() && gps_active
        && !isGpsTelemetryUserEnabled()
        && !gpsTelemetryReceiverRequired(millis())) stop_gps();
#endif
    _wisblock_power.setGpsActive(gps_active);
    _wisblock_discovery_completed = true;
    _wisblock_power.setDiscoveryActive(false);
    applyWisBlockRailPower();
#endif
    return true;
  }

  #if ENV_INCLUDE_GPS
  #if (defined(ESP32_PLATFORM) || defined(NRF52_PLATFORM)) \
    && !defined(RAK_WISBLOCK_GPS) \
    && !(defined(RAK_BOARD) && !defined(RAK_WISMESH_TAG) && !defined(GAT562_SERIAL_GPS))
  bool gps_discovery_pending = false;
  bool gps_discovery_preference_known = false;
  uint32_t gps_discovery_started_at = 0;
  void finishBasicGpsDiscovery(bool found);
  void serviceBasicGpsDiscovery();
  #endif
  LocationProvider* _location;
  LocationProvider* _configured_location;
  void armGpsPowerSavingCycle();
  void startGpsSerialTransport();
  void stopGpsSerialTransport();
  void start_gps();
  void stop_gps();
  bool telemetryGpsDetected() const override { return gps_detected; }
  bool telemetryGpsActive() const override { return gps_active; }
  void telemetryGpsStart() override { start_gps(); }
  void telemetryGpsStop() override { stop_gps(); }
  void initBasicGPS();
  virtual bool probeGpsOnStartup() const { return true; }
  #ifdef RAK_BOARD
  void rakGPSInit();
  bool gpsIsAwake(uint8_t ioPin, bool shared_power_rail);
  #endif
  #endif

public:
  #if ENV_INCLUDE_GPS
  EnvironmentSensorManager(LocationProvider &location):
      _location(&location), _configured_location(&location) {};
  LocationProvider* getLocationProvider() { return _location; }
  bool isGPSDetected() const override { return gps_detected; }
  #else
  EnvironmentSensorManager(){};
  #endif
  bool i2c_probe(TwoWire& wire, uint8_t addr) override;
  bool begin() override;
#if defined(ESP32_PLATFORM)
  // Configured expander addresses must not overlap another compiled driver
  // on the primary expansion bus, even when that sensor is currently absent.
  bool isPrimaryI2cAddressReserved(uint8_t address) const override;
#endif
  bool querySensors(uint8_t requester_permissions, CayenneLPP& telemetry) override;
  uint8_t getVoltageSensorChannels(uint8_t channels[],
                                   uint8_t capacity) const override;
  uint8_t queryVoltageSensors(VoltageSensorReading readings[],
                              uint8_t capacity,
                              const uint8_t requested_channels[] = nullptr,
                              uint8_t requested_count = 0) override;
  #if ENV_INCLUDE_GPS || defined(ENV_INCLUDE_BME680_BSEC)
  void loop() override;
  #endif
  int getNumSettings() const override;
  const char* getSettingName(int i) const override;
  const char* getSettingValue(int i) const override;
  bool setSettingValue(const char* name, const char* value) override;
  void setPowerSavingEnabled(bool enabled) override;
  bool supportsSharedPeripheralMode() const override;
  void configureSharedPeripheralMode(bool shared) override;
#ifdef RAK4631_ROOM_OPTIONAL_ETHERNET
  void setRoomEthernetPower(bool enabled) {
    _wisblock_power.setEthernetActive(enabled);
    applyWisBlockRailPower();
  }
#endif
  bool canRemoveSharedStoragePowerForDeepSleep() const override;
  bool isGpsPowered() const override;
  bool gpsUsesSerialUart(uint8_t uart) const override;
  bool gpsSerialTransportMayConflict(uint8_t uart) const override;
  bool gpsSerialTransportCanYield(uint8_t uart) const override;
  bool setGpsSerialTransportBlocked(uint8_t uart, bool blocked) override;
  void shutdownGpsTransportForDeepSleep() override;
};
