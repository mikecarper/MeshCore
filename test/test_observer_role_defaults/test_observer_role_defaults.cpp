#include <gtest/gtest.h>
#define WITH_MQTT_BRIDGE 1
#define MQTT_PRESETS_IMPLEMENTATION
#define PROGMEM
#include "helpers/MQTTDefaults.h"

TEST(ObserverRoleDefaults, DefaultsDependOnRole) {
  MQTTPrefs prefs{};
  applyMQTTDefaults(&prefs);
  EXPECT_EQ(2, prefs.mqtt_tx_enabled);
  EXPECT_EQ(0, prefs.webconfig_autostart);
  applyMQTTDefaults(&prefs, true);
  EXPECT_EQ(1, prefs.mqtt_tx_enabled);
  EXPECT_EQ(0, prefs.webconfig_autostart);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
