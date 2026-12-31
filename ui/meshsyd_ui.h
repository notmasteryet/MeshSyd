#pragma once
// MeshSyd shared UI bits: palette, icons, fonts, LVGL builders, time/route helpers.
#include "UITask.h"
#include "target.h"
#include <lvgl.h>
#include <time.h>
#include <math.h>
#include "MyMesh.h"

#define MESHSYD_VERSION "0.10.2"
#define INVITE_PREFIX "Join channel \""
#define CLOCK_SEED 1772323200UL   // ESP32RTCClock restarts here (1 Mar 2026) after a reboot without the phone

extern MyMesh the_mesh;
extern UITask* g_ui;

// ---- density (desktop/Android): sizes in this code are CYD pixels; DP() scales them to the screen ----
// DPS() leaves LVGL's special values (percent, LV_SIZE_CONTENT, LV_RADIUS_CIRCLE) alone. Firmware: no-ops.
#ifdef MESHSYD_DPI
  extern int g_dp;   // 1, 2 or 3 (ui/fonts/hd/meshsyd_density.cpp)
  void meshsyd_set_density(int d);
  static inline lv_coord_t DP(lv_coord_t v) { return v * g_dp; }
  static inline lv_coord_t DPS(lv_coord_t v) { return (LV_COORD_IS_SPEC(v) || v == LV_RADIUS_CIRCLE) ? v : v * g_dp; }
  // the font names below resolve to the fonts generated for g_dp
  #define inter_10  (*msf_inter_10)
  #define inter_12  (*msf_inter_12)
  #define inter_12b (*msf_inter_12b)
  #define inter_14  (*msf_inter_14)
  #define inter_16b (*msf_inter_16b)
  #define inter_17b (*msf_inter_17b)
  #define inter_46b (*msf_inter_46b)
  #define icons_14  (*msf_icons_14)
  #define icons_18  (*msf_icons_18)
#else
  #define DP(v)  (v)
  #define DPS(v) (v)
#endif

// Screen size in layout pixels (CYD pixels: DP() turns them into real ones on desktop/Android). Both
// views lay out from these instead of a fixed panel size: CYD 240x320, pocket 320x172, host any size.
static inline lv_coord_t SW() { return lv_disp_get_hor_res(nullptr) / DP(1); }
static inline lv_coord_t SH() { return lv_disp_get_ver_res(nullptr) / DP(1); }
static inline bool landscape() { return SW() > SH(); }

LV_FONT_DECLARE(inter_10)
LV_FONT_DECLARE(inter_12)
LV_FONT_DECLARE(inter_12b)
LV_FONT_DECLARE(inter_14)
LV_FONT_DECLARE(inter_16b)
LV_FONT_DECLARE(inter_17b)
LV_FONT_DECLARE(inter_46b)
LV_FONT_DECLARE(icons_14)
LV_FONT_DECLARE(icons_18)
// Text fonts with the icon font as fallback, so labels can mix text and icons (set up in UITask::begin).
extern lv_font_t F10, F12, F12B, F14, F16B;
extern const unsigned long SCREEN_OFF_MS[];
extern const char* SCREEN_OFF_TXT[];
extern const char* LED_STOP_TXT[];   // SydPrefs::led_stop_idx
#define LED_STOP_N 4

// ---- palette (matches the approved mockup) ----
#define C_BG        0x0D1117
#define C_CARD      0x161B22
#define C_CARD2     0x1F2630
#define C_KEY       0x2A323D
#define C_BORDER    0x222A33
#define C_DIVIDER   0x1A2028
#define C_TXT       0xE6EDF3
#define C_TXT2      0x9DA7B3
#define C_TXT3      0x6E7681
#define C_ACCENT    0x4CC2FF
#define C_ACC_INK   0x04121C
#define C_ACC_SOFT  0x13344A
#define C_OUT       0x0F3A55
#define C_OUT_META  0x8AD8FF
#define C_AMBER     0xF5A524
#define C_AMBER_BG  0x2A2111
#define C_AMBER_TXT 0xF5C463
#define C_AMBER_INK 0x1A1204
#define C_GREEN     0x3FB950
#define C_RED       0xFF8A80

// ---- FontAwesome 5 glyphs (UTF-8) ----
#define I_HOME     "\xEF\x80\x95"
#define I_CHAT     "\xEF\x81\xB5"
#define I_USERS    "\xEF\x83\x80"
#define I_SLIDERS  "\xEF\x87\x9E"
#define I_BT       "\xEF\x8A\x94"
#define I_SIGNAL   "\xEF\x80\x92"
#define I_BOLT     "\xEF\x83\xA7"
#define I_TOWER    "\xEF\x94\x99"
#define I_LEFT     "\xEF\x81\x93"
#define I_RIGHT    "\xEF\x81\x94"
#define I_SEND     "\xEF\x87\x98"
#define I_PLUS     "\xEF\x81\xA7"
#define I_CLOSE    "\xEF\x80\x8D"
#define I_CHECK    "\xEF\x80\x8C"
#define I_BKSP     "\xEF\x95\x9A"
#define I_SHIFT    "\xEF\x81\xA2"
#define I_ENTER    "\xEF\x8E\xBE"
#define I_SUN      "\xEF\x86\x85"
#define I_USER     "\xEF\x80\x87"
#define I_CLOCK    "\xEF\x80\x97"
#define I_BELL     "\xEF\x83\xB3"
#define I_INFO     "\xEF\x81\x9A"
#define I_HASH     "\xEF\x8A\x92"
#define I_LOCK     "\xEF\x80\xA3"
#define I_SYNC     "\xEF\x8B\xB1"
#define I_MAP      "\xEF\x89\xB9"   // U+F279 (map)
#define I_TERMINAL "\xEF\x84\xA0"   // U+F120 (terminal)
#define I_ROUTE    "\xEF\x93\x97"   // U+F4D7 (route)
#define I_TRASH    "\xEF\x8B\xAD"   // U+F2ED (trash-alt)
#define I_STAR     "\xEF\x80\x85"   // U+F005 (star)
#define I_COPY     "\xEF\x83\x85"   // U+F0C5 (copy)
#define I_BULLHORN "\xEF\x82\xA1"   // U+F0A1 (bullhorn)
#define I_THERMO   "\xEF\x8B\x89"   // U+F2C9 (thermometer-half)
#define I_CHART    "\xEF\x88\x81"   // U+F201 (chart-line)
#define I_HEART    "\xEF\x88\x9E"   // U+F21E (heartbeat)
#define I_POWER    "\xEF\x80\x91"   // U+F011 (power-off)
#define I_DISH     "\xEF\x9F\x80"   // U+F7C0 (satellite-dish)
#define I_KEY      "\xEF\x82\x84"   // U+F084 (key)
#define I_MOON     "\xEF\x86\x86"   // U+F186 (moon)
#define I_PIN      "\xEF\x8F\x85"   // U+F3C5 (map-marker-alt)
#define I_GLOBE    "\xEF\x95\xBD"   // U+F57D (globe-americas)
#define I_IMAGE    "\xEF\x80\xBE"   // U+F03E (image)
#define I_BELL_OFF "\xEF\x87\xB6"   // U+F1F6 (bell-slash)
#define I_QR       "\xEF\x80\xA9"   // U+F029 (qrcode)
#define I_PASTE    "\xEF\x83\xAA"   // U+F0EA (paste)
#define I_LEAVE    "\xEF\x8B\xB5"   // U+F2F5 (sign-out-alt)
static const char* I_BATT[] = { "\xEF\x89\x84", "\xEF\x89\x83", "\xEF\x89\x82", "\xEF\x89\x81", "\xEF\x89\x80" };

// message LED colours
#define LED_RED   1
#define LED_GREEN 2
#define LED_AMBER (LED_RED | LED_GREEN)

// ---- helpers (core/) ----
uint32_t now_epoch();
bool clock_valid();
void local_tm(uint32_t epoch, struct tm* out);
void fmt_hm(uint32_t epoch, char* buf, size_t n);   // "15:05" or "3:05 PM" (Settings > Clock: 12/24 hour)
// the parts, for big clocks: "15:05" + "" / "3:05" + "PM"; secs: "3:05:09"
void fmt_hm_parts(uint32_t epoch, char* buf, size_t n, const char** ampm, bool secs = false);
void fmt_when(uint32_t epoch, char* buf, size_t n);
void fmt_ago(uint32_t epoch, char* buf, size_t n);
void route_text(const ContactInfo& ci, char* buf, size_t n);
int  batt_percent(uint16_t mv);
bool mesh_time_offset(int32_t* out, int* samples);
void close_modal_ext();   // each view: close its modal, if any

// ---- small LVGL builders ----
// =====================================================================
static inline lv_obj_t* box(lv_obj_t* p, lv_coord_t w, lv_coord_t h, uint32_t bg = 0, lv_coord_t radius = 0, bool opaque = true) {
  lv_obj_t* o = lv_obj_create(p);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, DPS(w), DPS(h));
  if (opaque) {
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  }
  lv_obj_set_style_radius(o, DPS(radius), 0);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

static inline lv_obj_t* row(lv_obj_t* p, lv_coord_t h, lv_coord_t gap = 6) {
  lv_obj_t* o = box(p, lv_pct(100), h, 0, 0, false);
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(o, DP(gap), 0);
  return o;
}

static inline lv_obj_t* col(lv_obj_t* p, lv_coord_t w, lv_coord_t h, lv_coord_t gap = 0) {
  lv_obj_t* o = box(p, w, h, 0, 0, false);
  lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(o, DP(gap), 0);
  return o;
}

// Long lists, core/LazyRows.cpp: lazy_begin(), a lazy_row() for each entry, lazy_end(). fill() puts an entry's
// contents into its row when it comes near the visible part.
typedef void (*RowFill)(lv_obj_t* r, int id);
void lazy_begin(lv_obj_t* list, lv_coord_t h, lv_coord_t gap, lv_coord_t pad, bool divider, uint32_t pressed_bg, RowFill fill);
lv_obj_t* lazy_row(lv_obj_t* list, int id);
void lazy_end(lv_obj_t* scroller);   // the list, or what it scrolls in

// "Has a hold menu" mark: a tiny triangle tucked into the object's bottom-right corner, drawn after the
// object (no extra LVGL objects, so long lists stay cheap). Dark on light backgrounds, light on dark.
static void hold_mark_draw(lv_event_t* e) {
  lv_obj_t* o = lv_event_get_target(e);
  lv_draw_ctx_t* ctx = lv_event_get_draw_ctx(e);
  lv_area_t a; lv_obj_get_coords(o, &a);
  bool light = lv_color_brightness(lv_obj_get_style_bg_color(o, LV_PART_MAIN)) > 140 &&
               lv_obj_get_style_bg_opa(o, LV_PART_MAIN) > LV_OPA_50;
  lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
  d.bg_color = light ? lv_color_hex(0x000000) : lv_color_hex(0xFFFFFF);
  d.bg_opa = light ? LV_OPA_40 : LV_OPA_40;
  lv_coord_t r = lv_obj_get_style_radius(o, LV_PART_MAIN);
  lv_coord_t in = LV_MAX(DP(3), LV_MIN(r, DP(12)) / 3);   // clear of the rounded corner
  lv_coord_t sz = DP(6);
  lv_point_t t[3] = { { (lv_coord_t)(a.x2 - in), (lv_coord_t)(a.y2 - in - sz) },
                      { (lv_coord_t)(a.x2 - in), (lv_coord_t)(a.y2 - in) },
                      { (lv_coord_t)(a.x2 - in - sz), (lv_coord_t)(a.y2 - in) } };
  lv_draw_triangle(ctx, &d, t);
}
static inline void hold_mark(lv_obj_t* o) { lv_obj_add_event_cb(o, hold_mark_draw, LV_EVENT_DRAW_POST, nullptr); }

static inline lv_obj_t* label(lv_obj_t* p, const char* txt, const lv_font_t* f, uint32_t color) {
  lv_obj_t* l = lv_label_create(p);
  lv_obj_remove_style_all(l);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}
// One line ending in "…" when too long. LV_LABEL_LONG_DOT alone wraps a content-height label onto more lines;
// it needs a fixed height. Call after the label's font is set.
static inline void one_line(lv_obj_t* l) {
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN)));
}

static inline lv_obj_t* spacer(lv_obj_t* p) {
  lv_obj_t* s = box(p, 1, 1, 0, 0, false);
  lv_obj_set_flex_grow(s, 1);
  return s;
}

static inline void style_scrollbar(lv_obj_t* o) {
  lv_obj_set_style_width(o, DP(3), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(o, lv_color_hex(C_KEY), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(o, DP(2), LV_PART_SCROLLBAR);
  lv_obj_set_style_pad_right(o, DP(1), LV_PART_SCROLLBAR);
}

// round avatar with an initial; host builds: the node's picture instead, when it has one (key: its first 4 bytes)
static inline lv_obj_t* avatar(lv_obj_t* p, lv_coord_t size, const char* name, bool square, bool channel,
                               const uint8_t* key = nullptr) {
  static const uint32_t BG[] = { 0x3A2A12, 0x13344A, 0x2C2340, 0x1B3324, 0x3A1E1E };
  static const uint32_t FG[] = { 0xF5C463, 0x4CC2FF, 0xB392F0, 0x3FB950, 0xFF8A80 };
  uint32_t h = 0;
  for (const char* c = name; *c; c++) h = h * 31 + (uint8_t)*c;
  int k = channel ? 1 : (int)(h % 5);
  lv_obj_t* a = box(p, size, size, BG[k], square ? 7 : size / 2);
#ifdef MESHSYD_HOST
  if (key && !channel) {
    if (const void* pic = meshsyd_picture(key, DPS(size))) {
      lv_obj_set_style_clip_corner(a, true, 0);   // round (or rounded square) like the initial's disc
      lv_obj_t* im = lv_img_create(a);
      lv_img_set_src(im, pic);
      lv_obj_center(im);
      lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
      return a;
    }
  }
#endif
  char ini[8] = "#";
  if (!channel) {
    // first UTF-8 character of the name, uppercased if ASCII
    const char* s = name;
    while (*s == ' ' || *s == '#') s++;
    int n = 1;
    if ((uint8_t)*s >= 0xC0) n = ((uint8_t)*s >= 0xE0) ? 3 : 2;
    if (!*s) { ini[0] = '?'; ini[1] = 0; }
    else { memcpy(ini, s, n); ini[n] = 0; if (n == 1) ini[0] = toupper(ini[0]); }
  }
  lv_obj_t* l = label(a, ini, &F12B, FG[k]);
  lv_obj_center(l);
  lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
  return a;
}

static inline lv_obj_t* badge(lv_obj_t* p, int n) {
  char b[8]; snprintf(b, sizeof(b), "%d", n > 99 ? 99 : n);
  lv_obj_t* o = box(p, LV_SIZE_CONTENT, 15, C_AMBER, 8);
  lv_obj_set_style_min_width(o, DP(15), 0);
  lv_obj_set_style_pad_hor(o, DP(4), 0);
  lv_obj_t* l = label(o, b, &F10, C_AMBER_INK);
  lv_obj_set_style_text_font(l, &inter_10, 0);
  lv_obj_center(l);
  return o;
}


// ---- radio noise floor ----
// The radio driver re-measures the channel's noise floor every 2 s (average of 64 RSSI samples taken
// while no packet is being received, clamped at -120 dBm). 0 means "not measured yet".
// Colour is judged against thermal noise for the current bandwidth (-174 dBm/Hz + 10log10(BW) + ~6 dB
// receiver noise figure): within 6 dB = quiet (green), within 15 dB = raised (amber), above = interference (red).
static inline int noise_floor_dbm() { return radio_driver.getNoiseFloor(); }
static inline uint32_t noise_color(int nf, float bw_khz) {
  if (nf == 0) return C_TXT3;
  float thermal = -174.0f + 10.0f * log10f(bw_khz * 1000.0f) + 6.0f;
  float excess = nf - thermal;
  return excess <= 6.0f ? C_GREEN : excess <= 15.0f ? C_AMBER_TXT : C_RED;
}
// ---- sparklines: a LogSeries as a tiny line, now at the right, time on a log scale (back to 2 days) ----
// x = log(1 + age/A0) / log(1 + 2 days/A0). A0 = 866 s puts 8 h at 2/3 of the width (the last hours are what
// you look at; 1 h at ~31 %, 4 h ~54 %, 24 h ~87 %); the left third is 8 h .. 2 days.
// Each segment takes the colour of its value (noise: quiet / raised / interference; battery: ok / low).
enum SparkKind : uint8_t { SPARK_NOISE, SPARK_BATT };
struct SparkCtx { const LogSeries* s; uint8_t kind; float bw; };
static inline uint32_t spark_color(uint8_t kind, int v, float bw) {
  if (kind == SPARK_NOISE) return noise_color(v, bw);
  int p = batt_percent((uint16_t)v);
  return p > 40 ? C_GREEN : p > 20 ? C_AMBER_TXT : C_RED;
}
static void spark_draw_cb(lv_event_t* e) {
  lv_obj_t* o = lv_event_get_target(e);
  const SparkCtx* c = (const SparkCtx*)lv_event_get_user_data(e);
  if (!c || !c->s) return;
  lv_draw_ctx_t* dc = lv_event_get_draw_ctx(e);
  lv_area_t a; lv_obj_get_content_coords(o, &a);
  {   // the graph area, faint: top = full scale (100 % / -85 dBm), bottom = empty
    lv_draw_rect_dsc_t r; lv_draw_rect_dsc_init(&r);
    r.bg_color = lv_color_hex(C_CARD2); r.bg_opa = LV_OPA_COVER; r.radius = DPS(2);
    lv_area_t ba; lv_obj_get_coords(o, &ba);   // the whole object; the line stays inside its padding
    lv_draw_rect(dc, &r, &ba);
  }
  if (c->s->empty()) return;
  lv_coord_t w = lv_area_get_width(&a), h = lv_area_get_height(&a);
  if (w < 4 || h < 3) return;
  // fixed scales: noise -125..-85 dBm (thermal floor at LoRa bandwidths .. heavy interference),
  // battery 3.3..4.2 V (empty .. full, as batt_percent); values outside sit on the edge
  int lo = c->kind == SPARK_NOISE ? -125 : 3300, hi = c->kind == SPARK_NOISE ? -85 : 4200, n = 0;
  c->s->each([&](const LogSeries::E& x) { (void)x; n++; });
  const float A0 = 866.0f, SPAN = 2 * 86400.0f, LOGS = logf(1.0f + SPAN / A0);
  uint32_t now = millis() / 1000;
  lv_draw_line_dsc_t d; lv_draw_line_dsc_init(&d);
  d.width = DPS(1) > 1 ? DPS(1) + 1 : 1;   // a touch heavier when scaled up
  d.round_start = d.round_end = 1;
  lv_point_t prev; bool have = false;
  c->s->each([&](const LogSeries::E& x) {
    float age = now > x.t ? (float)(now - x.t) : 0.0f;
    float f = logf(1.0f + age / A0) / LOGS; if (f > 1) f = 1;
    lv_point_t p;
    p.x = a.x2 - (lv_coord_t)(f * (w - 1));
    int v = x.v < lo ? lo : x.v > hi ? hi : x.v;
    p.y = a.y2 - (lv_coord_t)((float)(v - lo) * (h - 1) / (float)(hi - lo));
    if (n == 1) { prev = p; prev.x = a.x2 - DPS(3); have = true; }   // one sample: a short dash
    if (have) {
      d.color = lv_color_hex(spark_color(c->kind, x.v, c->bw));
      lv_draw_line(dc, &d, &prev, &p);
    }
    prev = p; have = true;
  });
}
// A sparkline object (height in design px); ctx must outlive it (a static per screen slot).
static inline lv_obj_t* sparkline(lv_obj_t* parent, SparkCtx* ctx, lv_coord_t h) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(o, lv_pct(100), DPS(h));
  lv_obj_add_event_cb(o, spark_draw_cb, LV_EVENT_DRAW_MAIN, ctx);
  return o;
}

void hex_id(const uint8_t* h, uint8_t hsz, char* out, size_t n);   // a hop ID in full: "A35F" (core/Contacts.cpp)
extern const char* const QUICK_REPLIES[];   // short ones first (core/Messages.cpp)
extern const int QUICK_REPLIES_N;

// "−112" (true minus sign), or "--" when unknown; unit appended when asked.
static inline void fmt_dbm(char* b, size_t n, int v, bool unit) {
  if (v >= 0) { snprintf(b, n, "--"); return; }
  snprintf(b, n, unit ? "\xE2\x88\x92%d dBm" : "\xE2\x88\x92%d", -v);
}
