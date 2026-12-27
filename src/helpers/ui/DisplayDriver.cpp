#include "DisplayDriver.h"
#include "DisplayNightMode.h"
#include <Arduino.h>

#if MESH_NRF52_DISPLAY_FONT
namespace {
// Web flasher ABI v1. The flasher inserts sorted 11-byte records immediately
// before mOTALay1 (or at EOF on plain DFU) and updates these fields. Relative
// offsets keep the data independent of the SoftDevice's application base.
struct FontDescriptor {
  char magic[16];
  uint32_t distance, count;
};
const FontDescriptor descriptor = {"MCDISPLAYFONT01", 0, 0};
const volatile FontDescriptor& fontInfo = descriptor;
constexpr unsigned recordBytes = 11;

uint16_t fontCode(const uint8_t*& p) {
  const unsigned lead = *p++;
  if (lead < 0x80) return lead;
  if (lead < 0xC2 || lead > 0xF4) return '?';
  const unsigned tail = lead < 0xE0 ? 1 : lead < 0xF0 ? 2 : 3;
  unsigned value = lead & (0x3F >> tail);
  for (unsigned i = 0; i < tail; ++i) {
    if ((*p & 0xC0) != 0x80) return '?';
    value = (value << 6) | (*p++ & 63);
  }
  if (tail == 3 || (tail == 2 && value < 0x800) ||
      (value >= 0xD800 && value <= 0xDFFF)) return '?';
  return value;
}
}  // namespace

bool DisplayDriver::hasDisplayFont() {
  const uint32_t count = fontInfo.count;
  if (count < 95 || count > 4096) return false;
  const uintptr_t start = reinterpret_cast<uintptr_t>(&descriptor);
  const uint32_t distance = fontInfo.distance;
  return distance >= sizeof(descriptor) && distance < 0xED000 &&
         start + distance + count * recordBytes <= 0xED000;
}

uint16_t DisplayDriver::fontText(const char* str, bool draw) {
  const auto* table = reinterpret_cast<const uint8_t*>(
      reinterpret_cast<uintptr_t>(&descriptor) + fontInfo.distance);
  const auto* p = reinterpret_cast<const uint8_t*>(str);
  const int scale = _font_scale;
  int advance = 0;
  while (p && *p) {
    const unsigned code = fontCode(p);
    if (code == '\n' || code == '\r') {
      if (!draw) break;
      _font_x = advance = 0;
      if (code == '\n') _font_y += 8 * scale;
      continue;
    }
    // Every installed table starts with all 95 printable ASCII characters.
    const uint8_t* glyph = table + ('?' - 32) * recordBytes;
    if (code >= 32 && code <= 126) {
      glyph = table + (code - 32) * recordBytes;
    } else {
      unsigned lo = 95, hi = fontInfo.count;
      while (lo < hi) {
        const unsigned mid = (lo + hi) / 2;
        const uint8_t* entry = table + mid * recordBytes;
        const unsigned key = entry[0] | (entry[1] << 8);
        if (key == code) { glyph = entry; break; }
        if (key < code) lo = mid + 1;
        else hi = mid;
      }
    }
    if (draw) {
      for (int y = 0; y < 8; ++y) {
        const uint8_t row = glyph[3 + y];
        for (int x = 0; x < 8; ++x)
          if (row & (0x80 >> x))
            fillRect(_font_x + advance + x * scale, _font_y + y * scale, scale, scale);
      }
    }
    advance += glyph[2] * scale;
  }
  if (draw) _font_x += advance;
  return advance;
}
#endif

bool DisplayDriver::servicePower(bool usb_power, bool app_connected, bool pairing) {
  const auto& prefs = mesh::ui::displayPowerPrefs();
  const uint32_t now = millis();
#if MESH_EINK_BACKLIGHT_CONTROLS
  const auto mode = (usb_power ? prefs.usb : prefs.battery).mode;
  const bool timeout = _power_policy.timeoutDue(now) && _notification_power < 0
      && !pairing && mode != mesh::ui::DisplayMode::Off;
#endif
  _power_policy.update(prefs, usb_power, app_connected, pairing, now);
  const bool desired = _notification_power < 0 ? _power_policy.on() : _notification_power != 0;
  bool changed = isOn() != desired;
  if (changed) {
    if (desired) turnOn();
#if MESH_EINK_BACKLIGHT_CONTROLS
    else if (timeout) turnOffAtTimeout();
#endif
    else turnOff();
  }
#if MESH_EINK_BACKLIGHT_CONTROLS
  else if (image_retained && mode == mesh::ui::DisplayMode::Off) turnOff();
#endif
#ifdef MESHCORE_HAS_COLOR_DISPLAY
  const bool night = mesh::ui::displayNightActive();
  if (_night_seen != night) { _night_seen = night; changed = true; }
#endif
  return changed;
}

bool DisplayDriver::wake(mesh::ui::DisplayWake reason) {
  if (_notification_power >= 0) return false;
  if (!_power_policy.wake(reason, millis())) return false;
  if (_power_policy.on() && !isOn()) turnOn();
  return true;
}

void DisplayDriver::dismiss() {
  _power_policy.dismiss();
  bool visible = isOn();
#if MESH_EINK_BACKLIGHT_CONTROLS
  visible |= image_retained;
#endif
  if (!_power_policy.on() && visible) turnOff();
}

#if defined(ESP32_PLATFORM) && defined(MESHCORE_HAS_REAL_DISPLAY)

#include "QrCodeVersion.h"
#include <qrcode.h>

bool DisplayDriver::drawQrCode(const char* text, int x, int y, int size) {
  return drawQrCodeWithBorder(text, x, y, size, -1);
}

bool DisplayDriver::drawQrCodeWithBorder(const char* text, int x, int y,
                                        int size, int border_pixels) {
  if (text == nullptr || text[0] == 0 || x < 0 || y < 0 || size <= 0
      || size > width() || size > height()
      || x > width() - size || y > height() - size
      || border_pixels < -1 || border_pixels > (size - 1) / 2) {
    return false;
  }

  static constexpr uint8_t max_version = 9;
  const uint8_t version = mesh::ui::lowEccQrVersion(text);
  if (version == 0 || version > max_version) return false;
  static constexpr int max_modules = mesh::ui::qrModuleCount(max_version);
  uint8_t modules[(max_modules * max_modules + 7) / 8];
  QRCode qr = {};
  if (qrcode_initText(&qr, modules, version, ECC_LOW, text) != 0) return false;

  static constexpr int quiet_zone = 4;
  const int module_size = border_pixels < 0
      ? size / (qr.size + quiet_zone * 2)
      : (size - border_pixels * 2) / qr.size;
  if (module_size <= 0) return false;
  const int border = border_pixels < 0
      ? quiet_zone * module_size : border_pixels;
  const int used_size = module_size * qr.size + border * 2;
  const int left = x + (size - used_size) / 2;
  const int top = y + (size - used_size) / 2;
  const int matrix_left = left + border;
  const int matrix_top = top + border;

  // Dark-theme OLED/TFT drivers use a dark window and light popup text;
  // e-paper reverses that convention. Always emit the conventional dark
  // matrix on a light background instead of relying on scanner inversion.
  const ColorVal light = isEink() ? UIColor::window_bkg : UIColor::popup_txt;
  const ColorVal dark = isEink() ? UIColor::primary_txt : UIColor::window_bkg;
  setColor(light);
  // An explicit border is exact, even if a larger QR version leaves unused
  // space in the requested square. Do not add that space to the white border.
  if (border_pixels < 0) fillRect(x, y, size, size);
  else fillRect(left, top, used_size, used_size);
  setColor(dark);
  for (uint8_t row = 0; row < qr.size; ++row) {
    for (uint8_t column = 0; column < qr.size; ++column) {
      if (qrcode_getModule(&qr, column, row)) {
        fillRect(matrix_left + column * module_size,
                 matrix_top + row * module_size,
                 module_size, module_size);
      }
    }
  }
  return true;
}

#endif
