#include <Arduino.h>
#include <Wire.h>
#include "target.h"

S3EpdBoard board;

// SX1262 on the global SPI (FSPI); the e-paper has its own bus (EpdSSD1680).
RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, SPI);
WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);   // an RTC on the I2C header (IO1/IO2) is found if fitted
SensorManager sensors;
bool rtc_hw_trusted = false;

#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true, true);
  UITask ui_task(&board);
#endif

bool radio_init() {
  fallback_clock.begin();
  Wire.begin(PIN_BOARD_SDA, PIN_BOARD_SCL);
  rtc_clock.begin(Wire);
  return radio.std_init(&SPI);
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
