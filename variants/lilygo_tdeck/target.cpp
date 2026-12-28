#include <Arduino.h>
#include "target.h"

TDeckBoard board;

// SX1262 on the global SPI (SPI2), shared with the display and SD. TDeckBoard::begin() starts the bus.
RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, SPI);
WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);   // begin() not called: no clock chip
static NmeaGpsDriver gps_driver(Serial1);
static MicroNMEALocationProvider gps(gps_driver, &rtc_clock);
TDeckSensors sensors(gps);
bool rtc_hw_trusted = false;

#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true, true);   // the trackball's press
  UITask ui_task(&board);
#endif

bool radio_init() {
  fallback_clock.begin();
  return radio.std_init(&SPI);
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
