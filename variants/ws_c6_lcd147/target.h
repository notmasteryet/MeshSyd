#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/ArduinoHelpers.h>
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/SensorManager.h>
#include "WSC6Board.h"
#ifdef DISPLAY_CLASS
  #include "WSC6Display.h"
  #include <helpers/ui/MomentaryButton.h>
  #include <UITask.h>   // MeshSyd ui/ or MeshCore companion-new, by -I path
#endif

extern WSC6Board board;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;   // no I2C on this board: always the ESP32 clock
extern SensorManager sensors;
extern bool rtc_hw_trusted;

#ifdef DISPLAY_CLASS
  extern DISPLAY_CLASS display;
  extern MomentaryButton user_btn;
  extern UITask ui_task;
#endif

bool radio_init();
mesh::LocalIdentity radio_new_identity();
