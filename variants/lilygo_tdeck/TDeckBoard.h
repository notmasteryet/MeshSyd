#pragma once

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <esp_heap_caps.h>
#include <helpers/ESP32Board.h>

#ifndef TDECK_VBAT_MULT
  #define TDECK_VBAT_MULT 2.037f   // 2:1 divider on GPIO4, with the ADC's calibrated millivolts
#endif

// LilyGo T-Deck / T-Deck Plus (ESP32-S3, 16 MB flash, 8 MB PSRAM).
// Display, SX1262 and SD card share one SPI bus; touch and the keyboard's own controller share I2C.
class TDeckBoard : public ESP32Board {
public:
  void begin() {
    // The peripherals' power switch comes first: everything below hangs off it.
    pinMode(PIN_PERF_POWERON, OUTPUT); digitalWrite(PIN_PERF_POWERON, HIGH);
    // Every chip select high before anything talks on the shared bus.
    pinMode(P_LORA_NSS, OUTPUT);  digitalWrite(P_LORA_NSS, HIGH);
    pinMode(PIN_TFT_CS, OUTPUT);  digitalWrite(PIN_TFT_CS, HIGH);
    pinMode(PIN_SD_CS, OUTPUT);   digitalWrite(PIN_SD_CS, HIGH);
    heap_caps_malloc_extmem_enable(256);   // all but small blocks in PSRAM: internal RAM is for Bluetooth, WiFi and stacks
    delay(100);
    ESP32Board::begin();          // Wire on PIN_BOARD_SDA / SCL
    Wire.setClock(400000);
    Wire.setTimeOut(20);
    pinMode(P_LORA_MISO, INPUT_PULLUP);
    SPI.begin(P_LORA_SCLK, P_LORA_MISO, P_LORA_MOSI);
  }

  uint16_t getBattMilliVolts() override {
    analogReadResolution(12);
    uint32_t raw = 0;
    for (int i = 0; i < 8; i++) raw += analogReadMilliVolts(PIN_VBAT_ADC);
    return (uint16_t)((raw / 8) * TDECK_VBAT_MULT);
  }

  const char* getManufacturerName() const override { return "LilyGo T-Deck"; }
};
