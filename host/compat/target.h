// Host "board": SDL window as the CYD panel + touch, the node (over USB) as radio/battery/clock.
#pragma once
#include <Arduino.h>
#include <MeshCore.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/SensorManager.h>
#include "MyMesh.h"

namespace lgfx { struct swap565_t { uint16_t raw; }; }

// LovyanGFX-shaped panel: the CYD view only calls these.
class HostGfx {
public:
  void startWrite() {}
  void endWrite() {}
  void pushImage(int32_t x, int32_t y, int32_t w, int32_t h, const lgfx::swap565_t* px);
  uint8_t getTouch(uint16_t* x, uint16_t* y);   // 1 while the mouse button is down
  void setBrightness(uint8_t b) { brightness = b; }
  void sleep() {}
  void wakeup() {}
  uint8_t brightness = 160;
};
class HostDisplay : public DisplayDriver {
public:
  HostGfx* gfx() { return &_g; }
private:
  HostGfx _g;
};

class HostBoard : public mesh::MainBoard {
public:
  uint16_t getBattMilliVolts() override;
};
class HostRadio {
public:
  int getNoiseFloor() const;
  float getLastRSSI() const;
};
class HostClock {
public:
  uint32_t getCurrentTime();
  uint32_t getCurrentTimeUnique();
  void setCurrentTime(uint32_t t);
private:
  uint32_t _last_unique = 0;
  int64_t _offset = 0;   // Settings > Clock adjustments, on top of the system clock (a handheld's may be off)
};

#define BUTTON_EVENT_NONE 0
#define BUTTON_EVENT_CLICK 1
#define BUTTON_EVENT_LONG_PRESS 2
class HostButton {   // keyboard: Space = BOOT click (screen on/off), H = hold (Home)
public:
  void begin() {}
  int check() { int e = pending; pending = BUTTON_EVENT_NONE; return e; }
  int pending = BUTTON_EVENT_NONE;
};

extern MyMesh the_mesh;
extern HostDisplay display;
extern HostBoard board;
extern HostRadio radio_driver;
extern HostClock rtc_clock;
extern SensorManager sensors;
extern HostButton user_btn;
extern bool rtc_hw_trusted;
