#pragma once

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/devicetree.h>

#if DT_HAS_COMPAT_STATUS_OKAY(rakwireless_rak3401)
#define MODEL "RAK3401"
#define ADV_NAME "MC-Z-Rak"
#elif DT_HAS_COMPAT_STATUS_OKAY(heltec_t096)
#define MODEL "T096"
#define ADV_NAME "MC-Z-T096"
#elif DT_HAS_COMPAT_STATUS_OKAY(mtools_gat562_30s)
#define MODEL "GAT562"
#define ADV_NAME "MC-Z-GAT"
#elif DT_HAS_COMPAT_STATUS_OKAY(heltec_tower_v2)
#define MODEL "Tower"
#define ADV_NAME "MC-Z-TWR"
#else
#error Unsupported bench board
#endif

extern char bench_status[32];
int bench_start(const struct bt_data *ad, size_t ad_len, const struct bt_data *sd, size_t sd_len);
