// Debug build only: drive the device over its serial port, one command a line. Never in a release build: "wifi" and
// "feed" change settings without anyone at the screen.
//   shot              "SHOT <w> <h>\n" and the screen, RGB565 big-endian
//   tap <x> <y>       type <text>       enter       scroll <dy>       home       back
//   wifi <base64 name> <base64 password>       feed <field 0..7> <base64 value>       feedon <0|1> <0|1> (feed, observer)
//   tz <hours>        UTC offset
//   sf <n>            another spreading factor until a restart or "sf 0", not saved: deaf, to test the MQTT feed alone
//   gps               its state, no position
//   stat              memory, Wi-Fi, MQTT
//   beep <0|1>        the new-message sound (channel, direct)
//   say <text>        read aloud, by the server set; hush = stop
//   mic <0|1>         the microphone key up, down; stt <server> = where voice typing goes
//   clip              the last microphone recording
//   cmd <text>        as if said: a voice command
//   msg <0|1> <text>  a pretended new message (channel, direct): sound, light, read aloud; nothing stored
//   speech <0|1> [server]     read new messages aloud
#ifdef MESHSYD_DEVTOOLS
#include <Arduino.h>
#include <Wire.h>
#include <mbedtls/base64.h>
#include <esp_heap_caps.h>
#include <lvgl.h>
#include "target.h"
#include "MyMesh.h"

extern uint16_t* g_dev_shot;
extern int16_t g_dev_tap[2];

static String b64(const char* s) {
  unsigned char b[160]; size_t n = 0;
  if (mbedtls_base64_decode(b, sizeof(b) - 1, &n, (const unsigned char*)s, strlen(s)) != 0) return "";
  b[n] = 0;
  return String((const char*)b);
}

static void command(char* l) {
  char* arg = strchr(l, ' ');
  if (arg) *arg++ = 0; else arg = l + strlen(l);
  char* arg2 = strchr(arg, ' ');
  if (!strcmp(l, "shot")) {
    ui_task.inputWake();
    g_dev_shot = (uint16_t*)heap_caps_calloc(320 * 240, 2, MALLOC_CAP_SPIRAM);
    if (!g_dev_shot) return;
    lv_obj_invalidate(lv_scr_act()); lv_obj_invalidate(lv_layer_top());
    lv_refr_now(NULL);
    Serial.printf("SHOT 320 240\n");
    const uint8_t* p = (const uint8_t*)g_dev_shot;
    for (size_t o = 0; o < 320 * 240 * 2; ) { size_t w = Serial.write(p + o, min((size_t)1024, 320 * 240 * 2 - o)); if (!w) delay(1); o += w; }
    free(g_dev_shot); g_dev_shot = nullptr;
  } else if (!strcmp(l, "tap") && arg2) { ui_task.inputWake(); g_dev_tap[0] = atoi(arg); g_dev_tap[1] = atoi(arg2); }
  else if (!strcmp(l, "type")) ui_task.typeText(arg);
  else if (!strcmp(l, "enter")) ui_task.textKey(UITask::TK_ENTER);
  else if (!strcmp(l, "scroll")) ui_task.scrollBy(atoi(arg));
  else if (!strcmp(l, "home")) { ui_task.inputWake(); ui_task.show(SydScreen::Home); }
  else if (!strcmp(l, "gps")) { char d[160]; sensors.getLocationProvider()->formatDiagnostics(d, sizeof(d)); sensors.status(l, 60); Serial.printf("GPS %s | %s | clock from GPS %d, trusted %d\n", l, d, sensors.clockSet(), the_mesh.clock_trusted); }
  else if (!strcmp(l, "tz")) { ui_task.prefs().tz_hours = atoi(arg); ui_task.prefsChanged(); }
  else if (!strcmp(l, "sf")) { NodePrefs* p = the_mesh.getNodePrefs(); int sf = atoi(arg); radio_driver.setParams(p->freq, p->bw, sf ? sf : p->sf, p->cr); }
  else if (!strcmp(l, "kbraw")) {   // does the keyboard have the matrix mode (0x03; 0x04 = back)? Its state for <arg> s
    Wire.beginTransmission(0x55); Wire.write(0x03); int rc = Wire.endTransmission();
    uint8_t last[5] = { 1, 1, 1, 1, 1 };
    for (uint32_t t = millis(); millis() - t < (uint32_t)max(1, atoi(arg)) * 1000; delay(20)) {
      uint8_t b[5] = {}; int n = Wire.requestFrom(0x55, 5);
      for (int i = 0; i < 5; i++) b[i] = Wire.read();
      if (memcmp(b, last, 5)) { memcpy(last, b, 5); Serial.printf("RAW rc %d n %d: %02X %02X %02X %02X %02X\n", rc, n, b[0], b[1], b[2], b[3], b[4]); }
    }
    Wire.beginTransmission(0x55); Wire.write(0x04); Wire.endTransmission();
  }
  else if (!strcmp(l, "back")) ui_task.goBack();
  else if (!strcmp(l, "beep")) meshsyd_board_sound(atoi(arg));
#ifdef MESHSYD_BOARD_SPEECH
  else if (!strcmp(l, "say")) meshsyd_say(ui_task.prefs().speech_srv, arg);
  else if (!strcmp(l, "msg") && arg2) { *arg2++ = 0; ui_task.devMsg(atoi(arg), arg2); }
  else if (!strcmp(l, "mic")) ui_task.micKey(atoi(arg));
  else if (!strcmp(l, "clip")) {   // "CLIP <samples>\n" and the last recording, 16-bit little-endian
    extern int16_t* g_dev_pcm; extern uint32_t g_dev_pcm_n;
    Serial.printf("CLIP %u\n", (unsigned)g_dev_pcm_n);
    for (size_t o = 0; o < g_dev_pcm_n * 2; ) { size_t w = Serial.write((const uint8_t*)g_dev_pcm + o, min((size_t)1024, g_dev_pcm_n * 2 - o)); if (!w) delay(1); o += w; }
  }
  else if (!strcmp(l, "cmd")) ui_task.voiceCommand(arg);
  else if (!strcmp(l, "stt")) { snprintf(ui_task.prefs().stt_srv, sizeof(ui_task.prefs().stt_srv), "%s", arg); ui_task.prefsChanged(); }
  else if (!strcmp(l, "hush")) meshsyd_say_stop();
  else if (!strcmp(l, "speech")) {
    if (arg2) snprintf(ui_task.prefs().speech_srv, sizeof(ui_task.prefs().speech_srv), "%s", arg2 + 1);
    ui_task.prefs().msg_speak = atoi(arg) ? 1 : 0; ui_task.prefsChanged();
  }
#endif
#ifdef MESHSYD_WIFI
  else if (!strcmp(l, "wifi") && arg2) { *arg2++ = 0; meshsyd_wifi_set(b64(arg).c_str(), b64(arg2).c_str()); meshsyd_wifi_enable(true); }
  else if (!strcmp(l, "feed") && arg2) { *arg2++ = 0; meshsyd_feed_set(atoi(arg), b64(arg2).c_str()); }
  else if (!strcmp(l, "feedon") && arg2) { meshsyd_feed_enable(atoi(arg)); meshsyd_feed_set_observe(atoi(arg2)); }
  else if (!strcmp(l, "stat")) {
    char w[80], f[160]; meshsyd_wifi_status(w, sizeof(w), false); meshsyd_feed_line(f, sizeof(f));
    Serial.printf("RADIO received %u, errors %u, rssi %.1f, noise %d\n", (unsigned)radio_driver.getPacketsRecv(), (unsigned)radio_driver.getPacketsRecvErrors(),
                  radio_driver.getCurrentRSSI(), radio_driver.getNoiseFloor());
    Serial.printf("STAT up %lu s, internal free %u min %u largest %u, psram free %u | wifi %s | mqtt %s\n", millis() / 1000,
                  heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                  heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), heap_caps_get_free_size(MALLOC_CAP_SPIRAM), w, f);
  }
#endif
}

void devtools_loop() {
  static char line[400]; static size_t n = 0;
  static uint32_t tap_ms = 0;
  if (g_dev_tap[0] >= 0) { if (!tap_ms) tap_ms = millis(); else if (millis() - tap_ms > 90) { g_dev_tap[0] = -1; tap_ms = 0; } }
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') { line[n] = 0; n = 0; command(line); memset(line, 0, sizeof(line)); return; }
    if (c != '\r' && n < sizeof(line) - 1) line[n++] = c;
  }
}
#endif
