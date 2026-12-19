#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <helpers/ESP32Board.h>

#ifndef S3EPD_VBAT_MULT
  #define S3EPD_VBAT_MULT 2.0f   // R5/R6 100k:100k
#endif

// s3-wio-lora: ESP32-S3-WROOM-1-N8 (8 MB flash, no PSRAM) + Seeed Wio-SX1262 + 2.9" SSD1680 e-paper + EC11
// encoder with push, BOOT, one LED, TP4056 charger. Design: ~/Documents/KiCad/s3-wio-lora (gen_schematic.py pin map).
class S3EpdBoard : public ESP32Board {
public:
  void begin() {
    ESP32Board::begin();
    pinMode(P_LORA_NSS, OUTPUT); digitalWrite(P_LORA_NSS, HIGH);
    SPI.begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
#ifdef PIN_STATUS_LED
    pinMode(PIN_STATUS_LED, OUTPUT); digitalWrite(PIN_STATUS_LED, LOW);
#endif
#ifdef MESH_DEBUG
    Serial.printf("S3EPD: battery %u mV\n", getBattMilliVolts());
#endif
#ifdef MESHSYD_LIGHT_SLEEP
    powerBegin();
#endif
  }

#ifdef MESHSYD_LIGHT_SLEEP
  void powerBegin();      // target.cpp: automatic light sleep and its wake sources
  void loop() override;   // target.cpp: per pass: radio IRQ level check, encoder wake re-armed
#endif

  // VBAT through 100k:100k (high impedance, no capacitor): single ADC samples scatter. Warm-up, trimmed mean of 24,
  // then smoothed across reads (a battery changes slowly); a jump of more than 300 mV is taken as real at once.
  uint16_t getBattMilliVolts() override {
    analogReadResolution(12);
    analogReadMilliVolts(PIN_VBAT_ADC);                    // configures the pin as analog (and settles the divider)
    analogSetPinAttenuation(PIN_VBAT_ADC, ADC_11db);       // only valid once the pin is analog
    // Light sleep powers the ADC down; its first conversions after power-up are garbage (fine on USB, which keeps
    // the chip awake; random on battery). Warm up first; a busy wait, so the chip can't sleep in between.
    for (int i = 0; i < 8; i++) { analogReadMilliVolts(PIN_VBAT_ADC); delayMicroseconds(100); }
    uint16_t s[24];
    for (int i = 0; i < 24; i++) s[i] = analogReadMilliVolts(PIN_VBAT_ADC);
    for (int i = 1; i < 24; i++) { uint16_t v = s[i]; int j = i; while (j > 0 && s[j - 1] > v) { s[j] = s[j - 1]; j--; } s[j] = v; }
    uint32_t sum = 0;
    for (int i = 6; i < 18; i++) sum += s[i];
    uint16_t mv = (uint16_t)((sum / 12) * S3EPD_VBAT_MULT);
#ifdef MESH_DEBUG
    Serial.printf("S3EPD: VBAT %u mV (samples %u..%u at the pin, smoothed %u)\n", mv, s[0], s[23], _batt_mv);
#endif
    if (_batt_mv == 0 || mv > _batt_mv + 300 || mv + 300 < _batt_mv) _batt_mv = mv;
    else _batt_mv = (uint16_t)((_batt_mv * 3u + mv) / 4u);
    return _batt_mv;
  }

  const char* getManufacturerName() const override {
    return "s3-wio-lora";
  }

private:
  uint16_t _batt_mv = 0;   // smoothed
};
