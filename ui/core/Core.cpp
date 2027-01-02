// MeshSyd core (ui/core/): data, history, mesh actions and callbacks, shared by every MeshSyd view
// (ui/touch/ = CYD, desktop, Android, web; ui/pocket/ = the C6 pocket with its encoder).
// This part: globals, time helpers, prefs, power saving, the LED's timing, start-up and periodic work.
#include "meshsyd_ui.h"
#include "core.h"
#if defined(MESH_DEBUG) && defined(ENABLE_USB_INTERFACE)
  #error "MESH_DEBUG prints to Serial, which carries the USB companion protocol in this build"
#endif
#include <SPIFFS.h>
#include <algorithm>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/TxtDataHelpers.h>

lv_font_t F10, F12, F12B, F14, F16B;
UITask* g_ui = nullptr;
const unsigned long SCREEN_OFF_MS[] = { 15000, 30000, 60000, 300000, 0 };
const char* SCREEN_OFF_TXT[] = { "15 s", "30 s", "1 min", "5 min", "Never" };
static const unsigned long LED_STOP_MS[LED_STOP_N] = { 5 * 60000UL, 10 * 60000UL, 30 * 60000UL, 0 };   // 0: never
const char* LED_STOP_TXT[LED_STOP_N] = { "5 min", "10 min", "30 min", "Never" };

// ---- time helpers ----
uint32_t now_epoch() { return rtc_clock.getCurrentTime(); }
// After a reboot without the phone, ESP32RTCClock restarts at RTC_TIME_MIN (1 Mar 2026). Treat anything
// within a week of that seed as "not set": logins stamped with it are dropped by repeaters as replays.
bool clock_valid() { return now_epoch() > CLOCK_SEED + 7 * 86400UL; }

void local_tm(uint32_t epoch, struct tm* out) {
  time_t t = (time_t)epoch + (time_t)g_ui->prefs().tz_hours * 3600;
  gmtime_r(&t, out);
}

void fmt_hm_parts(uint32_t epoch, char* buf, size_t n, const char** ampm, bool secs) {
  *ampm = "";
  if (epoch < 1700000000UL) { snprintf(buf, n, "--:--"); return; }
  struct tm tm; local_tm(epoch, &tm);
  int h = tm.tm_hour;
  if (g_ui->prefs().clock_12h) { *ampm = h < 12 ? "AM" : "PM"; h = h % 12 ? h % 12 : 12; }
  if (secs) snprintf(buf, n, g_ui->prefs().clock_12h ? "%d:%02d:%02d" : "%02d:%02d:%02d", h, tm.tm_min, tm.tm_sec);
  else snprintf(buf, n, g_ui->prefs().clock_12h ? "%d:%02d" : "%02d:%02d", h, tm.tm_min);
}

void fmt_hm(uint32_t epoch, char* buf, size_t n) {
  const char* ap; fmt_hm_parts(epoch, buf, n, &ap);
  if (*ap) { size_t l = strlen(buf); snprintf(buf + l, n > l ? n - l : 0, " %s", ap); }
}

// short "when" for list rows: today -> HH:MM, this week -> weekday, else d/m
void fmt_when(uint32_t epoch, char* buf, size_t n) {
  static const char* WD[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
  if (epoch < 1700000000UL || !clock_valid()) { buf[0] = 0; return; }
  uint32_t now = now_epoch();
  struct tm a, b; local_tm(epoch, &a); local_tm(now, &b);
  if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) fmt_hm(epoch, buf, n);
  else if (now - epoch < 6 * 86400UL) snprintf(buf, n, "%s", WD[a.tm_wday]);
  else snprintf(buf, n, "%d/%d", a.tm_mday, a.tm_mon + 1);
}

void fmt_ago(uint32_t epoch, char* buf, size_t n) {
  if (epoch < 1700000000UL || !clock_valid()) { buf[0] = 0; return; }
  uint32_t d = now_epoch() > epoch ? now_epoch() - epoch : 0;
  if (d < 60) snprintf(buf, n, "now");
  else if (d < 3600) snprintf(buf, n, "%lum", (unsigned long)(d / 60));
  else if (d < 86400) snprintf(buf, n, "%luh", (unsigned long)(d / 3600));
  else snprintf(buf, n, "%lud", (unsigned long)(d / 86400));
}


// Route text like the phone app: "direct", "via yHR1", "via A › B", or "flood".
// out_path_len packs the hop count (low 6 bits) and the hash size per hop ((len >> 6) + 1).
void route_text(const ContactInfo& ci, char* buf, size_t n) {
  if (ci.out_path_len == OUT_PATH_UNKNOWN) { snprintf(buf, n, "flood"); return; }
  uint8_t hops = ci.out_path_len & 63, hsz = (ci.out_path_len >> 6) + 1;
  if (hops == 0) { snprintf(buf, n, "direct"); return; }
  size_t len = snprintf(buf, n, "via ");
  for (int i = 0; i < hops && len < n - 1; i++) {
    const uint8_t* h = &ci.out_path[i * hsz];
    char hop[24];
    ContactInfo* r = the_mesh.lookupContactByPubKey(h, hsz);
    if (r && r->name[0]) snprintf(hop, sizeof(hop), "%s", r->name);
    else if (hsz == 1) snprintf(hop, sizeof(hop), "%02X", h[0]);
    else snprintf(hop, sizeof(hop), "%02X%02X", h[0], h[1]);
    len += snprintf(buf + len, n - len, "%s%s", i ? " > " : "", hop);
  }
}

// Feeds the Home sparklines; called from loop().
void UITask::sampleHistory() {
  static unsigned long next_nf = 5000, next_bat = 5000;
  unsigned long now = millis();
  if ((long)(now - next_nf) >= 0) {
    next_nf = now + 15000;
    int nf = radio_driver.getNoiseFloor();
    if (nf < 0) _noise_hist.add(now / 1000, (int16_t)nf);
  }
  if ((long)(now - next_bat) >= 0) {
    next_bat = now + 60000;
    uint16_t mv = getBattMilliVolts();
    if (mv > 1000) _batt_hist.add(now / 1000, (int16_t)(mv > 32767 ? 32767 : mv));
  }
}

int batt_percent(uint16_t mv) {
  static const uint16_t V[] = { 3300, 3600, 3700, 3750, 3800, 3850, 3950, 4050, 4150 };
  static const uint8_t  P[] = { 0,    5,    15,   25,   40,   55,   70,   85,   100 };
  if (mv <= V[0]) return 0;
  for (int i = 1; i < 9; i++)
    if (mv <= V[i]) return P[i - 1] + (P[i] - P[i - 1]) * (mv - V[i - 1]) / (V[i] - V[i - 1]);
  return 100;
}

// =====================================================================
// prefs
// =====================================================================
void UITask::loadPrefs() {
  File f = SPIFFS.open("/meshsyd", "r");
  if (f) {
    SydPrefs p;   // fields missing from an older, shorter file keep their defaults
    if (f.read((uint8_t*)&p, sizeof(p)) >= 4 && p.magic == 0xC7) _prefs = p;
    f.close();
  }
  if (_prefs.brightness < 10) _prefs.brightness = 10;
  if (_prefs.screen_off_idx > 4) _prefs.screen_off_idx = 1;
  if (_prefs.kb_mode > 2) _prefs.kb_mode = 0;
  if (_prefs.text_size >= MESHSYD_TEXT_SIZE_N) _prefs.text_size = 5;
  if (_prefs.clock_12h > 1) _prefs.clock_12h = 0;
  if (_prefs.near_save > 2) _prefs.near_save = 0;
  if (_prefs.msg_sound > 1) _prefs.msg_sound = 1;
  if (_prefs.led_stop_idx >= LED_STOP_N) _prefs.led_stop_idx = 1;
  if (_prefs.msg_speak > 1) _prefs.msg_speak = 0;
  if (_prefs.speech_on > 1) _prefs.speech_on = 1;
  _prefs.speech_srv[sizeof(_prefs.speech_srv) - 1] = 0;
  _prefs.stt_srv[sizeof(_prefs.stt_srv) - 1] = 0;
}

void UITask::savePrefs() {
  File f = SPIFFS.open("/meshsyd", "w");
  if (f) { f.write((const uint8_t*)&_prefs, sizeof(_prefs)); f.close(); }
}

// Chat history: conversations + message ring, written a few seconds after changes.
struct HistHdr { uint32_t magic; uint16_t msg_size, conv_size, max_msgs, max_convs, head, count; };
#define HIST_MAGIC 0x4D534831   // "MSH1"

void UITask::loadHistory() {
  File f = SPIFFS.open("/meshsyd_hist", "r");
  if (!f) return;
  HistHdr h;
  bool ok = f.read((uint8_t*)&h, sizeof(h)) == sizeof(h) && h.magic == HIST_MAGIC &&
            (h.msg_size == sizeof(SydMsg) || h.msg_size == SYD_MSG_V2_SIZE || h.msg_size == SYD_MSG_V1_SIZE) &&
            h.conv_size == sizeof(SydConv) &&
            h.max_msgs >= 1 && h.max_msgs <= SYD_MAX_MSGS && h.max_convs == SYD_MAX_CONVS &&
            f.read((uint8_t*)_convs, sizeof(_convs)) == sizeof(_convs);
  if (ok) {
    memset(_msgs, 0, sizeof(SydMsg) * SYD_MAX_MSGS);
    if (h.msg_size == sizeof(SydMsg))
      ok = f.read((uint8_t*)_msgs, sizeof(SydMsg) * h.max_msgs) == sizeof(SydMsg) * h.max_msgs;
    else   // older file: shorter records (without 'hops' / 'sts'), the rest stays 0
      for (int i = 0; i < h.max_msgs && ok; i++) ok = f.read((uint8_t*)&_msgs[i], h.msg_size) == h.msg_size;
  }
  f.close();
  if (!ok) { memset(_convs, 0, sizeof(_convs)); memset(_msgs, 0, sizeof(SydMsg) * SYD_MAX_MSGS); return; }
  _msg_count = h.count > h.max_msgs ? h.max_msgs : h.count;
  if (h.max_msgs == SYD_MAX_MSGS) {
    _msg_head = h.head % SYD_MAX_MSGS;
  } else {   // a smaller ring (older build): oldest first from slot 0 in the bigger one
    int start = (h.head % h.max_msgs + h.max_msgs - _msg_count) % h.max_msgs;
    std::rotate(_msgs, _msgs + start, _msgs + h.max_msgs);
    if (_msg_count < h.max_msgs) memset(&_msgs[_msg_count], 0, sizeof(SydMsg) * (h.max_msgs - _msg_count));
    _msg_head = _msg_count % SYD_MAX_MSGS;
    historyChanged();   // rewrite in the new size
  }
  for (int i = 0; i < SYD_MAX_MSGS; i++) {           // pending states can't complete after a reboot
    if (_msgs[i].status == 1) _msgs[i].status = 4;   // was still waiting for an ACK: not confirmed
    if (_msgs[i].out) _msgs[i].tag = 0;            // received: tag 1 = a stored frequency error
  }
}

void UITask::saveHistory() {
  _save_due = 0;
  File f = SPIFFS.open("/meshsyd_hist", "w");
  if (!f) return;
  HistHdr h = { HIST_MAGIC, sizeof(SydMsg), sizeof(SydConv), SYD_MAX_MSGS, SYD_MAX_CONVS, _msg_head, _msg_count };
  f.write((const uint8_t*)&h, sizeof(h));
  f.write((const uint8_t*)_convs, sizeof(_convs));
  f.write((const uint8_t*)_msgs, sizeof(SydMsg) * SYD_MAX_MSGS);
  f.close();
#ifdef MESHSYD_FEED
  if (_relays_dirty) { relaysSave(); _relays_dirty = false; }
#endif
}

void UITask::applyBrightness() {
  if (_screen_on) display.gfx()->setBrightness(UI_BRIGHTNESS(_prefs.brightness));
}

unsigned long UITask::screenOffMillis() const {
#ifdef MESHSYD_HOST
  return 0;   // Android, desktop, browser: the device sleeps by its own settings; the app doesn't go dark by itself
#else
  return SCREEN_OFF_MS[_prefs.screen_off_idx];
#endif
}

// ---- power saving while dark ----
// The radio, mesh and BLE keep running; only the UI goes quiet. With the screen off the CPU drops to
// MESHSYD_DARK_MHZ (80 MHz keeps BLE, SPI and the APB clock unchanged), and loop() yields 1 ms per pass
// so the idle task can halt the core between radio events. 0 disables the clock change.
#ifndef MESHSYD_DARK_MHZ
  #define MESHSYD_DARK_MHZ 80
#endif
static uint32_t g_full_mhz = 0;
#ifdef MESHSYD_LIGHT_SLEEP
void meshsyd_power_ui_active(bool on);   // the variant: screen on holds the chip awake, dark lets it light-sleep
#endif
static void cpu_clock(bool dark) {
#ifdef MESHSYD_LIGHT_SLEEP
  meshsyd_power_ui_active(!dark);
#endif
#if MESHSYD_DARK_MHZ > 0
  if (!g_full_mhz) g_full_mhz = getCpuFrequencyMhz();
  uint32_t want = dark ? MESHSYD_DARK_MHZ : g_full_mhz;
  if (want > g_full_mhz) want = g_full_mhz;
  if (getCpuFrequencyMhz() != want) {
    setCpuFrequencyMhz(want);
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: CPU %lu MHz\n", (unsigned long)getCpuFrequencyMhz());
#endif
  }
#endif
}

#ifdef MESHSYD_HOST
bool UITask::bleConnected() const { return hasConnection(); }   // (the apps show no PIN)
#else
bool meshsyd_ble_connected();   // companion/main.cpp
bool UITask::bleConnected() const { return meshsyd_ble_connected(); }
#endif

void UITask::screenOff() {
  if (!_screen_on) return;
  _screen_on = false;
  display.gfx()->setBrightness(0);
  parkScreen();
#ifdef MESHSYD_PANEL_SLEEP
  display.gfx()->sleep();     // panel controller sleep-in (no touch controller shares it on this board)
#endif
  cpu_clock(true);
}

void UITask::wake() {
  _last_touch = millis();
  if (!_screen_on) {
    cpu_clock(false);         // full speed before the redraw
#ifdef MESHSYD_PANEL_SLEEP
    display.gfx()->wakeup();
#endif
    _screen_on = true;
    _wake_pending = true;   // loop() redraws first, then lights the backlight (no stale frame)
  }
}

void UITask::onTouchActivity() {
  if (!_screen_on) { wake(); _swallow_touch = true; }
  _last_touch = millis();
}

bool UITask::consumeWakeTouch() { return _swallow_touch; }
void UITask::endWakeTouch() { _swallow_touch = false; }

// ---- message LED timing (the colour output, ledSet(), lives in each view)
void UITask::ledFlash(uint8_t color, uint8_t count) {
  if (!_prefs.msg_led) return;
  _led_color = color;
  _led_steps = count * 2;
  _led_next = millis();
}

void UITask::msgNotify(bool dm) {
#ifdef MESHSYD_BOARD_SOUND
  static unsigned long last = 0;   // several at once (a room's backlog): one sound
  if (_prefs.msg_sound && (!last || millis() - last > 3000)) { last = millis(); meshsyd_board_sound(dm); }
#endif
  ledFlash(dm ? LED_AMBER : LED_GREEN, 3);
  _led_remind = _led_msg = millis();
  _led_quiet = false;
}

void UITask::msgSpeak(const SydConv& c, const char* sender, const char* text) {
#ifdef MESHSYD_BOARD_SPEECH
  if (_prefs.msg_speak && _prefs.speechReady() && meshsyd_wifi_up()) sayMsg(c, sender, text);   // (else the sound and the light still tell)
#endif
}
void UITask::sayMsg(const SydConv& c, const char* sender, const char* text) {
#ifdef MESHSYD_BOARD_SPEECH
  char b[SYD_MSG_LEN + 80];
  const bool who = sender && sender[0];
  if (c.is_channel) snprintf(b, sizeof(b), "%s%s%s: %s", who ? sender : "", who ? " on " : "", c.name, text);
  else snprintf(b, sizeof(b), "%s says: %s", who ? sender : c.name, text);
  meshsyd_say(_prefs.speech_srv, b);
#endif
}

void UITask::ledLoop(unsigned long now) {
  if (_led_steps) {
    if (now >= _led_next) {
      bool on = _led_steps % 2 == 0;
      ledSet(on ? _led_color : 0);
      _led_next = now + (on ? 70 : 150);
      _led_steps--;
    }
    return;
  }
  // reminder while anything is unread: one short blink every 5 s (amber if a direct message is waiting), until
  // the chosen time after the last new message (Settings > Notifications)
  const unsigned long stop = LED_STOP_MS[_prefs.led_stop_idx];
  if (stop && !_led_quiet && now - _led_msg > stop) _led_quiet = true;
  if (_prefs.msg_led && !_led_quiet && now - _led_remind > 5000) {
    _led_remind = now;
    bool dm = false, any = false;
    for (int i = 0; i < SYD_MAX_CONVS; i++)
      if (_convs[i].used && _convs[i].unread) { any = true; if (!_convs[i].is_channel) dm = true; }
    if (any) ledFlash(dm ? LED_AMBER : LED_GREEN, 1);
  }
}

// =====================================================================
// shared start-up and periodic work (called from each view's begin() / loop())
// =====================================================================
// Desktop/Android offline (a node's saved data, no link): anything that would talk to the node says so.
bool UITask::offline() const {
#ifdef MESHSYD_HOST
  return the_mesh.uiOffline();
#else
  return false;
#endif
}
bool UITask::noLink() {
  if (!offline() || rptMode()) return false;
  toast("Offline \xC2\xB7 no node connected");
  return true;
}

void UITask::coreBegin(DisplayDriver* disp, SensorManager* sensors, NodePrefs* node_prefs) {
  g_ui = this;
#ifndef MESHSYD_HOST
  the_mesh.setUiEvents(this);   // companion/MyMesh: login / status results, echoes, paths, every packet
#endif
  _display = disp;
  _sensors = sensors;
  _node_prefs = node_prefs;
  loadPrefs();
#ifdef MESHSYD_NEAR_SAVE
  the_mesh.uiSetNearSave(_prefs.near_save);
#endif
  if (rtc_hw_trusted) the_mesh.clock_trusted = true;   // a running DS3231 beats drifting repeater clocks
  loadPasswords();
  loadIgnored();
  loadNames();

  makeFonts();

  _msgs = (SydMsg*)calloc(SYD_MAX_MSGS, sizeof(SydMsg));
  if (_msgs) loadHistory();
#ifdef MESHSYD_FEED
  relaysLoad();
#endif
  archScan();
  int h;   // a preview left from messages lost before the archive (48-message ring): drop it
  for (int c = 0; c < SYD_MAX_CONVS; c++)
    if (_convs[c].used && _convs[c].last[0] && convView(c, 1, &h, nullptr) == 0) convRefreshLast(c);
}

// The text fonts with the icons as fallback (icons inline in labels). Again after a density change.
void UITask::makeFonts() {
  F10 = inter_10;   F10.fallback = &icons_14;
  F12 = inter_12;   F12.fallback = &icons_14;
  F12B = inter_12b; F12B.fallback = &icons_14;
  F14 = inter_14;   F14.fallback = &icons_14;
  F16B = inter_16b; F16B.fallback = &icons_18;
}

void UITask::coreTick(unsigned long now) {
  telemetryModeCheck();
  if (_save_due && now > _save_due) saveHistory();
  // archive recycling: a minute after start (the clock may be set by then), then every 6 hours
  if (_arch_recycle_ms ? now - _arch_recycle_ms > 6UL * 3600 * 1000 : now > 60000) { _arch_recycle_ms = now; archRecycle(); }
  retryTick(now);
  // a channel message of ours turns "not heard" 30 s after sending if no repeater echoed it: redraw then
  if (_meta_due && (long)(now - _meta_due) >= 0) { _meta_due = 0; if (_screen == SydScreen::Conversation) _dirty = true; }
  if (_login_pending && now > _login_deadline) {
    _login_pending = false;
    snprintf(_login_msg, sizeof(_login_msg), "No reply. Wrong password, or node out of reach.");
    show(SydScreen::Login);
  }
  if (_status_pending && now > _status_deadline) { _status_pending = false; toast("No status reply"); _dirty = true; }
  if (_nb_pending && now > _nb_deadline) { _nb_pending = false; toast("No neighbors reply"); _dirty = true; }
  if (_nbk_pending && now > _nbk_deadline) { _nbk_pending = false; toast("No reply from the repeater"); _dirty = true; }
  if (_cli_pending && now > _cli_deadline) { _cli_pending = false; consoleAppend("", "(no reply)"); }
  if (_sen_pending && now > _sen_deadline) { _sen_pending = 0; toast("No reply from the sensor"); _dirty = true; }
  if (_trace_tag && now > _trace_deadline) {
    _trace_tag = 0;
    snprintf(_trace_result, sizeof(_trace_result), "No reply%s", traceNoReply());
    if (_obs_tag && !_obs_ping) { _obs_failed = true; obsRefresh(); }
    if (_screen == SydScreen::PathEdit) _dirty = true;
  }
  if (_tm_state == 1 && now > _tm_deadline) {
    _tm_state = 3;
    if (_screen == SydScreen::Telemetry || _screen == SydScreen::Sensor) _dirty = true;
  }
  if (_ping_tag && now > _ping_deadline) {
    _ping_tag = 0;
    snprintf(_ping_result, sizeof(_ping_result), "No reply");
    if (_obs_tag && _obs_ping) { _obs_failed = true; obsRefresh(); }
    if (_screen == SydScreen::ContactDetail) _dirty = true;
  }
  // The app adds and removes contacts over the companion protocol without telling the UI: watch the count.
  int nc = the_mesh.getNumContacts();
  if (nc != _last_ncontacts) {
    if (_last_ncontacts >= 0 && (_screen == SydScreen::Contacts || _screen == SydScreen::Home)) _dirty = true;
    _last_ncontacts = nc;
  }
#ifdef MESHSYD_NEAR_SAVE
  // power save near a repeater turned on / off: Home shows the TX power, Settings the state
  static bool ns_was = false;
  if (the_mesh.uiNearSaveActive() != ns_was) {
    ns_was = !ns_was;
    if (_screen == SydScreen::Home || _screen == SydScreen::Settings) _dirty = true;
  }
#endif
  // minute tick refreshes clocks / "ago" labels
  uint32_t minute = now_epoch() / 60;
  if (minute != _last_minute) {
    _last_minute = minute;
    if (_screen == SydScreen::Home || _screen == SydScreen::Chats) _dirty = true;
  }
}

bool UITask::stillWaiting(bool pending, const char* what) {
  if (!pending) return false;
  char t[64]; snprintf(t, sizeof(t), "Still waiting for %s\xE2\x80\xA6", what);
  toast(t);
  return true;
}

void UITask::cancelWait(Wait w) {
  switch (w) {
    case Wait::Login:       _login_pending = false; break;
    case Wait::Status:      _status_pending = false; break;
    case Wait::Neighbors:   _nb_pending = false; break;
    case Wait::NeighborKey: _nbk_pending = false; break;
    case Wait::Cli:         if (_cli_pending) { _cli_pending = false; consoleAppend("", "(cancelled)"); } break;
    case Wait::Telemetry:   if (_tm_state == 1) _tm_state = 0; break;
    case Wait::Sensor:      _sen_pending = 0; break;
    case Wait::Ping:
      _ping_tag = 0; _ping_result[0] = 0;
      if (_obs_tag && _obs_ping) _obs_tag = 0;
      break;
    case Wait::Trace:
      _trace_tag = 0; _trace_result[0] = 0;
      if (_obs_tag && !_obs_ping) _obs_tag = 0;
      break;
  }
  _dirty = true;
}

bool UITask::cancelScreenWait() {
  bool login = _login_pending && memcmp(_admin_pub, _detail_pub, 6) == 0;
  Wait w;
  switch (_screen) {
    case SydScreen::ContactDetail:
      if (login) w = Wait::Login; else if (_ping_tag) w = Wait::Ping; else return false;
      break;
    case SydScreen::Status:    if (!_status_pending) return false; w = Wait::Status; break;
    case SydScreen::Neighbors:
      if (_nb_pending) w = Wait::Neighbors; else if (_nbk_pending) w = Wait::NeighborKey; else return false;
      break;
    case SydScreen::Telemetry: if (_tm_state != 1) return false; w = Wait::Telemetry; break;
    case SydScreen::Console:   if (!_cli_pending) return false; w = Wait::Cli; break;
    case SydScreen::Sensor:    if (!_sen_pending) return false; w = Wait::Sensor; break;
    case SydScreen::PathEdit:  if (!_pe_trace || !_trace_tag) return false; w = Wait::Trace; break;
    default: return false;
  }
  cancelWait(w);
  toast("Cancelled");
  return true;
}
