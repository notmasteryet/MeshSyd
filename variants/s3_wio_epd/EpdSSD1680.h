#pragma once
// A small driver for the 2.9" 296x128 black/white e-paper on an SSD1680 (WeAct / Waveshare 2.9" V2,
// GDEY029T94 class), written for MeshSyd (MIT, like the rest of this repo; GxEPD2 is GPL-3.0).
//
// LVGL draws into a 1-bit frame buffer (draw()); a FreeRTOS task pushes it to the panel, so a refresh (partial
// with our own waveform: only changed pixels move; full ~1.3 s, flashes) never stalls the mesh loop. Updates are debounced
// (EPD_DEBOUNCE_MS after the last flush), skipped when the picture did not change, and every
// EPD_FULL_EVERY partial refreshes (or on request) one is a full refresh, which clears the ghosting.
// The controller's analog supply is switched off EPD_IDLE_OFF_MS after the last refresh.
#include <Arduino.h>
#include <SPI.h>
#include <lv_conf.h>   // LV_COLOR_16_SWAP

#ifndef EPD_DEBOUNCE_MS
  #define EPD_DEBOUNCE_MS 120
#endif
#ifndef EPD_FULL_EVERY
  #define EPD_FULL_EVERY 30
#endif
#ifndef EPD_PARTIAL_FRAMES
  #define EPD_PARTIAL_FRAMES 10   // partial waveform main phase, frames (Waveshare 10: 0.78 s); more = darker, slower
#endif
#ifndef EPD_HOLD_FRAMES
  #define EPD_HOLD_FRAMES 4       // the closing "hold" pulse for unchanged pixels (Waveshare 1: blacks fade)
#endif
#ifndef EPD_IDLE_OFF_MS
  #define EPD_IDLE_OFF_MS 3000
#endif
#ifndef EPD_SPI_HZ
  #define EPD_SPI_HZ 4000000    // as GxEPD2; the module hangs on jumper wires
#endif
#ifndef EPD_ROTATION
  #define EPD_ROTATION 1   // landscape 296x128 as in the bring-up sketches (GxEPD2 setRotation(1)); 3 = flipped
#endif

class EpdSSD1680 {
public:
  static const int RAM_W = 128, RAM_H = 296;          // controller RAM: x across (8 px per byte), y down
  static const int W = RAM_H, H = RAM_W;              // what LVGL sees (landscape)
  static const int FB_BYTES = RAM_W / 8 * RAM_H;      // 4736

  EpdSSD1680(int sck, int mosi, int cs, int dc, int rst, int busy)
    : _sck(sck), _mosi(mosi), _cs(cs), _dc(dc), _rst(rst), _busy(busy) {}

  bool begin();
  // LVGL area -> frame buffer. px: one lv_color16 per pixel, 'ink' decided by inkOf(). last: the frame is complete.
  void draw(int x1, int y1, int x2, int y2, const uint16_t* px, bool last);
  // The next frame LVGL completes (e.g. a new screen) goes out as a full refresh. Not the frame pending now: that
  // one is still the old screen, and the new one would then arrive as a big partial change (grey, ghosting).
  void requestFull() { xSemaphoreTake(_mx, portMAX_DELAY); _full_req = true; xSemaphoreGive(_mx); }
  void sleep();                                        // screen off: picture stays, a full refresh first if ghosted
  void wake() {}
  // Before the chip's deep sleep: let the pending frame finish (the picture stays without power), stop the task,
  // then the controller's own deep sleep (a reset wakes it, which begin() does after the board wakes).
  void shutdown();
  bool busy() const { return _refreshing; }

  // RGB565 -> black? MeshSyd's palette is dark (light text on dark cards): inverted, then thresholded, so
  // backgrounds become paper and text ink. A colour at least this bright is ink.
  static inline bool inkOf(uint16_t c) {
#if LV_COLOR_16_SWAP
    c = (uint16_t)((c >> 8) | (c << 8));   // LVGL keeps RGB565 byte-swapped for the LCD boards (lv_conf.h)
#endif
    uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    uint32_t y = (r * 8 * 77 + g * 4 * 150 + b * 8 * 29) >> 8;   // 0..255 luma
    return y >= 84;
  }

private:
  int _sck, _mosi, _cs, _dc, _rst, _busy;
  SPIClass* _spi = nullptr;
  uint8_t _fb[FB_BYTES];       // LVGL draws here (main task)
  uint8_t _tx[FB_BYTES];       // copy being sent (refresh task)
  uint8_t _shown[FB_BYTES];    // what the panel shows
  SemaphoreHandle_t _mx = nullptr;
  TaskHandle_t _th = nullptr;   // the refresh task: woken by draw()/sleep()
  bool _full_req = false, _frame_full = false;   // under _mx: requested / due with the frame in _fb
  bool _lut_partial = false;   // our partial waveform is loaded (a full refresh re-inits the controller)
  volatile bool _dirty = false, _want_full = true, _refreshing = false, _powered = false, _sleep_req = false;
  volatile uint32_t _changed_at = 0;
  uint32_t _last_refresh = 0;
  int _partials = 0;

  static void taskFn(void* self) { ((EpdSSD1680*)self)->task(); }
  void task();
  void reset();
  void init();
  uint32_t waitBusy(uint32_t timeout_ms);   // ms BUSY was high
  void cmd(uint8_t c);
  void data(const uint8_t* d, size_t n);
  void cmdData(uint8_t c, std::initializer_list<uint8_t> d);
  void loadPartialLut();
  void writeRam(uint8_t reg, const uint8_t* fb);
  void update(uint8_t mode);
  void powerOff();
  void push(bool full);
};
