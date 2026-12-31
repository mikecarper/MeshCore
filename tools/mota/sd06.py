"""SD06 application identities, separate from ordinary firmware and lab targets."""

# OTAFIX board -> (application target, EndF hardware, number of S140 pages).
BOARDS = {
    "gat562": (0x5A056220, "GAT562_30S_Mesh_Kit", 37),
    "heltec_mesh_pocket": (0x5A100120, "Mesh_pocket", 37),
    "heltec_mesh_tower_v2_sdcard": (0x5A000220, "Heltec_tower_v2", 37),
    "heltec_t096": (0x5A009620, "Heltec_t096", 37),
    "heltec_t1": (0x5A000120, "Heltec_t1", 37),
    "heltec_t114": (0x5A011420, "Heltec_t114", 37),
    "keepteen_lt1": (0x5A100220, "KeepteenLT1", 37),
    "lilygo_techo": (0x5A100320, "LilyGo_T-Echo", 37),
    "lilygo_techo_lite": (0x5A100420, "LilyGo_T-Echo-Lite", 37),
    "meshtracker_x1": (0x5A100520, "MeshTracker_X1", 38),
    "minewsemi_mx25le01": (0x5A100620, "Minewsemi_me25ls01", 38),
    "pca10056": (0x5A100720, "PCA10056", 37),
    "promicro_nrf52840": (0x5A100820, "ProMicro", 37),
    "sensecap_solar_p1": (0x5A100920, "SenseCap_Solar", 38),
    "t1000_e": (0x5A100020, "t1000e", 38),
    "thinknode_m1": (0x5A101120, "ThinkNode_M1", 37),
    "thinknode_m3": (0x5A101320, "ThinkNode_M3", 37),
    "thinknode_m6": (0x5A101620, "ThinkNode_M6", 37),
    "wio_tracker_l1": (0x5A101720, "WioTrackerL1", 38),
    "wiscore_rak3401_auto": (0x5A340120, "RAK_3401", 37),
    "wiscore_rak4631_auto": (0x5A463120, "RAK4631", 37),
    "wismesh_tag": (0x5A101820, "RAK_WisMesh_Tag", 37),
    "xiao_nrf52840_ble": (0x5A101920, "Xiao_nrf52", 38),
}
TARGETS = {(target, name): pages for target, name, pages in BOARDS.values()}
# Variants share an OTAFIX loader, but their radio wiring, display or power
# limits differ. Keep the hardware identity in EndF and the running app.
VARIANTS = {
    "GAT562_Mesh_EVB_Pro": "gat562",
    "GAT562_Mesh_Tracker_Pro": "gat562",
    "ProMicro_m33s": "promicro_nrf52840",
    "ProMicro_400m33s": "promicro_nrf52840",
    "R1Neo": "wiscore_rak4631_auto",
    "Heltec_t114_without_display": "heltec_t114",
}


def receiver_pages(target, hardware):
    if hardware in VARIANTS:
        expected, _, pages = BOARDS[VARIANTS[hardware]]
        return pages if expected == target else None
    return TARGETS.get((target, hardware))


REMOVAL = b"MCRFRM01"


def app_limit(pages):
    return 0xED000 - (pages - 12) * 4096 - (pages + 1) * 4096
