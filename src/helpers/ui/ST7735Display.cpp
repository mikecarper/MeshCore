#include "ST7735Display.h"
#include "ColorTheme.h"
#include "../UsbLogging.h"
#include "Nrf52TftFontTrim.h"
#include <TFT_eSPI.h>

#ifdef MESHCORE_TRACKER_DISPLAY_AUTODETECT
extern const char meshcore_capability_display_autodetect_tracker[] =
    "meshcore.capability.display.autodetect.tracker.v1";
#endif

// Most ST7735 recipes keep the original RGB565 canvas. RAM-constrained
// targets can retain the complete UI in RGB332 and expand only one scanline
// while sending it to the panel; the panel still receives RGB565 pixels.
#ifndef ST7735_BUFFER_COLOR_DEPTH
  #define ST7735_BUFFER_COLOR_DEPTH 16
#endif
static_assert(ST7735_BUFFER_COLOR_DEPTH == 4 || ST7735_BUFFER_COLOR_DEPTH == 8 ||
              ST7735_BUFFER_COLOR_DEPTH == 16, "ST7735_BUFFER_COLOR_DEPTH must be 4, 8 or 16");
#if ST7735_BUFFER_COLOR_DEPTH == 4
// The SD06 repeater uses fewer than 16 colors per frame. Retain the exact
// RGB565 values, including custom themes, until the next full redraw.
static uint16_t frameColors[16];
static uint8_t frameColorCount = 1;  // Index zero always clears to black.
static uint8_t colorIndex(uint16_t color) {
  for (uint8_t i = 0; i < frameColorCount; ++i) {
    if (frameColors[i] == color) return i;
  }
  if (frameColorCount < 16) {
    frameColors[frameColorCount] = color;
    return frameColorCount++;
  }
  // An unusually colorful overlay must never recolor earlier pixels.
  uint8_t nearest = 0;
  int best = 65536;
  for (uint8_t i = 0; i < 16; ++i) {
    int r = (frameColors[i] >> 11) - (color >> 11);
    int g = ((frameColors[i] >> 5) & 63) - ((color >> 5) & 63);
    int b = (frameColors[i] & 31) - (color & 31);
    int distance = 4 * r * r + g * g + 4 * b * b;
    if (distance < best) {
      best = distance;
      nearest = i;
    }
  }
  return nearest;
}
// Include TFT_eSPI's own 16-entry palette and three allocation headers.
static_assert(sizeof(TFT_eSprite) + 32 + 3 * 16 <= 1024,
              "Increase the ST7735 indexed sprite runtime RAM allowance");
#elif ST7735_BUFFER_COLOR_DEPTH == 8
static_assert(sizeof(TFT_eSprite) + 2 * 16 <= 1024,
              "Increase the ST7735 sprite-object runtime RAM allowance");
#endif

#if defined(NRF52_PLATFORM)
  #include <nrf_gpio.h>
#endif

//#include <Fonts/GFXFF/FreeSans9pt7b.h>

// Optimised ST7735 display driver, derived from Adafruit_ST7735 library.

#define ST_CMD_DELAY 0x80 // special signifier for command lists

#define ST77XX_NOP 0x00
#define ST77XX_SWRESET 0x01
#define ST77XX_RDDID 0x04
#define ST77XX_RDDST 0x09

#define ST77XX_SLPIN 0x10
#define ST77XX_SLPOUT 0x11
#define ST77XX_PTLON 0x12
#define ST77XX_NORON 0x13

#define ST77XX_INVOFF 0x20
#define ST77XX_INVON 0x21
#define ST77XX_DISPOFF 0x28
#define ST77XX_DISPON 0x29
#define ST77XX_CASET 0x2A
#define ST77XX_RASET 0x2B
#define ST77XX_RAMWR 0x2C
#define ST77XX_RAMRD 0x2E

#define ST77XX_PTLAR 0x30
#define ST77XX_TEOFF 0x34
#define ST77XX_TEON 0x35
#define ST77XX_MADCTL 0x36
#define ST77XX_COLMOD 0x3A

#define ST77XX_MADCTL_MY 0x80
#define ST77XX_MADCTL_MX 0x40
#define ST77XX_MADCTL_MV 0x20
#define ST77XX_MADCTL_ML 0x10
#define ST77XX_MADCTL_RGB 0x00

#define ST77XX_RDID1 0xDA
#define ST77XX_RDID2 0xDB
#define ST77XX_RDID3 0xDC
#define ST77XX_RDID4 0xDD

// Some ready-made 16-bit ('565') color settings:
#define ST77XX_BLACK 0x0000
#define ST77XX_WHITE 0xFFFF
#define ST77XX_RED 0xF800
#define ST77XX_GREEN 0x07E0
#define ST77XX_BLUE 0x001F
#define ST77XX_CYAN 0x07FF
#define ST77XX_MAGENTA 0xF81F
#define ST77XX_YELLOW 0xFFE0
#define ST77XX_ORANGE 0xFC00


// some flags for initR() :(
#define INITR_GREENTAB 0x00
#define INITR_REDTAB 0x01
#define INITR_BLACKTAB 0x02
#define INITR_18GREENTAB INITR_GREENTAB
#define INITR_18REDTAB INITR_REDTAB
#define INITR_18BLACKTAB INITR_BLACKTAB
#define INITR_144GREENTAB 0x01
#define INITR_MINI160x80 0x04
#define INITR_HALLOWING 0x05
#define INITR_MINI160x80_PLUGIN 0x06

// Some register settings
#define ST7735_MADCTL_BGR 0x08
#define ST7735_MADCTL_MH 0x04

#define ST7735_FRMCTR1 0xB1
#define ST7735_FRMCTR2 0xB2
#define ST7735_FRMCTR3 0xB3
#define ST7735_INVCTR 0xB4
#define ST7735_DISSET5 0xB6

#define ST7735_PWCTR1 0xC0
#define ST7735_PWCTR2 0xC1
#define ST7735_PWCTR3 0xC2
#define ST7735_PWCTR4 0xC3
#define ST7735_PWCTR5 0xC4
#define ST7735_VMCTR1 0xC5

#define ST7735_PWCTR6 0xFC

#define ST7735_GMCTRP1 0xE0
#define ST7735_GMCTRN1 0xE1

// Some ready-made 16-bit ('565') color settings:
#define ST7735_BLACK ST77XX_BLACK
#define ST7735_WHITE ST77XX_WHITE
#define ST7735_RED ST77XX_RED
#define ST7735_GREEN ST77XX_GREEN
#define ST7735_BLUE ST77XX_BLUE
#define ST7735_CYAN ST77XX_CYAN
#define ST7735_MAGENTA ST77XX_MAGENTA
#define ST7735_YELLOW ST77XX_YELLOW
#define ST7735_ORANGE ST77XX_ORANGE

static TFT_eSPI lcd = TFT_eSPI(160, 80);
static uint32_t curr_color;

// HELTEC_TRACKER_V1_1 added to upstream's HSPI guard (d30d8ed7): that board uses
// the same ST7735 panel and also needs a dedicated HSPI instance. Without it the
// #else branch references SPI1, which is not instantiated on ESP32, so every
// heltec_tracker_v1_1 env fails to compile.
#if defined(HELTEC_LORA_V3) || defined(HELTEC_TRACKER_V2) || defined(HELTEC_TRACKER_V1_1) || defined(DFROBOT_LORAWAN_ESP32S3)
  static SPIClass tft_spi(HSPI);
  #define  _spi   (&tft_spi)
#else
  #define  _spi   (&SPI1)
#endif

SPISettings  _spiSettings = SPISettings(40000000, MSBFIRST, SPI_MODE0);

// clang-format off
static const uint8_t PROGMEM
  Bcmd[] = {                        // Init commands for 7735B screens
    18,                             // 18 commands in list:
    ST77XX_SWRESET,   ST_CMD_DELAY, //  1: Software reset, no args, w/delay
      50,                           //     50 ms delay
    ST77XX_SLPOUT,    ST_CMD_DELAY, //  2: Out of sleep mode, no args, w/delay
      255,                          //     255 = max (500 ms) delay
    ST77XX_COLMOD,  1+ST_CMD_DELAY, //  3: Set color mode, 1 arg + delay:
      0x05,                         //     16-bit color
      10,                           //     10 ms delay
    ST7735_FRMCTR1, 3+ST_CMD_DELAY, //  4: Frame rate control, 3 args + delay:
      0x00,                         //     fastest refresh
      0x06,                         //     6 lines front porch
      0x03,                         //     3 lines back porch
      10,                           //     10 ms delay
    ST77XX_MADCTL,  1,              //  5: Mem access ctl (directions), 1 arg:
      0x08,                         //     Row/col addr, bottom-top refresh
    ST7735_DISSET5, 2,              //  6: Display settings #5, 2 args:
      0x15,                         //     1 clk cycle nonoverlap, 2 cycle gate
                                    //     rise, 3 cycle osc equalize
      0x02,                         //     Fix on VTL
    ST7735_INVCTR,  1,              //  7: Display inversion control, 1 arg:
      0x0,                          //     Line inversion
    ST7735_PWCTR1,  2+ST_CMD_DELAY, //  8: Power control, 2 args + delay:
      0x02,                         //     GVDD = 4.7V
      0x70,                         //     1.0uA
      10,                           //     10 ms delay
    ST7735_PWCTR2,  1,              //  9: Power control, 1 arg, no delay:
      0x05,                         //     VGH = 14.7V, VGL = -7.35V
    ST7735_PWCTR3,  2,              // 10: Power control, 2 args, no delay:
      0x01,                         //     Opamp current small
      0x02,                         //     Boost frequency
    ST7735_VMCTR1,  2+ST_CMD_DELAY, // 11: Power control, 2 args + delay:
      0x3C,                         //     VCOMH = 4V
      0x38,                         //     VCOML = -1.1V
      10,                           //     10 ms delay
    ST7735_PWCTR6,  2,              // 12: Power control, 2 args, no delay:
      0x11, 0x15,
    ST7735_GMCTRP1,16,              // 13: Gamma Adjustments (pos. polarity), 16 args + delay:
      0x09, 0x16, 0x09, 0x20,       //     (Not entirely necessary, but provides
      0x21, 0x1B, 0x13, 0x19,       //      accurate colors)
      0x17, 0x15, 0x1E, 0x2B,
      0x04, 0x05, 0x02, 0x0E,
    ST7735_GMCTRN1,16+ST_CMD_DELAY, // 14: Gamma Adjustments (neg. polarity), 16 args + delay:
      0x0B, 0x14, 0x08, 0x1E,       //     (Not entirely necessary, but provides
      0x22, 0x1D, 0x18, 0x1E,       //      accurate colors)
      0x1B, 0x1A, 0x24, 0x2B,
      0x06, 0x06, 0x02, 0x0F,
      10,                           //     10 ms delay
    ST77XX_CASET,   4,              // 15: Column addr set, 4 args, no delay:
      0x00, 0x02,                   //     XSTART = 2
      0x00, 0x81,                   //     XEND = 129
    ST77XX_RASET,   4,              // 16: Row addr set, 4 args, no delay:
      0x00, 0x02,                   //     XSTART = 1
      0x00, 0x81,                   //     XEND = 160
    ST77XX_NORON,     ST_CMD_DELAY, // 17: Normal display on, no args, w/delay
      10,                           //     10 ms delay
    ST77XX_DISPON,    ST_CMD_DELAY, // 18: Main screen turn on, no args, delay
      255 },                        //     255 = max (500 ms) delay

  Rcmd1[] = {                       // 7735R init, part 1 (red or green tab)
    14,                             // 14 commands in list:
    /*ST77XX_SWRESET,   ST_CMD_DELAY, //  1: Software reset, 0 args, w/delay
      150,  */                        //     150 ms delay
    ST77XX_SLPOUT,    ST_CMD_DELAY, //  2: Out of sleep mode, 0 args, w/delay
      120,                          //     120 ms delay
    ST7735_FRMCTR1, 3,              //  3: Framerate ctrl - normal mode, 3 arg:
      0x01, 0x2C, 0x2D,             //     Rate = fosc/(1x2+40) * (LINE+2C+2D)
    ST7735_FRMCTR2, 3,              //  4: Framerate ctrl - idle mode, 3 args:
      0x01, 0x2C, 0x2D,             //     Rate = fosc/(1x2+40) * (LINE+2C+2D)
    ST7735_FRMCTR3, 6,              //  5: Framerate - partial mode, 6 args:
      0x01, 0x2C, 0x2D,             //     Dot inversion mode
      0x01, 0x2C, 0x2D,             //     Line inversion mode
    ST7735_INVCTR,  1,              //  6: Display inversion ctrl, 1 arg:
      0x07,                         //     No inversion
    ST7735_PWCTR1,  3,              //  7: Power control, 3 args, no delay:
      0xA2,
      0x02,                         //     -4.6V
      0x84,                         //     AUTO mode
    ST7735_PWCTR2,  1,              //  8: Power control, 1 arg, no delay:
      0xC5,                         //     VGH25=2.4C VGSEL=-10 VGH=3 * AVDD
    ST7735_PWCTR3,  2,              //  9: Power control, 2 args, no delay:
      0x0A,                         //     Opamp current small
      0x00,                         //     Boost frequency
    ST7735_PWCTR4,  2,              // 10: Power control, 2 args, no delay:
      0x8A,                         //     BCLK/2,
      0x2A,                         //     opamp current small & medium low
    ST7735_PWCTR5,  2,              // 11: Power control, 2 args, no delay:
      0x8A, 0xEE,
    ST7735_VMCTR1,  1,              // 12: Power control, 1 arg, no delay:
      0x0E,
    ST77XX_INVOFF,  0,              // 13: Don't invert display, no args
    ST77XX_MADCTL,  1,              // 14: Mem access ctl (directions), 1 arg:
      0xC8,                         //     row/col addr, bottom-top refresh
    ST77XX_COLMOD,  1,              // 15: set color mode, 1 arg, no delay:
      0x05 },                       //     16-bit color

  Rcmd2green[] = {                  // 7735R init, part 2 (green tab only)
    2,                              //  2 commands in list:
    ST77XX_CASET,   4,              //  1: Column addr set, 4 args, no delay:
      0x00, 0x02,                   //     XSTART = 0
      0x00, 0x7F+0x02,              //     XEND = 127
    ST77XX_RASET,   4,              //  2: Row addr set, 4 args, no delay:
      0x00, 0x01,                   //     XSTART = 0
      0x00, 0x9F+0x01 },            //     XEND = 159

  Rcmd2red[] = {                    // 7735R init, part 2 (red tab only)
    2,                              //  2 commands in list:
    ST77XX_CASET,   4,              //  1: Column addr set, 4 args, no delay:
      0x00, 0x00,                   //     XSTART = 0
      0x00, 0x7F,                   //     XEND = 127
    ST77XX_RASET,   4,              //  2: Row addr set, 4 args, no delay:
      0x00, 0x00,                   //     XSTART = 0
      0x00, 0x9F },                 //     XEND = 159

  Rcmd2green144[] = {               // 7735R init, part 2 (green 1.44 tab)
    2,                              //  2 commands in list:
    ST77XX_CASET,   4,              //  1: Column addr set, 4 args, no delay:
      0x00, 0x00,                   //     XSTART = 0
      0x00, 0x7F,                   //     XEND = 127
    ST77XX_RASET,   4,              //  2: Row addr set, 4 args, no delay:
      0x00, 0x00,                   //     XSTART = 0
      0x00, 0x7F },                 //     XEND = 127

  Rcmd2green160x80[] = {            // 7735R init, part 2 (mini 160x80)
    2,                              //  2 commands in list:
    ST77XX_CASET,   4,              //  1: Column addr set, 4 args, no delay:
      0x00, 0x00,                   //     XSTART = 0
      0x00, 0x4F,                   //     XEND = 79
    ST77XX_RASET,   4,              //  2: Row addr set, 4 args, no delay:
      0x00, 0x00,                   //     XSTART = 0
      0x00, 0x9F },                 //     XEND = 159

  Rcmd2green160x80plugin[] = {      // 7735R init, part 2 (mini 160x80 with plugin FPC)
    3,                              //  3 commands in list:
    ST77XX_INVON,  0,              //   1: Display is inverted
    ST77XX_CASET,   4,              //  2: Column addr set, 4 args, no delay:
      0x00, 0x00,                   //     XSTART = 0
      0x00, 0x4F,                   //     XEND = 79
    ST77XX_RASET,   4,              //  3: Row addr set, 4 args, no delay:
      0x00, 0x00,                   //     XSTART = 0
      0x00, 0x9F },                 //     XEND = 159

  Rcmd2invert[] = {      // Tracker V1, part 2
    1,                              //  1 command in list:
    ST77XX_INVON,  0 },             //    1: Display is inverted

  Rcmd3[] = {                       // 7735R init, part 3 (red or green tab)
    2,                              //  2 commands in list:
    ST7735_GMCTRP1, 16      ,       //  1: Gamma Adjustments (pos. polarity), 16 args + delay:
      0x02, 0x1c, 0x07, 0x12,       //     (Not entirely necessary, but provides
      0x37, 0x32, 0x29, 0x2d,       //      accurate colors)
      0x29, 0x25, 0x2B, 0x39,
      0x00, 0x01, 0x03, 0x10,
    ST7735_GMCTRN1, 16      ,       //  2: Gamma Adjustments (neg. polarity), 16 args + delay:
      0x03, 0x1d, 0x07, 0x06,       //     (Not entirely necessary, but provides
      0x2E, 0x2C, 0x29, 0x2D,       //      accurate colors)
      0x2E, 0x2E, 0x37, 0x3F,
      0x00, 0x00, 0x02, 0x10 };                        //     100 ms delay

static int16_t _xstart = 0;          ///< Internal framebuffer X offset
static int16_t _ystart = 0;          ///< Internal framebuffer Y offset
static uint8_t _colstart = 0;   ///< Some displays need this changed to offset
static uint8_t _rowstart = 0;       ///< Some displays need this changed to offset
static uint8_t rotation = 0;
static int16_t _width = 0;       ///< Display width as modified by current rotation
static int16_t _height = 0;      ///< Display height as modified by current rotation

static void set_CS(uint8_t level) {
  //if (_cs != (uint8_t) -1) {
    digitalWrite(PIN_TFT_CS, level);
  //}
}
static void sendCommand(uint8_t com) {
    set_CS(HIGH);
    digitalWrite(PIN_TFT_DC, LOW);
    set_CS(LOW);
    _spi->beginTransaction(_spiSettings);
    _spi->transfer(com);
    _spi->endTransaction();
    set_CS(HIGH);
    digitalWrite(PIN_TFT_DC, HIGH);
}

static void WriteData(uint8_t data) {
    digitalWrite(PIN_TFT_CS, LOW);
    _spi->beginTransaction(_spiSettings);
    _spi->transfer(data);
    _spi->endTransaction();
    digitalWrite(PIN_TFT_CS, HIGH);
}
static void SPI_WRITE32(uint32_t l) {
    _spi->transfer(l >> 24);
    _spi->transfer(l >> 16);
    _spi->transfer(l >> 8);
    _spi->transfer(l);
}
static void writeCommand(uint8_t cmd) {
    digitalWrite(PIN_TFT_DC, LOW);
    _spi->transfer(cmd);
    digitalWrite(PIN_TFT_DC, HIGH);
}

static void displayInit(const uint8_t *addr) {
  uint8_t numCommands, cmd, numArgs;
  uint16_t ms;

  numCommands = pgm_read_byte(addr++); // Number of commands to follow
  while (numCommands--) {              // For each command...
    cmd = pgm_read_byte(addr++);       // Read command
    numArgs = pgm_read_byte(addr++);   // Number of args to follow
    ms = numArgs & ST_CMD_DELAY;       // If hibit set, delay follows args
    numArgs &= ~ST_CMD_DELAY;          // Mask out delay bit
    sendCommand(cmd);
    for (int k = 0; k < numArgs; k++) {
      WriteData(addr[k]);
    }
    addr += numArgs;

    if (ms) {
      ms = pgm_read_byte(addr++); // Read post-command delay time (ms)
      if (ms == 255)
        ms = 500; // If 255, delay for 500 ms
      delay(ms);
    }
  }
}

static void setRotation(uint8_t m) {
  uint8_t madctl = 0;

  rotation = m & 3; // can't be higher than 3

  switch (rotation) {
  case 0:
    madctl = ST77XX_MADCTL_MX | ST77XX_MADCTL_MY | ST7735_MADCTL_BGR;

    _height = 160;
    _width = 80;
    _xstart = _colstart;
    _ystart = _rowstart;
    break;
  case 1:
    madctl = ST77XX_MADCTL_MY | ST77XX_MADCTL_MV | ST7735_MADCTL_BGR;

    _width = 160;
    _height = 80;
    _ystart = _colstart;
    _xstart = _rowstart;
    break;
  case 2:
    madctl = ST7735_MADCTL_BGR;

    _height = 160;
    _width = 80;
    _xstart = _colstart;
    _ystart = _rowstart;
    break;
  case 3:
    madctl = ST77XX_MADCTL_MX | ST77XX_MADCTL_MV | ST7735_MADCTL_BGR;

    _width = 160;
    _height = 80;
    _ystart = _colstart;
    _xstart = _rowstart;
    break;
  }

  sendCommand(ST77XX_MADCTL);
  WriteData(madctl);
}

static void setAddrWindow(uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
  x += _xstart;
  y += _ystart;
  uint32_t xa = ((uint32_t)x << 16) | (x + w - 1);
  uint32_t ya = ((uint32_t)y << 16) | (y + h - 1);

  writeCommand(ST77XX_CASET); // Column addr set
  SPI_WRITE32(xa);

  writeCommand(ST77XX_RASET); // Row addr set
  SPI_WRITE32(ya);

  writeCommand(ST77XX_RAMWR); // write to RAM
}

// Compile-time 1:1 on T096; keep the legacy 1.25x coordinates on other boards.

static TFT_eSprite *sprite = NULL;

static bool spriteReady() {
  return sprite != NULL && sprite->getPointer() != NULL;
}

bool ST7735Display::i2c_probe(TwoWire& wire, uint8_t addr) {
  return true;
/*
  wire.beginTransmission(addr);
  uint8_t error = wire.endTransmission();
  return (error == 0);
*/
}

#ifndef PIN_TFT_LEDA_CTL_ACTIVE
  #define PIN_TFT_LEDA_CTL_ACTIVE  HIGH
#endif

#ifdef MESHCORE_TRACKER_DISPLAY_AUTODETECT
  #include "WirelessTrackerDisplayProbe.h"
#endif

// Dark colors reduce panel current on the PowerSaving builds.
ColorVal UIColor::window_bkg = ST77XX_BLACK;
ColorVal UIColor::title_bkg = ST77XX_BLACK;
ColorVal UIColor::title_txt = ST77XX_GREEN;
ColorVal UIColor::primary_txt = ST77XX_GREEN;
ColorVal UIColor::secondary_txt = ST77XX_YELLOW;
ColorVal UIColor::warning_txt = ST77XX_RED;
ColorVal UIColor::popup_bkg = ST77XX_BLACK;
ColorVal UIColor::popup_txt = ST77XX_WHITE;
ColorVal UIColor::corp_blue = ST77XX_BLUE;

bool ST7735Display::begin() {
#ifdef MESHCORE_TRACKER_DISPLAY_AUTODETECT
  bool probePowerClaimed = false;
  if (!_probeComplete) {
    if (_peripher_power) {
      _peripher_power->claim();
      probePowerClaimed = true;
    }
    delay(100);
    const volatile char* capability = meshcore_capability_display_autodetect_tracker;
    (void)*capability;
    _probeComplete = true;
    _present = mesh::ui::wireless_tracker::probe();
    if (!_present) {
      if (probePowerClaimed) _peripher_power->release();
      return false;
    }
  }
  if (!_present) return false;
#endif
  if (!sprite) {
    // alloc offscreen canvas
    sprite = new TFT_eSprite(&lcd);
    if (!sprite) {
      mesh::usbLoggingPort().println("ST7735Display: failed to alloc canvas");
#ifdef MESHCORE_TRACKER_DISPLAY_AUTODETECT
      mesh::ui::wireless_tracker::parkAbsentPanel();
      if (probePowerClaimed) _peripher_power->release();
#endif
      return false;
    }
    sprite->setColorDepth(ST7735_BUFFER_COLOR_DEPTH);
    if (!sprite->createSprite(160, 80)) {
      mesh::usbLoggingPort().println(
          "ST7735Display: failed to alloc canvas pixels");
      delete sprite;
      sprite = NULL;
#ifdef MESHCORE_TRACKER_DISPLAY_AUTODETECT
      mesh::ui::wireless_tracker::parkAbsentPanel();
      if (probePowerClaimed) _peripher_power->release();
#endif
      return false;
    }
    sprite->fillScreen(ST77XX_BLACK);
    curr_color = mesh::ui::color_theme::render(ST77XX_WHITE);
#if ST7735_BUFFER_COLOR_DEPTH == 4
    curr_color = colorIndex(curr_color);
#endif
    sprite->setTextColor(curr_color);
  }

  if (!spriteReady()) {
#ifdef MESHCORE_TRACKER_DISPLAY_AUTODETECT
    if (probePowerClaimed) _peripher_power->release();
#endif
    return false;
  }

  if (!_isOn) {
#ifdef MESHCORE_TRACKER_DISPLAY_AUTODETECT
    if (_peripher_power && !probePowerClaimed) _peripher_power->claim();
#else
    if (_peripher_power) _peripher_power->claim();
#endif

    delay(100); // allow the peripheral rail to stabilize
    pinMode(PIN_TFT_RST, OUTPUT);
    pinMode(PIN_TFT_CS, OUTPUT);
    pinMode(PIN_TFT_DC, OUTPUT);
    // Preload the inactive latch before changing direction. This prevents an
    // active-low backlight from flashing while the controller initializes.
    digitalWrite(PIN_TFT_LEDA_CTL, !PIN_TFT_LEDA_CTL_ACTIVE);
    pinMode(PIN_TFT_LEDA_CTL, OUTPUT);

    // turnOff() releases the TFT bus pins to prevent back-powering. Restore
    // them explicitly before touching SPI: on Adafruit nRF52, SPIClass::begin()
    // is intentionally a no-op after the first initialization and therefore
    // cannot repair pin modes that application power saving changed.
    pinMode(PIN_TFT_SDA, OUTPUT);
    pinMode(PIN_TFT_SCL, OUTPUT);

#if defined(NRF52_PLATFORM)
    // SPIClass::begin() deliberately returns early after its first call. Match
    // the Adafruit nRF52 SPI core's high-drive GPIO setup here so a display
    // wake repairs the bus even while the SPI object remains initialized.
    nrf_gpio_cfg(PIN_TFT_SCL,
                 NRF_GPIO_PIN_DIR_OUTPUT,
                 NRF_GPIO_PIN_INPUT_CONNECT,
                 NRF_GPIO_PIN_NOPULL,
                 NRF_GPIO_PIN_H0H1,
                 NRF_GPIO_PIN_NOSENSE);
    nrf_gpio_cfg(PIN_TFT_SDA,
                 NRF_GPIO_PIN_DIR_OUTPUT,
                 NRF_GPIO_PIN_INPUT_DISCONNECT,
                 NRF_GPIO_PIN_NOPULL,
                 NRF_GPIO_PIN_H0H1,
                 NRF_GPIO_PIN_NOSENSE);
#endif

#ifdef ESP_PLATFORM
    _spi->begin(PIN_TFT_SCL, -1 /* _miso */, PIN_TFT_SDA /* _mosi */, -1);
  #ifdef HELTEC_TRACKER_V2
    // SPIClass::begin() is a no-op on wake if HSPI is already initialized.
    spiAttachSCK(_spi->bus(), PIN_TFT_SCL);
    spiAttachMOSI(_spi->bus(), PIN_TFT_SDA);
  #endif
#else
    _spi->begin();
#endif
    _spi->setClockDivider(SPI_CLOCK_DIV2);

    _height = 80;
    _width = 160;
#if defined(HELTEC_LORA_V3)  // Tracker v1
    _colstart = 26;
    _rowstart = 1;
#else
    _colstart = 24;
    _rowstart = 0;
#endif

    _resetAndInit();

    // Re-enter normal display mode explicitly and let the controller settle
    // before priming its display RAM. A framebuffer transfer made only before
    // DISPON can be lost while the panel is completing wake initialization.
    sendCommand(ST77XX_NORON);
    delay(10);
    sendCommand(ST77XX_DISPON);
    delay(100);

    // Prime the now-active controller with the retained UI frame before enabling
    // the backlight. This makes a button-only wake visible even when the UI has
    // no other reason to redraw; a newly allocated sprite is already zeroed.
    endFrame();
    digitalWrite(PIN_TFT_LEDA_CTL, PIN_TFT_LEDA_CTL_ACTIVE);

    _isOn = true;
  }
  return true;
}

void ST7735Display::_resetAndInit() {
    if (!spriteReady()) return;

    // Pulse reset low, then give the controller its full reset-release recovery
    // time before sending SLPOUT. Shorter delays can work on a cold panel but
    // fail intermittently when the shared peripheral rail has only just cycled.
    digitalWrite(PIN_TFT_RST, HIGH);
    delay(2);
    digitalWrite(PIN_TFT_RST, LOW);
    delay(10);
    digitalWrite(PIN_TFT_RST, HIGH);
    delay(120);

    // run init commands
    displayInit(Rcmd1);
#if defined(HELTEC_TRACKER_V2) || defined(HELTEC_T096) || defined(DFROBOT_LORAWAN_ESP32S3)
    displayInit(Rcmd2green160x80);
    //uint8_t madctl = ST77XX_MADCTL_MY | ST77XX_MADCTL_MV |ST7735_MADCTL_BGR;//Adjust color to BGR
    //display.sendCommand(ST77XX_MADCTL, &madctl, 1);
#elif defined(HELTEC_LORA_V3)  // Tracker v1
    displayInit(Rcmd2invert);   // invert RGB
#endif
    displayInit(Rcmd3);
    setRotation(DISPLAY_ROTATION);

}

void ST7735Display::turnOn() {
  // turnOff() releases every TFT pin to prevent back-powering. Re-run the
  // complete initialization so the pin modes and SPI bus are restored too.
  begin();
}

void ST7735Display::turnOff() {
  if (_isOn) {
    sendCommand(ST77XX_DISPOFF);

    //digitalWrite(PIN_TFT_RST, LOW);
    // Now turn off the backlight
    digitalWrite(PIN_TFT_LEDA_CTL, !PIN_TFT_LEDA_CTL_ACTIVE);

    // DISPOFF only blanks the panel. GPS can retain the T096's shared rail,
    // and some boards never gate it: stop the controller oscillator/converter
    // too. Let Sleep In settle before releasing the pins or removing power.
    sendCommand(ST77XX_SLPIN);
    delay(5);

    // Prevent back-powering to save 2.8 mA. Keep the SPI object initialized:
    // begin() restores these GPIO directions explicitly on the next wake, and
    // retaining the peripheral avoids an unchecked nrfx uninit/reinit cycle.
    pinMode(PIN_TFT_CS, INPUT);
    pinMode(PIN_TFT_DC, INPUT);
#ifdef HELTEC_TRACKER_V2
    // Disconnect HSPI from the pins before the shared peripheral rail goes off.
    spiDetachSCK(_spi->bus(), PIN_TFT_SCL);
    spiDetachMOSI(_spi->bus(), PIN_TFT_SDA);
#endif
    pinMode(PIN_TFT_SDA, INPUT);
    pinMode(PIN_TFT_SCL, INPUT);
    pinMode(PIN_TFT_RST, INPUT);
    pinMode(PIN_TFT_LEDA_CTL, INPUT);

    _isOn = false;

    if (_peripher_power) _peripher_power->release();
  }
}

void ST7735Display::clear() {
  if (!spriteReady()) return;
  sprite->fillScreen(ST77XX_BLACK);
}

void ST7735Display::startFrame(ColorVal bkg) {
  if (!spriteReady()) return;
  uint16_t background = mesh::ui::color_theme::background(bkg);
#if ST7735_BUFFER_COLOR_DEPTH == 4
  frameColorCount = 1;
  background = colorIndex(background);
#endif
  sprite->fillScreen(background);
  setColor(UIColor::primary_txt);
  sprite->setFreeFont();
#if MESH_NRF52_DISPLAY_FONT
  fontScale(1);
#endif
  sprite->setTextSize(1);      // This one affects size of Please wait... message
  sprite->setTextWrap(false);
  //sprite->cp437(true);         // Use full 256 char 'Code Page 437' font
}

void ST7735Display::setTextSize(int sz) {
  fontScale(sz);
  if (!spriteReady()) return;
  sprite->setTextSize(sz);
}

int ST7735Display::textLineHeight() {
  return spriteReady() ? sprite->fontHeight() : 8;
}

void ST7735Display::setColor(ColorVal c) {
  if (!spriteReady()) return;
  curr_color = mesh::ui::color_theme::render(c);
#if ST7735_BUFFER_COLOR_DEPTH == 4
  curr_color = colorIndex(curr_color);
#endif
  sprite->setTextColor(curr_color);
}

void ST7735Display::setCursor(int x, int y) {
  fontCursor(x, y);
  if (!spriteReady()) return;
  sprite->setCursor(x, y);
}

void ST7735Display::print(const char* str) {
  if (!spriteReady()) return;
  if (printDisplayFont(str)) return;
  sprite->print(str);
}

void ST7735Display::fillRect(int x, int y, int w, int h) {
  if (!spriteReady()) return;
  sprite->fillRect(x, y, w, h, curr_color);
}

void ST7735Display::drawRect(int x, int y, int w, int h) {
  if (!spriteReady()) return;
  sprite->drawRect(x, y, w, h, curr_color);
}

void ST7735Display::drawXbm(int x, int y, const uint8_t* bits, int w, int h) {
  if (!spriteReady()) return;
  sprite->drawBitmap(x, y, bits, w, h, curr_color);
}

uint16_t ST7735Display::getTextWidth(const char* str) {
  if (hasDisplayFont()) return fontText(str, false);
  if (!spriteReady()) return 0;
  return sprite->textWidth(str);
}

void ST7735Display::endFrame() {
  if (!spriteReady()) return;
  // blit the canvas buffer to LCD
  set_CS(LOW);
  _spi->beginTransaction(_spiSettings);
  uint16_t x, y;
#if ST7735_BUFFER_COLOR_DEPTH <= 8
  const uint8_t* pixels = static_cast<const uint8_t*>(sprite->getPointer());
  // This bounded stack buffer replaces a second full-size canvas. Explicit
  // wire bytes preserve the panel's high-byte-first order on every MCU.
  uint8_t scanline[160 * 2];
  for (y = 0; y < 80; y++, pixels += 160 * ST7735_BUFFER_COLOR_DEPTH / 8) {
    for (x = 0; x < 160; ++x) {
#if ST7735_BUFFER_COLOR_DEPTH == 4
      const uint8_t pair = pixels[x / 2];
      const uint16_t color = frameColors[(x & 1) ? (pair & 15) : (pair >> 4)];
#else
      const uint16_t color = lcd.color8to16(pixels[x]);
#endif
      scanline[2 * x] = static_cast<uint8_t>(color >> 8);
      scanline[2 * x + 1] = static_cast<uint8_t>(color);
    }
    setAddrWindow(0, y, 160, 1);
#ifdef ESP_PLATFORM
    _spi->transferBytes(scanline, NULL, sizeof(scanline));
#else
    _spi->transfer(scanline, NULL, sizeof(scanline));
#endif
  }
#else
  uint16_t* pixels = (uint16_t *) ((TFT_eSprite *) sprite)->getPointer();
  for (y = 0; y < 80; y++, pixels += 160) {
    setAddrWindow(0, y, 160, 1);
#ifdef ESP_PLATFORM
    _spi->transferBytes((uint8_t *)pixels, NULL, 2 * 160);
#else
    _spi->transfer(pixels, NULL, 2 * 160);
#endif
  }
#endif

  _spi->endTransaction();
  set_CS(HIGH);
}
