#pragma once
// The 2.9" e-paper as MeshSyd's DISPLAY_CLASS. LVGL draws through drawArea() (ui/pocket flush_cb, MESHSYD_EPD);
// the stock MeshCore drawing calls are no-ops (MeshSyd builds only). gfx() returns a tiny stand-in for the
// LovyanGFX calls the shared UI code makes on the LCD boards (brightness, sleep).
#include <helpers/ui/DisplayDriver.h>
#include "EpdSSD1680.h"

class S3EpdDisplay : public DisplayDriver {
  EpdSSD1680 _epd { PIN_EPD_CLK, PIN_EPD_DIN, PIN_EPD_CS, PIN_EPD_DC, PIN_EPD_RST, PIN_EPD_BUSY };
  bool _on = false;

  struct Gfx {
    S3EpdDisplay* d;
    void setBrightness(uint8_t b) { if (!b) d->_epd.sleep(); }   // "backlight off" = screen off: stop refreshing
    void sleep() { d->_epd.sleep(); }
    void wakeup() { d->_epd.wake(); }
  } _gfx { this };

public:
  S3EpdDisplay() : DisplayDriver(EpdSSD1680::W, EpdSSD1680::H) {}

  bool begin() { _on = _epd.begin(); return _on; }
  Gfx* gfx() { return &_gfx; }
  void drawArea(int x1, int y1, int x2, int y2, const uint16_t* px, bool last) { _epd.draw(x1, y1, x2, y2, px, last); }
  void forceFullRefresh() override { _epd.requestFull(); }
  bool isEink() override { return true; }
  void shutdown() { _epd.shutdown(); }

  bool isOn() override { return _on; }
  void turnOn() override { _on = true; }
  void turnOff() override { _on = false; }
  void clear() override { }
  void startFrame(ColorVal bkg = UIColor::window_bkg) override { }
  void setTextSize(int sz) override { }
  void setColor(ColorVal c) override { }
  void setCursor(int x, int y) override { }
  void print(const char* str) override { }
  void fillRect(int x, int y, int w, int h) override { }
  void drawRect(int x, int y, int w, int h) override { }
  void drawXbm(int x, int y, const uint8_t* bits, int w, int h) override { }
  uint16_t getTextWidth(const char* str) override { return 0; }
  void endFrame() override { }
};
