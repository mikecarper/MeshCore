#include "SH1106Display.h"
#include <Adafruit_GrayOLED.h>
#include "Adafruit_SH110X.h"

#if defined(ESP32_PLATFORM)
// One fixed monochrome framebuffer and one BusIO adapter survive begin(),
// including retries. Count the linked global display again conservatively,
// plus metadata for both heap allocations. Shared Wire belongs to the core.
static_assert(SH1106Display::FRAMEBUFFER_BYTES == 1024,
              "Update the SH1106 OLED framebuffer budget");
static_assert(sizeof(SH1106Display) + SH1106Display::FRAMEBUFFER_BYTES
                  + sizeof(Adafruit_I2CDevice) + 64 <= 2048,
              "Update the SH1106 OLED runtime budget");
#endif

bool SH1106Display::i2c_probe(TwoWire &wire, uint8_t addr)
{
  wire.beginTransmission(addr);
  uint8_t error = wire.endTransmission();
  return (error == 0);
}

// Color scheme
__attribute__((weak)) ColorVal UIColor::window_bkg = SH110X_BLACK;
__attribute__((weak)) ColorVal UIColor::title_bkg = SH110X_BLACK;
__attribute__((weak)) ColorVal UIColor::title_txt = SH110X_WHITE;
__attribute__((weak)) ColorVal UIColor::primary_txt = SH110X_WHITE;
__attribute__((weak)) ColorVal UIColor::secondary_txt = SH110X_WHITE;
__attribute__((weak)) ColorVal UIColor::warning_txt = SH110X_WHITE;
__attribute__((weak)) ColorVal UIColor::popup_bkg = SH110X_BLACK;
__attribute__((weak)) ColorVal UIColor::popup_txt = SH110X_WHITE;
__attribute__((weak)) ColorVal UIColor::corp_blue = SH110X_WHITE;

bool SH1106Display::begin()
{
  // Wire must already be initialised by board.begin() before this is called.
  // Boards with non-standard SH1106 addresses should define DISPLAY_ADDRESS
  // in their variant/platformio configuration. The SA0 strap selects 0x3C or
  // 0x3D and differs between revisions of the same board. Variants may name a
  // preferred alternate explicitly; otherwise try the other address in the
  // pair. Always run the Adafruit init so its buffer and device objects exist,
  // even when no panel answers the probe.
  _initialized = false;
  uint8_t addr = 0;
  if (i2c_probe(Wire, DISPLAY_ADDRESS)) {
    addr = DISPLAY_ADDRESS;
  }
#ifdef DISPLAY_ADDRESS_ALT
  if (addr == 0 && DISPLAY_ADDRESS_ALT != DISPLAY_ADDRESS &&
      i2c_probe(Wire, DISPLAY_ADDRESS_ALT)) {
    addr = DISPLAY_ADDRESS_ALT;
  }
#endif
  if (addr == 0 && i2c_probe(Wire, DISPLAY_ADDRESS ^ 1)) {
    addr = DISPLAY_ADDRESS ^ 1;
  }
  bool ok = display.begin(addr ? addr : DISPLAY_ADDRESS, true);
  _initialized = addr != 0 && ok;
  return _initialized;
}

void SH1106Display::turnOn()
{
  if (!_initialized) return;
  display.oled_command(SH110X_DISPLAYON);
  _isOn = true;
}

void SH1106Display::turnOff()
{
  if (!_initialized) {
    _isOn = false;
    return;
  }
  display.oled_command(SH110X_DISPLAYOFF);
  _isOn = false;
}

void SH1106Display::clear()
{
  display.clearDisplay();
  display.display();
}

void SH1106Display::startFrame(ColorVal bkg)
{
  display.clearDisplay(); // TODO: apply 'bkg'
  _color = SH110X_WHITE;
  display.setTextColor(_color);
  fontScale(1);
  display.setTextSize(1);
  display.cp437(true); // Use full 256 char 'Code Page 437' font
}

void SH1106Display::setTextSize(int sz)
{
  fontScale(sz);
  display.setTextSize(sz);
}

void SH1106Display::setColor(ColorVal c)
{
  _color = c;
  display.setTextColor(_color);
}

void SH1106Display::setCursor(int x, int y)
{
  fontCursor(x, y);
  display.setCursor(x, y);
}

void SH1106Display::print(const char *str)
{
  if (printDisplayFont(str)) return;
  display.print(str);
}

void SH1106Display::fillRect(int x, int y, int w, int h)
{
  display.fillRect(x, y, w, h, _color);
}

void SH1106Display::drawRect(int x, int y, int w, int h)
{
  display.drawRect(x, y, w, h, _color);
}

void SH1106Display::drawXbm(int x, int y, const uint8_t *bits, int w, int h)
{
  display.drawBitmap(x, y, bits, w, h, _color);
}

uint16_t SH1106Display::getTextWidth(const char *str)
{
  if (hasDisplayFont()) return fontText(str, false);
  int16_t x1, y1;
  uint16_t w, h;
  display.getTextBounds(str, 0, 0, &x1, &y1, &w, &h);
  return w;
}

void SH1106Display::endFrame()
{
  display.display();
}
