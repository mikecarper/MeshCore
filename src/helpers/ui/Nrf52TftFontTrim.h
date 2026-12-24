#pragma once

// All ST7735Display variants use the same GLCD-only renderer.
// Load the selected library setup first so its driver, bus and pin settings
// remain unchanged, then prevent TFT_eSPI from loading those settings again.
#if defined(MESH_TFT_GLCD_ONLY) && MESH_TFT_GLCD_ONLY
#include <User_Setup_Select.h>
#ifndef USER_SETUP_LOADED
#define USER_SETUP_LOADED
#endif

// ST7735Display uses the normal GLCD font and integer scaling. Keep GFXFF's
// no-argument setFreeFont() API; the numbered and smooth fonts are never used.
#undef LOAD_FONT2
#undef LOAD_FONT4
#undef LOAD_FONT6
#undef LOAD_FONT7
#undef LOAD_FONT8
#undef LOAD_FONT8N
#undef SMOOTH_FONT
#endif
