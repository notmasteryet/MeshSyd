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

void meshsyd_encoder_power(bool on);   // ui/pocket/UIPocket.cpp: the pulse counter's power lock blocks light sleep

void meshsyd_power_ui_active(bool on) {   // ui/core/Core.cpp: screen on = awake, dark = may sleep
  if (!s_ui_lock || on == s_ui_held) return;
  meshsyd_encoder_power(on);
  if (on) esp_pm_lock_acquire(s_ui_lock); else esp_pm_lock_release(s_ui_lock);
  s_ui_held = on;
}

// ---- deep sleep (Settings -> Sleep, or BOOT held 10 s): about everything off, BOOT wakes it (a restart) ----
#include <driver/rtc_io.h>
void meshsyd_deep_sleep() {
  display.shutdown();                      // the sleep picture is up; the panel keeps it without power
  digitalWrite(PIN_STATUS_LED, LOW);
  radio_driver.powerOff();                 // SX1262 sleep
  digitalWrite(P_LORA_NSS, HIGH);          // ... and kept deselected while the S3 is off
  rtc_gpio_hold_en((gpio_num_t)P_LORA_NSS);
  Serial.flush();
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  rtc_gpio_pullup_en((gpio_num_t)PIN_USER_BTN);
  rtc_gpio_pulldown_dis((gpio_num_t)PIN_USER_BTN);
  esp_sleep_enable_ext0_wakeup((gpio_num_t)PIN_USER_BTN, 0);   // BOOT pressed (low)
  esp_deep_sleep_start();
}

void S3EpdBoard::powerBegin() {
  rtc_gpio_hold_dis((gpio_num_t)P_LORA_NSS);   // after waking from deep sleep: give the radio's select back
  esp_pm_config_t pm = {};
  pm.max_freq_mhz = 80;
  pm.min_freq_mhz = 80;   // no frequency switching (it crashed: interrupt WDT in the PM ISR hook); sleep is the saving
  pm.light_sleep_enable = true;
  esp_err_t e = s_pm_err = esp_pm_configure(&pm);
  esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "ui", &s_ui_lock);
  meshsyd_power_ui_active(true);   // the screen starts on
  // No GPIO wake for the buttons and the knob: gpio_wakeup_enable() makes the pin's interrupt level-triggered, and a
  // held button then fired it continuously (interrupt watchdog reset on every press). While dark the main loop
  // wakes every 100 ms anyway (its delay) and polls them; the knob shows as a change of its A/B levels.
  (void)e;
}

void S3EpdBoard::loop() {
#ifdef MESH_DEBUG
  static bool said = false;   // once USB is up (the boot-time print is lost)
  if (!said && millis() > 8000) { said = true; Serial.printf("S3EPD: light sleep %s\n", s_pm_err == ESP_OK ? "on" : esp_err_to_name(s_pm_err)); }
  // Every minute: time in each power mode since boot and the locks (CONFIG_PM_PROFILING). Run on battery, plug USB
  // back in (a USB host keeps it awake), read the totals.
  static uint32_t next_dump = 60000;
  if (millis() > next_dump) {
    next_dump = millis() + 60000;
    char* buf = nullptr; size_t len = 0;
    FILE* f = open_memstream(&buf, &len);
    if (f) { esp_pm_dump_locks(f); fclose(f); Serial.printf("S3EPD: power modes since boot:\n%s", buf); free(buf); }
  }
#endif
  // The DIO1 edge interrupt misses edges while asleep; the pin stays high until the packet is read.
  radio_driver.pollIrqPin(P_LORA_DIO_1);
}
#endif

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);
}
