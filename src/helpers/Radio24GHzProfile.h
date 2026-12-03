#pragma once

#include <atomic>

namespace mesh { namespace radio24 {

#ifndef MESH_24GHZ_HAS_SCREEN
#if defined(DISPLAY_CLASS)
// A few profiles compile a placeholder display for the UI without fitting one.
#define MESH_24GHZ_NULL_DISPLAY_NullDisplayDriver 1
#define MESH_24GHZ_DISPLAY_KIND_(type) MESH_24GHZ_NULL_DISPLAY_##type
#define MESH_24GHZ_DISPLAY_KIND(type) MESH_24GHZ_DISPLAY_KIND_(type)
#if MESH_24GHZ_DISPLAY_KIND(DISPLAY_CLASS)
#define MESH_24GHZ_HAS_SCREEN 0
#else
#define MESH_24GHZ_HAS_SCREEN 1
#endif
#elif defined(CARDPUTER_ADV_UI) && CARDPUTER_ADV_UI
#define MESH_24GHZ_HAS_SCREEN 1
#else
#define MESH_24GHZ_HAS_SCREEN 0
#endif
#endif

// Off retains the BLE power limit for a fitted or unprobed panel.
enum class Screen { None, Present, HeltecV4Oled, Off };

inline std::atomic<Screen>& screen() {
  static std::atomic<Screen> selected{
      MESH_24GHZ_HAS_SCREEN ? Screen::Present : Screen::None};
  return selected;
}

inline bool screenPresent() {
  const auto selected = screen().load();
  return selected == Screen::Present || selected == Screen::HeltecV4Oled;
}

inline bool screenMayBeFitted() {
  return screen().load() != Screen::None;
}

inline bool wifiReducesLoRaSensitivity() {
#if defined(HELTEC_LORA_V4)
  return screen().load() == Screen::HeltecV4Oled;
#else
  return false;
#endif
}

}} // namespace mesh::radio24
