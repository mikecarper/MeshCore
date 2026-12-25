#pragma once

/* Keep the board in the Nordic init command even for boards with shared
 * USB IDs. OTAFIX independently pins this board's complete receiver. */
#if defined(CONFIG_BOARD_MESH_RAK3401)
#define SECURE_DFU_HW_VERSION 0x5A340110u
#define ZDFU_NAME "MC-R-rak3401"
#elif defined(CONFIG_BOARD_MESH_T096)
#define SECURE_DFU_HW_VERSION 0x5A009610u
#define ZDFU_NAME "MC-R-t096"
#elif defined(CONFIG_BOARD_MESH_GAT562_30S)
#define SECURE_DFU_HW_VERSION 0x5A056210u
#define ZDFU_NAME "MC-R-gat562_30s"
#elif defined(CONFIG_BOARD_MESH_TOWER_V2)
#define SECURE_DFU_HW_VERSION 0x5A000210u
#define ZDFU_NAME "MC-R-tower_v2"
#else
#error "Unsupported GP37 recovery board"
#endif
