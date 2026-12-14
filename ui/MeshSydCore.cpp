// MeshSyd core: data, history, mesh actions and callbacks. Shared by every MeshSyd view
// (ui-cyd/UITask.cpp = CYD touch, ui-cyd/pocket/UIPocket.cpp = C6 pocket + encoder).
#include "meshsyd_ui.h"
#if defined(MESH_DEBUG) && defined(ENABLE_USB_INTERFACE)
  #error "MESH_DEBUG prints to Serial, which carries the USB companion protocol in this build"
#endif
#include <SPIFFS.h>
#include <algorithm>
#ifdef MESHSYD_HOST
#include <dirent.h>
#endif
#include <helpers/AdvertDataHelpers.h>
#include <helpers/TxtDataHelpers.h>
// base64.hpp is header-only (non-inline); BaseChatMesh.cpp already compiles it, so just declare what we use
unsigned int decode_base64(const unsigned char input[], unsigned char output[]);
unsigned int decode_base64_length(const unsigned char input[]);

lv_font_t F10, F12, F12B, F14, F16B;
UITask* g_ui = nullptr;
const unsigned long SCREEN_OFF_MS[] = { 15000, 30000, 60000, 300000, 0 };
const char* SCREEN_OFF_TXT[] = { "15 s", "30 s", "1 min", "5 min", "Never" };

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
    CydPrefs p;   // fields missing from an older, shorter file keep their defaults
    if (f.read((uint8_t*)&p, sizeof(p)) >= 4 && p.magic == 0xC7) _prefs = p;
    f.close();
  }
  if (_prefs.brightness < 10) _prefs.brightness = 10;
  if (_prefs.screen_off_idx > 4) _prefs.screen_off_idx = 1;
  if (_prefs.kb_mode > 2) _prefs.kb_mode = 0;
  if (_prefs.text_size >= MESHSYD_TEXT_SIZE_N) _prefs.text_size = 5;
  if (_prefs.clock_12h > 1) _prefs.clock_12h = 0;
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
            (h.msg_size == sizeof(CydMsg) || h.msg_size == CYD_MSG_V2_SIZE || h.msg_size == CYD_MSG_V1_SIZE) &&
            h.conv_size == sizeof(CydConv) &&
            h.max_msgs >= 1 && h.max_msgs <= CYD_MAX_MSGS && h.max_convs == CYD_MAX_CONVS &&
            f.read((uint8_t*)_convs, sizeof(_convs)) == sizeof(_convs);
  if (ok) {
    memset(_msgs, 0, sizeof(CydMsg) * CYD_MAX_MSGS);
    if (h.msg_size == sizeof(CydMsg))
      ok = f.read((uint8_t*)_msgs, sizeof(CydMsg) * h.max_msgs) == sizeof(CydMsg) * h.max_msgs;
    else   // older file: shorter records (without 'hops' / 'sts'), the rest stays 0
      for (int i = 0; i < h.max_msgs && ok; i++) ok = f.read((uint8_t*)&_msgs[i], h.msg_size) == h.msg_size;
  }
  f.close();
  if (!ok) { memset(_convs, 0, sizeof(_convs)); memset(_msgs, 0, sizeof(CydMsg) * CYD_MAX_MSGS); return; }
  _msg_count = h.count > h.max_msgs ? h.max_msgs : h.count;
  if (h.max_msgs == CYD_MAX_MSGS) {
    _msg_head = h.head % CYD_MAX_MSGS;
  } else {   // a smaller ring (older build): oldest first from slot 0 in the bigger one
    int start = (h.head % h.max_msgs + h.max_msgs - _msg_count) % h.max_msgs;
    std::rotate(_msgs, _msgs + start, _msgs + h.max_msgs);
    if (_msg_count < h.max_msgs) memset(&_msgs[_msg_count], 0, sizeof(CydMsg) * (h.max_msgs - _msg_count));
    _msg_head = _msg_count % CYD_MAX_MSGS;
    historyChanged();   // rewrite in the new size
  }
  for (int i = 0; i < CYD_MAX_MSGS; i++) {           // pending states can't complete after a reboot
    if (_msgs[i].status == 1) _msgs[i].status = 4;   // was still waiting for an ACK: not confirmed
    if (_msgs[i].out) _msgs[i].tag = 0;            // received: tag 1 = a stored frequency error
  }
}

void UITask::saveHistory() {
  _save_due = 0;
  File f = SPIFFS.open("/meshsyd_hist", "w");
  if (!f) return;
  HistHdr h = { HIST_MAGIC, sizeof(CydMsg), sizeof(CydConv), CYD_MAX_MSGS, CYD_MAX_CONVS, _msg_head, _msg_count };
  f.write((const uint8_t*)&h, sizeof(h));
  f.write((const uint8_t*)_convs, sizeof(_convs));
  f.write((const uint8_t*)_msgs, sizeof(CydMsg) * CYD_MAX_MSGS);
  f.close();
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
static void cpu_clock(bool dark) {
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

void UITask::screenOff() {
  if (!_screen_on) return;
  _screen_on = false;
  display.gfx()->setBrightness(0);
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
  // reminder while anything is unread: one short blink every 5 s (amber if a direct message is waiting)
  if (_prefs.msg_led && now - _led_remind > 5000) {
    _led_remind = now;
    bool dm = false, any = false;
    for (int i = 0; i < CYD_MAX_CONVS; i++)
      if (_convs[i].used && _convs[i].unread) { any = true; if (!_convs[i].is_channel) dm = true; }
    if (any) ledFlash(dm ? LED_AMBER : LED_GREEN, 1);
  }
}

// =====================================================================
// data
// =====================================================================
int UITask::findOrAddChannelConv(int chan_idx, const char* name) {
  int free_i = -1;
  for (int i = 0; i < CYD_MAX_CONVS; i++) {
    if (_convs[i].used && _convs[i].is_channel && _convs[i].chan_idx == chan_idx) {
      if (name && name[0]) strncpy(_convs[i].name, name, sizeof(_convs[i].name) - 1);
      return i;
    }
    if (!_convs[i].used && free_i < 0) free_i = i;
  }
  if (free_i < 0) return -1;
  CydConv& c = _convs[free_i];
  archRemoveConv(free_i);   // a slot reused: not the old chat's archive
  memset(&c, 0, sizeof(c));
  c.used = 1; c.is_channel = 1; c.chan_idx = chan_idx;
  strncpy(c.name, (name && name[0]) ? name : "Channel", sizeof(c.name) - 1);
  return free_i;
}

int UITask::findOrAddContactConv(const ContactInfo& ci) {
  int free_i = -1, oldest = -1;
  for (int i = 0; i < CYD_MAX_CONVS; i++) {
    if (_convs[i].used && !_convs[i].is_channel && memcmp(_convs[i].pub_prefix, ci.id.pub_key, 6) == 0) {
      strncpy(_convs[i].name, ci.name, sizeof(_convs[i].name) - 1);
      return i;
    }
    if (!_convs[i].used && free_i < 0) free_i = i;
    if (_convs[i].used && !_convs[i].is_channel && (oldest < 0 || _convs[i].last_ts < _convs[oldest].last_ts)) oldest = i;
  }
  int k = free_i >= 0 ? free_i : oldest;
  if (k < 0) return -1;
  CydConv& c = _convs[k];
  archRemoveConv(k);   // a slot reused: not the old chat's archive
  memset(&c, 0, sizeof(c));
  c.used = 1; c.is_channel = 0; c.type = ci.type;
  memcpy(c.pub_prefix, ci.id.pub_key, 6);
  strncpy(c.name, ci.name, sizeof(c.name) - 1);
  return k;
}

void UITask::refreshChannels() {
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails cd;
    if (the_mesh.getChannel(i, cd) && cd.name[0]) findOrAddChannelConv(i, cd.name);
  }
}

// Conversation preview line ("You: ...", "Sender: ...") and time from one message.
static void conv_set_last(CydConv& c, const CydMsg& m) {
  c.last_ts = m.ts;
  if (m.out) snprintf(c.last, sizeof(c.last), "You: %s", m.text);
  else if (c.is_channel && m.sender[0]) snprintf(c.last, sizeof(c.last), "%s: %s", m.sender, m.text);
  else snprintf(c.last, sizeof(c.last), "%s", m.text);
}

void UITask::addMsg(int conv, bool out, const char* sender, const char* text, uint32_t ts, uint32_t ack, uint8_t status, bool quiet) {
  if (conv < 0) return;
  if (_msg_count == CYD_MAX_MSGS) {
    makeRoom();
    if (_msgs[_msg_head].conv < CYD_MAX_CONVS) archAppend(_msgs[_msg_head]);   // to flash, not lost
  }
  CydMsg& m = _msgs[_msg_head];
  _msg_head = (_msg_head + 1) % CYD_MAX_MSGS;
  if (_msg_count < CYD_MAX_MSGS) _msg_count++;
  memset(&m, 0, sizeof(m));
  m.ts = ts; m.ack = ack; m.conv = conv; m.out = out; m.status = status;
  strncpy(m.sender, sender ? sender : "", sizeof(m.sender) - 1);
  strncpy(m.text, text, sizeof(m.text) - 1);

  CydConv& c = _convs[conv];
  conv_set_last(c, m);
  bool viewing = _screen_on && (_screen == CydScreen::Conversation || _screen == CydScreen::Compose) && _open_conv == conv;
  if (!out && !viewing && !quiet && !c.muted) {
    c.unread++;
    ledFlash(c.is_channel ? LED_GREEN : LED_AMBER, 3);
    _led_remind = millis();
  }
  _dirty = true;
  historyChanged();
}

// ---- deleting history (local only) ----
// A deleted message stays in the ring as an empty slot owned by no conversation (conv 0xFF), so ring order
// and the saved file layout don't change; new messages overwrite it in turn.
void UITask::dropMsg(int slot) {
  CydMsg& m = _msgs[slot];
  if (m.out && m.tag)   // stop a DM still being retried: deleting it means "don't send"
    for (auto& r : _retry) if (r.tag == m.tag) r.tag = 0;
  memset(&m, 0, sizeof(m));
  m.conv = 0xFF;
}

// The ring is full and the next message overwrites the oldest slot (_msg_head). Rather than always moving out the
// oldest message (with the MQTT feed a busy channel would push every quiet chat out of RAM), free a deleted slot
// if there is one, else archive the oldest message of the chat holding the most. The messages older than it move
// one slot newer, so the oldest slot is free and ring order stays chronological. Quiet chats keep their newest
// messages in RAM (Details, ACKs); within each chat the archive stays older than the ring.
void UITask::makeRoom() {
  const int N = CYD_MAX_MSGS, start = _msg_head;
  uint16_t cnt[CYD_MAX_CONVS] = {};
  int victim = -1;
  for (int i = 0; i < N; i++) {
    uint8_t c = _msgs[(start + i) % N].conv;
    if (c >= CYD_MAX_CONVS) { victim = i; break; }
    cnt[c]++;
  }
  if (victim < 0) {
    int hog = 0;
    for (int c = 1; c < CYD_MAX_CONVS; c++) if (cnt[c] > cnt[hog]) hog = c;
    for (int i = 0; i < N; i++) if (_msgs[(start + i) % N].conv == hog) { victim = i; break; }
  }
  if (victim <= 0) return;   // the oldest slot goes anyway (addMsg archives it)
  CydMsg& v = _msgs[(start + victim) % N];
  if (v.conv < CYD_MAX_CONVS) archAppend(v);
  if (v.out && v.tag)        // stop a DM still being retried
    for (auto& r : _retry) if (r.tag == v.tag) r.tag = 0;
  for (int i = victim; i > 0; i--) _msgs[(start + i) % N] = _msgs[(start + i - 1) % N];
  _msgs[start].conv = 0xFF;  // moved one newer: free, not archived again
  if (_info_slot >= 0) {     // the message Details shows may have moved
    int p = (_info_slot - start + N) % N;
    if (p < victim) _info_slot = (_info_slot + 1) % N;
  }
}

int UITask::findMsg(int slot, uint32_t ts) const {
  if (slot >= CYD_MAX_MSGS) { const CydMsg* m = msgAt(slot); return m && m->ts == ts ? slot : -1; }
  if (slot < 0) return -1;
  if (_msgs[slot].conv < CYD_MAX_CONVS && _msgs[slot].ts == ts) return slot;
  int next = (slot + 1) % CYD_MAX_MSGS;
  if (_msgs[next].conv < CYD_MAX_CONVS && _msgs[next].ts == ts) return next;
  return -1;
}

// ---- message archive (flash) ----
// The RAM ring keeps the newest messages (live state: ACKs, echoes, MQTT matching). A message pushed out of it is
// appended to its conversation's archive: chunk files of ARCH_CHUNK records, "/msaCC_SSSSS" (conversation slot,
// chunk sequence). Whole chunks are dropped: when every message in one is over ARCH_DAYS old, or when the
// flash runs low (oldest chunk of all first). Deleting one message marks its record (conv = 0xFF) in place.
// Archived messages are addressed by handles >= CYD_MAX_MSGS (conversation, chunk, record), see msgAt().
#define ARCH_CHUNK 64
#define ARCH_DAYS 30
#define ARCH_MAGIC 0x4D534131   // "MSA1"
struct ArchHdr { uint32_t magic; uint16_t rec_size, conv; };

static File s_arch_f;           // the chunk last read (kept open)
static int s_arch_f_key = -1;   // conv * 65536 + seq
static CydMsg s_arch_tmp;       // msgAt() of an archived message

static void arch_path(int conv, int seq, char* p, size_t n) { snprintf(p, n, "/msa%02d_%05d", conv, seq); }
static void arch_close() { if (s_arch_f_key >= 0) { s_arch_f.close(); s_arch_f_key = -1; } }
static int arch_handle(int conv, int seq, int idx) { return CYD_MAX_MSGS + ((conv * 65536 + seq) * ARCH_CHUNK + idx); }
static void arch_split(int h, int& conv, int& seq, int& idx) {
  h -= CYD_MAX_MSGS; idx = h % ARCH_CHUNK; h /= ARCH_CHUNK; seq = h % 65536; conv = h / 65536;
}
static size_t fs_low() {   // free flash to keep (contacts and the ring file are rewritten whole)
#ifdef MESHSYD_HOST
  return 0;
#else
  size_t t = SPIFFS.totalBytes(), r = t / 4;
  return r < 128 * 1024 ? 128 * 1024 : r;
#endif
}
static size_t fs_free() {
#ifdef MESHSYD_HOST
  return SIZE_MAX;
#else
  size_t t = SPIFFS.totalBytes(), u = SPIFFS.usedBytes();
  return u < t ? t - u : 0;
#endif
}

// Open chunk (cached for reads); false if missing or written by another build (record size differs).
static bool arch_open(int conv, int seq) {
  int key = conv * 65536 + seq;
  if (s_arch_f_key == key) return true;
  arch_close();
  char p[24]; arch_path(conv, seq, p, sizeof(p));
  s_arch_f = SPIFFS.open(p, "r");
  if (!s_arch_f) return false;
  ArchHdr h;
  if (s_arch_f.read((uint8_t*)&h, sizeof(h)) != sizeof(h) || h.magic != ARCH_MAGIC || h.rec_size != sizeof(CydMsg)) {
    s_arch_f.close(); return false;
  }
  s_arch_f_key = key;
  return true;
}
static int arch_recs() { size_t sz = s_arch_f.size(); return sz > sizeof(ArchHdr) ? (int)((sz - sizeof(ArchHdr)) / sizeof(CydMsg)) : 0; }
static bool arch_rec(int idx, CydMsg& m) {
  return s_arch_f.seek(sizeof(ArchHdr) + (size_t)idx * sizeof(CydMsg)) &&
         s_arch_f.read((uint8_t*)&m, sizeof(m)) == sizeof(m);
}

// Which chunks exist: from the file names.
void UITask::archScan() {
  memset(_arch_first, 0, sizeof(_arch_first)); memset(_arch_last, 0, sizeof(_arch_last));
  memset(_arch_any, 0, sizeof(_arch_any));
  auto note = [this](const char* name) {
    if (*name == '/') name++;
    int conv, seq;
    if (sscanf(name, "msa%2d_%5d", &conv, &seq) != 2 || conv < 0 || conv >= CYD_MAX_CONVS) return;
    if (!_arch_any[conv]) { _arch_any[conv] = 1; _arch_first[conv] = _arch_last[conv] = seq; return; }
    if (seq < _arch_first[conv]) _arch_first[conv] = seq;
    if (seq > _arch_last[conv]) _arch_last[conv] = seq;
  };
#ifdef MESHSYD_HOST
  std::string dir = SPIFFS.full("/");
  if (DIR* d = opendir(dir.c_str())) {
    while (struct dirent* e = readdir(d)) note(e->d_name);
    closedir(d);
  }
#else
  File root = SPIFFS.open("/");
  for (File f = root.openNextFile(); f; f = root.openNextFile()) { note(f.name()); f.close(); }
  root.close();
#endif
  for (int c = 0; c < CYD_MAX_CONVS; c++) if (_arch_any[c] && !_convs[c].used) archRemoveConv(c);   // stale
}

void UITask::archRemoveConv(int conv) {
  if (conv < 0 || conv >= CYD_MAX_CONVS || !_arch_any[conv]) return;
  arch_close();
  char p[24];
  for (int s = _arch_first[conv]; s <= _arch_last[conv]; s++) { arch_path(conv, s, p, sizeof(p)); SPIFFS.remove(p); }
  _arch_any[conv] = 0;
}

// Drop the chunk whose first message is the oldest of all. False if there is none.
bool UITask::archDropOldest() {
  int best = -1; uint32_t best_ts = 0;
  CydMsg m;
  for (int c = 0; c < CYD_MAX_CONVS; c++) {
    if (!_arch_any[c]) continue;
    uint32_t ts = 0;   // unreadable chunk: oldest
    if (arch_open(c, _arch_first[c]) && arch_recs() > 0 && arch_rec(0, m)) ts = m.ts;
    if (best < 0 || ts < best_ts) { best = c; best_ts = ts; }
  }
  if (best < 0) return false;
  archDropFirst(best);
  return true;
}

void UITask::archDropFirst(int conv) {
  arch_close();
  char p[24]; arch_path(conv, _arch_first[conv], p, sizeof(p));
  SPIFFS.remove(p);
  if (_arch_first[conv] >= _arch_last[conv]) _arch_any[conv] = 0;
  else _arch_first[conv]++;
}

void UITask::archAppend(const CydMsg& msg) {
  int conv = msg.conv;
  if (conv >= CYD_MAX_CONVS || !_convs[conv].used) return;
  CydMsg m = msg;
  if (m.status == 1) m.status = 4;   // still waiting for an ACK: it can't arrive for an archived message
  int n = ARCH_CHUNK;                // records in the last chunk (unreadable: start a new one)
  if (_arch_any[conv] && arch_open(conv, _arch_last[conv])) {
    n = arch_recs();
    CydMsg prev;   // after a restart the saved ring can still hold the message archived just before
    if (n > 0 && arch_rec(n - 1, prev) && memcmp(&prev, &m, sizeof(m)) == 0) return;
  }
  for (int i = 0; i < 64 && fs_free() < fs_low() + sizeof(CydMsg) + 2048; i++)   // full: oldest chunks go
    if (!archDropOldest()) break;
  arch_close();
  bool have = _arch_any[conv], fresh = !have || n >= ARCH_CHUNK;
  int seq = have && fresh ? _arch_last[conv] + 1 : _arch_last[conv];   // none left: reuse the number
  if (seq > 65535) return;
  char p[24]; arch_path(conv, seq, p, sizeof(p));
  File f = SPIFFS.open(p, fresh ? "w" : "a");
  if (!f) return;
  if (fresh) { ArchHdr h = { ARCH_MAGIC, (uint16_t)sizeof(CydMsg), (uint16_t)conv }; f.write((const uint8_t*)&h, sizeof(h)); }
  f.write((const uint8_t*)&m, sizeof(m));
  f.close();
  if (!have) { _arch_any[conv] = 1; _arch_first[conv] = seq; }
  _arch_last[conv] = seq;
}

bool UITask::archRead(int h, CydMsg& m) const {
  int conv, seq, idx; arch_split(h, conv, seq, idx);
  if (conv >= CYD_MAX_CONVS || !_arch_any[conv] || seq < _arch_first[conv] || seq > _arch_last[conv]) return false;
  return arch_open(conv, seq) && idx < arch_recs() && arch_rec(idx, m) && m.conv == conv;
}

bool UITask::archMark(int h, uint32_t ts) {
  CydMsg m;
  if (!archRead(h, m) || m.ts != ts) return false;
  int conv, seq, idx; arch_split(h, conv, seq, idx);
  arch_close();
  char p[24]; arch_path(conv, seq, p, sizeof(p));
  File f = SPIFFS.open(p, "r+");
  if (!f) return false;
  m.conv = 0xFF;
  bool ok = f.seek(sizeof(ArchHdr) + (size_t)idx * sizeof(CydMsg)) && f.write((const uint8_t*)&m, sizeof(m)) == sizeof(m);
  f.close();
  return ok;
}

// Every ARCH_DAYS: drop chunks (and ring messages) older than that. The cut-off never runs ahead of the newest
// message, so a clock set wrongly into the future can't wipe the history; an unset clock skips it.
void UITask::archRecycle() {
  uint32_t now = rtc_clock.getCurrentTime();
  if (now < 1772323200UL) return;   // 2026-03-01: clock not set
  uint32_t newest = 0;
  for (int i = 0; i < CYD_MAX_MSGS; i++) if (_msgs[i].conv < CYD_MAX_CONVS && _msgs[i].ts > newest) newest = _msgs[i].ts;
  CydMsg m;
  for (int c = 0; c < CYD_MAX_CONVS; c++)
    if (_arch_any[c] && arch_open(c, _arch_last[c]) && arch_recs() > 0 && arch_rec(arch_recs() - 1, m) && m.ts > newest) newest = m.ts;
  if (!newest) return;
  uint32_t cut = (newest < now ? newest : now) - ARCH_DAYS * 86400UL;
  for (int c = 0; c < CYD_MAX_CONVS; c++) {
    while (_arch_any[c]) {   // a chunk goes when its newest record is past the cut-off
      if (arch_open(c, _arch_first[c]) && arch_recs() > 0 && arch_rec(arch_recs() - 1, m) && m.ts >= cut) break;
      archDropFirst(c);
    }
  }
  bool changed = false;
  for (int i = 0; i < CYD_MAX_MSGS; i++)
    if (_msgs[i].conv < CYD_MAX_CONVS && _msgs[i].ts < cut && !(_msgs[i].out && _msgs[i].status == 1)) {
      int c = _msgs[i].conv; dropMsg(i); convRefreshLast(c); changed = true;
    }
  if (changed) { _dirty = true; historyChanged(); }
}

// The newest 'max' messages of a conversation, oldest first: archived ones (handles) then the ring's (slots).
int UITask::convView(int conv, int max, int* out, bool* more) const {
  int n = 0;
  if (more) *more = false;
  int start = (_msg_head + CYD_MAX_MSGS - _msg_count) % CYD_MAX_MSGS;
  for (int i = _msg_count - 1; i >= 0; i--) {
    int slot = (start + i) % CYD_MAX_MSGS;
    if (_msgs[slot].conv != conv) continue;
    if (n == max) { if (more) *more = true; goto done; }
    out[n++] = slot;
  }
  if (conv >= 0 && conv < CYD_MAX_CONVS && _arch_any[conv]) {
    for (int s = _arch_last[conv]; s >= _arch_first[conv]; s--) {
      if (!arch_open(conv, s)) continue;
      int recs = arch_recs(), live[ARCH_CHUNK], k = 0;
      CydMsg m;
      for (int j = 0; j < recs && j < ARCH_CHUNK; j++) if (arch_rec(j, m) && m.conv == conv) live[k++] = j;
      while (k > 0) {
        if (n == max) { if (more) *more = true; goto done; }
        out[n++] = arch_handle(conv, s, live[--k]);
      }
    }
  }
done:
  for (int i = 0, j = n - 1; i < j; i++, j--) { int t = out[i]; out[i] = out[j]; out[j] = t; }
  return n;
}

const CydMsg* UITask::msgAt(int h) const {
  if (h >= 0 && h < CYD_MAX_MSGS) return &_msgs[h];
  if (h >= CYD_MAX_MSGS && archRead(h, s_arch_tmp)) return &s_arch_tmp;
  return nullptr;
}

void UITask::convRefreshLast(int conv) {
  CydConv& c = _convs[conv];
  int start = (_msg_head + CYD_MAX_MSGS - _msg_count) % CYD_MAX_MSGS;
  for (int i = _msg_count - 1; i >= 0; i--) {
    const CydMsg& m = _msgs[(start + i) % CYD_MAX_MSGS];
    if (m.conv == conv) { conv_set_last(c, m); return; }
  }
  int h;
  if (convView(conv, 1, &h, nullptr) == 1) { const CydMsg* m = msgAt(h); if (m) { conv_set_last(c, *m); return; } }
  c.last[0] = 0;
  c.last_ts = 0;   // empty chats sort last
  c.unread = 0;
}

bool UITask::deleteMsg(int slot, uint32_t ts) {
  slot = findMsg(slot, ts);
  if (slot < 0) return false;
  if (slot >= CYD_MAX_MSGS) {
    int conv = msgAt(slot)->conv;
    if (!archMark(slot, ts)) return false;
    convRefreshLast(conv);
    _dirty = true; historyChanged();
    return true;
  }
  CydMsg& m = _msgs[slot];
  int conv = m.conv;
  dropMsg(slot);
  convRefreshLast(conv);
  _dirty = true; historyChanged();
  return true;
}

int UITask::convMsgCount(int conv) const {
  int n = 0;
  for (int i = 0; i < _msg_count; i++) if (_msgs[i].conv == conv) n++;
  if (conv >= 0 && conv < CYD_MAX_CONVS && _arch_any[conv]) {
    CydMsg m;
    for (int s = _arch_first[conv]; s <= _arch_last[conv]; s++)
      if (arch_open(conv, s)) for (int j = 0, r = arch_recs(); j < r; j++) if (arch_rec(j, m) && m.conv == conv) n++;
  }
  return n;
}

void UITask::clearConversation(int conv) {
  if (conv < 0 || conv >= CYD_MAX_CONVS) return;
  for (int i = 0; i < CYD_MAX_MSGS; i++) if (_msgs[i].conv == conv) dropMsg(i);
  archRemoveConv(conv);
  convRefreshLast(conv);
  _dirty = true; historyChanged();
}

int UITask::totalUnread() const {
  int n = 0;
  for (int i = 0; i < CYD_MAX_CONVS; i++) if (_convs[i].used) n += _convs[i].unread;
  return n;
}

// ---- mesh listener ----
// The newest message (just received): how it got here, for its Details.
void UITask::noteArrival(const mesh::Packet* pkt) {
  if (!pkt || !_msg_count) return;
  CydMsg& m = _msgs[(_msg_head + CYD_MAX_MSGS - 1) % CYD_MAX_MSGS];
  m.route = pkt->isRouteDirect() ? 2 : 1;
  m.hops = pkt->isRouteDirect() ? 0 : pkt->getPathHashCount() + 1;
  float s = pkt->getSNR() * 4;
  m.snr4 = (int8_t)(s > 127 ? 127 : s < -128 ? -128 : s);
  m.tag = 0;
#ifndef MESHSYD_HOST
  float fe = radio_driver.getLastFreqError();   // of whoever transmitted it last (sender or last repeater)
  if (!isnan(fe)) { m.ack = (uint32_t)(int32_t)lroundf(fe); m.tag = 1; historyChanged(); }
#endif
}

void UITask::heardAdd(uint32_t tag, uint8_t kind, uint8_t path_len, const uint8_t* hop, int8_t snr4, int8_t rssi) {
  if (!tag) return;
  CydHeard& h = _heard[_heard_head];
  _heard_head = (_heard_head + 1) % CYD_MAX_HEARD;
  memset(&h, 0, sizeof(h));
  h.tag = tag; h.ms = millis(); h.kind = kind; h.path_len = path_len; h.snr4 = snr4; h.rssi = rssi;
  h.fei = CYD_FEI_NONE;
#ifndef MESHSYD_HOST
  float fe = radio_driver.getLastFreqError();
  if (kind == HE_ECHO && !isnan(fe)) h.fei = (int16_t)(fe > 32000 ? 32000 : fe < -32000 ? -32000 : lroundf(fe));
#endif
  if (hop) memcpy(h.hop, hop, 2);
}

// A repeater re-sent one of our packets: note who (the last hop of its path), how far, how loud.
void UITask::onEchoPacket(uint32_t ui_tag, const mesh::Packet* pkt) {
  uint8_t n = pkt->getPathHashCount(), hsz = pkt->getPathHashSize();
  uint8_t hop[2] = { 0, 0 };
  if (n) memcpy(hop, &pkt->path[(n - 1) * hsz], hsz >= 2 ? 2 : 1);
#ifdef MESHSYD_HOST
  float s = pkt->getSNR() * 4, r = pkt->rssi;   // from the node's rx log
#else
  float s = pkt->getSNR() * 4, r = radio_driver.getLastRSSI();
#endif
  heardAdd(ui_tag, HE_ECHO, pkt->path_len, hop, (int8_t)(s > 127 ? 127 : s < -128 ? -128 : s),
           (int8_t)(r < -128 ? -128 : r > 0 ? 0 : r));
}

#ifndef MESHSYD_HOST
// Who put this packet on the air: the last repeater of a flood, else the originator of a
// zero-hop packet (advert key, or the 1-byte source hash when exactly one contact matches).
static bool unique_contact_by_hash(const uint8_t* h, uint8_t hsz, uint8_t out[6]) {
  int found = 0;
  ContactInfo c;
  for (int i = 0, n = the_mesh.getNumContacts(); i < n && found < 2; i++)
    if (the_mesh.getContactByIdx(i, c) && memcmp(c.id.pub_key, h, hsz) == 0) { if (!found) memcpy(out, c.id.pub_key, 6); found++; }
  return found == 1;
}
#endif

void UITask::onRxPacket(const mesh::Packet* pkt) {
#ifndef MESHSYD_HOST
  uint8_t pt = pkt->getPayloadType();
  if (pt == PAYLOAD_TYPE_ADVERT || pt == PAYLOAD_TYPE_TRACE) {
    float s4 = pkt->getSNR() * 4;
    onOverheard(pt, pkt->path_len, pkt->path, pkt->payload, pkt->payload_len, (int8_t)(s4 > 127 ? 127 : s4 < -128 ? -128 : s4));
  }
  float fe = radio_driver.getLastFreqError();
  if (isnan(fe)) return;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: rx type %u %s hops %u snr %.1f fei %.0f Hz\n", pkt->getPayloadType(),
                pkt->isRouteFlood() ? "flood" : "direct", pkt->getPathHashCount(), pkt->getSNR(), fe);
#endif
  uint8_t who[6];
  uint8_t n = pkt->getPathHashCount(), hsz = pkt->getPathHashSize(), t = pkt->getPayloadType();
  bool ok = false;
  if (pkt->isRouteFlood() && n) ok = unique_contact_by_hash(&pkt->path[(n - 1) * hsz], hsz, who);
  else if (pkt->isRouteFlood() || n == 0) {   // zero hops: from the originator
    if (t == PAYLOAD_TYPE_ADVERT && pkt->payload_len >= 6) { memcpy(who, pkt->payload, 6); ok = the_mesh.lookupContactByPubKey(who, 6) != nullptr; }
    else if (t == PAYLOAD_TYPE_ANON_REQ && pkt->payload_len >= 7) { memcpy(who, pkt->payload + 1, 6); ok = the_mesh.lookupContactByPubKey(who, 6) != nullptr; }
    else if ((t == PAYLOAD_TYPE_REQ || t == PAYLOAD_TYPE_RESPONSE || t == PAYLOAD_TYPE_TXT_MSG || t == PAYLOAD_TYPE_PATH) &&
             pkt->payload_len >= 2) {
      // a direct packet at its last hop came from the node itself only if we reach it directly
      ok = unique_contact_by_hash(&pkt->payload[1], 1, who);
      if (ok && pkt->isRouteDirect()) { ContactInfo* c = the_mesh.lookupContactByPubKey(who, 6); ok = c && c->out_path_len == 0; }
    }
  }
  if (!ok) return;
  feiAdd(who, fe);
#endif
}

void UITask::feiAdd(const uint8_t who[6], float fe) {
#ifndef MESHSYD_HOST
  if (isnan(fe)) return;
  if (!_fei) { _fei = (CydFei*)calloc(CYD_FEI_SLOTS, sizeof(CydFei)); if (!_fei) return; }
  CydFei* s = nullptr; CydFei* old = &_fei[0];
  for (int i = 0; i < CYD_FEI_SLOTS; i++) {
    if (_fei[i].n && memcmp(_fei[i].pub, who, 6) == 0) { s = &_fei[i]; break; }
    if (!_fei[i].n) { if (old->n) old = &_fei[i]; } else if (old->n && _fei[i].at < old->at) old = &_fei[i];
  }
  if (!s) { s = old; memset(s, 0, sizeof(*s)); memcpy(s->pub, who, 6); }
  int32_t hz = (int32_t)lroundf(fe);
  if (s->n >= 200) { s->sum -= s->sum / s->n; s->n--; }   // keep a long-ish running mean
  s->sum += hz; s->n++; s->last = hz; s->at = millis();
#endif
}

static void fmt_fei(int32_t v, char* b, size_t m) {
  if (v > -1000 && v < 1000) snprintf(b, m, "%+ld Hz", (long)v); else snprintf(b, m, "%+.1f kHz", v / 1000.0f);
}

bool UITask::freqError(const uint8_t* pub, char* buf, size_t n, bool compact) const {
  if (!_fei) return false;
  for (int i = 0; i < CYD_FEI_SLOTS; i++) {
    const CydFei& s = _fei[i];
    if (!s.n || memcmp(s.pub, pub, 6) != 0) continue;
    char l[16], a[16];
    fmt_fei(s.last, l, sizeof(l));
    fmt_fei((int32_t)lroundf(s.sum / (float)s.n), a, sizeof(a));
    if (s.n == 1) snprintf(buf, n, "%s", l);
    else if (compact) snprintf(buf, n, "avg %s", a);
    else snprintf(buf, n, "%s (avg %s)", l, a);
    return true;
  }
  return false;
}

void UITask::showMsgInfo(int slot) {
  const CydMsg* m = msgAt(slot);
  if (!m) return;
  _info_slot = slot; _info_ts = m->ts;
  show(CydScreen::MsgInfo);
}

static void hop_name(const uint8_t* h, uint8_t hsz, char* buf, size_t n) {
  ContactInfo* r = the_mesh.lookupContactByPubKey(h, hsz);
  if (r && r->name[0]) snprintf(buf, n, "%s", r->name);
  else if (hsz == 1) snprintf(buf, n, "%02X", h[0]);
  else snprintf(buf, n, "%02X%02X", h[0], h[1]);
}

int UITask::msgInfo(char (*lines)[96], uint8_t* kinds, int max) const {
  const CydMsg* m = msgAt(_info_slot);
  if (!m || m->ts != _info_ts || max < 3) return 0;
  const CydConv& c = _convs[m->conv];
  int n = 0;
  char hm[12]; fmt_hm(m->ts, hm, sizeof(hm));
  if (!m->out) {
    kinds[n] = 0;
    if (m->route == 1 && m->hops) snprintf(lines[n++], 96, "Received %s \xC2\xB7 by flood, %u hop%s", hm, m->hops - 1, m->hops == 2 ? "" : "s");
    else if (m->route == 1) snprintf(lines[n++], 96, "Received %s \xC2\xB7 by flood", hm);
    else if (m->route == 2) snprintf(lines[n++], 96, "Received %s \xC2\xB7 by a direct route", hm);
    else if (m->route == 3) snprintf(lines[n++], 96, "Received %s via MQTT \xC2\xB7 our radio missed it", hm);
    else snprintf(lines[n++], 96, "Received %s", hm);
    if (m->snr4) { kinds[n] = 0; snprintf(lines[n++], 96, "SNR %.1f dB", m->snr4 / 4.0f); }
    if (m->tag == 1 && n < max) {
      char f[16]; fmt_fei((int32_t)m->ack, f, sizeof(f));
      kinds[n] = 0;
      snprintf(lines[n++], 96, "Freq error %s \xC2\xB7 %s", f, m->route == 1 && m->hops > 1 ? "of the last repeater" : m->route == 1 ? "of the sender" : "of the last hop");
    }
#ifdef MESHSYD_HOST
    if (c.is_channel) n = seenLines(m, lines, kinds, n, max);
#endif
    return n;
  }
  static const char* RT[] = { "", "auto route", "direct (zero hop)", "flood" };
  kinds[n] = 0;
  if (c.is_channel) snprintf(lines[n++], 96, "Sent %s to %s", hm, c.name);
  else snprintf(lines[n++], 96, "Sent %s \xC2\xB7 %s", hm, m->route <= 3 ? RT[m->route] : "");
  kinds[n] = 0;
  if (m->status == 3) snprintf(lines[n++], 96, "Failed to send");
  else if (c.is_channel) snprintf(lines[n++], 96, "Heard %u repeat%s", m->echoes, m->echoes == 1 ? "" : "s");
  else if (m->status == 2 && m->hops == 1) snprintf(lines[n++], 96, "Delivered \xE2\x9C\x93 \xC2\xB7 direct");
  else if (m->status == 2 && m->hops) snprintf(lines[n++], 96, "Delivered \xE2\x9C\x93 \xC2\xB7 %u hop%s", m->hops - 1, m->hops == 2 ? "" : "s");
  else if (m->status == 2) snprintf(lines[n++], 96, "Delivered \xE2\x9C\x93");
  else if (m->status == 4) snprintf(lines[n++], 96, "Not confirmed after %u attempt%s", m->attempts, m->attempts == 1 ? "" : "s");
  else snprintf(lines[n++], 96, "Sending\xE2\x80\xA6");
  // the history, oldest first
  uint32_t t0 = 0; bool any = false;
  for (int i = 0; i < CYD_MAX_HEARD && n < max; i++) {
    const CydHeard& h = _heard[(_heard_head + i) % CYD_MAX_HEARD];
    if (!m->tag || h.tag != m->tag) continue;
    if (!any) { t0 = h.ms; any = true; }
    char at[16]; unsigned long d = h.ms - t0; snprintf(at, sizeof(at), "+%lu.%lu s", d / 1000, d % 1000 / 100);
    if (h.kind == HE_SENT) {
      kinds[n] = 1;
      if (c.is_channel) snprintf(lines[n++], 96, "%s  Sent (flood)", at);
      else if (h.path_len == OUT_PATH_UNKNOWN) snprintf(lines[n++], 96, "%s  Attempt \xC2\xB7 flood", at);
      else if ((h.path_len & 63) == 0) snprintf(lines[n++], 96, "%s  Attempt \xC2\xB7 zero hop", at);
      else snprintf(lines[n++], 96, "%s  Attempt \xC2\xB7 path, %u hop%s", at, h.path_len & 63, (h.path_len & 63) == 1 ? "" : "s");
    } else if (h.kind == HE_ECHO) {
      kinds[n] = 2;
      uint8_t hops = h.path_len & 63, hsz = (h.path_len >> 6) + 1;
      char who[32] = "a repeater";
      if (hops) hop_name(h.hop, hsz > 2 ? 2 : hsz, who, sizeof(who));
      char f[24] = "";
      if (h.fei != CYD_FEI_NONE) { strcpy(f, " \xC2\xB7 "); fmt_fei(h.fei, f + strlen(f), sizeof(f) - strlen(f)); }
      snprintf(lines[n++], 96, "%s  Repeated by %s \xC2\xB7 %u hop%s \xC2\xB7 SNR %.1f \xC2\xB7 %d dBm%s",
               at, who, hops, hops == 1 ? "" : "s", h.snr4 / 4.0f, h.rssi, f);
    } else {
      kinds[n] = 3;
      if (h.path_len == OUT_PATH_UNKNOWN) snprintf(lines[n++], 96, "%s  ACK received", at);
      else snprintf(lines[n++], 96, "%s  ACK \xC2\xB7 %u hop%s", at, h.path_len, h.path_len == 1 ? "" : "s");
    }
  }
#ifdef MESHSYD_HOST
  if (c.is_channel) n = seenLines(m, lines, kinds, n, max);   // observers that reported it (MQTT)
#endif
  if (!any && n < max) { kinds[n] = 0; snprintf(lines[n++], 96, "Repeats and attempts are kept until the device restarts."); }
  return n;
}
void UITask::onDiscoveredContact(ContactInfo& contact, bool is_new, uint8_t path_len, const uint8_t* path) {
  nameHeard(contact.id.pub_key, contact.name);
  // Clock not set yet (no phone since reboot): adopt the advert timestamp of a node whose clock looks sane.
  uint32_t ts = contact.last_advert_timestamp;
  if (!clock_valid() && ts > CLOCK_SEED + 7 * 86400UL && ts < 2208988800UL /* 2040 */) {
    rtc_clock.setCurrentTime(ts);
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: clock set from %s advert: %lu\n", contact.name, (unsigned long)ts);
#endif
    toast("Clock set from the mesh");
  }
  // Boot time may be stale (RTC chip or ESP32 backup). Until the phone, the user or the mesh confirms it,
  // collect advert-clock offsets heard since boot; once two agree, adopt their time, even backward.
  static int32_t offs[8]; static int noffs = 0;
  if (!the_mesh.clock_trusted && ts > CLOCK_SEED + 7 * 86400UL && ts < 2208988800UL) {
    offs[noffs % 8] = (int32_t)(ts - now_epoch());
    Serial.printf("MeshSyd: advert clock offset %ld s (%s)\n", (long)offs[noffs % 8], contact.name);
    noffs++;
    int n = noffs < 8 ? noffs : 8;
    if (n >= 3) {
      int32_t srt[8]; memcpy(srt, offs, sizeof(srt));
      for (int i = 1; i < n; i++) { int32_t v = srt[i]; int j = i - 1; while (j >= 0 && srt[j] > v) { srt[j + 1] = srt[j]; j--; } srt[j + 1] = v; }
      int32_t med = srt[n / 2];
      int agree = 0;
      for (int i = 0; i < n; i++) if (abs(srt[i] - med) <= 120) agree++;
      if (agree >= 3) {
        if (abs(med) > 60) {
          rtc_clock.setCurrentTime(now_epoch() + med);
          Serial.printf("MeshSyd: clock corrected by %ld s from mesh (%d nodes)\n", (long)med, agree);
          toast("Clock corrected from the mesh");
        }
        the_mesh.clock_trusted = true;
      }
    }
  }
  if (is_new && contact.name[0]) {
    char t[64];
    const char* kind = contact.type == ADV_TYPE_REPEATER ? "repeater" : contact.type == ADV_TYPE_ROOM ? "room" :
                       contact.type == ADV_TYPE_SENSOR ? "sensor" : "contact";
    snprintf(t, sizeof(t), "New %s: %s", kind, contact.name);
    logEvent(EV_CONTACT, t);
  }
  _dirty = true;
}


void UITask::onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) {
  if (txt_type == TXT_TYPE_CLI_DATA) {
    if (memcmp(from.id.pub_key, _admin_pub, 6) == 0) { _cli_pending = false; consoleAppend("", text); }
    return;
  }
  if (txt_type != TXT_TYPE_PLAIN && txt_type != TXT_TYPE_SIGNED_PLAIN) return;
  if (isIgnored(from.id.pub_key)) return;   // ACKed by the core already; just not shown
  // A sender's retry (its ACK from us got lost) arrives as a new packet with the same timestamp and text.
  // The core still ACKs it; we just don't show it twice.
  {
    struct Seen { uint8_t pub[4]; uint32_t ts; uint32_t h; };
    static Seen seen[12]; static uint8_t seen_next = 0;
    uint32_t h = 2166136261u;
    for (const char* c = text; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (auto& e : seen)
      if (e.ts == sender_timestamp && e.h == h && memcmp(e.pub, from.id.pub_key, 4) == 0) {
#ifdef MESH_DEBUG
        Serial.printf("MeshSyd: duplicate DM from %s (sender retry) ignored\n", from.name);
#endif
        return;
      }
    Seen& n = seen[seen_next]; seen_next = (seen_next + 1) % 12;
    memcpy(n.pub, from.id.pub_key, 4); n.ts = sender_timestamp; n.h = h;
  }
  int k = findOrAddContactConv(from);
  if (txt_type == TXT_TYPE_SIGNED_PLAIN && from.type == ADV_TYPE_ROOM) {   // a room post: who wrote it, and when
    const uint8_t* a = the_mesh.uiLastSigner();
    char who[24];   // an unknown author stays a key, named when the chat is drawn once we hear their advert
    const char* nm = nameForKey(a, 4);
    if (nm) snprintf(who, sizeof(who), "%s", nm);
    else snprintf(who, sizeof(who), "%02X%02X%02X%02X", a[0], a[1], a[2], a[3]);
    // posts we missed come in a row at login: their own time (the room's clock), not when they arrived
    addMsg(k, false, who, text, sender_timestamp > CLOCK_SEED ? sender_timestamp : now_epoch(), 0, 0);
  } else
  addMsg(k, false, from.name, text, clock_valid() ? now_epoch() : sender_timestamp, 0, 0);
  noteArrival(pkt);
  if (convMuted(k)) return;
#ifdef MESHSYD_HOST
  meshsyd_notify(from.name, text);
#endif
  wake();
}

void UITask::onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& cd, const char* text) {
  int idx = -1;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails x;
    if (the_mesh.getChannel(i, x) && memcmp(x.channel.hash, cd.channel.hash, sizeof(x.channel.hash)) == 0) { idx = i; break; }
  }
  int k = findOrAddChannelConv(idx < 0 ? 0 : idx, cd.name);
  // channel text arrives as "Sender: message"
  char sender[24] = "";
  const char* body = text;
  const char* sep = strstr(text, ": ");
  if (sep && sep - text < (int)sizeof(sender)) {
    memcpy(sender, text, sep - text); sender[sep - text] = 0;
    body = sep + 2;
  }
  if (ignoredSender(sender)) return;
#ifdef MESHSYD_HOST
  if (pkt && pkt->remote) { feedChannelMsg(k, sender, body, pkt); return; }
  if (feedPromote(k, sender, body, pkt)) {   // the feed brought it first; now our radio has it too
    if (!convMuted(k)) {   // a radio message like any other: notify (the feed copy was quiet)
      char line[CYD_MSG_LEN + 32]; snprintf(line, sizeof(line), "%s%s%s", sender, sender[0] ? ": " : "", body);
      meshsyd_notify(cd.name, line);
      wake();
    }
    return;
  }
#endif
  addMsg(k, false, sender, body, now_epoch(), 0, 0);
  if (convMuted(k)) {   // stored, nothing else
#ifdef MESHSYD_HOST
    if (pkt) _msgs[(_msg_head + CYD_MAX_MSGS - 1) % CYD_MAX_MSGS].sts = pkt->sent_ts;
#endif
    noteArrival(pkt);
    return;
  }
#ifdef MESHSYD_HOST
  if (pkt) _msgs[(_msg_head + CYD_MAX_MSGS - 1) % CYD_MAX_MSGS].sts = pkt->sent_ts;
  {
    char title[64]; snprintf(title, sizeof(title), "%s", cd.name);
    char line[CYD_MSG_LEN + 32]; snprintf(line, sizeof(line), "%s%s%s", sender, sender[0] ? ": " : "", body);
    meshsyd_notify(title, line);
  }
#endif
  noteArrival(pkt);
  wake();
}

#ifdef MESHSYD_HOST
// ---- MQTT feed (host) ----
// Same message: same sender and text, and the same sender timestamp (radio and MQTT copies of one packet
// carry the same one, however wrong the sender's clock is); the same words said again get a new one. Without
// it (older history): arrival within 2 min (both copies are stamped on arrival; the feed is live).
static bool same_msg(const CydMsg& m, int conv, const char* sender, const char* body, uint32_t ts, uint32_t sts) {
  if (m.conv != conv || m.out || strcmp(m.sender, sender) != 0 || strcmp(m.text, body) != 0) return false;
  if (m.sts && sts) return m.sts == sts;
  uint32_t d = m.ts > ts ? m.ts - ts : ts - m.ts;
  return d < 120;
}

// MQTT sightings are keyed by the message itself (received messages have no tag), kept in RAM for Details.
static uint32_t seen_key(const CydMsg& m) { return (m.ts * 2654435761u) ^ (uint32_t(m.conv) << 1) ^ m.out; }

void UITask::noteSeen(CydMsg& m, const mesh::Packet* pkt) {
  if (m.attempts < 255) m.attempts++;
  FeedSeen& s = _seen[_seen_head];
  _seen_head = uint8_t((_seen_head + 1) % 48);
  memset(&s, 0, sizeof(s));
  s.key = seen_key(m); s.ms = millis(); s.path_len = pkt->path_len;
  uint8_t n = pkt->getPathHashCount(), hsz = pkt->getPathHashSize();
  if (n && n * hsz <= (int)sizeof(pkt->path)) memcpy(s.hop, &pkt->path[(n - 1) * hsz], hsz >= 2 ? 2 : 1);
  snprintf(s.origin, sizeof(s.origin), "%s", pkt->origin);
  _dirty = true;
  historyChanged();
}

int UITask::seenLines(const CydMsg* m, char (*lines)[96], uint8_t* kinds, int n, int max) const {
  if (!m->attempts || n >= max) return n;
  kinds[n] = 0;
  snprintf(lines[n++], 96, "Seen on MQTT by %u observer%s", m->attempts, m->attempts == 1 ? "" : "s");
  uint32_t k = seen_key(*m);
  for (int i = 0; i < 48 && n < max; i++) {
    const FeedSeen& s = _seen[(_seen_head + i) % 48];
    if (!s.ms || s.key != k) continue;
    uint8_t hops = s.path_len & 63, hsz = (s.path_len >> 6) + 1;
    char via[40] = "";
    if (hops) { char who[32]; hop_name(s.hop, hsz > 2 ? 2 : hsz, who, sizeof(who)); snprintf(via, sizeof(via), " \xC2\xB7 last %s", who); }
    kinds[n] = 2;
    snprintf(lines[n++], 96, "MQTT  %s \xC2\xB7 %u hop%s%s", s.origin[0] ? s.origin : "an observer", hops, hops == 1 ? "" : "s", via);
  }
  return n;
}

void UITask::feedOwnSeen(int conv, const char* body, const mesh::Packet* pkt) {
  for (int i = _msg_count - 1; i >= 0; i--) {   // newest first
    CydMsg& m = _msgs[(_msg_head + CYD_MAX_MSGS - _msg_count + i) % CYD_MAX_MSGS];
    if (m.conv != conv || !m.out || strcmp(m.text, body) != 0) continue;
    // the timestamp we sent it with (sts); older history: arrival within 2 min (the feed is live)
    if (m.sts) { if (m.sts != pkt->sent_ts) continue; }
    else { uint32_t now = now_epoch(), da = m.ts > now ? m.ts - now : now - m.ts; if (da >= 120) continue; }
    noteSeen(m, pkt);
    return;
  }
}

// Someone else's channel message from the feed: each observer's copy is noted on the message; the first copy
// also decides whether our radio missed it (then it's added dimmed).
void UITask::feedChannelMsg(int conv, const char* sender, const char* body, const mesh::Packet* pkt) {
  if (strcmp(sender, the_mesh.getNodeName()) == 0) { feedOwnSeen(conv, body, pkt); return; }   // ours
  uint32_t ts = now_epoch();   // arrival, like a radio copy (not the sender's clock: it may be wrong)
  for (int j = 0; j < _msg_count; j++) {   // newest first: the same words may have been said before
    CydMsg& m = _msgs[(_msg_head + CYD_MAX_MSGS - 1 - j) % CYD_MAX_MSGS];
    if (!same_msg(m, conv, sender, body, ts, pkt->sent_ts)) continue;
    if (pkt->first && m.route != 3) { _feed_n++; _feed_caught++; }   // our radio had it
    noteSeen(m, pkt);
    return;
  }
  if (!pkt->first) return;   // (the first copy was dropped: not ours to show)
  _feed_n++;
  addMsg(conv, false, sender, body, ts, 0, 0, true);   // quiet: no unread, no LED, no notification
  CydMsg& m = _msgs[(_msg_head + CYD_MAX_MSGS - 1) % CYD_MAX_MSGS];
  m.route = 3;
  m.sts = pkt->sent_ts;
  noteSeen(m, pkt);
}

bool UITask::feedPromote(int conv, const char* sender, const char* body, const mesh::Packet* pkt) {
  for (int i = 0; i < _msg_count; i++) {
    CydMsg& m = _msgs[i];
    if (m.route != 3 || !same_msg(m, conv, sender, body, now_epoch(), pkt ? pkt->sent_ts : 0)) continue;
    _feed_caught++;   // late, but our radio got it
    m.route = pkt && pkt->isRouteDirect() ? 2 : 1;
    m.hops = pkt && !pkt->isRouteDirect() ? pkt->getPathHashCount() + 1 : 0;
    if (pkt) { float s = pkt->getSNR() * 4; m.snr4 = (int8_t)(s > 127 ? 127 : s < -128 ? -128 : s); }
    CydConv& c = _convs[conv];
    bool viewing = _screen_on && (_screen == CydScreen::Conversation || _screen == CydScreen::Compose) && _open_conv == conv;
    if (!viewing && !c.muted) c.unread++;
    _dirty = true;
    historyChanged();
    return true;
  }
  return false;
}
#endif

int UITask::convMissed(int conv) const {
  int n = 0;
  for (int i = 0; i < _msg_count; i++) if (_msgs[i].conv == conv && !_msgs[i].out && _msgs[i].route == 3) n++;
  return n;
}

static int g_feed_field = 0;
int UITask::feedField() const { return g_feed_field; }
void UITask::feedEdit(int field) { g_feed_field = field; show(CydScreen::FeedInput); }

// Both MQTT sections in one line: "OKC · 9 packets · observer: 12 sent", "Observer: OKC · 12 sent", "Off".
void meshsyd_feed_line(char* buf, size_t n) {
  buf[0] = 0;
#ifdef MESHSYD_HOST
  char f[96] = "", o[96] = "";
  if (meshsyd_feed_on()) meshsyd_feed_status(f, sizeof(f), false);
  if (meshsyd_feed_observing()) meshsyd_feed_status(o, sizeof(o), true);
  if (!strcmp(f, "Not set up")) f[0] = 0;
  if (!strcmp(o, "Not set up")) o[0] = 0;
  const char* os = o;
  char fi[12] = ""; meshsyd_feed_get(3, fi, sizeof(fi));
  size_t fl = strlen(fi);
  if (f[0] && fl && !strncmp(o, fi, fl) && !strncmp(o + fl, " \xC2\xB7 ", 4)) os = o + fl + 4;   // same region: once
  if (f[0] && o[0]) snprintf(buf, n, "%s \xC2\xB7 observer: %s", f, os);
  else if (o[0]) snprintf(buf, n, "Observer: %s", o);
  else snprintf(buf, n, "%s", f[0] ? f : "Off");
#endif
}

void UITask::feedSummary(char* buf, size_t n) const {
  buf[0] = 0;
#ifdef MESHSYD_HOST
  if (!meshsyd_feed_any()) return;
  char st[128]; meshsyd_feed_line(st, sizeof(st));
  if (_feed_n) snprintf(buf, n, "MQTT %s \xC2\xB7 radio caught %u of %u (%u%%)", st, _feed_caught, _feed_n,
                        (unsigned)(_feed_caught * 100 / _feed_n));
  else snprintf(buf, n, "MQTT %s", st);
#endif
}

void UITask::onEchoHeard(uint32_t ui_tag, uint8_t count) {
  for (int i = 0; i < _ev_count; i++)
    if (_events[i].kind == EV_ADVERT && _events[i].tag == ui_tag) { _events[i].count = count; _dirty = true; return; }
  for (int i = 0; i < _msg_count; i++)
    if (_msgs[i].out && _msgs[i].tag == ui_tag) { _msgs[i].echoes = count; _dirty = true; historyChanged(); break; }
}

// A contact's route changed (learned from a returned path, e.g. the ACK of a flooded message).
// Toast it when it differs from the last one we told the user about.
void UITask::onPathUpdated(const ContactInfo& c) {
  struct Seen { uint8_t pub[4]; uint8_t len; uint8_t path[8]; };
  static Seen seen[8]; static uint8_t next = 0;
  uint8_t plen = c.out_path_len == OUT_PATH_UNKNOWN ? 0 : (c.out_path_len & 63) * ((c.out_path_len >> 6) + 1);
  if (plen > 8) plen = 8;
  for (auto& s : seen)
    if (memcmp(s.pub, c.id.pub_key, 4) == 0) {
      if (s.len == c.out_path_len && memcmp(s.path, c.out_path, plen) == 0) return;
      s.len = c.out_path_len; memcpy(s.path, c.out_path, plen);
      goto changed;
    }
  { Seen& s = seen[next]; next = (next + 1) % 8;
    memcpy(s.pub, c.id.pub_key, 4); s.len = c.out_path_len; memcpy(s.path, c.out_path, plen); }
changed:
  if (c.out_path_len == OUT_PATH_UNKNOWN) return;   // a reset, not something learned
  char route[64], t[80];
  route_text(c, route, sizeof(route));
  snprintf(t, sizeof(t), "Path to %s: %s", c.name, route);
  toast(t);
  snprintf(t, sizeof(t), "%s: %s", c.name, route);
  logEvent(EV_PATH, t);
}

// Heard on the air, not ours: adverts (name, role, hops) and traces (the route, how far it got). Copies of the
// same advert (key + time) or trace (tag) update one row.
void UITask::onOverheard(uint8_t type, uint8_t path_len, const uint8_t* path, const uint8_t* pl, size_t n, int8_t snr4) {
  char t[96];
  uint32_t tag; uint8_t kind, reached = 0;
  char snr[16]; snprintf(snr, sizeof(snr), "SNR %d", snr4 / 4);
  if (type == PAYLOAD_TYPE_ADVERT) {
    if (n < PUB_KEY_SIZE + 4 + 64 + 1 || memcmp(pl, the_mesh.selfPubKey(), PUB_KEY_SIZE) == 0) return;
    kind = EV_HEARD_ADVERT;
    uint32_t at; memcpy(&at, pl + PUB_KEY_SIZE, 4); memcpy(&tag, pl, 4); tag ^= at;
    const uint8_t* ad = pl + PUB_KEY_SIZE + 4 + 64; size_t an = n - (PUB_KEY_SIZE + 4 + 64);
    uint8_t fl = ad[0]; size_t k = 1;
    if (fl & 0x10) k += 8; if (fl & 0x20) k += 2; if (fl & 0x40) k += 2;
    char name[33] = "";
    ContactInfo* c = the_mesh.lookupContactByPubKey(pl, PUB_KEY_SIZE);
    if (c && c->name[0]) snprintf(name, sizeof(name), "%s", c->name);
    else if ((fl & 0x80) && k < an) { size_t m = an - k < 32 ? an - k : 32; memcpy(name, ad + k, m); name[m] = 0; }
    if (!name[0]) snprintf(name, sizeof(name), "%02X%02X%02X%02X", pl[0], pl[1], pl[2], pl[3]);
    static const char* roles[] = { "", "", "Repeater ", "Room ", "Sensor " };
    uint8_t hops = path_len & 63;
    char hp[16]; if (hops) snprintf(hp, sizeof(hp), "%u hop%s", hops, hops == 1 ? "" : "s"); else snprintf(hp, sizeof(hp), "zero hop");
    snprintf(t, sizeof(t), "Advert: %s%s%s \xC2\xB7 %s \xC2\xB7 %s", (fl & 15) < 5 ? roles[fl & 15] : "", name,
             c ? "" : " (new)", hp, snr);
  } else if (type == PAYLOAD_TYPE_TRACE) {
    if (n < 9) return;
    memcpy(&tag, pl, 4);
    if (tag == _ping_tag || tag == _trace_tag) return;   // ours: on the contact / trace screen
    kind = EV_HEARD_TRACE;
    uint8_t hsz = uint8_t(1 << (pl[8] & 3));
    int total = int(n - 9) / hsz;
    reached = path_len & 63;
    int len = snprintf(t, sizeof(t), "Trace ");
    for (int i = 0; i < total && len < (int)sizeof(t) - 12; i++) {
      char h[24]; hop_name(pl + 9 + i * hsz, hsz >= 2 ? 2 : 1, h, sizeof(h));
      len += snprintf(t + len, sizeof(t) - len, "%s%s", i ? " > " : "", h);
    }
    if (len < (int)sizeof(t)) snprintf(t + len, sizeof(t) - len, " \xC2\xB7 %u/%d \xC2\xB7 %s", reached, total, snr);
  } else return;
  for (int i = 0; i < _ev_count; i++) {   // another copy: count it; a trace that got further updates the row
    CydEvent& e = _events[i];
    if (e.kind != kind || e.tag != tag) continue;
    if (e.count < 255) e.count++;
    if (kind == EV_HEARD_TRACE && reached > e.flood) { e.flood = reached; strncpy(e.text, t, sizeof(e.text) - 1); }
    _dirty = true;
    return;
  }
  logEvent(kind, t, tag, reached);
  _events[(_ev_head + CYD_MAX_EVENTS - 1) % CYD_MAX_EVENTS].count = 1;
}

void UITask::logEvent(uint8_t kind, const char* text, uint32_t tag, uint8_t flood) {
  CydEvent& e = _events[_ev_head];
  memset(&e, 0, sizeof(e));
  e.ts = clock_valid() ? now_epoch() : 0;
  e.kind = kind; e.tag = tag; e.flood = flood;
  strncpy(e.text, text, sizeof(e.text) - 1);
  if (kind == EV_ADVERT) _last_advert = _ev_head;
  else if (_last_advert == _ev_head) _last_advert = -1;   // overwritten
  _ev_head = (_ev_head + 1) % CYD_MAX_EVENTS;
  if (_ev_count < CYD_MAX_EVENTS) _ev_count++;
  _dirty = true;
}

void UITask::eventText(const CydEvent& e, char* buf, size_t n) const {
  if (e.kind == EV_ADVERT && e.count)
    snprintf(buf, n, "%s \xC2\xB7 heard %u repeat%s", e.text, e.count, e.count == 1 ? "" : "s");
  else if ((e.kind == EV_HEARD_ADVERT || e.kind == EV_HEARD_TRACE) && e.count > 1)
    snprintf(buf, n, "%s \xC2\xB7 %u copies", e.text, e.count);
  else snprintf(buf, n, "%s", e.text);
}

bool UITask::advertStatus(char* buf, size_t n) const {
  if (_last_advert < 0) return false;
  const CydEvent& e = _events[_last_advert];
  char hm[12]; fmt_hm(e.ts, hm, sizeof(hm));
  int len = snprintf(buf, n, "Last advert %s \xC2\xB7 %s", e.ts ? hm : "--:--", e.flood ? "flood" : "nearby");
  if (e.count && len < (int)n) snprintf(buf + len, n - len, " \xC2\xB7 heard %u repeat%s", e.count, e.count == 1 ? "" : "s");
  return true;
}

void UITask::onACKRecv(uint32_t ack_crc) {
  for (auto& r : _retry) {
    if (!r.tag) continue;
    for (int a = 0; a < r.attempt && a < 4; a++) {
      if (r.acks[a] != ack_crc) continue;
      CydMsg* m = msgByTag(r.tag);
      if (m && m->status != 2) {
        m->status = 2;
        // The route it took: a one-off Direct went zero hop; otherwise the contact's path, which a flood
        // delivery has just set (the ACK came back with the path).
        ContactInfo* ci = the_mesh.lookupContactByPubKey(r.pub, 6);
        if (r.route == CYD_ROUTE_DIRECT) m->hops = 1;
        else if (r.route == CYD_ROUTE_AUTO || r.route == CYD_ROUTE_FLOOD)
          m->hops = ci && ci->out_path_len != OUT_PATH_UNKNOWN ? (ci->out_path_len & 63) + 1 : 0;
        heardAdd(r.tag, HE_ACK, m->hops ? m->hops - 1 : OUT_PATH_UNKNOWN);
        _dirty = true; historyChanged();
      }
#ifdef MESH_DEBUG
      Serial.printf("MeshSyd: DM tag %lu delivered (ACK for attempt %d of %d)\n", (unsigned long)r.tag, a + 1, r.total);
#endif
      r.tag = 0;
      return;
    }
  }
  for (int i = 0; i < _msg_count; i++) {
    CydMsg& m = _msgs[i];
    if (m.out && (m.status == 1 || m.status == 4) && m.ack == ack_crc) { m.status = 2; _dirty = true; historyChanged(); }
  }
}

CydMsg* UITask::msgByTag(uint32_t tag) {
  if (!tag) return nullptr;
  for (int i = 0; i < _msg_count; i++) if (_msgs[i].out && _msgs[i].tag == tag) return &_msgs[i];
  return nullptr;
}

int UITask::retryAttempt(uint32_t tag) const {
  for (auto& r : _retry) if (r.tag == tag && tag && !r.done) return r.attempt;
  return 0;
}
int UITask::retryTotal(uint32_t tag) const {
  for (auto& r : _retry) if (r.tag == tag && tag) return r.total;
  return 0;
}

// Sends the next attempt. The last attempt of a routed DM resets the route and floods,
// which also lets the recipient's flood ACK teach us a fresh route.
bool UITask::retrySend(CydRetry& r) {
  CydMsg* m = msgByTag(r.tag);
  ContactInfo* ci = the_mesh.lookupContactByPubKey(r.pub, 6);
  if (!m || !ci || r.attempt >= 4) return false;
  bool last = r.attempt + 1 == r.total;
  if (r.route == CYD_ROUTE_AUTO && last && r.total > RETRY_FLOOD_TRIES && ci->out_path_len != OUT_PATH_UNKNOWN)
    the_mesh.uiResetPath(ci->id.pub_key);
  ContactInfo to = *ci;   // a one-message route goes in a copy; the stored path stays
  if (r.route == CYD_ROUTE_DIRECT) to.out_path_len = 0;
  else if (r.route == CYD_ROUTE_FLOOD) to.out_path_len = OUT_PATH_UNKNOWN;
  uint32_t ack = 0, timeout = 0;
  int rc = the_mesh.sendMessage(to, r.send_ts, r.attempt, m->text, ack, timeout);
  if (rc == MSG_SEND_FAILED) return false;
  r.acks[r.attempt] = ack;
  r.attempt++;
  m->ack = ack;
  m->attempts = r.attempt;
  heardAdd(r.tag, HE_SENT, rc == MSG_SEND_SENT_FLOOD ? OUT_PATH_UNKNOWN : to.out_path_len);
  r.deadline = millis() + timeout + 1500;
  _dirty = true;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: DM tag %lu attempt %d/%d %s, timeout %lu ms\n", (unsigned long)r.tag, r.attempt, r.total,
                rc == MSG_SEND_SENT_FLOOD ? "flood" : "direct", (unsigned long)timeout);
#endif
  return true;
}

void UITask::retryTick(unsigned long now) {
  for (auto& r : _retry) {
    if (!r.tag || (long)(now - r.deadline) < 0) continue;
    if (r.done) { r.tag = 0; continue; }                // linger over, no late ACK
    CydMsg* m = msgByTag(r.tag);
    if (!m || m->status == 2) { r.tag = 0; continue; }
    if (r.attempt < r.total && retrySend(r)) continue;
    m->status = 4;                                      // reached the mesh (probably) but no ACK came back
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: DM tag %lu not confirmed after %d attempts\n", (unsigned long)r.tag, r.attempt);
#endif
    r.done = true;
    r.deadline = now + RETRY_LINGER_MS;
    _dirty = true; historyChanged();
  }
}

// ---- actions ----
// Sends our advert and logs it; repeaters re-sending a flood advert are counted (onEchoHeard).
bool UITask::advertSend(bool flood) {
  uint32_t tag = ++_tag_ctr;
  the_mesh.uiTrackNextTx(tag, PAYLOAD_TYPE_ADVERT);
  if (!the_mesh.uiAdvert(flood)) { the_mesh.uiTrackNextTx(0, 0); return false; }
  logEvent(EV_ADVERT, flood ? "Advert sent (flood)" : "Advert sent (nearby)", tag, flood);
  return true;
}

void UITask::sendAdvert(bool flood) {
  if (rptMode()) { rptAction(flood ? 0 : 1); return; }   // the repeater's own advert, from its console
  if (noLink()) return;
  toast(advertSend(flood) ? (flood ? "Advert sent to the whole mesh" : "Advert sent to nearby nodes") : "Advert failed");
}

void UITask::showActivity() { show(CydScreen::Activity); }

void UITask::openConversation(int k) {
  if (k < 0) return;
  _open_conv = k;
  if (_convs[k].unread) { _convs[k].unread = 0; historyChanged(); }
  show(CydScreen::Conversation);
}

// ---- rooms ----
void UITask::roomOpen() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!ci) return;
  int k = findOrAddContactConv(*ci);
  if (k < 0) return;
  _open_conv = k;
  if (isAdminFor(_detail_pub) || offline()) { show(CydScreen::Conversation); return; }   // logged in this session
  adminOpen(CydScreen::Conversation);   // saved password: at once; else the Join screen
}

void UITask::openContact(int idx) {
  ContactInfo ci;
  if (!the_mesh.getContactByIdx(idx, ci)) return;
  memcpy(_detail_pub, ci.id.pub_key, 32);
  _delete_armed = false;
  _ping_result[0] = 0; _ping_tag = 0;
  show(CydScreen::ContactDetail);
}

void UITask::contactMessage() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (ci && ci->type == ADV_TYPE_ROOM) { roomOpen(); return; }
  if (ci) openConversation(findOrAddContactConv(*ci));
}

void UITask::contactResetPath() {
  if (noLink()) return;
  toast(the_mesh.uiResetPath(_detail_pub) ? "Path reset \xE2\x80\x94 next message floods" : "Contact not found");
  _dirty = true;
}

void UITask::contactDelete() {
  if (noLink()) return;
  if (!_delete_armed) { _delete_armed = true; show(CydScreen::ContactDetail); return; }
  // drop any conversation with them too
  for (int i = 0; i < CYD_MAX_CONVS; i++)
    if (_convs[i].used && !_convs[i].is_channel && memcmp(_convs[i].pub_prefix, _detail_pub, 6) == 0) {
      clearConversation(i);   // else a later chat reusing this slot would show their messages
      _convs[i].used = 0;
      if (_open_conv == i) _open_conv = -1;
    }
  bool ok = the_mesh.uiRemoveContact(_detail_pub);
  toast(ok ? "Contact deleted" : "Delete failed");
  show(CydScreen::Contacts);
}

// Trace hash sizes are 1, 2, 4 or 8 bytes (flags & 3 = log2). A 3-byte route sends the first 2 bytes of each
// hash: still a prefix of that node's key.
static uint8_t trace_hsz(uint8_t hsz) { return hsz >= 8 ? 8 : hsz >= 4 ? 4 : hsz >= 2 ? 2 : 1; }
static uint8_t trace_flags(uint8_t thsz) { return thsz == 1 ? 0 : thsz == 2 ? 1 : thsz == 4 ? 2 : 3; }

// ---- route editor ----
void UITask::traceOpen() {
  if (!_pe_trace) { _pe_n = 0; _pe_hsz = trace_hsz(the_mesh.uiPathHashSize()); _trace_result[0] = 0; }   // trace IDs: 1, 2, 4 or 8 bytes   // reopening keeps the last route
  _pe_trace = true;
  show(CydScreen::PathEdit);
}

// Out along the hops, turn around at the last one, back the same way: a b c b a. Or "finish": a b c, the trace
// ends at the last hop; we get it only if we hear that hop (else the MQTT feed may show how far it got).
void UITask::traceSend() {
  if (noLink()) return;
  if (!_pe_n) { toast("Add at least one repeater"); return; }
  uint8_t th = trace_hsz(_pe_hsz);
  if ((_trace_back ? 2 * _pe_n - 1 : _pe_n) * th > MAX_PATH_SIZE) { toast("Route too long to trace"); return; }
  uint8_t path[MAX_PATH_SIZE]; int n = 0;
  for (int i = 0; i < _pe_n; i++) { memcpy(&path[n], _pe_path[i], th); n += th; }
  if (_trace_back) for (int i = _pe_n - 2; i >= 0; i--) { memcpy(&path[n], _pe_path[i], th); n += th; }
  uint8_t flags = trace_flags(th);
  uint32_t timeout = 0;
  _trace_tag = esp_random() | 1;
  obsStart(_trace_tag, false);
  if (!the_mesh.uiSendTrace(path, n, flags, _trace_tag, timeout)) {
    _trace_tag = 0;
    snprintf(_trace_result, sizeof(_trace_result), "Trace failed to send");
  } else {
    _trace_sent = millis();
    _trace_deadline = _trace_sent + (timeout ? timeout : 8000) + 3000;
    snprintf(_trace_result, sizeof(_trace_result), "Tracing\xE2\x80\xA6");
  }
  show(CydScreen::PathEdit);
}

void UITask::pathEditOpen() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!ci) return;
  _pe_trace = false;
  _pe_n = 0; _pe_hsz = the_mesh.uiPathHashSize();   // a new route: the node's hop ID size
  if (ci->out_path_len != OUT_PATH_UNKNOWN) {
    _pe_hsz = (ci->out_path_len >> 6) + 1;
    uint8_t hops = ci->out_path_len & 63;
    for (int i = 0; i < hops && i < 8; i++) { memcpy(_pe_path[i], &ci->out_path[i * _pe_hsz], _pe_hsz); _pe_n++; }
  }
  show(CydScreen::PathEdit);
}

void UITask::pathEditAdd(int idx) {
  ContactInfo r;
  if (_pe_n >= 8) { toast("Max 8 hops"); return; }
  if (!the_mesh.getContactByIdx(idx, r)) return;
  memcpy(_pe_path[_pe_n++], r.id.pub_key, _pe_hsz);
  show(CydScreen::PathEdit);
}

void UITask::pathEditRemove(int hop) {
  if (hop < 0 || hop >= _pe_n) return;
  memmove(_pe_path[hop], _pe_path[hop + 1], (size_t)(_pe_n - hop - 1) * sizeof(_pe_path[0]));
  _pe_n--;
  show(CydScreen::PathEdit);
}

// Typed route: hex hop IDs separated by spaces, commas or ">", e.g. "a3 5f 1c" or "a35f,1c2d".
void UITask::pathEditTyped(const char* text) {
  uint8_t hops[8][4]; int n = 0, hsz = 0;
  const char* p = text;
  while (*p) {
    while (*p && !isxdigit((uint8_t)*p)) p++;
    if (!*p) break;
    const char* st = p;
    while (isxdigit((uint8_t)*p)) p++;
    int len = p - st;
    if (len % 2 || len < 2 || len > 8) { toast("Each ID needs 2, 4, 6 or 8 hex digits"); show(CydScreen::PathInput); return; }
    if (hsz && len / 2 != hsz) { toast("All IDs must be the same length"); show(CydScreen::PathInput); return; }
    if (n >= 8) { toast("Max 8 hops"); show(CydScreen::PathInput); return; }
    hsz = len / 2;
    for (int i = 0; i < hsz; i++) { char b[3] = { st[i * 2], st[i * 2 + 1], 0 }; hops[n][i] = (uint8_t)strtoul(b, nullptr, 16); }
    n++;
  }
  if (hsz == 3) { toast("Use 1, 2 or 4-byte IDs"); show(CydScreen::PathInput); return; }
  _pe_n = n; _pe_hsz = hsz ? hsz : 1;
  for (int i = 0; i < n; i++) memcpy(_pe_path[i], hops[i], _pe_hsz);
  show(CydScreen::PathEdit);
}


void UITask::pathEditSave(bool flood) {
  if (noLink()) return;
  bool ok;
  if (flood) ok = the_mesh.uiResetPath(_detail_pub);
  else {
    uint8_t flat[32];
    for (int i = 0; i < _pe_n; i++) memcpy(&flat[i * _pe_hsz], _pe_path[i], _pe_hsz);
    ok = the_mesh.uiSetPath(_detail_pub, flat, _pe_n, _pe_hsz);
  }
  toast(!ok ? "Could not save route" : flood ? "Route cleared \xE2\x80\x94 flood" : _pe_n ? "Route saved" : "Route saved: direct");
  show(CydScreen::ContactDetail);
}

// hex string (spaces / - / : ignored) -> exactly n bytes
static bool parse_hex(const char* text, uint8_t* out, int n) {
  int k = 0, nib = -1;
  for (const char* p = text; *p; p++) {
    if (*p == ' ' || *p == '-' || *p == ':') continue;
    if (!isxdigit((uint8_t)*p)) return false;
    int v = isdigit((uint8_t)*p) ? *p - '0' : (tolower(*p) - 'a' + 10);
    if (nib < 0) nib = v; else { if (k >= n) return false; out[k++] = (nib << 4) | v; nib = -1; }
  }
  return k == n && nib < 0;
}

// ---- contacts: add by key, share me ----
void UITask::contactNameEntered(const char* name) {
  if (_nbk_naming) {   // a repeater's neighbour: now fetch its key and add it under this name
    _nbk_naming = false;
    strncpy(_nbk_name, name, sizeof(_nbk_name) - 1);
    _nbk_name[sizeof(_nbk_name) - 1] = 0;
    show(CydScreen::Neighbors);
    for (int i = 0; i < _nb_n; i++)
      if (memcmp(_nb[i].pub, _nbk_pub, 6) == 0) { neighborAdd(i, _nbk_route); return; }
    toast("Not in its list any more");
    return;
  }
  strncpy(_new_ct_name, name, sizeof(_new_ct_name) - 1);
  _new_ct_name[sizeof(_new_ct_name) - 1] = 0;
  show(CydScreen::ContactKey);
}

void UITask::contactKeyEntered(const char* key) {
  if (!parse_hex(key, _new_ct_key, 32)) { toast("Public key must be 64 hex digits"); show(CydScreen::ContactKey); return; }
  show(CydScreen::ContactType);
}

void UITask::contactTypeChosen(uint8_t type) {
  if (noLink()) return;
  int r = the_mesh.uiAddContact(_new_ct_name, _new_ct_key, type);
  toast(r == 1 ? "Contact added" : r == -1 ? "Already in contacts" : "Contacts full");
  show(CydScreen::Contacts);
}

void UITask::messageContact(int idx) {
  ContactInfo ci;
  if (!the_mesh.getContactByIdx(idx, ci)) return;
  if (ci.type == ADV_TYPE_REPEATER) { toast("Repeaters don't take messages"); return; }
  openConversation(findOrAddContactConv(ci));
}

void UITask::addContactFromLink(const char* name, const char* hex_key, uint8_t type) {
  if (noLink()) return;
  uint8_t key[32];
  if (!parse_hex(hex_key, key, 32)) { toast("The link's key isn't 64 hex digits"); return; }
  int r = the_mesh.uiAddContact(name, key, type);
  toast(r == 1 ? "Contact added" : r == -1 ? "Already in contacts" : "Contacts full");
  if (r == 1) show(CydScreen::Contacts);
}

void UITask::shareMe(bool flood) {
  close_modal_ext();
  toast(advertSend(flood) ? (flood ? "Advert sent to the whole mesh" : "Advert sent to nearby nodes") : "Advert failed");
}

// ---- channel invites over (encrypted) DMs ----
void UITask::shareChannelTo(int contact_idx) {
  if (noLink()) return;
  ChannelDetails cd; ContactInfo ci;
  if (!the_mesh.getChannel(_info_chan, cd) || !the_mesh.getContactByIdx(contact_idx, ci)) return;
  char text[96]; int n = snprintf(text, sizeof(text), INVITE_PREFIX "%s\" key ", cd.name);
  for (int i = 0; i < 16; i++) n += snprintf(text + n, sizeof(text) - n, "%02x", cd.channel.secret[i]);
  int k = findOrAddContactConv(ci);
  int prev = _open_conv;
  _open_conv = k;
  sendCompose(text);   // DM: end-to-end encrypted to this contact; shows in that chat
  (void)prev;
  toast("Invite sent");
}

void UITask::joinChannelFromText(const char* text) {
  if (noLink()) return;
  const char* q = text + strlen(INVITE_PREFIX);
  const char* e = strchr(q, '"');
  const char* kp = e ? strstr(e, "key ") : nullptr;
  uint8_t secret[16];
  if (!e || !kp || e - q > 31 || !parse_hex(kp + 4, secret, 16)) { toast("Invite not readable"); return; }
  char name[32]; memcpy(name, q, e - q); name[e - q] = 0;
  int idx = the_mesh.uiAddChannel(name, secret);
  if (idx == -2) { toast("Already joined"); return; }
  if (idx < 0) { toast("No free channel slots (16)"); return; }
  findOrAddChannelConv(idx, name);
  historyChanged();
  char t[48]; snprintf(t, sizeof(t), "Joined %s", name);
  toast(t);
  _dirty = true;
}

// ---- channels ----
// A name starting with '#' is a public hashtag channel: key = first 16 bytes of sha256(name), no key to enter.
void UITask::channelNameEntered(const char* name) {
  strncpy(_new_ch_name, name, sizeof(_new_ch_name) - 1);
  _new_ch_name[sizeof(_new_ch_name) - 1] = 0;
  if (_new_ch_name[0] == '#') {
    if (!_new_ch_name[1]) { toast("Type a name after #"); show(CydScreen::ChannelName); return; }
    uint8_t secret[16];
    mesh::Utils::sha256(secret, 16, (const uint8_t*)_new_ch_name, strlen(_new_ch_name));
    addChannel(secret, false);
    return;
  }
  show(CydScreen::ChannelKey);
}

// key: 32 hex digits (spaces allowed) or base64 of 16 bytes; empty = new random key
void UITask::channelKeyEntered(const char* key) {
  uint8_t secret[16];
  char clean[64]; int n = 0;
  for (const char* p = key; *p && n < (int)sizeof(clean) - 1; p++) if (*p != ' ' && *p != '-' && *p != ':') clean[n++] = *p;
  clean[n] = 0;
  bool generated = false;
  if (n == 0) { esp_fill_random(secret, 16); generated = true; }
  else {
    bool hex = n == 32;
    for (int i = 0; hex && i < n; i++) hex = isxdigit((uint8_t)clean[i]);
    if (hex) {
      for (int i = 0; i < 16; i++) { char b[3] = { clean[i * 2], clean[i * 2 + 1], 0 }; secret[i] = strtoul(b, nullptr, 16); }
    } else {
      uint8_t tmp[48];
      if (decode_base64_length((unsigned char*)clean) != 16) {
        toast("Key must be 32 hex digits");
        show(CydScreen::ChannelKey);
        return;
      }
      decode_base64((unsigned char*)clean, tmp);
      memcpy(secret, tmp, 16);
    }
  }
  addChannel(secret, generated);
}

void UITask::addChannel(const uint8_t* secret, bool generated) {
  if (noLink()) return;
  int idx = the_mesh.uiAddChannel(_new_ch_name, secret);
  if (idx == -2) { toast("You already have a channel with this key"); show(CydScreen::Chats); return; }
  if (idx < 0) { toast("No free channel slots (16)"); show(CydScreen::Chats); return; }
  findOrAddChannelConv(idx, _new_ch_name);
  historyChanged();
  toast(generated ? "Channel created \xE2\x80\x94 share its key" : _new_ch_name[0] == '#' ? "Joined hashtag channel" : "Channel added");
  _info_chan = idx;
  _leave_armed = false;
  show(generated ? CydScreen::ChannelInfo : CydScreen::Chats);
}

void UITask::openChannelInfo() {
  if (_open_conv < 0 || !_convs[_open_conv].is_channel) return;
  _info_chan = _convs[_open_conv].chan_idx;
  _leave_armed = false;
  show(CydScreen::ChannelInfo);
}

// Bytes per hop in the paths of our floods (MeshCore's path hash mode): 1 -> 2 -> 3 -> 1. Bigger IDs tell
// repeaters apart in busy meshes; every repeater on the way must support them (MeshCore 1.14+).
void UITask::cyclePathHashSize() {
  if (noLink()) return;
  uint8_t next = uint8_t(the_mesh.uiPathHashSize() % 3 + 1);
  if (!the_mesh.uiSetPathHashSize(next)) { toast("Could not change the path hash size"); return; }
  char t[40]; snprintf(t, sizeof(t), "Path hash size: %u byte%s", next, next == 1 ? "" : "s");
  toast(t);
  _dirty = true;
}

void UITask::toggleGps() {
#ifdef MESHSYD_HOST
  if (noLink()) return;
  int st = the_mesh.uiGps(nullptr, nullptr, nullptr, nullptr);
  if (!st) return;
  bool on = st == 1;
  if (!the_mesh.uiSetGps(on)) { toast("Could not change the GPS setting"); return; }
  toast(on ? "GPS on \xC2\xB7 waiting for a fix" : "GPS off");
  _dirty = true;
#endif
}

void UITask::toggleMute(int conv) {
  if (conv < 0 || conv >= CYD_MAX_CONVS || !_convs[conv].used) return;
  CydConv& c = _convs[conv];
  c.muted = !c.muted;
  if (c.muted) c.unread = 0;   // nothing waiting from it any more
  toast(c.muted ? "Muted: no alerts from this chat" : "Unmuted");
  _dirty = true;
  historyChanged();
}

// Chat list > hold > Delete chat: its messages (RAM and archive) and the entry; the contact stays, and a new
// message from them starts a fresh chat. Channels keep their entry while we are in them (cleared only).
void UITask::deleteChat(int conv) {
  if (conv < 0 || conv >= CYD_MAX_CONVS || !_convs[conv].used) return;
  clearConversation(conv);
  if (!_convs[conv].is_channel) {
    memset(&_convs[conv], 0, sizeof(CydConv));
    if (_open_conv == conv) _open_conv = -1;
  }
  _dirty = true;
  historyChanged();
}

void UITask::leaveChannel() {
  if (noLink()) return;
  if (!_leave_armed) { _leave_armed = true; show(CydScreen::ChannelInfo); return; }
  if (!the_mesh.uiRemoveChannel(_info_chan)) { toast("Could not remove channel"); return; }
  for (int i = 0; i < CYD_MAX_CONVS; i++)
    if (_convs[i].used && _convs[i].is_channel && _convs[i].chan_idx == _info_chan) {
      clearConversation(i);
      _convs[i].used = 0;
      if (_open_conv == i) _open_conv = -1;
    }
  historyChanged();
  toast("Left channel");
  show(CydScreen::Chats);
}

// ---- remote admin ----
void UITask::loadIgnored() {
  memset(_ign, 0, sizeof(_ign));
  File f = SPIFFS.open("/meshsyd_ign", "r");
  if (f) { f.read((uint8_t*)_ign, sizeof(_ign)); f.close(); }
  for (auto& e : _ign) e.name[sizeof(e.name) - 1] = 0;
}

void UITask::saveIgnored() {
  File f = SPIFFS.open("/meshsyd_ign", "w");
  if (f) { f.write((const uint8_t*)_ign, sizeof(_ign)); f.close(); }
}

static bool ign_used(const uint8_t* p) { for (int i = 0; i < 6; i++) if (p[i]) return true; return false; }

bool UITask::isIgnored(const uint8_t* pub) const {
  for (auto& e : _ign) if (ign_used(e.pub) && memcmp(e.pub, pub, 6) == 0) return true;
  return false;
}

// Channel senders are just names (not verified): match the ignored contact's current name, or the
// name it had when ignored.
bool UITask::ignoredSender(const char* sender) const {
  if (!sender || !sender[0]) return false;
  for (auto& e : _ign) {
    if (!ign_used(e.pub)) continue;
    ContactInfo* c = the_mesh.lookupContactByPubKey(e.pub, 6);
    if ((c && strcmp(c->name, sender) == 0) || strcmp(e.name, sender) == 0) return true;
  }
  return false;
}

void UITask::toggleFavourite() {
  if (noLink()) return;
  ContactInfo* c = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!c) return;
  bool fav = !(c->flags & 0x01);
  if (!the_mesh.uiSetFavourite(_detail_pub, fav)) { toast("Couldn't change it"); return; }
  toast(fav ? "Favourite: always on top" : "No longer a favourite");
  show(CydScreen::ContactDetail);
}

void UITask::toggleIgnore() {
  ContactInfo* c = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!c) return;
  if (isIgnored(_detail_pub)) {
    for (auto& e : _ign) if (memcmp(e.pub, _detail_pub, 6) == 0) memset(&e, 0, sizeof(e));
    toast("No longer ignored");
  } else {
    Ignored* slot = nullptr;
    for (auto& e : _ign) if (!ign_used(e.pub)) { slot = &e; break; }
    if (!slot) { toast("Ignore list is full (16)"); return; }
    memcpy(slot->pub, _detail_pub, 6);
    strncpy(slot->name, c->name, sizeof(slot->name) - 1);
    toast("Ignored: their messages won't show");
  }
  saveIgnored();
  show(CydScreen::ContactDetail);
}

// Saved repeater / room server passwords. Device: /meshsyd_pw. Host: one file for the whole app ($MESHSYD_PW, set
// in main_sdl.cpp) so a repeater's password works from every node; a node's older own /meshsyd_pw is merged in
// once and removed.
void UITask::loadPasswords() {
  memset(_pws, 0, sizeof(_pws));
#ifdef MESHSYD_HOST
  const char* gp = getenv("MESHSYD_PW");
  if (gp) {
    if (FILE* g = fopen(gp, "rb")) { fread(_pws, 1, sizeof(_pws), g); fclose(g); }
    SavedPw old[8] = {};
    File f = SPIFFS.open("/meshsyd_pw", "r");
    if (!f) return;
    size_t n = f.read((uint8_t*)old, sizeof(old)) / sizeof(SavedPw);
    f.close();
    for (size_t i = 0; i < n; i++) {
      if (!old[i].pw[0] && !old[i].pw[1]) continue;
      if (savedPassword(old[i].pub)) continue;   // the app-wide one wins
      char pw[sizeof(old[i].pw)] = {};
      memcpy(pw, old[i].pw, sizeof(pw) - 1);
      rememberPassword(old[i].pub, pw);          // saves the app-wide file
    }
    savePasswords();
    SPIFFS.remove("/meshsyd_pw");
    return;
  }
#endif
  File f = SPIFFS.open("/meshsyd_pw", "r");
  if (f) { f.read((uint8_t*)_pws, sizeof(_pws)); f.close(); }
}

// ---- names heard in adverts ----
static const char* names_path() {
#ifdef MESHSYD_HOST
  return getenv("MESHSYD_NAMES");
#else
  return nullptr;
#endif
}

void UITask::loadNames() {
  if (!_names) _names = (NameEntry*)calloc(CYD_MAX_NAMES, sizeof(NameEntry));
  if (!_names) return;
  _names_n = 0;
  if (const char* p = names_path()) {
#ifdef MESHSYD_HOST
    if (FILE* g = fopen(p, "rb")) { _names_n = fread(_names, sizeof(NameEntry), CYD_MAX_NAMES, g); fclose(g); }
#endif
  } else if (File f = SPIFFS.open("/meshsyd_names", "r")) {
    _names_n = f.read((uint8_t*)_names, sizeof(NameEntry) * CYD_MAX_NAMES) / sizeof(NameEntry);
    f.close();
  }
  for (int i = 0; i < _names_n; i++) _names[i].name[sizeof(_names[i].name) - 1] = 0;
}

void UITask::saveNames() {
  _names_dirty = false;
  if (!_names) return;
  if (const char* p = names_path()) {
#ifdef MESHSYD_HOST
    if (FILE* g = fopen(p, "wb")) { fwrite(_names, sizeof(NameEntry), _names_n, g); fclose(g); }
#endif
    return;
  }
  File f = SPIFFS.open("/meshsyd_names", "w");
  if (f) { f.write((const uint8_t*)_names, sizeof(NameEntry) * _names_n); f.close(); }
}

void UITask::nameHeard(const uint8_t* pub, const char* name) {
  if (!_names || !name || !name[0]) return;
  int i = 0;
  while (i < _names_n && memcmp(_names[i].pub, pub, 6) != 0) i++;
  if (i == 0 && _names_n && strncmp(_names[0].name, name, sizeof(_names[0].name) - 1) == 0) return;   // newest already
  if (i == _names_n) { if (_names_n < CYD_MAX_NAMES) _names_n++; i = _names_n - 1; }   // new: the oldest goes
  bool changed = i == _names_n - 1 || strncmp(_names[i].name, name, sizeof(_names[i].name) - 1) != 0;
  memmove(&_names[1], &_names[0], sizeof(NameEntry) * i);   // to the front
  memcpy(_names[0].pub, pub, 6);
  strncpy(_names[0].name, name, sizeof(_names[0].name) - 1);
  _names[0].name[sizeof(_names[0].name) - 1] = 0;
  // flash wear: write new names and renames soon, re-orderings only now and then (the host: a file, cheap; and
  // Android may end the app any time)
#ifdef MESHSYD_HOST
  const uint32_t soon = 2000, later = 60000;
#else
  const uint32_t soon = 20000, later = 600000;
#endif
  if (!_names_dirty) _names_save = millis() + (changed ? soon : later);
  else if (changed && (int32_t)(_names_save - millis()) > (int32_t)soon) _names_save = millis() + soon;
  _names_dirty = true;
}

const char* UITask::nameForKey(const uint8_t* prefix, int len) const {
  if (len > 6) len = 6;
  ContactInfo* ci = the_mesh.lookupContactByPubKey(prefix, len);
  if (ci && ci->name[0]) return ci->name;
  for (int i = 0; _names && i < _names_n; i++) if (memcmp(_names[i].pub, prefix, len) == 0) return _names[i].name;
  return nullptr;
}

void UITask::savePasswords() {
#ifdef MESHSYD_HOST
  if (const char* gp = getenv("MESHSYD_PW")) {
    if (FILE* g = fopen(gp, "wb")) { fwrite(_pws, 1, sizeof(_pws), g); fclose(g); }
    return;
  }
#endif
  File f = SPIFFS.open("/meshsyd_pw", "w");
  if (f) { f.write((const uint8_t*)_pws, sizeof(_pws)); f.close(); }
}

const char* UITask::savedPassword(const uint8_t* pub) const {
  for (auto& e : _pws) if (e.pw[0] && memcmp(e.pub, pub, 6) == 0) return e.pw;
  // an empty saved password (guest) is stored as a single 0x01 marker
  for (auto& e : _pws) if (e.pw[0] == 0 && e.pw[1] == 1 && memcmp(e.pub, pub, 6) == 0) return "";
  return nullptr;
}

void UITask::rememberPassword(const uint8_t* pub, const char* pw) {
  SavedPw* slot = nullptr;
  for (auto& e : _pws) if ((e.pw[0] || e.pw[1]) && memcmp(e.pub, pub, 6) == 0) slot = &e;
  if (!slot) for (auto& e : _pws) if (!e.pw[0] && !e.pw[1]) { slot = &e; break; }
  if (!slot) { memmove(&_pws[0], &_pws[1], sizeof(SavedPw) * (CYD_MAX_PWS - 1)); slot = &_pws[CYD_MAX_PWS - 1]; }   // drop the oldest
  memset(slot, 0, sizeof(*slot));
  memcpy(slot->pub, pub, 6);
  if (pw[0]) strncpy(slot->pw, pw, sizeof(slot->pw) - 1); else slot->pw[1] = 1;
  savePasswords();
}

void UITask::forgetPassword() {
  for (auto& e : _pws) if (memcmp(e.pub, _detail_pub, 6) == 0) memset(&e, 0, sizeof(e));
  savePasswords();
  if (memcmp(_admin_pub, _detail_pub, 6) == 0) { _admin_ok = false; _status_len = 0; }
  _admin_pw[0] = 0;
  toast("Password forgotten");
  show(CydScreen::ContactDetail);
}

void UITask::adminOpen(CydScreen target) {
  if (isAdminFor(_detail_pub)) {
    if (target == CydScreen::Status && !_status_len) requestStatus();
    if (target == CydScreen::Neighbors && !_nb_pending &&
        (memcmp(_nb_pub, _detail_pub, 6) != 0 || !_nb_n || millis() - _nb_at > 60000)) requestNeighbors();
    show(target);
    return;
  }
  _after_login = target;
  _login_msg[0] = 0;
  const char* pw = savedPassword(_detail_pub);
  if (pw) { submitLogin(pw); return; }   // saved: log in without asking
  _admin_pw[0] = 0;
  show(CydScreen::Login);
}

void UITask::submitLogin(const char* password) {
  if (noLink()) return;
  if (!clock_valid()) {
    // repeaters reject logins stamped earlier than the last one they accepted
    snprintf(_login_msg, sizeof(_login_msg), "Clock not set. Connect the phone app or wait for an advert.");
    strncpy(_admin_pw, password, sizeof(_admin_pw) - 1);
    show(CydScreen::Login);
    return;
  }
  strncpy(_admin_pw, password, sizeof(_admin_pw) - 1);
  uint32_t timeout = 0;
  int r = the_mesh.uiSendLogin(_detail_pub, password, timeout);
  if (r == MSG_SEND_FAILED) { toast("Login failed to send"); show(CydScreen::ContactDetail); return; }
  _login_pending = true;
  _login_deadline = millis() + (timeout ? timeout : 10000) + 3000;
  _admin_ok = false;
  memcpy(_admin_pub, _detail_pub, 32);   // MyMesh lookups compare the full 32-byte key
  _status_len = 0;
  toast("Logging in\xE2\x80\xA6");
  show(CydScreen::ContactDetail);
}

void UITask::onLoginResult(const ContactInfo& contact, bool ok, uint8_t permissions) {
  if (!_login_pending || memcmp(contact.id.pub_key, _admin_pub, 6) != 0) return;
  _login_pending = false;
  _admin_ok = ok;
  if (!ok) {
    _after_login_advert = false;
    for (auto& e : _pws) if (memcmp(e.pub, _admin_pub, 6) == 0) memset(&e, 0, sizeof(e));
    savePasswords();
    _admin_pw[0] = 0;
    snprintf(_login_msg, sizeof(_login_msg), "Wrong password, try again.");
    show(CydScreen::Login);
    return;
  }
  rememberPassword(_admin_pub, _admin_pw);
  toast((permissions & 0x03) == 0x03 || (permissions & 0x01) ? "Logged in (admin)" : "Logged in");
  if (_after_login == CydScreen::Conversation) {   // a room: its chat
    ContactInfo* rc = the_mesh.lookupContactByPubKey(_admin_pub, 32);
    if (rc) _open_conv = findOrAddContactConv(*rc);
  }
  if (_after_login == CydScreen::Status) requestStatus();
  if (_after_login == CydScreen::Neighbors) requestNeighbors();
  show(_after_login);
  if (_after_login_advert) { _after_login_advert = false; sendCli("advert"); }
}

// Neighbours: who the repeater hears directly (REQ_TYPE_GET_NEIGHBOURS, v0), strongest first.
void UITask::requestNeighbors() {
#ifdef MESHSYD_HOST
  if (rptMode()) {   // "neighbors": "<8 hex>:<secs ago>:<snr x4>" per line, newest first, or "-none-"
    std::string r;
    memcpy(_detail_pub, the_mesh.selfPubKey(), 32);
    memcpy(_nb_pub, _detail_pub, 6);
    _nb_n = 0;
    if (the_mesh.rptRun("neighbors", &r, 3000)) {
      for (size_t p = 0; p < r.size() && _nb_n < CYD_MAX_NEIGHBORS; ) {
        size_t e = r.find('\n', p); if (e == std::string::npos) e = r.size();
        std::string ln = r.substr(p, e - p);
        p = e + 1;
        char hex[16]; unsigned long ago; int snr;
        if (sscanf(ln.c_str(), "%15[0-9A-Fa-f]:%lu:%d", hex, &ago, &snr) != 3 || strlen(hex) < 8) continue;
        CydNeighbor& nb = _nb[_nb_n++];
        memset(nb.pub, 0, sizeof(nb.pub));
        for (int k = 0; k < 4; k++) { char b2[3] = { hex[2 * k], hex[2 * k + 1], 0 }; nb.pub[k] = (uint8_t)strtoul(b2, nullptr, 16); }
        nb.ago = ago; nb.snr4 = (int8_t)snr;
      }
    } else toast("No answer");
    _nb_total = _nb_n;
    _nb_pending = false;
    _nb_at = millis();
    _dirty = true;
    return;
  }
#endif
  if (noLink()) return;
  uint8_t req[11] = { 0x06, 0, CYD_MAX_NEIGHBORS, 0, 0, 2 /* strongest first */, 6 /* key prefix bytes */ };
  uint32_t r = (uint32_t)millis() * 2654435761u ^ ++_tag_ctr;   // packet uniqueness
  memcpy(&req[7], &r, 4);
  uint32_t tag = 0, timeout = 0;
  if (the_mesh.uiSendRequest(_detail_pub, req, sizeof(req), tag, timeout) == MSG_SEND_FAILED) { toast("Request failed to send"); return; }
  if (memcmp(_nb_pub, _detail_pub, 6) != 0) { _nb_n = 0; _nb_total = 0; memcpy(_nb_pub, _detail_pub, 6); }
  _nb_tag = tag;
  _nb_pending = true;
  _nb_deadline = millis() + (timeout ? timeout : 10000) + 3000;
  _dirty = true;
}

// ---- a neighbour: open / add (full key from the repeater) / route via the repeater ----
int UITask::neighborContactIdx(int i) const {
  if (i < 0 || i >= _nb_n) return -1;
  for (int k = 0; k < the_mesh.getTotalContactSlots(); k++) {
    ContactInfo ci;
    if (the_mesh.getContactByIdx(k, ci) && ci.name[0] && memcmp(ci.id.pub_key, _nb[i].pub, 6) == 0) return k;
  }
  return -1;
}

bool UITask::neighborRouteOk() const {
  ContactInfo* r = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  return r && r->out_path_len != OUT_PATH_UNKNOWN && (r->out_path_len & 63) < 63;
}

// pub_key's route := our route to the repeater (_detail_pub), then the repeater itself, which hears it directly.
bool UITask::routeViaRepeater(const uint8_t* pub_key) {
  ContactInfo* r = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!r || r->out_path_len == OUT_PATH_UNKNOWN) return false;
  uint8_t hops = r->out_path_len & 63;
  uint8_t hsz = hops ? (r->out_path_len >> 6) + 1 : the_mesh.uiPathHashSize();   // zero hop: our floods' size
  if (hsz < 1 || hsz > 4 || (hops + 1) * hsz > MAX_PATH_SIZE || hops >= 63) return false;
  uint8_t path[MAX_PATH_SIZE];
  memcpy(path, r->out_path, hops * hsz);
  memcpy(path + hops * hsz, r->id.pub_key, hsz);
  return the_mesh.uiSetPath(pub_key, path, hops + 1, hsz);
}

void UITask::neighborRoute(int i) {
  if (noLink()) return;
  int k = neighborContactIdx(i);
  ContactInfo ci;
  if (k < 0 || !the_mesh.getContactByIdx(k, ci)) return;
  if (!routeViaRepeater(ci.id.pub_key)) { toast("No route to the repeater yet"); return; }
  toast("Route set via the repeater");
  _dirty = true;
}

void UITask::neighborName(int i, bool route) {
  if (i < 0 || i >= _nb_n) return;
  memcpy(_nbk_pub, _nb[i].pub, 6);
  _nbk_route = route;
  _nbk_naming = true;
  snprintf(_nbk_name, sizeof(_nbk_name), "%02X%02X%02X%02X", _nb[i].pub[0], _nb[i].pub[1], _nb[i].pub[2], _nb[i].pub[3]);
  show(CydScreen::ContactName);
}

void UITask::neighborAdd(int i, bool route) {
  if (noLink()) return;
  if (i < 0 || i >= _nb_n || _nbk_pending) return;
  // the full key: 37 bytes a neighbour, 3 to a reply (130-byte buffer), same order as the list
  int off = i > 0 ? i - 1 : 0;
  uint8_t req[11] = { 0x06, 0, 3, (uint8_t)(off & 0xFF), (uint8_t)(off >> 8), 2 /* strongest first */, 32 };
  uint32_t rnd = (uint32_t)millis() * 2654435761u ^ ++_tag_ctr;
  memcpy(&req[7], &rnd, 4);
  uint32_t tag = 0, timeout = 0;
  if (the_mesh.uiSendRequest(_detail_pub, req, sizeof(req), tag, timeout) == MSG_SEND_FAILED) { toast("Request failed to send"); return; }
  memcpy(_nbk_pub, _nb[i].pub, 6);
  _nbk_route = route;
  _nbk_tag = tag;
  _nbk_pending = true;
  _nbk_deadline = millis() + (timeout ? timeout : 10000) + 3000;
  toast("Asking the repeater for its key\xE2\x80\xA6");
  _dirty = true;
}

bool UITask::onUnhandledResponse(const ContactInfo& from, uint32_t tag, const uint8_t* data, uint8_t len) {
  if (_tm_state == 1 && tag == _tm_tag && memcmp(from.id.pub_key, _tm_pub, 6) == 0) {   // telemetry: Cayenne LPP
    _tm_state = 2;
    _tm_rtt = millis() - _tm_sent;
#ifndef MESHSYD_HOST
    _tm_snr = (int8_t)radio_driver.getLastSNR(); _tm_has_snr = true;   // the reply's last leg
#endif
    _tm_len = len > sizeof(_tm_data) ? sizeof(_tm_data) : len;
    memcpy(_tm_data, data, _tm_len);
    if (_screen == CydScreen::Telemetry) _dirty = true;
    return true;
  }
  if (_nbk_pending && tag == _nbk_tag && memcmp(from.id.pub_key, _detail_pub, 6) == 0 && len >= 4) {
    _nbk_pending = false;
    uint16_t count; memcpy(&count, data + 2, 2);
    for (int i = 0; i < count && 4 + (i + 1) * 37 <= len; i++) {
      const uint8_t* e = data + 4 + i * 37;
      if (memcmp(e, _nbk_pub, 6) != 0) continue;
      char nm[32];   // typed (or the key prefix); its advert renames it
      if (_nbk_name[0]) snprintf(nm, sizeof(nm), "%s", _nbk_name);
      else snprintf(nm, sizeof(nm), "%02X%02X%02X%02X", e[0], e[1], e[2], e[3]);
      _nbk_name[0] = 0;
      int r = the_mesh.uiAddContact(nm, e, ADV_TYPE_REPEATER);
      if (r == 0) { toast("Contacts full"); return true; }
      bool routed = _nbk_route && routeViaRepeater(e);
      toast(r == -1 ? (routed ? "Already a contact \xC2\xB7 route set" : "Already in contacts")
                    : routed ? "Added \xC2\xB7 route via the repeater" : "Added as a repeater");
      _dirty = true;
      return true;
    }
    toast("Its list changed \xE2\x80\x94 refresh and try again");
    _dirty = true;
    return true;
  }
  if (!_nb_pending || tag != _nb_tag || memcmp(from.id.pub_key, _nb_pub, 6) != 0 || len < 4) return false;
  _nb_pending = false;
  uint16_t total, count;
  memcpy(&total, data, 2); memcpy(&count, data + 2, 2);
  _nb_total = total;
  _nb_n = 0;
  for (int i = 0; i < count && _nb_n < CYD_MAX_NEIGHBORS && 4 + (i + 1) * 11 <= len; i++) {
    const uint8_t* e = data + 4 + i * 11;
    CydNeighbor& n = _nb[_nb_n++];
    memcpy(n.pub, e, 6); memcpy(&n.ago, e + 6, 4); n.snr4 = (int8_t)e[10];
  }
  _nb_at = millis();
  _dirty = true;
  return true;
}

void UITask::repeaterAdvert() {
  if (noLink()) return;
  if (isAdminFor(_detail_pub)) { sendCli("advert"); return; }
  _after_login_advert = true;
  adminOpen(CydScreen::Console);
}

void UITask::setContactSearch(const char* q) {
  while (*q == ' ') q++;
  strncpy(_ct_search, q, sizeof(_ct_search) - 1);
  _ct_search[sizeof(_ct_search) - 1] = 0;
  show(CydScreen::Contacts);
}

static char lower_c(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

bool UITask::contactShown(const ContactInfo& ci) const {
  bool person = ci.type == ADV_TYPE_CHAT;
  if (_contact_filter == 1 && !person) return false;
  if (_contact_filter == 2 && person) return false;
  if (!_ct_search[0]) return true;
  // name: case-insensitive substring
  for (const char* s = ci.name; *s; s++) {
    const char* a = s; const char* b = _ct_search;
    while (*a && *b && lower_c(*a) == lower_c(*b)) { a++; b++; }
    if (!*b) return true;
  }
  // key: hex prefix, spaces ignored ("3031", "30 31")
  char hex[24]; int n = 0;
  for (const char* b = _ct_search; *b && n < (int)sizeof(hex) - 1; b++) {
    char c = lower_c(*b);
    if (c == ' ') continue;
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    hex[n++] = c;
  }
  if (n < 2) return false;
  for (int i = 0; i < n; i++) {
    uint8_t v = ci.id.pub_key[i / 2];
    char c = "0123456789abcdef"[i % 2 ? v & 15 : v >> 4];
    if (c != hex[i]) return false;
  }
  return true;
}

// About: what runs where. Host builds: MeshSyd is the app, MeshCore is the connected node's firmware.
int UITask::aboutRows(const char** keys, char (*vals)[48], int max) const {
  int n = 0;
#define ABOUT(k, ...) do { if (n < max) { keys[n] = k; snprintf(vals[n], 48, __VA_ARGS__); n++; } } while (0)
  ABOUT("MeshSyd", "%s \xC2\xB7 built %s", MESHSYD_VERSION, __DATE__);
#ifdef MESHSYD_HOST
  ABOUT("MeshCore (node)", "%s \xC2\xB7 %s", the_mesh.uiFwVersion(), the_mesh.uiFwBuildDate());
  ABOUT("Node device", "%s", the_mesh.uiDeviceName());
  const uint8_t* k = the_mesh.selfPubKey();
#else
  ABOUT("MeshCore", "%s \xC2\xB7 %s", the_mesh.uiFwVersion(), the_mesh.uiFwBuildDate());
  ABOUT("Device", "%s", the_mesh.uiDeviceName());
  const uint8_t* k = the_mesh.self_id.pub_key;
#endif
  ABOUT("LVGL", "%d.%d.%d", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
  ABOUT("Public key", "%02X%02X%02X%02X%02X%02X\xE2\x80\xA6", k[0], k[1], k[2], k[3], k[4], k[5]);
  ABOUT("Battery", "%u mV", getBattMilliVolts());
#ifndef MESHSYD_HOST
  ABOUT("Free memory", "%u KB (lowest %u KB)", (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(ESP.getMinFreeHeap() / 1024));
#endif
#undef ABOUT
  return n;
}

// Public (the well-known key) or a hashtag channel (key = sha256(name)): anyone can join by name,
// so there's no key worth sharing.
bool UITask::channelIsPublic(const ChannelDetails& cd) {
  static const uint8_t PUB[16] = { 0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a, 0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72 };
  if (memcmp(cd.channel.secret, PUB, 16) == 0 || cd.name[0] == '#') return true;
  uint8_t h[16];
  char tag[34]; snprintf(tag, sizeof(tag), "#%s", cd.name);   // a hashtag channel saved without its '#'
  mesh::Utils::sha256(h, 16, (const uint8_t*)tag, strlen(tag));
  return memcmp(cd.channel.secret, h, 16) == 0;
}

const char* UITask::regionName() const { return the_mesh.uiDefaultScope(); }

void UITask::setRegion(const char* name) {
  if (noLink()) return;
  char t[48];
  if (!the_mesh.uiSetDefaultScope(name)) { toast("Couldn't set the region"); return; }
  if (regionName()[0]) snprintf(t, sizeof(t), "Region: %s", regionName());
  else snprintf(t, sizeof(t), "No region");
  toast(t);
}

bool UITask::repeatOn() const { return the_mesh.uiRepeatEnabled(); }
uint32_t UITask::repeatCount() const { return the_mesh.ui_fwd_count; }

void UITask::toggleRepeat() {
  if (noLink()) return;
  bool on = !the_mesh.uiRepeatEnabled();
  char t[48];
  // MeshSyd firmware allows repeat at any frequency (MESHSYD_ANY_REPEAT_FREQ); a stock node
  // connected from the desktop/Android app only on 433 / 869.495 / 918 MHz
  if ((on && !the_mesh.uiRepeatAllowed()) || !the_mesh.uiSetRepeat(on)) {
    if (rptMode()) snprintf(t, sizeof(t), on ? "It refused to turn repeat on" : "Couldn't turn repeat off");
    else if (on) snprintf(t, sizeof(t), "Not allowed on %.3f MHz", _node_prefs->freq);
    else snprintf(t, sizeof(t), "Couldn't turn repeat off");
    toast(t);
    return;
  }
  toast(on ? "Repeating other nodes' packets" : "Repeat off");
  _dirty = true;
}

void UITask::requestStatus() {
  if (noLink()) return;
  uint32_t timeout = 0;
  if (the_mesh.uiSendStatusReq(_detail_pub, timeout) == MSG_SEND_FAILED) { toast("Status request failed"); return; }
  _status_pending = true;
  _status_deadline = millis() + (timeout ? timeout : 10000) + 3000;
  _dirty = true;
}

void UITask::onStatusResult(const ContactInfo& contact, const uint8_t* data, uint8_t len) {
  if (memcmp(contact.id.pub_key, _detail_pub, 6) != 0) return;
  _status_pending = false;
  _status_len = len > sizeof(_status) ? sizeof(_status) : len;
  memcpy(_status, data, _status_len);
  _status_at = millis();
  _dirty = true;
}

void UITask::consoleAppend(const char* prefix, const char* text) {
  if (!_console) { _console = (char*)calloc(CYD_CONSOLE_LEN, 1); if (!_console) return; }
  char line[200];
  snprintf(line, sizeof(line), "%s%s\n", prefix, text);
  size_t cur = strlen(_console), add = strlen(line);
  if (add >= CYD_CONSOLE_LEN) return;
  if (cur + add >= CYD_CONSOLE_LEN) {   // drop oldest lines
    size_t drop = cur + add - CYD_CONSOLE_LEN + 1;
    char* nl = strchr(_console + drop, '\n');
    size_t cut = nl ? (nl - _console) + 1 : cur;
    memmove(_console, _console + cut, cur - cut + 1);
    cur -= cut;
  }
  memcpy(_console + cur, line, add + 1);
  _dirty = true;
}

// ---- repeater mode: the link is a repeater's USB console (host only; see MyMesh::rptRun) ----
bool UITask::rptMode() const {
#ifdef MESHSYD_HOST
  return the_mesh.uiRepeater();
#else
  return false;
#endif
}

#ifdef MESHSYD_HOST
static double rpt_num(const std::string& js, const char* key) {   // {"key":123,...} -> 123 (0 when missing)
  std::string q = std::string("\"") + key + "\":";
  size_t p = js.find(q);
  return p == std::string::npos ? 0 : atof(js.c_str() + p + q.size());
}
#endif

bool UITask::rptRoom() const {
#ifdef MESHSYD_HOST
  return rptMode() && the_mesh.rptRole() == "room_server";
#else
  return false;
#endif
}

// "posts <since>" (MeshSyd's room/ firmware): "<time> <author key, 8 hex> <text>" per line, oldest first
void UITask::rptPollPosts() {
#ifdef MESHSYD_HOST
  if (!rptRoom()) return;
  if (_room_conv < 0 || !_convs[_room_conv].used || !_convs[_room_conv].is_channel || _convs[_room_conv].chan_idx != 0xFE) {
    _room_conv = findOrAddChannelConv(0xFE, _node_prefs->node_name);
    if (_room_conv < 0) return;
    _room_since = 0;   // saved history (this room's folder): go on after its newest post
    for (int i = 0; i < CYD_MAX_MSGS; i++)
      if (_msgs[i].conv == _room_conv && _msgs[i].ts > _room_since) _room_since = _msgs[i].ts;
  }
  const bool history = _room_since == 0;   // what it kept before we connected: not "unread"
  char cmd[24]; snprintf(cmd, sizeof(cmd), "posts %lu", (unsigned long)_room_since);
  std::string r, lines;
  if (!the_mesh.rptRun(cmd, &r, 3000, &lines)) return;
  if (r.find("posts") == std::string::npos) return;   // stock room firmware: "Unknown command"
  const uint8_t* me = the_mesh.selfPubKey();
  char mine[9]; snprintf(mine, sizeof(mine), "%02X%02X%02X%02X", me[0], me[1], me[2], me[3]);
  for (size_t p = 0; p < lines.size(); ) {
    size_t e = lines.find('\n', p); if (e == std::string::npos) e = lines.size();
    std::string ln = lines.substr(p, e - p);
    p = e + 1;
    while (!ln.empty() && ln.back() == '\r') ln.pop_back();
    unsigned long ts; char who[9]; int off = 0;
    if (sscanf(ln.c_str(), "%lu %8[0-9A-Fa-f] %n", &ts, who, &off) < 2 || off <= 0 || ts <= _room_since) continue;
    bool out = strcasecmp(who, mine) == 0;   // the room's own (room.post from here): ours
    addMsg(_room_conv, out, out ? nullptr : who, ln.c_str() + off, (uint32_t)ts, 0, out ? 2 : 0, history);
    _room_since = (uint32_t)ts;
  }
#endif
}

void UITask::rptRefresh() {
#ifdef MESHSYD_HOST
  if (!rptMode()) return;
  std::string r;
  CydRpt& t = _rpt;
  if (!t.board[0]) {   // once: what never changes while connected
    if (the_mesh.rptRun("board", &r)) snprintf(t.board, sizeof(t.board), "%s", r.c_str());
    if (the_mesh.rptRun("get radio", &r) && r.size() > 2) {
      float f = 0, bw = 0; int sf = 0, cr = 0;
      if (sscanf(r.c_str() + 2, "%f,%f,%d,%d", &f, &bw, &sf, &cr) == 4)
        snprintf(t.radio, sizeof(t.radio), "%.3f \xC2\xB7 BW%g \xC2\xB7 SF%d/%d", f, bw, sf, cr);
    }
    if (the_mesh.rptRun("get tx", &r) && r.size() > 2) snprintf(t.tx, sizeof(t.tx), "%s", r.c_str() + 2);
    t.guest[0] = 0;
    if (the_mesh.rptRun("get guest.password", &r) && r.compare(0, 2, "> ") == 0) snprintf(t.guest, sizeof(t.guest), "%s", r.c_str() + 2);
  }
  if (the_mesh.rptRun("stats-core", &r)) {
    t.batt_mv = rpt_num(r, "battery_mv"); t.uptime = rpt_num(r, "uptime_secs");
    t.errors = rpt_num(r, "errors"); t.queue = rpt_num(r, "queue_len");
  }
  if (the_mesh.rptRun("stats-radio", &r)) {
    t.noise = rpt_num(r, "noise_floor"); t.rssi = rpt_num(r, "last_rssi"); t.snr = rpt_num(r, "last_snr");
    t.tx_air = rpt_num(r, "tx_air_secs"); t.rx_air = rpt_num(r, "rx_air_secs");
  }
  if (the_mesh.rptRun("stats-packets", &r)) {
    t.recv = rpt_num(r, "recv"); t.sent = rpt_num(r, "sent"); t.flood_tx = rpt_num(r, "flood_tx");
    t.direct_tx = rpt_num(r, "direct_tx"); t.flood_rx = rpt_num(r, "flood_rx"); t.direct_rx = rpt_num(r, "direct_rx");
    t.recv_err = rpt_num(r, "recv_errors");
  }
  // its clock counted on from the last reading (exact to the second after we set it)
  uint32_t counted = t.clock_epoch ? t.clock_epoch + uint32_t((millis() - t.at) / 1000) : 0;
  t.at = millis();
  if (the_mesh.rptRun("clock", &r)) {   // "23:06 - 13/12/2026 UTC"
    snprintf(t.clock, sizeof(t.clock), "%s", r.c_str());
    int hh, mm, d, mo, y;
    t.clock_epoch = 0;
    if (sscanf(r.c_str(), "%d:%d - %d/%d/%d", &hh, &mm, &d, &mo, &y) == 5 && y >= 1970 && mo >= 1 && mo <= 12) {
      y -= mo <= 2; long era = y / 400; unsigned yoe = unsigned(y - era * 400);   // days from civil (UTC)
      unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
      long days = era * 146097 + long(doe) - 719468;
      t.clock_epoch = uint32_t(days * 86400L + hh * 3600L + mm * 60L);
      // the console gives minutes only: within that minute, keep the count (its seconds)
      if (counted >= t.clock_epoch && counted < t.clock_epoch + 60) t.clock_epoch = counted;
    }
  }
  requestNeighbors();   // its count on Home
  t.have = true;
  _dirty = true;
#endif
}

bool UITask::rptSetName(const char* name) {
#ifdef MESHSYD_HOST
  std::string r, c = std::string("set name ") + name;
  if (!the_mesh.rptRun(c.c_str(), &r, 3000) || r.compare(0, 2, "OK") != 0) {
    toast(r.empty() ? "No answer" : r.c_str());   // e.g. "Error, bad chars"
    return false;
  }
  snprintf(_node_prefs->node_name, sizeof(_node_prefs->node_name), "%s", name);
  toast("Name saved (its next advert carries it)");
  _dirty = true;
  return true;
#else
  return false;
#endif
}

void UITask::rptSetPassword(const char* pw) {
#ifdef MESHSYD_HOST
  bool admin = _rpt_pw_kind == 1;
  if (admin && !pw[0]) { toast("The admin password can't be empty"); return; }
  std::string r, c = admin ? std::string("password ") + pw : std::string("set guest.password ") + pw;
  bool ok = the_mesh.rptRun(c.c_str(), &r, 3000) && (admin ? r.compare(0, 12, "password now") == 0 : r.compare(0, 2, "OK") == 0);
  if (!ok) { toast(r.empty() ? "No answer" : r.c_str()); return; }   // e.g. "Error, must differ from ..."
  if (!admin) snprintf(_rpt.guest, sizeof(_rpt.guest), "%s", pw);
  toast(admin ? "Admin password changed" : pw[0] ? "Guest password changed"
        : rptRoom() ? "No guest password: anyone can join" : "Guest password removed");
#endif
}

void UITask::rptAction(int a) {
#ifdef MESHSYD_HOST
  std::string r;
  char cmd[32];
  uint32_t set_to = 0;
  switch (a) {
    case 0: snprintf(cmd, sizeof(cmd), "advert"); break;
    case 1: snprintf(cmd, sizeof(cmd), "advert.zerohop"); break;
    case 2:
      if (!clock_valid()) { toast("This device's clock isn't set"); return; }
      snprintf(cmd, sizeof(cmd), "time %lu", (unsigned long)now_epoch()); set_to = now_epoch(); break;
    default: snprintf(cmd, sizeof(cmd), "reboot"); break;
  }
  consoleAppend("> ", cmd);
  bool ok = the_mesh.rptRun(cmd, &r, 3000);
  consoleAppend("", !ok ? "(no answer)" : r.empty() ? "(done)" : r.c_str());
  if (a == 3) { toast("Rebooting\xE2\x80\xA6"); return; }   // (USB drops: back to the connection screen)
  if (ok && a <= 1 && r.find("OK") == 0) toast(a == 0 ? "Advert sent to the whole mesh" : "Advert sent to nearby nodes");
  else toast(!ok ? "No answer" : r.empty() ? "Done" : r.c_str());
  if (a == 2) {   // show its new clock
    if (ok && r.find("OK") == 0) { _rpt.clock_epoch = set_to; _rpt.at = millis(); }
    _rpt_next = 0;
  }
#endif
}

void UITask::sendCli(const char* cmd) {
#ifdef MESHSYD_HOST
  if (rptMode()) {   // the console itself: the reply comes back at once
    consoleAppend("> ", cmd);
    std::string r;
    bool ok = the_mesh.rptRun(cmd, &r, 3000);
    consoleAppend("", !ok ? "(no answer)" : r.empty() ? "(done)" : r.c_str());
    if (strncmp(cmd, "set ", 4) == 0) { _rpt.board[0] = 0; _rpt_next = 0; }   // e.g. set radio: read it again
    show(CydScreen::Console);
    return;
  }
#endif
  if (noLink()) return;
  uint32_t timeout = 0;
  consoleAppend("> ", cmd);
  if (the_mesh.uiSendCli(_admin_pub, cmd, timeout) == MSG_SEND_FAILED) consoleAppend("", "(send failed)");
  else { _cli_pending = true; _cli_deadline = millis() + (timeout ? timeout : 10000) + 4000; }
  show(CydScreen::Console);
}

// Ping = trace round trip along a repeater's / room server's stored route (SNR at every hop). People have
// Telemetry instead: companions don't forward traces.
// Cayenne LPP value -> "Battery" "3.92 V" etc.; returns the value's size (0: unknown type, stop).
int meshsyd_lpp_item(uint8_t type, const uint8_t* v, char* k, size_t kn, char* out, size_t on) {
  auto be = [&](int n, bool sgn) { int32_t x = 0; for (int i = 0; i < n; i++) x = (x << 8) | v[i];
                                   if (sgn && (v[0] & 0x80)) x -= (int32_t)1 << (8 * n); return x; };
  switch (type) {
    case 0: case 1:  snprintf(k, kn, type ? "Output" : "Input"); snprintf(out, on, "%s", v[0] ? "On" : "Off"); return 1;
    case 142:        snprintf(k, kn, "Switch"); snprintf(out, on, "%s", v[0] ? "On" : "Off"); return 1;
    case 102:        snprintf(k, kn, "Presence"); snprintf(out, on, "%s", v[0] ? "Yes" : "No"); return 1;
    case 104:        snprintf(k, kn, "Humidity"); snprintf(out, on, "%d.%d %%", v[0] / 2, v[0] % 2 * 5); return 1;
    case 120:        snprintf(k, kn, "Percent"); snprintf(out, on, "%d %%", v[0]); return 1;
    case 2: case 3:  { int32_t x = be(2, true); snprintf(k, kn, type == 2 ? "Analog in" : "Analog out");
                       snprintf(out, on, "%s%ld.%02ld", x < 0 ? "-" : "", labs(x) / 100, labs(x) % 100); return 2; }
    case 101:        snprintf(k, kn, "Light"); snprintf(out, on, "%ld lux", (long)be(2, false)); return 2;
    case 103:        { int32_t x = be(2, true); snprintf(k, kn, "Temperature");
                       snprintf(out, on, "%s%ld.%ld \xC2\xB0" "C", x < 0 ? "-" : "", labs(x) / 10, labs(x) % 10); return 2; }
    case 115:        { int32_t x = be(2, false); snprintf(k, kn, "Pressure"); snprintf(out, on, "%ld.%ld hPa", x / 10, x % 10); return 2; }
    case 116:        { int32_t x = be(2, false); snprintf(k, kn, "Voltage"); snprintf(out, on, "%ld.%02ld V", x / 100, x % 100); return 2; }
    case 117:        { int32_t x = be(2, true); snprintf(k, kn, "Current"); snprintf(out, on, "%ld mA", (long)x); return 2; }
    case 121:        snprintf(k, kn, "Altitude"); snprintf(out, on, "%ld m", (long)be(2, true)); return 2;
    case 125:        snprintf(k, kn, "Concentration"); snprintf(out, on, "%ld ppm", (long)be(2, false)); return 2;
    case 128:        snprintf(k, kn, "Power"); snprintf(out, on, "%ld W", (long)be(2, false)); return 2;
    case 132:        snprintf(k, kn, "Direction"); snprintf(out, on, "%ld\xC2\xB0", (long)be(2, false)); return 2;
    case 135:        snprintf(k, kn, "Colour"); snprintf(out, on, "#%02X%02X%02X", v[0], v[1], v[2]); return 3;
    case 100:        snprintf(k, kn, "Value"); snprintf(out, on, "%lu", (unsigned long)be(4, false)); return 4;
    case 118:        snprintf(k, kn, "Frequency"); snprintf(out, on, "%lu Hz", (unsigned long)be(4, false)); return 4;
    case 130:        { int32_t x = be(4, false); snprintf(k, kn, "Distance"); snprintf(out, on, "%ld.%03ld m", x / 1000, x % 1000); return 4; }
    case 131:        { int32_t x = be(4, false); snprintf(k, kn, "Energy"); snprintf(out, on, "%ld.%03ld kWh", x / 1000, x % 1000); return 4; }
    case 133:        { snprintf(k, kn, "Time"); uint32_t t = (uint32_t)be(4, false); fmt_hm(t, out, on); return 4; }
    case 113: case 134: snprintf(k, kn, type == 113 ? "Acceleration" : "Gyro");
                     snprintf(out, on, "%ld, %ld, %ld", (long)be(2, true), (long)((int16_t)((v[2] << 8) | v[3])), (long)((int16_t)((v[4] << 8) | v[5]))); return 6;
    case 136: {      // GPS: lat, lon 0.0001 deg, alt 0.01 m (3 bytes each, signed)
      auto s3 = [&](const uint8_t* p) { int32_t x = (p[0] << 16) | (p[1] << 8) | p[2]; if (x & 0x800000) x -= 0x1000000; return x; };
      int32_t la = s3(v), lo = s3(v + 3);
      snprintf(k, kn, "Location");
      snprintf(out, on, "%s%ld.%04ld, %s%ld.%04ld", la < 0 ? "-" : "", labs(la) / 10000, labs(la) % 10000,
               lo < 0 ? "-" : "", labs(lo) / 10000, labs(lo) % 10000);
      return 9;
    }
  }
  return 0;
}

// ---- telemetry: a contact's battery, location, sensors (if they share them with us) ----
void UITask::telemetryOpen() {
  if (memcmp(_tm_pub, _detail_pub, 6) != 0) { memcpy(_tm_pub, _detail_pub, 6); _tm_state = 0; _tm_len = 0; }
  if (_tm_state != 1) requestTelemetry();
  show(CydScreen::Telemetry);
}

void UITask::requestTelemetry() {
  if (noLink()) return;
  // [type][inverse permission mask: 0 = everything they allow][3 reserved][4 random: packet uniqueness]
  uint8_t req[9] = { 0x03 /* REQ_TYPE_GET_TELEMETRY_DATA */, 0 };
  uint32_t r = (uint32_t)millis() * 2654435761u ^ ++_tag_ctr;
  memcpy(&req[5], &r, 4);
  uint32_t tag = 0, timeout = 0;
  memcpy(_tm_pub, _detail_pub, 6);
  _tm_has_snr = false;
  if (the_mesh.uiSendRequest(_detail_pub, req, sizeof(req), tag, timeout) == MSG_SEND_FAILED) { _tm_state = 4; _dirty = true; return; }
  _tm_tag = tag;
  _tm_state = 1;
  _tm_sent = millis();
  _tm_deadline = _tm_sent + (timeout ? timeout : 10000) + 3000;
  _dirty = true;
}

// Telemetry permissions are per contact only (MeshCore "contact flags" mode, as other apps' per-contact
// options): what a contact gets when it asks: nothing, battery, battery + location. Battery comes first: a node
// doesn't answer at all without it. Sensors (environment) are left as another app set them.
static const char* const PERM_TXT[] = { "Nothing", "Battery", "Battery, location" };
int UITask::contactPermsIdx() const {
  if ((the_mesh.uiTelemetryModes() & 3) == 2) return -1;   // "allow all" from another app
  ContactInfo* c = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  uint8_t p = c ? (c->flags >> 1) & 3 : 0;
  return p == 3 ? 2 : p == 1 ? 1 : 0;   // location alone: nothing (no answer without battery)
}
const char* UITask::contactPermsText(char* buf, size_t n) const {
  (void)buf; (void)n;
  int i = contactPermsIdx();
  return i < 0 ? "Everyone (set in another app)" : PERM_TXT[i];
}
void UITask::setContactPerms(int idx) {
  if (noLink() || idx < 0 || idx > 2) return;
  ContactInfo* c = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!c) return;
  uint8_t perms = (uint8_t)(((c->flags >> 1) & 4) | (idx == 2 ? 3 : idx));   // sensors bit kept
  uint8_t m = the_mesh.uiTelemetryModes(), want = (m & 0x30) | 0x05;          // battery, location: contact flags
  if (m != want && !the_mesh.uiSetTelemetryModes(want)) { toast("Couldn't change it"); return; }
  if (!the_mesh.uiSetContactPerms(_detail_pub, perms)) { toast("Couldn't change it"); return; }
  _dirty = true;
}
// Once per node connected: a node that denies battery / location ignores per-contact permissions, so it is moved
// to "contact flags" for them (contacts without permissions still get nothing). "Allow all" is left alone.
void UITask::telemetryModeCheck() {
  if (offline()) return;
  const uint8_t* me = the_mesh.selfPubKey();
  static const uint8_t zero[6] = {};
  if (memcmp(me, zero, 6) == 0 || memcmp(me, _tm_mode_node, 6) == 0) return;   // not started yet / done
  memcpy(_tm_mode_node, me, 6);
  uint8_t m = the_mesh.uiTelemetryModes(), want = m;
  if ((m & 3) == 0) want |= 0x01;
  if (((m >> 2) & 3) == 0) want |= 0x04;
  if (want != m) the_mesh.uiSetTelemetryModes(want);
}

void UITask::contactPing() {
  if (noLink()) return;
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!ci) return;
  bool fwd = ci->type == ADV_TYPE_REPEATER || ci->type == ADV_TYPE_ROOM;
  uint8_t hops = ci->out_path_len == OUT_PATH_UNKNOWN ? 0 : (ci->out_path_len & 63);
  uint8_t hsz = ci->out_path_len == OUT_PATH_UNKNOWN ? 1 : (ci->out_path_len >> 6) + 1;
  if (!fwd) return;   // people: Telemetry instead (companions don't forward traces)
  // out along the route + the node itself, back the same way
  uint8_t th = trace_hsz(hsz);
  int entries = fwd ? 2 * hops + 1 : 2 * hops - 1;
  if (entries * th > MAX_PATH_SIZE) {
    snprintf(_ping_result, sizeof(_ping_result), "Route too long to ping");
    show(CydScreen::ContactDetail); return;
  }
  uint8_t path[MAX_PATH_SIZE];
  int n = 0;
  for (int i = 0; i < hops; i++) { memcpy(&path[n], &ci->out_path[i * hsz], th); n += th; }
  if (fwd) { memcpy(&path[n], ci->id.pub_key, th); n += th; }
  for (int i = (fwd ? hops : hops - 1) - 1; i >= 0; i--) { memcpy(&path[n], &ci->out_path[i * hsz], th); n += th; }
  uint8_t flags = trace_flags(th);
  uint32_t timeout = 0;
  // The reply's last leg comes from the first hop of the route (or the node itself when it's direct):
  // its frequency error is that node's crystal offset.
#ifndef MESHSYD_HOST
  if (hops == 0) { memcpy(_ping_from, ci->id.pub_key, 6); _ping_from_ok = true; }
  else _ping_from_ok = unique_contact_by_hash(&ci->out_path[0], hsz, _ping_from);
#endif
  _ping_tag = esp_random() | 1;
  obsStart(_ping_tag, true);
  if (!the_mesh.uiSendTrace(path, n, flags, _ping_tag, timeout)) {
    _ping_tag = 0;   // (else the timeout check replaces this with "No reply")
    snprintf(_ping_result, sizeof(_ping_result), "Ping failed to send");
  } else {
    _ping_sent = millis();
    _ping_deadline = _ping_sent + (timeout ? timeout : 8000) + 2000;
    snprintf(_ping_result, sizeof(_ping_result), "Pinging\xE2\x80\xA6");
  }
  show(CydScreen::ContactDetail);
}

// ---- MQTT: how far a ping / trace got ----
// Each repeater on a trace's path adds the SNR it heard and passes it on, so an observer's copy with k SNRs
// shows the first k hops received it. Kept: the furthest copy. Shown while waiting and after "No reply"
// (an observer only hears the legs near it, so a missing hop may just be out of every observer's range).
void UITask::onTraceObserved(uint32_t tag, uint8_t flags, const uint8_t* hashes, uint8_t hashes_len,
                             const int8_t* snrs, uint8_t reached, const char* origin) {
  if (!_obs_tag || tag != _obs_tag) return;
  uint8_t hsz = 1 << (flags & 3);
  if (hashes_len > sizeof(_obs_hashes) || (size_t)reached * hsz > hashes_len) return;   // malformed (feed data)
  if (_obs_reached != 0xFF && reached <= _obs_reached) return;
  _obs_reached = reached; _obs_flags = flags;
  _obs_hlen = hashes_len > sizeof(_obs_hashes) ? sizeof(_obs_hashes) : hashes_len;
  memcpy(_obs_hashes, hashes, _obs_hlen);
  obsRefresh();
}

int UITask::obsSuffix(char* buf, size_t n) const {
  buf[0] = 0;
  if (!_obs_tag || _obs_reached == 0xFF) return 0;
  uint8_t hsz = 1 << (_obs_flags & 3), total = _obs_hlen / hsz;
  if (_obs_reached > total) return 0;   // (onTraceObserved drops these)
  if (_obs_reached == 0) return snprintf(buf, n, " \xC2\xB7 MQTT: seen leaving, no hop yet");
  int len = snprintf(buf, n, " \xC2\xB7 MQTT: reached");
  int k = _obs_reached, from = k > 3 ? k - 3 : 0;   // the last three hops reached
  if (from) len += snprintf(buf + len, n - len, " \xE2\x80\xA6");
  for (int i = from; i < k && len < (int)n - 16; i++) {
    char nm[12];
    ContactInfo* r = the_mesh.lookupContactByPubKey(&_obs_hashes[i * hsz], hsz);
    if (r && r->name[0]) snprintf(nm, sizeof(nm), "%.10s", r->name); else snprintf(nm, sizeof(nm), "%02X", _obs_hashes[i * hsz]);
    len += snprintf(buf + len, n - len, "%s %s", i > from ? " >" : "", nm);
  }
  if (len < (int)n - 16) len += snprintf(buf + len, n - len, " (%d of %d hops)", k, total);
  return len;
}

void UITask::obsRefresh() {
  char suf[80]; obsSuffix(suf, sizeof(suf));
  if (_obs_ping) {
    if (_ping_tag == _obs_tag) snprintf(_ping_result, sizeof(_ping_result), "Pinging\xE2\x80\xA6%s", suf);
    else if (_obs_failed) snprintf(_ping_result, sizeof(_ping_result), "No reply%s", suf);
    else return;
    if (_screen == CydScreen::ContactDetail) _dirty = true;
  } else {
    if (_trace_tag == _obs_tag) snprintf(_trace_result, sizeof(_trace_result), "Tracing\xE2\x80\xA6%s", suf);
    else if (_obs_failed) snprintf(_trace_result, sizeof(_trace_result), "No reply%s", suf[0] ? suf : traceNoReply());
    else return;
    if (_screen == CydScreen::PathEdit) _dirty = true;
  }
}

void UITask::onTraceRecv(mesh::Packet* pkt, uint32_t tag, uint32_t auth_code, uint8_t flags,
                         const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) {
  if (_trace_tag && tag == _trace_tag) {   // built trace: round trip + SNR heard at each hop, then ours
    _trace_tag = 0;
    uint8_t hops = path_len >> (flags & 0x03), hsz = 1 << (flags & 0x03);
    unsigned long rtt = millis() - _trace_sent;
    int len = snprintf(_trace_result, sizeof(_trace_result), "%lu.%lu s \xC2\xB7 SNR", rtt / 1000, (rtt % 1000) / 100);
    for (int i = 0; i < hops && len < (int)sizeof(_trace_result) - 24; i++) {
      char nm[12];
      ContactInfo* r = the_mesh.lookupContactByPubKey(&path_hashes[i * hsz], hsz);
      if (r && r->name[0]) snprintf(nm, sizeof(nm), "%.8s", r->name); else snprintf(nm, sizeof(nm), "%02X", path_hashes[i * hsz]);
      len += snprintf(_trace_result + len, sizeof(_trace_result) - len, "%s %s %d", i ? "," : "", nm, (int8_t)path_snrs[i] / 4);
    }
    if (len < (int)sizeof(_trace_result) - 12)
      snprintf(_trace_result + len, sizeof(_trace_result) - len, ", you %d dB", (int)pkt->getSNR());
    _dirty = true;
    return;
  }
  if (!_ping_tag || tag != _ping_tag) return;
  _ping_tag = 0;
  uint8_t hops = path_len >> (flags & 0x03);
  unsigned long rtt = millis() - _ping_sent;
  int len = snprintf(_ping_result, sizeof(_ping_result), "%lu.%lu s", rtt / 1000, (rtt % 1000) / 100);
  // SNR at each hop (dB), plus ours for the final leg
  for (int i = 0; i < hops && len < (int)sizeof(_ping_result) - 8; i++)
    len += snprintf(_ping_result + len, sizeof(_ping_result) - len, "%s%d", i ? " / " : " \xC2\xB7 SNR ", (int8_t)path_snrs[i] / 4);
  if (len < (int)sizeof(_ping_result) - 8)
    len += snprintf(_ping_result + len, sizeof(_ping_result) - len, "%s%d dB", hops ? " / " : " \xC2\xB7 SNR ", (int)pkt->getSNR());
#ifndef MESHSYD_HOST
  // The reply's frequency error goes to its sender's stats (shown on "Last heard"), not into the ping line.
  if (_ping_from_ok) feiAdd(_ping_from, radio_driver.getLastFreqError());   // of the node that sent the last leg
#endif
  _dirty = true;
}

// ---- channel replies and mentions ----
bool UITask::canReply(int slot) const {
  const CydMsg* m = msgAt(slot);
  return m && !m->out && m->sender[0] && m->conv < CYD_MAX_CONVS && _convs[m->conv].is_channel;
}
void UITask::replyTo(int slot) {
  if (!canReply(slot)) return;
  const CydMsg* m = msgAt(slot);
  _open_conv = m->conv;
  strncpy(_reply_to, m->sender, sizeof(_reply_to) - 1);
  _reply_to[sizeof(_reply_to) - 1] = 0;
  show(CydScreen::Compose);
}
int UITask::replyPrefix(char* buf, size_t n) const {
  if (!n) return 0;
  buf[0] = 0;
  if (!_reply_to[0]) return 0;
  int k = snprintf(buf, n, "@[%s] ", _reply_to);
  return k < 0 ? 0 : k >= (int)n ? (int)n - 1 : k;
}
bool UITask::mentionsMe(const char* text) const {
  const char* me = the_mesh.getNodeName();
  if (!text || !me || !me[0]) return false;
  size_t ml = strlen(me);
  for (const char* p = strstr(text, "@["); p; p = strstr(p + 2, "@["))
    if (strncmp(p + 2, me, ml) == 0 && p[2 + ml] == ']') return true;
  return false;
}
bool UITask::fmtMentions(const char* in, char* out, size_t n) const {
  const char* me = the_mesh.getNodeName();
  size_t ml = me ? strlen(me) : 0;
  bool changed = false;
  size_t o = 0;
  if (!n) return false;
  for (const char* p = in; *p && o + 1 < n; ) {
    const char* end = (p[0] == '@' && p[1] == '[') ? strchr(p + 2, ']') : nullptr;
    if (end && end - p - 2 > 0 && end - p - 2 <= 31) {
      size_t nl = end - p - 2;
      bool mine = ml && nl == ml && strncmp(p + 2, me, ml) == 0;
      if (o + 10 + nl + 1 >= n) break;
      o += snprintf(out + o, n - o, "#%06X @", (unsigned)(mine ? C_AMBER_TXT : C_ACCENT));
      for (size_t k = 0; k < nl; k++) if (p[2 + k] != '#') out[o++] = p[2 + k];   // '#' would end the colour
      out[o++] = '#';
      p = end + 1; changed = true;
      continue;
    }
    if (*p == '#') { if (o + 2 >= n) break; out[o++] = '#'; out[o++] = '#'; p++; changed = true; continue; }
    out[o++] = *p++;
  }
  out[o] = 0;
  return changed;
}

void UITask::sendCompose(const char* text, uint8_t route) {
#ifdef MESHSYD_HOST
  if (rptRoom() && _open_conv == _room_conv) {   // a post as the room itself (its members get it over the mesh)
    if (!text || !text[0]) return;
    std::string cmd = std::string("room.post ") + text, r;
    bool ok = the_mesh.rptRun(cmd.c_str(), &r, 3000);
    if (!ok || r != "OK") toast(!ok ? "No answer" : r.c_str());
    rptPollPosts();
    show(CydScreen::Conversation);
    return;
  }
#endif
  if (noLink()) return;
  _reply_to[0] = 0;
  if (_open_conv < 0 || !text || !text[0]) return;
  CydConv& c = _convs[_open_conv];
  uint32_t ts = rtc_clock.getCurrentTimeUnique();
  uint32_t tag = ++_tag_ctr;
  the_mesh.uiTrackNextTx(tag, c.is_channel ? PAYLOAD_TYPE_GRP_TXT : PAYLOAD_TYPE_TXT_MSG);
  if (c.is_channel) {
    ChannelDetails cd;
    if (!the_mesh.getChannel(c.chan_idx, cd)) { toast("Channel not found"); return; }
    bool ok = the_mesh.sendGroupMessage(ts, cd.channel, the_mesh.getNodeName(), text, strlen(text));
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: channel send '%s' idx %d ts %lu -> %s\n", cd.name, c.chan_idx, (unsigned long)ts, ok ? "queued" : "FAILED");
#endif
    addMsg(_open_conv, true, nullptr, text, now_epoch(), 0, ok ? 2 : 3);
#ifdef MESHSYD_HOST
    _msgs[(_msg_head + CYD_MAX_MSGS - 1) % CYD_MAX_MSGS].sts = ts;   // the timestamp in the packet (MQTT matches it)
#endif
    if (ok) heardAdd(tag, HE_SENT, OUT_PATH_UNKNOWN);
  } else {
    ContactInfo* ci = the_mesh.lookupContactByPubKey(c.pub_prefix, 6);
    if (!ci) { toast("Contact not found"); return; }
    addMsg(_open_conv, true, nullptr, text, now_epoch(), 0, 1);
    _msgs[(_msg_head + CYD_MAX_MSGS - 1) % CYD_MAX_MSGS].tag = tag;
    _msgs[(_msg_head + CYD_MAX_MSGS - 1) % CYD_MAX_MSGS].route = route + 1;
    // take a free retry slot, or the oldest one (that message then just stops retrying)
    CydRetry* slot = &_retry[0];
    for (auto& r : _retry) { if (!r.tag) { slot = &r; break; } if ((long)(r.deadline - slot->deadline) < 0) slot = &r; }
    if (slot->tag && !slot->done) { CydMsg* om = msgByTag(slot->tag); if (om && om->status == 1) om->status = 4; }
    memset(slot, 0, sizeof(*slot));
    slot->tag = tag;
    memcpy(slot->pub, ci->id.pub_key, 6);
    slot->send_ts = ts;
    slot->route = route;
    slot->total = route == CYD_ROUTE_DIRECT ? RETRY_DIRECT_TRIES
                : route == CYD_ROUTE_FLOOD || ci->out_path_len == OUT_PATH_UNKNOWN ? RETRY_FLOOD_TRIES
                : RETRY_DIRECT_TRIES + 1;
    if (route == CYD_ROUTE_DIRECT) toast("Sending direct (nearby only)");
    else if (route == CYD_ROUTE_FLOOD) toast("Sending by flood");
    if (!retrySend(*slot)) {
      slot->tag = 0;
      CydMsg* m = msgByTag(tag); if (m) m->status = 3;
    }
    show(CydScreen::Conversation);
    return;
  }
  _msgs[(_msg_head + CYD_MAX_MSGS - 1) % CYD_MAX_MSGS].tag = tag;
  show(CydScreen::Conversation);
}

// ---- Settings > Radio ----
static const UITask::RadioPreset RADIO_PRESETS[] = {
  { "USA / Canada",       910.525f,  62.5f,  7, 5 },
  { "EU / UK (narrow)",   869.618f,  62.5f,  8, 8 },
  { "EU / UK (long range)", 869.525f, 250.0f, 11, 5 },
  { "Australia",          915.800f, 250.0f, 10, 5 },
  { "New Zealand",        917.375f, 250.0f, 11, 5 },
};
static const float RADIO_BWS[] = { 7.8f, 10.4f, 15.6f, 20.8f, 31.25f, 41.7f, 62.5f, 125.0f, 250.0f, 500.0f };

const UITask::RadioPreset* UITask::radioPresets(int* n) { *n = sizeof(RADIO_PRESETS) / sizeof(RADIO_PRESETS[0]); return RADIO_PRESETS; }

void UITask::radioEditStart() {
  _rf_freq = _node_prefs->freq; _rf_bw = _node_prefs->bw; _rf_sf = _node_prefs->sf; _rf_cr = _node_prefs->cr;
  _rf_tx = _node_prefs->tx_power_dbm;
}

static bool feq(float a, float b, float eps) { return a > b ? a - b < eps : b - a < eps; }

bool UITask::radioChanged() const {
  return !feq(_rf_freq, _node_prefs->freq, 0.0005f) || !feq(_rf_bw, _node_prefs->bw, 0.05f) || _rf_sf != _node_prefs->sf ||
         _rf_cr != _node_prefs->cr || _rf_tx != _node_prefs->tx_power_dbm;
}

int UITask::radioPresetMatch() const {
  int n; const RadioPreset* p = radioPresets(&n);
  for (int i = 0; i < n; i++)
    if (feq(_rf_freq, p[i].freq, 0.0005f) && feq(_rf_bw, p[i].bw, 0.05f) && _rf_sf == p[i].sf && _rf_cr == p[i].cr) return i;
  return -1;
}

void UITask::radioStep(int field) {
  if (field == 0) {
    int n = sizeof(RADIO_BWS) / sizeof(RADIO_BWS[0]), k = 0;
    for (int i = 0; i < n; i++) if (feq(_rf_bw, RADIO_BWS[i], 0.05f)) k = (i + 1) % n;
    _rf_bw = RADIO_BWS[k];
  } else if (field == 1) _rf_sf = _rf_sf >= 12 || _rf_sf < 5 ? 5 : _rf_sf + 1;
  else _rf_cr = _rf_cr >= 8 || _rf_cr < 5 ? 5 : _rf_cr + 1;
}

int8_t UITask::maxTxPower() const { return the_mesh.uiMaxTxPower(); }

void UITask::radioApply() {
  if (noLink()) return;
  bool radio = !feq(_rf_freq, _node_prefs->freq, 0.0005f) || !feq(_rf_bw, _node_prefs->bw, 0.05f) ||
               _rf_sf != _node_prefs->sf || _rf_cr != _node_prefs->cr;
  if (radio && !the_mesh.uiSetRadio(_rf_freq, _rf_bw, _rf_sf, _rf_cr)) { toast("The node refused these settings"); return; }
  if (_rf_tx != _node_prefs->tx_power_dbm && !the_mesh.uiSetTxPower(_rf_tx)) { toast("The node refused this TX power"); return; }
  if (rptMode() && radio) {   // a repeater saves them; its radio changes when it restarts
    _rpt.board[0] = 0; _rpt_next = 0;   // (read again)
    rptAskReboot();
  } else
  toast("Radio settings applied");
  radioEditStart();
  _dirty = true;
}

// ---- Settings > Node: identity key ----
bool UITask::nodeKeyHex(char* out, size_t n) {
  if (noLink()) return false;
  uint8_t k[64];
  int r = the_mesh.uiExportKey(k);
  if (r != 1) { toast(r < 0 ? "This node's firmware doesn't allow key export" : "Couldn't read the key"); return false; }
  for (int i = 0; i < 64 && (size_t)i * 2 + 2 < n; i++) snprintf(out + i * 2, 3, "%02X", k[i]);
  memset(k, 0, sizeof(k));
  return true;
}

void UITask::nodeKeyImport(const char* hex) {
  if (noLink()) return;
  uint8_t k[64]; int nb = 0, hi = -1;
  for (const char* p = hex; *p && nb <= 64; p++) {
    char c = *p; int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -2;
    if (v == -2) { if (c == ' ' || c == ':' || c == '-' || c == '\n') continue; toast("Not a hex key"); return; }
    if (hi < 0) hi = v; else { if (nb < 64) k[nb] = uint8_t(hi << 4 | v); nb++; hi = -1; }
  }
  if (nb != 64 || hi >= 0) { toast("The key is 128 hex digits"); return; }
  int r = the_mesh.uiImportKey(k);
  memset(k, 0, sizeof(k));
  if (r == 1) toast("Key imported \xC2\xB7 send an advert");
  else if (r == 0) toast("That isn't a valid private key");
  else if (r == -1) toast("This node's firmware doesn't allow key import");
  else toast("Couldn't save the key");
  _dirty = true;
}

void UITask::setNodeName(const char* name) {
  if (noLink()) return;
  if (!name || !name[0]) return;
  if (rptMode()) { rptSetName(name); return; }
  strncpy(_node_prefs->node_name, name, sizeof(_node_prefs->node_name) - 1);
  _node_prefs->node_name[sizeof(_node_prefs->node_name) - 1] = 0;
  the_mesh.savePrefs();
  toast("Name saved");
}

void UITask::toggleBluetooth() {
  if (isBluetoothEnabled()) disableBluetooth(); else enableBluetooth();
  _dirty = true;
}


// Mesh time: median of (their advert clock - our receive time) over nodes heard in the last 2 hours.
bool mesh_time_offset(int32_t* out, int* samples) {
  int32_t off[24]; int n = 0;
  uint32_t now = now_epoch();
  for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots() && n < 24; i++) {
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(i, ci) || !ci.name[0]) continue;
    if (ci.lastmod + 7200 < now || ci.lastmod > now + 60) continue;
    if (ci.last_advert_timestamp < CLOCK_SEED) continue;
    off[n++] = (int32_t)(ci.last_advert_timestamp - ci.lastmod);
  }
  *samples = n;
  if (n == 0) return false;
  for (int i = 1; i < n; i++) { int32_t v = off[i]; int j = i - 1; while (j >= 0 && off[j] > v) { off[j + 1] = off[j]; j--; } off[j + 1] = v; }
  *out = off[n / 2];
  return true;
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
  if (rtc_hw_trusted) the_mesh.clock_trusted = true;   // a running DS3231 beats drifting repeater clocks
  loadPasswords();
  loadIgnored();
  loadNames();

  makeFonts();

  _msgs = (CydMsg*)calloc(CYD_MAX_MSGS, sizeof(CydMsg));
  if (_msgs) loadHistory();
  archScan();
  int h;   // a preview left from messages lost before the archive (48-message ring): drop it
  for (int c = 0; c < CYD_MAX_CONVS; c++)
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
  if (_login_pending && now > _login_deadline) {
    _login_pending = false;
    snprintf(_login_msg, sizeof(_login_msg), "No reply. Wrong password, or node out of reach.");
    show(CydScreen::Login);
  }
  if (_status_pending && now > _status_deadline) { _status_pending = false; toast("No status reply"); _dirty = true; }
  if (_nb_pending && now > _nb_deadline) { _nb_pending = false; toast("No neighbors reply"); _dirty = true; }
  if (_nbk_pending && now > _nbk_deadline) { _nbk_pending = false; toast("No reply from the repeater"); _dirty = true; }
  if (_cli_pending && now > _cli_deadline) { _cli_pending = false; consoleAppend("", "(no reply)"); }
  if (_trace_tag && now > _trace_deadline) {
    _trace_tag = 0;
    snprintf(_trace_result, sizeof(_trace_result), "No reply%s", traceNoReply());
    if (_obs_tag && !_obs_ping) { _obs_failed = true; obsRefresh(); }
    if (_screen == CydScreen::PathEdit) _dirty = true;
  }
  if (_tm_state == 1 && now > _tm_deadline) {
    _tm_state = 3;
    if (_screen == CydScreen::Telemetry) _dirty = true;
  }
  if (_ping_tag && now > _ping_deadline) {
    _ping_tag = 0;
    snprintf(_ping_result, sizeof(_ping_result), "No reply");
    if (_obs_tag && _obs_ping) { _obs_failed = true; obsRefresh(); }
    if (_screen == CydScreen::ContactDetail) _dirty = true;
  }
  // minute tick refreshes clocks / "ago" labels
  uint32_t minute = now_epoch() / 60;
  if (minute != _last_minute) {
    _last_minute = minute;
    if (_screen == CydScreen::Home || _screen == CydScreen::Chats) _dirty = true;
  }
}
