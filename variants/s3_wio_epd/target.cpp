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

#ifdef MESHSYD_LIGHT_SLEEP
// ---- automatic light sleep ----
// With the libraries built with CONFIG_PM_ENABLE + tickless idle (platformio.ini custom_sdkconfig), the S3
// sleeps whenever every task is blocked: the radio keeps listening (the SX1262 holds a packet until read), BLE
// keeps its advert/connection timing (modem sleep, main crystal kept on). While the screen is on, a lock keeps
// it awake (the knob's pulse counter stops in light sleep); while dark, the knob, its button and BOOT wake it.
// While a USB host is connected the chip stays awake (CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION): serial keeps working.
#include <esp_pm.h>
#include <esp_sleep.h>
#include <driver/gpio.h>

static esp_pm_lock_handle_t s_ui_lock = nullptr;
static esp_err_t s_pm_err = ESP_OK;
static bool s_ui_held = false;

void meshsyd_power_ui_active(bool on) {   // ui/core/Core.cpp: screen on = awake, dark = may sleep
  if (!s_ui_lock || on == s_ui_held) return;
  if (on) esp_pm_lock_acquire(s_ui_lock); else esp_pm_lock_release(s_ui_lock);
  s_ui_held = on;
}

void S3EpdBoard::powerBegin() {
  esp_pm_config_t pm = {};
  pm.max_freq_mhz = 80;
  pm.min_freq_mhz = 40;   // the crystal
  pm.light_sleep_enable = true;
  esp_err_t e = s_pm_err = esp_pm_configure(&pm);
  esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "ui", &s_ui_lock);
  meshsyd_power_ui_active(true);   // the screen starts on
  // Wake sources while dark (polled pins only: a GPIO wake sets the pin's interrupt type to a level).
  gpio_wakeup_enable((gpio_num_t)PIN_USER_BTN, GPIO_INTR_LOW_LEVEL);
#ifdef PIN_ENC_BTN
  gpio_wakeup_enable((gpio_num_t)PIN_ENC_BTN, GPIO_INTR_LOW_LEVEL);
#endif
  esp_sleep_enable_gpio_wakeup();
  (void)e;
}

void S3EpdBoard::loop() {
#ifdef MESH_DEBUG
  static bool said = false;   // once USB is up (the boot-time print is lost)
  if (!said && millis() > 8000) { said = true; Serial.printf("S3EPD: light sleep %s\n", s_pm_err == ESP_OK ? "on" : esp_err_to_name(s_pm_err)); }
#endif
  // The DIO1 edge interrupt misses edges while asleep; the pin stays high until the packet is read.
  radio_driver.pollIrqPin(P_LORA_DIO_1);
#ifdef PIN_ENC_A
  // The knob: wake when encoder A leaves its current level (re-armed every pass).
  gpio_wakeup_enable((gpio_num_t)PIN_ENC_A, gpio_get_level((gpio_num_t)PIN_ENC_A) ? GPIO_INTR_LOW_LEVEL : GPIO_INTR_HIGH_LEVEL);   // IDF read: the pulse counter owns the pin
#endif
}
#endif

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
