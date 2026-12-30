"""Link qualified universal radio images with the compiler's LTO plugin."""
import os
import re

COMMON_LINK_FLAGS = ("-flto", "-flto-partition=one", "-ffunction-sections", "-fdata-sections")
LINK_FLAGS = COMMON_LINK_FLAGS + ("-mtext-section-literals", "-mlongcalls")


def enabled(platform, mcu, board, target, *, full=False):
    return (platform == "espressif32" and (
        (mcu == "esp32c3" and board == "seeed_xiao_esp32c3"
         and target == "Xiao_C3_repeater_observer_mqtt")
        or (mcu == "esp32s3" and board == "t3_s3_v1_x"
         and re.fullmatch(r"LilyGo_T3S3_(?:repeater(?:_bridge_espnow|_observer_mqtt)?|"
                          r"room_server(?:_observer_mqtt)?|kiss_modem|terminal_chat|"
                          r"companion_radio_(?:usb|ble|full)(?:_ps)?)", target) is not None)
        or (mcu == "esp32s3" and board == "t3_s3_v1_x" and full
            and re.fullmatch(r"LilyGo_T3S3_sx(?:1262|1276)_(?:repeater|room_server)_observer_mqtt",
                             target) is not None)
        or (mcu == "esp32s3" and board == "ebyte_eora-s3"
            and target in ("Ebyte_EoRa-S3_repeater_observer_mqtt",
                           "Ebyte_EoRa-S3_room_server_observer_mqtt"))
        or (mcu == "esp32s3" and (
            (board == "esp32-s3-devkitc-1" and target in (
                "Heltec_Wireless_Tracker_repeater_observer_mqtt", "Heltec_WSL3_repeater_observer_mqtt"))
            or (board == "heltec_tracker_v2" and target == "heltec_tracker_v2_repeater_observer_mqtt")
            or (board == "esp32-s3-zero" and target in (
                "Waveshare_S3_LR1121_companion_radio_web", "Waveshare_S3_LR1121_companion_observer_web"))
            or (board == "esp32-s3-zero" and full
                and target in ("Waveshare_S3_LR1121_repeater", "Waveshare_S3_LR1121_repeater_observer_mqtt",
                               "Waveshare_S3_LR1121_room_server", "Waveshare_S3_LR1121_room_server_observer_mqtt"))))
        or (mcu == "esp32c6" and board == "esp32-c6-devkitm-1" and full
            and target in ("LilyGo_Tlora_C6_repeater_", "LilyGo_Tlora_C6_room_server_", "Xiao_C6_repeater_", "Meshimi_repeater_", "M5Stack_Unit_C6L_repeater"))
        or (mcu == "esp32" and board == "ttgo-lora32-v1" and full
            and target in ("LilyGo_TLora_V2_1_1_6_repeater_observer_mqtt_",
                           "LilyGo_TLora_V2_1_1_6_room_server_observer_mqtt",
                           "LilyGo_TLora_V2_1_1_6_room_server_observer_mqtt_"))
        or (mcu == "esp32" and board == "ttgo-t-beam"
            and target in ("Tbeam_repeater_observer_mqtt", "Tbeam_room_server_observer_mqtt"))
        or (mcu == "esp32" and target in ("Meshadventurer_companion_radio_ble",
                                           "Meshadventurer_m33s_companion_radio_ble"))))


def install(build_env):
    mcu = str(build_env.BoardConfig().get("build.mcu", "")).lower()
    full = os.environ.get("MESHCORE_ESP32_FULL_BUILD") == "1"
    target = str(build_env.get("PIOENV", ""))
    if not enabled(build_env.PioPlatform().name,
                   mcu,
                   str(build_env.get("BOARD", "")), target, full=full):
        return False
    # PlatformIO already supplies plugin-aware gcc-ar/gcc-ranlib. BUILD_FLAGS
    # reaches compilation, but LTO's final code generation needs these too.
    # Xtensa keeps each function's literals nearby for L32R and retains the
    # SDK's cross-file call policy. RISC-V needs neither Xtensa flag.
    flags = list(COMMON_LINK_FLAGS if mcu in ("esp32c3", "esp32c6") else LINK_FLAGS)
    # EoRa's exact-identity Full repeater uses its Observer compile base.
    if full and target in ("LilyGo_T3S3_repeater_observer_mqtt", "Ebyte_EoRa-S3_repeater_observer_mqtt"):
        flags.append("-mno-target-align")
    if mcu == "esp32c3":
        # The C3 core archive precedes the SDK startup code that references app_main.
        flags.extend(("-Wl,-u,app_main", "-fno-inline-functions-called-once", "--param=max-crossjump-edges=1000"))
    if mcu == "esp32":
        # The T-LoRa V2.1 has no PSRAM. The T-Beam workaround would also
        # select the larger PSRAM multilib for both T-LoRa Observer images.
        if build_env.get("BOARD") != "ttgo-lora32-v1":
            flags.append("-mfix-esp32-psram-cache-issue")
        flags.extend(("-fno-tree-loop-im", "-fno-partial-inlining", "-mno-target-align"))
        if build_env.get("BOARD") == "ttgo-t-beam":
            flags[flags.index("-flto-partition=one")] = "-flto-partition=1to1"
            # Match both observer recipes at the final LTO pass.
            flags.extend(("--param=max-crossjump-edges=1000", "-fno-inline-functions-called-once"))
    build_env.AppendUnique(LINKFLAGS=flags)
    return True


if "Import" in globals():
    Import("env")
    install(env)
