#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/ArduinoHelpers.h>
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/SensorManager.h>
#include "TDeckBoard.h"
#include "TDeckGps.h"
#ifdef DISPLAY_CLASS
  #include "TDeckDisplay.h"
  #include <helpers/ui/MomentaryButton.h>
  #include <UITask.h>
#endif

extern TDeckBoard board;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;   // no clock chip on this board: the ESP32's, set by GPS, NTP or the app
extern TDeckSensors sensors;
extern bool rtc_hw_trusted;

#ifdef DISPLAY_CLASS
  extern DISPLAY_CLASS display;
  extern MomentaryButton user_btn;
  extern UITask ui_task;
#endif

bool radio_init();
mesh::LocalIdentity radio_new_identity();
