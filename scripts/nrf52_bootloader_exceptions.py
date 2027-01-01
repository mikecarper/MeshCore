"""Define and render exact nRF52 bootloader release exceptions."""

from __future__ import annotations

import re

from nrf52_embedded_bootloader import STABLE_X1_CATALOGS, STABLE_2_4_22, STABLE_2_4_26


CASCADE_11803 = "v1.18.0.3-halo-keymind-cascade-dev"
CASCADE_11901 = "v1.19.0.1-halo-keymind-cascade-dev"
CASCADE_11902 = "v1.19.0.2-halo-keymind-cascade-dev"
CASCADE_11903 = "v1.19.0.3-halo-keymind-cascade-dev"

# Ordinary firmware must contain the same pins used by the release packager.
INSTALLER_RELEASES = {CASCADE_11902: STABLE_2_4_22, CASCADE_11903: STABLE_2_4_26}

_RAK4631_FULL_STANDALONE = {"RAK_4631_repeater_unified_lora_ota",
                           "RAK_4631_repeater_lora_ota_no_external_sensors"}

_STANDALONE_FULL_TARGETS = {
    CASCADE_11803: {"RAK_4631_repeater_unified_lora_ota"},
    CASCADE_11901: _RAK4631_FULL_STANDALONE,
    CASCADE_11902: _RAK4631_FULL_STANDALONE,
    CASCADE_11903: _RAK4631_FULL_STANDALONE,
}


def embedded_sensor_profiles(firmware_version: str | None, target: str,
                             bootloader_version: str) -> tuple[str, ...]:
    if (bootloader_version in STABLE_X1_CATALOGS
            and target in _STANDALONE_FULL_TARGETS.get(firmware_version, ())):
        return ("reduced",)
    return ("full", "reduced")


DISPLAY_NAMES = {
    "GAT562_Mesh_Watch13": "GAT562 Mesh Watch13",
    "Meshtiny": "MeshTiny",
    "heltec_rc52": "Heltec RadioCore RC52",
    "heltec_rc52_without_display": "Heltec RadioCore RC52 without display",
    "heltec_meshpocket_v2": "Heltec MeshPocket V2",
    "Heltec_mesh_solar": "Heltec Mesh Solar",
    "Heltec_tower_v2": "Heltec MeshTower V2",
    "LilyGo_T-Echo_Card": "LilyGo T-Echo Card",
    "LilyGo_T_Impulse_Plus": "LilyGo T-Impulse Plus",
    "MeshTracker_X1": "MeshTracker X1",
    "Nano_G2_Ultra": "Nano G2 Ultra",
    "RAK_4631": "RAK4631",
    "ThinkNode_M4": "ThinkNode M4",
    "ThinkNode_M8": "ThinkNode M8",
    "muzi_base": "Muzi Base Uno and Duo",
    "muzi_base_uno": "Muzi Base Uno",
    "muzi_base_duo": "Muzi Base Duo",
    "wio_wm1110": "Wio WM1110 Dev Kit",
}


def render_bootloader_exceptions(variants: dict | None) -> str:
    """Describe manifest exclusions without inventing unsupported board aliases."""
    if variants is None:
        return ""
    if not isinstance(variants, dict) or not isinstance(variants.get("exclusions"), list):
        raise ValueError("invalid nRF52 bootloader exception inventory")
    version = variants.get("release")
    if not isinstance(version, str) or not re.fullmatch(r"[0-9]+(?:\.[0-9]+)+", version):
        raise ValueError("invalid nRF52 bootloader release version")

    entries = {}
    targets = set()
    for item in variants["exclusions"]:
        if not isinstance(item, dict):
            raise ValueError("invalid nRF52 bootloader exception")
        hardware, target = item.get("source_hardware"), item.get("target")
        status, reason = item.get("status"), item.get("reason")
        if (not isinstance(hardware, str) or not re.fullmatch(r"[A-Za-z0-9_.-]+", hardware)
                or not isinstance(target, str) or not re.fullmatch(r"[A-Za-z0-9_.-]+", target)
                or not isinstance(status, str)
                or status not in ("source-pending", "source-blocked", "retired", "standalone-only", "swd-only")
                or (status == "standalone-only" and item.get("sensor_profile") != "full")
                or not isinstance(reason, str) or not reason.strip() or not reason.isascii()
                or any(char in reason for char in "\r\n") or target in targets):
            raise ValueError("invalid nRF52 bootloader exception")
        targets.add(target)
        entry = entries.setdefault(hardware, {"status": status, "reason": reason, "targets": []})
        if entry["status"] != status or entry["reason"] != reason:
            raise ValueError("inconsistent nRF52 bootloader exception for board")
        entry["targets"].append(target)

    if not entries:
        return ""
    lines = [
        "# nRF52 bootloader exceptions", "",
        f"Boards listed under pending qualification have no verified bundled or standalone "
        f"OTAFIX {version} bootloader in this release. Their application-only firmware "
        "preserves the installed bootloader; check that the application and installed "
        "bootloader are compatible. Do not use a bootloader intended for a different board. "
        "Retired profiles are listed separately and do not imply that all profiles for that "
        "board are unavailable.", "",
    ]
    for title, statuses in (
        ("Standalone bootloader", {"standalone-only"}),
        ("Separate SWD installer", {"swd-only"}),
        ("Pending qualification", {"source-pending", "source-blocked"}),
        ("Retired profile", {"retired"}),
    ):
        matches = [(hardware, entry) for hardware, entry in sorted(entries.items())
                   if entry["status"] in statuses]
        if not matches:
            continue
        lines.extend(["## " + title, ""])
        for hardware, entry in matches:
            name = DISPLAY_NAMES.get(hardware, hardware.replace("_", " "))
            targets_text = ", ".join(f"`{target}`" for target in sorted(entry["targets"]))
            affected = "Affected Full sensor targets" if entry["status"] == "standalone-only" else "Affected targets"
            lines.extend([f"- **{name}:** {entry['reason']}", f"  {affected}: {targets_text}."])
        lines.append("")
    lines.extend([
        "[OTAFIX board coverage and qualification details]"
        "(https://github.com/mikecarper/Adafruit_nRF52_Bootloader_OTAFIX/blob/"
        "feature/ota-delta-apply/docs/meshcore-hardware-coverage.md)", "",
    ])
    return "\n".join(lines)
