#pragma once

#include <helpers/ui/LGFXDisplay.h>
#include <Wire.h>

#define LGFX_USE_V1
#include <LovyanGFX.hpp>

#ifndef TDECK_BRIGHTNESS
  #define TDECK_BRIGHTNESS 160
#endif

// GT911 capacitive touch, read over Wire: the keyboard's controller is on the same I2C bus and is read through Wire
// too, so LovyanGFX's own I2C driver must stay off it. Registers: Goodix GT911 programming guide.
class TDeckTouch : public lgfx::ITouch {
  uint8_t _addr = 0;
  uint32_t _probe_ms = 0, _read_ms = 0;
  bool _down = false;
  lgfx::touch_point_t _last;

  bool readReg(uint16_t reg, uint8_t* buf, uint8_t n) {
    Wire.beginTransmission(_addr);
    Wire.write(reg >> 8); Wire.write(reg & 0xFF);
    if (Wire.endTransmission() != 0) return false;
    if (Wire.requestFrom(_addr, n) != n) return false;
    for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
    return true;
  }
  void clearStatus() {   // the controller fills in the next frame only after this
    Wire.beginTransmission(_addr);
    Wire.write(0x81); Wire.write(0x4E); Wire.write(0);
    Wire.endTransmission();
  }
  bool probe() {   // 0x5D or 0x14, by the level of INT when it was powered; it can take seconds to answer
    static const uint8_t ADDRS[] = { 0x5D, 0x14 };
    for (uint8_t a : ADDRS) {
      _addr = a;
      uint8_t id[4];
      if (readReg(0x8140, id, 4) && id[0] == '9') { _inited = true; clearStatus(); return true; }
    }
    _addr = 0;
    return false;
  }

public:
  TDeckTouch() {
    auto cfg = config();
    cfg.x_min = 0; cfg.x_max = 239;
    cfg.y_min = 0; cfg.y_max = 319;
    cfg.bus_shared = false;   // not on the display's SPI bus
    cfg.offset_rotation = 0;
    cfg.i2c_addr = 0x5D;
    config(cfg);
  }
  uint8_t address() const { return _addr; }
  bool init() override { probe(); return true; }   // true: LovyanGFX keeps asking, and a late one is found below
  void wakeup() override {}
  void sleep() override {}
  uint_fast8_t getTouchRaw(lgfx::touch_point_t* tp, uint_fast8_t count) override {
    uint32_t now = millis();
    if (!_addr) {
      if (now - _probe_ms < 500) return 0;
      _probe_ms = now;
      if (!probe()) return 0;
    }
    uint8_t st;
    if (now - _read_ms >= 8 && readReg(0x814E, &st, 1)) {
      if (st & 0x80) {   // a new frame
        uint8_t p[6];
        _down = false;
        if ((st & 0x0F) && readReg(0x8150, p, 6)) {
          _last.x = p[0] | (p[1] << 8);
          _last.y = p[2] | (p[3] << 8);
          _last.size = p[4] | (p[5] << 8);
          _last.id = 0;
          _down = _last.x < 240 && _last.y < 320;
        }
        clearStatus();
        _read_ms = now;
      } else if (_down && now - _read_ms > 300) _down = false;   // frames stopped without a release
    }
    if (!_down || !count) return 0;
    tp[0] = _last;
    return 1;
  }
};

// 2.8" ST7789, a 240x320 panel used in landscape.
class TDeck_LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel;
  lgfx::Bus_SPI      _bus;
  lgfx::Light_PWM    _light;
  TDeckTouch         _touch;

public:
  TDeck_LGFX() {
    {
      auto cfg = _bus.config();
      cfg.spi_host   = SPI2_HOST;   // the Arduino SPI object's (the SX1262's) host
      cfg.spi_mode   = 0;
      cfg.freq_write = TFT_SPI_FREQ;
      cfg.freq_read  = 16000000;
      cfg.spi_3wire  = false;       // MISO belongs to the radio
      cfg.use_lock   = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk = P_LORA_SCLK;
      cfg.pin_mosi = P_LORA_MOSI;
      cfg.pin_miso = P_LORA_MISO;
      cfg.pin_dc   = PIN_TFT_DC;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs   = PIN_TFT_CS;
      cfg.pin_rst  = -1;
      cfg.pin_busy = -1;
      cfg.panel_width  = 240;
      cfg.panel_height = 320;
      cfg.offset_rotation = 0;
      cfg.readable  = false;
      cfg.invert    = true;
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = true;        // SX1262 and SD on the same bus
      _panel.config(cfg);
    }
    {
      auto cfg = _light.config();
      cfg.pin_bl = PIN_TFT_BL;
      cfg.invert = false;
      cfg.freq   = 12000;
      cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light);
    }
    _panel.setTouch(&_touch);
    setPanel(&_panel);
  }
  uint8_t touchAddress() const { return _touch.address(); }
};

class TDeckDisplay : public LGFXDisplay {
  TDeck_LGFX disp;
public:
  TDeckDisplay() : LGFXDisplay(320, 240, disp) {}

  bool begin() {
    display->init();
    turnOn();
    display->setRotation(1);
    display->setBrightness(TDECK_BRIGHTNESS);
    display->setColorDepth(16);
    display->fillScreen(0x0000);
    return true;   // LVGL draws straight to the panel
  }

  lgfx::LGFX_Device* gfx() { return display; }
  uint8_t touchAddress() const { return disp.touchAddress(); }

  // main.cpp draws "Loading..." through DisplayDriver before the UI starts; LVGL owns the panel.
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
