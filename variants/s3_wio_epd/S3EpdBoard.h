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

  uint16_t getBattMilliVolts() override {
    analogReadResolution(12);
    analogSetPinAttenuation(PIN_VBAT_ADC, ADC_11db);
    analogReadMilliVolts(PIN_VBAT_ADC);   // discard the first sample (high-impedance divider)
    uint32_t mv = 0;
    for (int i = 0; i < 16; i++) mv += analogReadMilliVolts(PIN_VBAT_ADC);
    return (uint16_t)((mv / 16) * S3EPD_VBAT_MULT);
  }

  const char* getManufacturerName() const override {
    return "s3-wio-lora";
  }
};
