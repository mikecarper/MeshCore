"""Guard both Arduino and direct ESP-IDF wireless startup on the ESP32-S3."""

Import("env")

if env.BoardConfig().get("build.mcu") == "esp32s3":
    env.Append(CPPDEFINES=["MESH_ESP32_WIRELESS_CLOCK"])
    env.Append(LINKFLAGS=["-Wl,--wrap=" + name for name in (
        "esp_wifi_init", "esp_wifi_start", "esp_bt_controller_init", "esp_bt_controller_enable"
    )])
