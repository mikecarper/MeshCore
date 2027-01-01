"""Release selection shared by the local builder and firmware catalogs."""

import re

from consolidated_profiles import omit_redundant_records
from package_cascade_release import is_sd06_test_target, omit_retired_onboard_qspi_records
from station_g3_profiles import omit_redundant_slot_records
from t114_profiles import omit_legacy_display_records


V4_TXSYNC_LAB = "heltec_v4_repeater_espnow_txsync_lab"


def select_ordinary_full_records(records: list[dict]) -> list[dict]:
    """Keep one ESP32 Full OTA identity per board/role in the public matrix.

    Explicit alternate images and old partition identities still belong in
    their separately built migration packages or direct --full-exact builds.
    This also removes stale sibling artifacts when a matrix build is resumed.
    nRF52 Full/reduced sensor OTA records pass through independently, even
    when their logical target ID and storage layout are the same. MeshTower
    SD and onboard-QSPI primaries replace retired internal-only or lean
    artifacts on resume; those files must never be relabeled with a primary's
    different OTA ID.
    """
    # Resumed directories can contain portable or transport-specific images
    # from older release policies. They are recovery inputs, not ordinary
    # ESP32 choices. Full qualification failures must fail the release rather
    # than silently substitute one of those smaller images. KISS is a distinct
    # host-modem role and the ordinary release command skips it separately.
    def ordinary_record(record: dict) -> bool:
        manifest = record["manifest"]
        if is_sd06_test_target(manifest["target"]):
            return False
        if manifest["target"].lower() == "rak_4631_repeater_rak15002_sd_seeder_only":
            # An exact opt-in, source-only hardware trial is not a qualified
            # self-updating nRF52 release, including when resuming old output.
            return False
        if manifest["platform"] != "ESP32_PLATFORM":
            return True
        target = manifest["target"].lower()
        if "kiss" in target:
            return True
        if ("_lora_ota_no_external_sensors" in target
                or "terminal_chat" in target
                or "partition_migrator" in target
                or "partition_expander" in target
                or "partition_legacy_seed" in target
                or target.endswith(("_legacy_partition_test", "_sim"))
                or target.startswith(("profile_switch_", "profile_fixed_"))
                or target in ("profile_four_tx_v4_rx", V4_TXSYNC_LAB)):
            return False
        if (("companion" in target or "comp_radio" in target)
                and "companion_radio_full" not in target):
            return False
        if (re.search(r"companion_radio_.*_ps(?:_|$)", target)
                or ("companion_radio_" in target and target.endswith("_femoff"))
                or target.startswith(("station_g2_logging_", "station_g3_esp32_logging_"))):
            return False
        return manifest["build_profile"] == "full"

    records = omit_redundant_slot_records(
        [record for record in records if ordinary_record(record)])
    records = omit_legacy_display_records(records)
    records = omit_redundant_records(records)
    records = omit_retired_onboard_qspi_records(records)

    tower_primary = "heltec_tower_v2_sdcard_repeater_lora_ota_no_external_sensors"
    tower_legacy = {
        "heltec_tower_v2_repeater",
        "heltec_tower_v2_repeater_lora_ota_no_external_sensors",
    }
    targets = {record["manifest"]["target"].lower() for record in records}
    if targets & tower_legacy and tower_primary not in targets:
        raise ValueError("MeshTower V2 release requires the SD primary; old internal-only "
                         "artifacts cannot substitute for its distinct OTA identity")

    mke_primary = "mke_s3_repeater"
    mke_legacy = {mke_primary + "_bridge_rs232", mke_primary + "_bridge_espnow"}
    mke_bridges = {"bridge.rs232", "bridge.espnow"}

    def qualified_full(manifest: dict) -> bool:
        return (manifest["platform"] == "ESP32_PLATFORM"
                and manifest["build_profile"] == "full"
                and manifest.get("verified") is True)

    def proven_espnow(manifest: dict) -> bool:
        return (qualified_full(manifest)
                and "bridge.espnow" in (manifest.get("capabilities") or [])
                and any(check.get("capability") == "bridge.espnow"
                        and check.get("present") is True
                        for check in manifest.get("verification") or []))

    def proven_rs232(manifest: dict) -> bool:
        return (qualified_full(manifest)
                and "bridge.rs232" in (manifest.get("capabilities") or [])
                and any(check.get("capability") == "bridge.rs232"
                        and check.get("present") is True
                        for check in manifest.get("verification") or []))

    def role_base(target: str) -> str:
        base = target.rstrip("_").lower()
        if base.endswith("_observer_mqtt"):
            base = base[:-len("_observer_mqtt")]
        return base

    # These normal repeaters already supply a UART. Full MQTT source
    # substitution must never remove it while retiring the dedicated image.
    # TLora cannot fit all three transports; its normal and observer Full
    # images remain separate, and only its normal image requires UART.
    uart_full_targets = {"heltec_v3_repeater", "heltec_wsl3_repeater",
                         "rak_3112_repeater", "lilygo_tlora_v2_1_1_6_repeater"}
    tlora_uart_target = "lilygo_tlora_v2_1_1_6_repeater"

    def requires_uart_full(target: str) -> bool:
        base = role_base(target)
        return (base in uart_full_targets
                and (base != tlora_uart_target or target.rstrip("_").lower() == base))

    combined_rs232 = {role_base(record["manifest"]["target"]) for record in records
                      if proven_rs232(record["manifest"])} & uart_full_targets

    # A resumed build directory can still contain old normal or dedicated
    # bridge images. The canonical Full image must prove both runtime bridges
    # even when no stale legacy image happens to remain beside it.
    mke_full = [record["manifest"] for record in records
                if record["manifest"]["target"].lower() == mke_primary
                and record["manifest"]["build_profile"] == "full"]
    if mke_full or targets & mke_legacy:
        if not mke_full or any(
            not qualified_full(manifest)
            or not mke_bridges <= set(manifest.get("capabilities") or [])
            or not mke_bridges <= {
                check["capability"] for check in manifest.get("verification") or []
                if check.get("present") is True
            }
            for manifest in mke_full
        ):
            raise ValueError("MKE S3 release requires a qualified combined repeater "
                             "with verified RS232 and ESP-NOW bridges; old normal or "
                             "legacy bridge artifacts cannot replace that canonical image")

    # A dedicated ESP-NOW image is redundant only when the matching normal or
    # observer Full image really advertises that capability. Filename suffixes
    # alone previously suppressed V4 TFT's only ESP-NOW implementation.
    combined_espnow = set()
    for record in records:
        manifest = record["manifest"]
        if not proven_espnow(manifest):
            continue
        base = manifest["target"].rstrip("_").lower()
        if base.endswith("_observer_mqtt"):
            base = base[:-len("_observer_mqtt")]
        if base.endswith("_repeater"):
            combined_espnow.add(base)

    chosen: dict[str, tuple[int, dict]] = {}
    passthrough: list[dict] = []
    for record in records:
        manifest = record["manifest"]
        if manifest["target"].lower() in tower_legacy | mke_legacy:
            continue
        legacy_base = manifest["target"].rstrip("_").lower()
        if (manifest["platform"] == "ESP32_PLATFORM"
                and legacy_base.endswith("_repeater_bridge_espnow")
                and legacy_base[:-len("_bridge_espnow")] in combined_espnow):
            # Resume may contain portable legacy images as well as Full ones.
            # Retire them only after the matching combined driver is proven.
            continue
        if (manifest["platform"] == "ESP32_PLATFORM"
                and legacy_base.endswith("_repeater_bridge_rs232")
                and legacy_base[:-len("_bridge_rs232")] in combined_rs232):
            continue
        if manifest["platform"] != "ESP32_PLATFORM" or manifest["build_profile"] != "full":
            passthrough.append(record)
            continue
        target = manifest["target"]
        base = target.rstrip("_")
        kind = "plain"
        if base.lower().endswith("_observer_mqtt"):
            base = base[:-len("_observer_mqtt")]
            kind = "observer"
        elif base.lower().endswith("_bridge_espnow"):
            bridge_base = base[:-len("_bridge_espnow")]
            if bridge_base.lower() in combined_espnow or bridge_base.lower() in {
                "meshadventurer_sx1262_repeater", "meshadventurer_sx1268_repeater",
            }:
                base = bridge_base
            kind = "bridge"
        key = base.lower()
        if key == tlora_uart_target and kind == "observer":
            key = target.rstrip("_").lower()
        # G2's observer is the deployed Full identity. The other listed
        # observer/bridge recipes offer features that their plain images do
        # not combine, so keep the richer ordinary release choice.
        special = key in {
            "station_g2_repeater", "station_g2_room_server",
            "tbeam_sx1262_repeater", "tbeam_sx1276_repeater",
            "tbeam_sx1262_room_server", "tbeam_sx1276_room_server",
            "tbeam_repeater", "tbeam_room_server",
        }
        # Capacity exceptions may still need a dedicated bridge. Old plain
        # Meshadventurer images without the linked driver must not supersede it.
        if key in {"meshadventurer_sx1262_repeater", "meshadventurer_sx1268_repeater"}:
            special = key not in combined_espnow
        priority = {"observer": 20, "bridge": 10, "plain": 0 if special else 30}[kind]
        if key in combined_espnow and not proven_espnow(manifest):
            # A stale normal image must not displace the proven transport
            # while simultaneously suppressing its historical dedicated image.
            priority = -1
        if key in combined_rs232 and not proven_rs232(manifest):
            priority = -1
        old = chosen.get(key)
        if old is None or priority > old[0]:
            chosen[key] = (priority, record)
    selected = [item[1] for item in chosen.values()]
    for record in selected:
        manifest = record["manifest"]
        if requires_uart_full(manifest["target"]) and not proven_rs232(manifest):
            raise ValueError(manifest["target"] + ": Full release requires the verified "
                             "RS232 bridge from its normal repeater")
    for record in selected:
        if not qualified_full(record["manifest"]):
            raise ValueError(record["manifest"]["target"]
                             + ": ordinary ESP32 release requires a verified Full image")
    return passthrough + selected
