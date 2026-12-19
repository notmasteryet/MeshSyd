#include "EpdSSD1680.h"

// SSD1680 commands (datasheet section 6)
enum : uint8_t {
  C_DRIVER_OUTPUT = 0x01, C_DEEP_SLEEP = 0x10, C_DATA_ENTRY = 0x11, C_SW_RESET = 0x12, C_TEMP_SENSOR = 0x18,
  C_MASTER_ACTIVATE = 0x20, C_UPDATE_CTRL1 = 0x21, C_UPDATE_CTRL2 = 0x22, C_WRITE_BW = 0x24, C_WRITE_RED = 0x26,
  C_TEMP_WRITE = 0x1A, C_GATE_V = 0x03, C_SOURCE_V = 0x04, C_VCOM = 0x2C, C_WRITE_LUT = 0x32, C_DISPLAY_OPT = 0x37,
  C_EOPT = 0x3F, C_BORDER = 0x3C, C_RAM_X = 0x44, C_RAM_Y = 0x45, C_RAM_X_CNT = 0x4E, C_RAM_Y_CNT = 0x4F,
};
// Display Update Control 2 (0x22) sequences. Bits: 80 clock on, 40 analog on, 20 load temperature, 10 load LUT
// from OTP, 08 display mode 2, 04 display, 02 analog off, 01 clock off.
//  Full: the OTP mode-1 LUT (flashes), with 100 C written first instead of the sensor's temperature: the shortest
//    waveform, ~1.3 s (the "fast full update" of GDEY029T94 drivers). EPD_CLEAN_FULL: the sensor's temperature,
//    ~4 s at room temperature.
//  Partial: mode 2 with OUR LUT (uploaded once, below), no OTP load: only pixels that changed move, no flash.
//    This panel's OTP mode-2 LUT flashes the whole screen and takes ~2 s.
#ifndef EPD_CLEAN_FULL
static const uint8_t UPD_FULL = 0xD7;   // no "load temperature": the 100 C we write
#else
static const uint8_t UPD_FULL = 0xF7;
#endif
static const uint8_t UPD_ON = 0xC0, UPD_PARTIAL = 0xCC, UPD_OFF = 0x83;

// Partial-update waveform for the 2.9" V2 (SSD1680) panel: 153 bytes for 0x32, then EOPT (0x3F), gate voltage
// (0x03), source voltages VSH/VSH2/VSL (0x04), VCOM (0x2C). From Waveshare's epd2in9_V2 driver,
// github.com/waveshareteam/e-Paper (Arduino/epd2in9_V2/epd2in9_V2.cpp, _WF_PARTIAL_2IN9).
// Copyright (C) Waveshare, MIT-style licence: permission granted to use, copy, modify, merge, publish,
// distribute, sublicense and/or sell, provided this notice is kept; provided "as is", without warranty.
static const uint8_t LUT_PARTIAL[159] = {
  0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x80, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x40, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x00, 0x00, 0x00,
  0x22, 0x17, 0x41, 0xB0, 0x32, 0x36,
};

bool EpdSSD1680::begin() {
  pinMode(_cs, OUTPUT); digitalWrite(_cs, HIGH);
  pinMode(_dc, OUTPUT); digitalWrite(_dc, HIGH);
  pinMode(_rst, OUTPUT); digitalWrite(_rst, HIGH);
  pinMode(_busy, INPUT);
  _spi = new SPIClass(HSPI);   // its own bus (SPI3): the radio has the global SPI
  _spi->begin(_sck, -1, _mosi, -1);
  memset(_fb, 0xFF, sizeof(_fb));
  memset(_shown, 0xFF, sizeof(_shown));
  _mx = xSemaphoreCreateMutex();
  reset();
  init();
  // the refresh task: core 0 (the Arduino loop and the mesh run on core 1), low priority; it mostly waits on BUSY
  return xTaskCreatePinnedToCore(taskFn, "epd", 3072, this, 1, &_th, 0) == pdPASS;
}

void EpdSSD1680::draw(int x1, int y1, int x2, int y2, const uint16_t* px, bool last) {
  xSemaphoreTake(_mx, portMAX_DELAY);
  for (int y = y1; y <= y2; y++) {
    for (int x = x1; x <= x2; x++, px++) {
      if ((unsigned)x >= (unsigned)W || (unsigned)y >= (unsigned)H) continue;
#if EPD_ROTATION == 3
      int rx = y, ry = RAM_H - 1 - x;
#else
      int rx = RAM_W - 1 - y, ry = x;
#endif
      uint8_t* b = &_fb[ry * (RAM_W / 8) + (rx >> 3)];
      uint8_t m = 0x80 >> (rx & 7);
      if (inkOf(*px)) *b &= ~m; else *b |= m;   // 0 = black
    }
  }
  if (last) {
    _dirty = true; _changed_at = millis();
    if (_full_req) { _full_req = false; _frame_full = true; }   // the frame drawn after the request (the new screen)
  }
  xSemaphoreGive(_mx);
  if (last && _th) xTaskNotifyGive(_th);
}

void EpdSSD1680::shutdown() {
  uint32_t t0 = millis();
  for (int quiet = 0; quiet < 3 && millis() - t0 < 8000; ) {   // idle for 3 looks in a row (no frame between)
    quiet = (_dirty || _refreshing) ? 0 : quiet + 1;
    delay(50);
  }
  if (_th) vTaskSuspend(_th);
  powerOff();
  cmdData(C_DEEP_SLEEP, { 0x01 });   // mode 1
}

void EpdSSD1680::sleep() {
  _sleep_req = true;
  if (_th) xTaskNotifyGive(_th);
}

void EpdSSD1680::task() {
  for (;;) {
    // Sleep until there is something to do (a frame, the debounce running out, the idle power-off), so the
    // CPU can stay in light sleep instead of waking every few ms to look.
    uint32_t now = millis();
    TickType_t wait = portMAX_DELAY;
    if (_dirty) wait = pdMS_TO_TICKS(now - _changed_at >= EPD_DEBOUNCE_MS ? 0 : EPD_DEBOUNCE_MS - (now - _changed_at));
    else if (_sleep_req) wait = 0;
    else if (_powered) wait = pdMS_TO_TICKS(now - _last_refresh > EPD_IDLE_OFF_MS ? 0 : EPD_IDLE_OFF_MS + 1 - (now - _last_refresh));
    if (wait) ulTaskNotifyTake(pdTRUE, wait);
    now = millis();
    if (_dirty && now - _changed_at >= EPD_DEBOUNCE_MS) {
      xSemaphoreTake(_mx, portMAX_DELAY);
      memcpy(_tx, _fb, sizeof(_tx));
      _dirty = false;
      bool full = _frame_full || _want_full || _partials >= EPD_FULL_EVERY;
      _frame_full = false;
      xSemaphoreGive(_mx);
      if (full || memcmp(_tx, _shown, sizeof(_tx)) != 0) push(full);
    } else if (_sleep_req && !_dirty) {
      _sleep_req = false;
      if (_partials > EPD_FULL_EVERY / 3) push(true);   // leave a clean picture while dark
      powerOff();
    } else if (_powered && now - _last_refresh > EPD_IDLE_OFF_MS) {
      powerOff();
    }
  }
}

void EpdSSD1680::push(bool full) {
  _refreshing = true;
  uint32_t t0 = millis();
  if (full) {
    reset(); init();              // back to the OTP waveforms (drops our partial LUT and ping-pong)
    _lut_partial = false;
    writeRam(C_WRITE_RED, _tx);   // both RAMs = the new picture: the base for the partials that follow
    writeRam(C_WRITE_BW, _tx);
#ifndef EPD_CLEAN_FULL
    cmdData(C_TEMP_WRITE, { 0x64 });   // 100 C: the shortest full waveform
#endif
    update(UPD_FULL);
    _partials = 0;
    _want_full = false;
    _powered = false;             // UPD_FULL ends with the supply off
  } else {
    if (!_lut_partial) loadPartialLut();
    if (!_powered) { update(UPD_ON); _powered = true; }
    writeRam(C_WRITE_BW, _tx);    // the new picture; the controller keeps the shown one (ping-pong)
    update(UPD_PARTIAL);          // drives only the pixels that differ
    _partials++;
  }
  memcpy(_shown, _tx, sizeof(_shown));
  _last_refresh = millis();
  _refreshing = false;
#ifdef MESH_DEBUG
  Serial.printf("EPD: %s refresh %lu ms\n", full ? "full" : "partial", (unsigned long)(millis() - t0));
#else
  (void)t0;
#endif
}

void EpdSSD1680::reset() {
  digitalWrite(_rst, LOW);  delay(10);
  digitalWrite(_rst, HIGH); delay(10);
  waitBusy(100);
}

void EpdSSD1680::init() {
  cmd(C_SW_RESET); delay(10); waitBusy(100);
  cmdData(C_DRIVER_OUTPUT, { (RAM_H - 1) & 0xFF, (RAM_H - 1) >> 8, 0x00 });
  cmdData(C_DATA_ENTRY, { 0x03 });                               // x+, y+
  cmdData(C_RAM_X, { 0x00, RAM_W / 8 - 1 });
  cmdData(C_RAM_Y, { 0x00, 0x00, (RAM_H - 1) & 0xFF, (RAM_H - 1) >> 8 });
  cmdData(C_BORDER, { 0x05 });                                   // border follows the white LUT
  cmdData(C_UPDATE_CTRL1, { 0x00, 0x80 });
  cmdData(C_TEMP_SENSOR, { 0x80 });                              // internal sensor
}

void EpdSSD1680::loadPartialLut() {
  // Our strength: the main phase's length (group 0, TP[A], byte 60; Waveshare 10 frames, repeated 3 times). Longer
  // drives the changed pixels further: less ghosting, slower partials (~26 ms per frame x 3).
  uint8_t lut[153];
  memcpy(lut, LUT_PARTIAL, sizeof(lut));
  lut[60] = EPD_PARTIAL_FRAMES;
  // The hold pulse (group 1, TP[A], byte 67): every pixel pushed toward the state it is in (unchanged blacks to
  // black, whites to white; no flash). During a partial the whole panel is scanned and the unchanged pixels sit
  // at 0 V against VCOM's offset, so blacks drift lighter with every frame; Waveshare's 1 frame doesn't undo it.
  lut[67] = EPD_HOLD_FRAMES;
  cmd(C_WRITE_LUT); data(lut, sizeof(lut));
  waitBusy(100);
  cmdData(C_EOPT, { LUT_PARTIAL[153] });
  cmdData(C_GATE_V, { LUT_PARTIAL[154] });
  cmdData(C_SOURCE_V, { LUT_PARTIAL[155], LUT_PARTIAL[156], LUT_PARTIAL[157] });
  cmdData(C_VCOM, { LUT_PARTIAL[158] });
  // display option: RAM ping-pong for display mode 2 (after each update the new picture becomes the old one)
  cmdData(C_DISPLAY_OPT, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00 });
  cmdData(C_BORDER, { 0x80 });    // border: hold (VSS) during partials
  _lut_partial = true;
}

void EpdSSD1680::writeRam(uint8_t reg, const uint8_t* fb) {
  cmdData(C_RAM_X_CNT, { 0x00 });
  cmdData(C_RAM_Y_CNT, { 0x00, 0x00 });
  cmd(reg);
  data(fb, FB_BYTES);
}

void EpdSSD1680::update(uint8_t mode) {
  int before = digitalRead(_busy);
  cmdData(C_UPDATE_CTRL2, { mode });
  cmd(C_MASTER_ACTIVATE);
  uint32_t ms = waitBusy(mode == UPD_FULL ? 5000 : 2000);
#ifdef MESH_DEBUG
  Serial.printf("EPD: update 0x%02X busy before %d, high %lu ms, now %d\n", mode, before, (unsigned long)ms, digitalRead(_busy));
#else
  (void)before; (void)ms;
#endif
}

void EpdSSD1680::powerOff() {
  if (!_powered) return;
  update(UPD_OFF);
  _powered = false;
}

uint32_t EpdSSD1680::waitBusy(uint32_t timeout_ms) {
  uint32_t t0 = millis();
  delayMicroseconds(200);   // BUSY rises shortly after the command
  while (digitalRead(_busy) == HIGH) {
    if (millis() - t0 > timeout_ms) {
#ifdef MESH_DEBUG
      Serial.println("EPD: BUSY timeout");
#endif
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  return millis() - t0;
}

void EpdSSD1680::cmd(uint8_t c) {
  _spi->beginTransaction(SPISettings(EPD_SPI_HZ, MSBFIRST, SPI_MODE0));
  digitalWrite(_dc, LOW); digitalWrite(_cs, LOW);
  _spi->transfer(c);
  digitalWrite(_cs, HIGH); digitalWrite(_dc, HIGH);
  _spi->endTransaction();
}

void EpdSSD1680::data(const uint8_t* d, size_t n) {
  _spi->beginTransaction(SPISettings(EPD_SPI_HZ, MSBFIRST, SPI_MODE0));
  digitalWrite(_cs, LOW);
  _spi->writeBytes(d, n);
  digitalWrite(_cs, HIGH);
  _spi->endTransaction();
}

void EpdSSD1680::cmdData(uint8_t c, std::initializer_list<uint8_t> d) {
  cmd(c);
  data(d.begin(), d.size());
}
