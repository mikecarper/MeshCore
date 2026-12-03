"""Link qualified universal radio images with the compiler's LTO plugin."""
import os
import re

LINK_FLAGS = ("-flto", "-flto-partition=one", "-ffunction-sections", "-fdata-sections",
              "-mtext-section-literals", "-mlongcalls")


def enabled(platform, mcu, board, target, *, full=False):
    return (platform == "espressif32" and (
        (mcu == "esp32s3" and board == "t3_s3_v1_x"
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
            or (board == "heltec_tracker_v2" and target == "heltec_tracker_v2_repeater_observer_mqtt")))
        or (mcu == "esp32" and board == "ttgo-t-beam"
            and target in ("Tbeam_repeater_observer_mqtt", "Tbeam_room_server_observer_mqtt"))
        or (mcu == "esp32" and target in ("Meshadventurer_companion_radio_ble",
                                           "Meshadventurer_m33s_companion_radio_ble"))))


def install(build_env):
    if not enabled(build_env.PioPlatform().name,
                   str(build_env.BoardConfig().get("build.mcu", "")).lower(),
                   str(build_env.get("BOARD", "")), str(build_env.get("PIOENV", "")),
                   full=os.environ.get("MESHCORE_ESP32_FULL_BUILD") == "1"):
        return False
    # PlatformIO already supplies plugin-aware gcc-ar/gcc-ranlib. BUILD_FLAGS
    # reaches compilation, but LTO's final code generation needs these too.
    # Keep each function's literals nearby so a large LTO partition cannot
    # exceed L32R's range; longcalls retains the SDK's cross-file call policy.
    flags = list(LINK_FLAGS)
    if str(build_env.BoardConfig().get("build.mcu", "")).lower() == "esp32":
        # The T-Beam's PSRAM cache workaround must also affect LTO codegen.
        flags.extend(("-mfix-esp32-psram-cache-issue", "-fno-tree-loop-im", "-fno-partial-inlining",
                      "-mno-target-align"))
    build_env.AppendUnique(LINKFLAGS=flags)
    return True


if "Import" in globals():
    Import("env")
    install(env)
