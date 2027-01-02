// T-Deck keyboard and trackball, for the touch view (ui/touch/Shell.cpp calls these: MESHSYD_BOARD_INPUT, MESHSYD_BOARD_LED).
// The keyboard is a small ESP32-C3 at I2C 0x55: a one-byte read gives the key pressed since the last read (ASCII, shift
// and symbols already applied) or 0; writing {0x01, level} sets its backlight.
#include <Arduino.h>
#include <Wire.h>
#include "target.h"

#define KB_ADDR 0x55
#define KB_POLL_MS 25
#define BALL_STEP 28   // pixels scrolled per trackball step

static volatile uint8_t g_up, g_down, g_left, g_right;
static void IRAM_ATTR ball_up()    { g_up++; }
static void IRAM_ATTR ball_down()  { g_down++; }
static void IRAM_ATTR ball_left()  { g_left++; }
static void IRAM_ATTR ball_right() { g_right++; }

static int take(volatile uint8_t& c) { noInterrupts(); int n = c; c = 0; interrupts(); return n; }

#ifdef MESHSYD_BOARD_SPEECH
// The microphone key alone gives no character, so its state comes from the keyboard's raw mode (its firmware of June 2025
// or later): write 3, read the matrix, write 4. Typed characters still wait for the normal read.
static void mic_key() {
  static bool down = false, raw = false;
  uint8_t b[5] = {};
  if (ui_task.micKeyWanted()) {
    Wire.beginTransmission(KB_ADDR); Wire.write(0x03); raw = Wire.endTransmission() == 0;
    if (raw && Wire.requestFrom(KB_ADDR, 5) == 5) for (auto& v : b) v = Wire.read();
  }
  if (raw) { Wire.beginTransmission(KB_ADDR); Wire.write(0x04); raw = Wire.endTransmission() != 0; }   // (failed: again next time)
  bool now = b[0] == 0x40 && !b[1] && !b[2] && !b[3] && !b[4];   // it, and no sym (sym + mic = 0)
  if (now != down) { down = now; ui_task.micKey(now); }
}
#endif

static void begin_input() {
  static const struct { uint8_t pin; void (*isr)(); } BALL[] = {
    { PIN_BALL_UP, ball_up }, { PIN_BALL_DOWN, ball_down }, { PIN_BALL_LEFT, ball_left }, { PIN_BALL_RIGHT, ball_right },
  };
  for (auto& b : BALL) { pinMode(b.pin, INPUT_PULLUP); attachInterrupt(b.pin, b.isr, FALLING); }
#ifdef MESH_DEBUG
  lgfx::touch_point_t t[3];   // panel (portrait) -> screen: expect x = raw y, y = 239 - raw x
  t[0].x = 0; t[0].y = 0; t[1].x = 239; t[1].y = 0; t[2].x = 0; t[2].y = 319;
  display.gfx()->convertRawXY(t, 3);
  Serial.printf("T-Deck: touch 0x%02X, raw 0,0 > %d,%d  239,0 > %d,%d  0,319 > %d,%d\n", display.touchAddress(),
                t[0].x, t[0].y, t[1].x, t[1].y, t[2].x, t[2].y);
  Wire.beginTransmission(KB_ADDR);
  Serial.printf("T-Deck: keyboard %s, psram %u, battery %u mV\n", Wire.endTransmission() == 0 ? "ok" : "no answer",
                ESP.getPsramSize(), board.getBattMilliVolts());
#endif
  ui_task.setHardwareKeyboard(true);   // no on-screen keyboard
}

#ifdef MESHSYD_DEVTOOLS
void devtools_loop();
#endif

void meshsyd_board_input() {
#ifdef MESHSYD_DEVTOOLS
  devtools_loop();
#endif
  static bool begun = false;
  if (!begun) { begun = true; begin_input(); }
  int dy = take(g_down) - take(g_up), dx = take(g_right) - take(g_left);

  static uint32_t next = 0;
  uint8_t key = 0;
  uint32_t now = millis();
  if ((int32_t)(now - next) >= 0) {
    next = now + KB_POLL_MS;
    if (Wire.requestFrom(KB_ADDR, 1) == 1) key = Wire.read();
    else next = now + 1000;   // not up yet
    if (key == 0xFF) key = 0;
#ifdef MESHSYD_DEVTOOLS
    if (key) Serial.printf("KEY 0x%02X\n", key);
#endif
  }
#ifdef MESHSYD_BOARD_SPEECH
  static uint32_t mic_next = 0;
  if ((int32_t)(now - mic_next) >= 0 && now - (next - KB_POLL_MS) < 2) { mic_next = now + 50; mic_key(); }   // right after a normal read
#endif
  if (!key && !dx && !dy) return;
  if (ui_task.inputWake()) return;   // dark: it only wakes the screen

#ifdef MESHSYD_OFFLINE_MAP
  if (ui_task.screen() == SydScreen::OfflineMap) {   // the ball moves the map; I / O zoom in / out
    ui_task.mapInput(dx * BALL_STEP, dy * BALL_STEP, key == 'i' ? 1 : key == 'o' ? -1 : 0);
    return;
  }
#endif
  if (dy) ui_task.scrollBy(dy * BALL_STEP);
  if (dx && ui_task.textInputActive())
    for (int i = abs(dx); i > 0; i--) ui_task.textKey(dx < 0 ? UITask::TK_LEFT : UITask::TK_RIGHT);
  if (key == 0x08 || key == 0x7F) { if (ui_task.textInputActive()) ui_task.textKey(UITask::TK_BACKSPACE); }
  else if (key == '\r' || key == '\n') { if (ui_task.textInputActive()) ui_task.textKey(UITask::TK_ENTER); }
  else if (key >= 0x20 && key < 0x7F) { char t[2] = { (char)key, 0 }; ui_task.typeText(t); }
}

// New-message alert: the keyboard's backlight (one colour, so amber / green look the same)
void meshsyd_board_led(uint8_t color) {
  static uint8_t shown = 0xFF;
  uint8_t level = color ? 160 : 0;
  if (level == shown) return;
  Wire.beginTransmission(KB_ADDR);
  Wire.write(0x01); Wire.write(level);
  if (Wire.endTransmission() == 0) shown = level;
}
