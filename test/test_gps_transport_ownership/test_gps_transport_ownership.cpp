#include <gtest/gtest.h>
#include <Arduino.h>

#define ENV_INCLUDE_GPS 1
#include "../../src/helpers/SensorManager.cpp"

class TestGpsSensorManager : public SensorManager {
public:
  bool detected = true;
  bool active = false;
  uint8_t starts = 0;
  uint8_t stops = 0;

  void setUserEnabled(bool enabled) { setGpsTelemetryUserEnabled(enabled); }
  void setTransportAvailable(bool available) {
    setGpsTelemetryTransportAvailable(available);
  }
  void setLocationAccessAvailable(bool available) {
    setTelemetryLocationAccessAvailable(available);
  }
  void setStopAfterFix(bool enabled) {
    setGpsTelemetryStopAfterFix(enabled);
  }
  void service(unsigned long now) { loopGpsTelemetry(now); }
  bool receiverRequired(unsigned long now) const {
    return gpsTelemetryReceiverRequired(now);
  }
  bool queryLocation(CayenneLPP& telemetry) {
    return queryGpsTelemetry(TELEM_PERM_LOCATION, telemetry);
  }
  void acceptFix(float lat, float lon, float altitude, unsigned long now) {
    processGpsTelemetryFix(lat, lon, altitude, now);
  }
  void stopReceiver() { telemetryGpsStop(); }

protected:
  bool telemetryGpsDetected() const override { return detected; }
  bool telemetryGpsActive() const override { return active; }
  void telemetryGpsStart() override {
    active = true;
    starts++;
  }
  void telemetryGpsStop() override {
    active = false;
    stops++;
  }
};

void LocationProvider::sendSentence(const char*) {}

class TestGpsProvider : public LocationProvider {
public:
  long getLatitude() override { return 0; }
  long getLongitude() override { return 0; }
  long getAltitude() override { return 0; }
  long satellitesCount() override { return 0; }
  bool isValid() override { return false; }
  long getTimestamp() override { return 0; }
  void reset() override {}
  void begin() override {}
  void stop() override {}
  void loop() override {}
  bool isEnabled() override { return true; }
};

class TestGpsModeManager : public TestGpsSensorManager {
public:
  TestGpsProvider provider;
  LocationProvider* getLocationProvider() override { return &provider; }
  bool setSettingValue(const char* name, const char* value) override {
    if (strcmp(name, "gps") != 0) return false;
    const bool enabled = value[0] == '1';
    provider.setGPSPowerSaving(enabled && gpsUsesPowerSaving());
    setUserEnabled(enabled);
    return true;
  }
};

TEST(GpsTransportOwnership, ClockModeClearsPositionDemandAndKeepsItsOwnInterval) {
  resetArduinoMock();
  TestGpsModeManager sensors;
  CayenneLPP telemetry(64);
  sensors.applyGpsTimeSyncInterval(24);
  EXPECT_FALSE(sensors.queryLocation(telemetry));
  ASSERT_TRUE(sensors.receiverRequired(millis()));

  ASSERT_TRUE(sensors.setGpsMode(mesh::gps::Clock));
  EXPECT_TRUE(sensors.provider.getGPSPowerSaving());
  EXPECT_EQ(12, sensors.provider.getTimeSyncIntervalHours());
  EXPECT_FALSE(sensors.receiverRequired(millis()));
  EXPECT_FALSE(sensors.queryLocation(telemetry));
  EXPECT_FALSE(sensors.receiverRequired(millis()));

  ASSERT_TRUE(sensors.setGpsMode(mesh::gps::PowerSave));
  EXPECT_TRUE(sensors.provider.getGPSPowerSaving());
  EXPECT_EQ(24, sensors.provider.getTimeSyncIntervalHours());

  sensors.setPowerSavingEnabled(true);
  ASSERT_TRUE(sensors.setGpsMode(mesh::gps::On));
  EXPECT_FALSE(sensors.provider.getGPSPowerSaving());
  ASSERT_TRUE(sensors.setGpsMode(mesh::gps::FollowDevicePowerSaving));
  EXPECT_TRUE(sensors.provider.getGPSPowerSaving());
  ASSERT_TRUE(sensors.setGpsMode(mesh::gps::Off));
  EXPECT_FALSE(sensors.active);
}

TEST(GpsTransportOwnership, BlockingCancelsAcquisitionAndRemoteHold) {
  resetArduinoMock();
  TestGpsSensorManager sensors;
  CayenneLPP telemetry(64);

  EXPECT_FALSE(sensors.queryLocation(telemetry));
  EXPECT_TRUE(sensors.active);
  EXPECT_TRUE(sensors.receiverRequired(millis()));

  // Hardware-specific ownership code stops the receiver before handing its
  // UART to the bridge; the base transition clears acquisition and hold state.
  sensors.stopReceiver();
  sensors.setTransportAvailable(false);
  EXPECT_FALSE(sensors.active);
  EXPECT_FALSE(sensors.receiverRequired(millis()));
  EXPECT_FALSE(sensors.queryLocation(telemetry));
  EXPECT_EQ(1, sensors.starts);
}

TEST(GpsTransportOwnership, UserPreferenceSurvivesBlockAndRestartsOnRelease) {
  resetArduinoMock();
  TestGpsSensorManager sensors;

  sensors.setUserEnabled(true);
  ASSERT_TRUE(sensors.active);
  ASSERT_EQ(1, sensors.starts);

  sensors.stopReceiver();
  sensors.setTransportAvailable(false);
  EXPECT_FALSE(sensors.active);

  sensors.setTransportAvailable(true);
  EXPECT_TRUE(sensors.active);
  EXPECT_EQ(2, sensors.starts);
}

TEST(GpsTransportOwnership, UserOffCancelsTelemetryAcquisitionAndHold) {
  resetArduinoMock();
  TestGpsSensorManager sensors;
  CayenneLPP telemetry(64);

  sensors.setLocationAccessAvailable(true);
  EXPECT_FALSE(sensors.queryLocation(telemetry));
  ASSERT_TRUE(sensors.active);
  ASSERT_TRUE(sensors.receiverRequired(millis()));

  // This is the path used by `gps off`/`set gps off`. It must immediately
  // override a telemetry acquisition and the request's two-hour hold.
  sensors.setUserEnabled(false);
  EXPECT_FALSE(sensors.active);
  EXPECT_FALSE(sensors.receiverRequired(millis()));
  EXPECT_EQ(1, sensors.stops);

  // Location-access policy may still be enabled, but the scheduled refresh
  // must not immediately turn the receiver back on in the next loop.
  sensors.service(millis());
  EXPECT_FALSE(sensors.active);
  EXPECT_EQ(1, sensors.starts);
}

TEST(GpsTransportOwnership, RepeaterTelemetryStopsAfterFirstFix) {
  resetArduinoMock();
  TestGpsSensorManager sensors;
  CayenneLPP telemetry(64);

  sensors.setStopAfterFix(true);
  EXPECT_FALSE(sensors.queryLocation(telemetry));
  ASSERT_TRUE(sensors.active);
  ASSERT_TRUE(sensors.receiverRequired(millis()));

  sensors.acceptFix(47.61f, -122.33f, 125.0f, millis());
  EXPECT_FALSE(sensors.active);
  EXPECT_FALSE(sensors.receiverRequired(millis()));
  EXPECT_EQ(1, sensors.starts);
  EXPECT_EQ(1, sensors.stops);

  // The next request receives the cached fix without another GPS wake.
  EXPECT_TRUE(sensors.queryLocation(telemetry));
  EXPECT_EQ(1, telemetry.gps_count);
  EXPECT_FALSE(sensors.active);
  EXPECT_EQ(1, sensors.starts);
}

TEST(GpsTransportOwnership, LastGoodCacheSurvivesTemporaryUartOwnership) {
  resetArduinoMock();
  TestGpsSensorManager sensors;
  CayenneLPP telemetry(64);

  EXPECT_FALSE(sensors.queryLocation(telemetry));
  sensors.acceptFix(47.61f, -122.33f, 125.0f, millis());
  g_mock_millis += 31000;
  sensors.acceptFix(47.61f, -122.33f, 125.0f, millis());
  // Non-repeater roles retain the normal two-hour request hold.
  EXPECT_TRUE(sensors.active);
  EXPECT_TRUE(sensors.receiverRequired(millis()));
  ASSERT_TRUE(sensors.queryLocation(telemetry));
  ASSERT_EQ(1, telemetry.gps_count);

  sensors.stopReceiver();
  sensors.setTransportAvailable(false);
  EXPECT_TRUE(sensors.queryLocation(telemetry));
  EXPECT_EQ(2, telemetry.gps_count);
  EXPECT_FALSE(sensors.receiverRequired(millis()));

  sensors.setTransportAvailable(true);
  EXPECT_TRUE(sensors.queryLocation(telemetry));
  EXPECT_EQ(3, telemetry.gps_count);
  EXPECT_FLOAT_EQ(47.61f, telemetry.last_latitude);
  EXPECT_FLOAT_EQ(-122.33f, telemetry.last_longitude);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
