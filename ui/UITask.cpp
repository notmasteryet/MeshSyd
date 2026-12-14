// MeshSyd: LVGL touch view for the CYD + LR1121 MeshCore companion (240x320 portrait).
// Data and mesh logic live in MeshSydCore.cpp.
#include "meshsyd_ui.h"
#include <SPIFFS.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/TxtDataHelpers.h>


static lv_obj_t* g_toast = nullptr;
static lv_obj_t* g_ta = nullptr;       // compose / edit textarea
static lv_obj_t* g_count = nullptr;    // compose char counter
static lv_obj_t* g_modal = nullptr;
static void (*g_disconnect_cb)() = nullptr;   // host app: Home > Disconnect
static char g_key_hex[132];   // Node: the private key while its modal shows (wiped when any modal closes / the screen changes)
static void close_modal() { memset(g_key_hex, 0, sizeof(g_key_hex)); if (g_modal) { lv_obj_del(g_modal); g_modal = nullptr; } }

// ---- responsive layout: the screen is whatever size the display is (CYD 240x320; desktop/Android any
// size and orientation, see UITask::resize). Layout is relative; these give the few derived sizes.
static lv_coord_t g_conv_w = 0;   // width the conversation is laid out in (0 = the screen)
// widest a message bubble's text may get: 172 px on the 240-wide CYD, ~72% of the width, capped for big screens
static inline lv_coord_t bubble_text_w() { return LV_MIN((g_conv_w ? g_conv_w : SW()) * 172 / 240, 420); }
// Wide landscape (tablet, desktop window): Chats and the open conversation side by side.
static inline bool split_view() { return landscape() && SW() >= 560; }
// on-screen keyboard height: 176 px in portrait (CYD), half the height in landscape
static inline lv_coord_t kb_height() { return landscape() ? LV_MIN(176, SH() / 2) : 176; }
static void share_me_modal();
static void route_modal();
#ifdef MESHSYD_HOST
static void picture_modal(const uint8_t* key4);
#endif
static void choice_modal(const char* title, const char* note, const char* const* names, int n, lv_event_cb_t cb,
                         int accent = 0);
static void advert_modal();
static uint8_t g_route = CYD_ROUTE_AUTO;   // route for the next typed message (set by route_modal)
static void msg_menu(int slot);
static void clear_chat_modal();
static lv_obj_t* confirm_modal(const char* title, const char* note, const char* action, lv_event_cb_t cb, void* ud,
                               bool danger = true);
static bool g_shift = false, g_nums = false, g_syms = false;

void close_modal_ext();

// ---- MeshCore links, the format of the MeshCore app's QR codes:
//   meshcore://contact/add?name=<name>&public_key=<64 hex>&type=<1 person, 2 repeater, 3 room, 4 sensor>
//   meshcore://channel/add?name=<name>&secret=<32 hex>
static int url_enc(char* out, int cap, const char* s) {
  static const char* hexd = "0123456789ABCDEF";   // (HEX is an Arduino macro)
  int n = 0;
  for (; *s && n < cap - 4; s++) {
    unsigned char c = (unsigned char)*s;
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out[n++] = c;
    else { out[n++] = '%'; out[n++] = hexd[c >> 4]; out[n++] = hexd[c & 15]; }
  }
  out[n] = 0;
  return n;
}
static void hex_append(char* out, int cap, int& n, const uint8_t* b, int len) {
  for (int i = 0; i < len && n < cap - 3; i++) n += snprintf(out + n, cap - n, "%02x", b[i]);
}
static void contact_link(char* out, int cap, const char* name, const uint8_t* pub, uint8_t type) {
  int n = snprintf(out, cap, "meshcore://contact/add?name=");
  n += url_enc(out + n, cap - n, name);
  n += snprintf(out + n, cap - n, "&public_key=");
  hex_append(out, cap, n, pub, 32);
  snprintf(out + n, cap - n, "&type=%u", type);
}
static void channel_link(char* out, int cap, const char* name, const uint8_t* secret) {
  int n = snprintf(out, cap, "meshcore://channel/add?name=");
  n += url_enc(out + n, cap - n, name);
  n += snprintf(out + n, cap - n, "&secret=");
  hex_append(out, cap, n, secret, 16);
}
// value of ?k=v&... in a URL, %xx and '+' decoded; false if absent
static bool url_param(const char* url, const char* key, char* out, int cap) {
  const char* p = strchr(url, '?');
  size_t kl = strlen(key);
  while (p) {
    p++;
    if (!strncmp(p, key, kl) && p[kl] == '=') {
      p += kl + 1;
      int n = 0;
      while (*p && *p != '&' && n < cap - 1) {
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
          char h[3] = { p[1], p[2], 0 }; out[n++] = (char)strtol(h, nullptr, 16); p += 3;
        } else { out[n++] = *p == '+' ? ' ' : *p; p++; }
      }
      out[n] = 0;
      return true;
    }
    p = strchr(p, '&');
  }
  return false;
}

#ifdef MESHSYD_QR
// QR code on a white card (the quiet zone scanners need)
static lv_obj_t* qr_code(lv_obj_t* p, const char* text, lv_coord_t size) {
  lv_obj_t* frame = box(p, size + 20, size + 20, 0xFFFFFF, 12);
  lv_obj_t* q = lv_qrcode_create(frame, DP(size), lv_color_hex(0x000000), lv_color_hex(0xFFFFFF));
  lv_qrcode_update(q, text, strlen(text));
  lv_obj_center(q);
  return frame;
}
#endif

static void input_screen(const char* title, const char* initial, int max_len, bool password, int mode,
                         CydScreen back, const char* hint);


// =====================================================================
// display + touch glue (LovyanGFX)
// =====================================================================
#define BUF_LINES 24
#ifndef MESHSYD_MAX_W
  #define MESHSYD_MAX_W 240   // widest screen (desktop/Android builds raise it)
#endif
static lv_disp_draw_buf_t draw_buf;
static lv_color_t* buf1 = nullptr;   // heap (DMA-capable)
static lv_disp_drv_t disp_drv;
static lv_indev_drv_t indev_drv;
static lv_indev_t* g_indev = nullptr;

static void flush_cb(lv_disp_drv_t* drv, const lv_area_t* a, lv_color_t* px) {
  uint32_t w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
  auto* gfx = display.gfx();
  gfx->startWrite();
  gfx->pushImage(a->x1, a->y1, w, h, (lgfx::swap565_t*)&px->full);
  gfx->endWrite();
  lv_disp_flush_ready(drv);
}

static uint32_t g_touch_reads = 0;
static void touch_cb(lv_indev_drv_t* drv, lv_indev_data_t* data) {
  g_touch_reads++;
  uint16_t x, y;
  bool pressed = display.gfx()->getTouch(&x, &y) > 0;
  if (g_ui) {
    if (pressed) {
      g_ui->onTouchActivity();
      if (g_ui->consumeWakeTouch()) pressed = false;   // the press that woke the screen
    } else {
      g_ui->endWakeTouch();                            // any release ends it
    }
  }
  data->state = pressed ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
  if (pressed) { data->point.x = x; data->point.y = y; }
  // A drag is not a tap. LVGL clicks on release unless the drag scrolled something, so a drag over a list
  // that fits the screen (or sideways) still "tapped" the row under the finger. Once the finger has moved
  // past the tap distance, and by the next read nothing scrolls, the press is dropped: no click, no long press.
  static bool down = false, far = false;
  static int16_t x0 = 0, y0 = 0;
  if (!pressed) { down = far = false; }
  else if (!down) { down = true; far = false; x0 = x; y0 = y; }
  else if (g_indev && !g_indev->proc.wait_until_release) {
    if (far && !g_indev->proc.types.pointer.scroll_obj) lv_indev_wait_release(g_indev);
    else if (!far) { int dx = x - x0, dy = y - y0; far = dx * dx + dy * dy > DP(10) * DP(10); }
  }
#ifdef MESH_DEBUG
  static bool was = false;
  static unsigned long t0 = 0;
  bool raw = display.gfx()->getTouch(&x, &y) > 0;
  if (raw != was) {
    if (raw) { t0 = millis(); Serial.printf("MeshSyd: touch down %u,%u%s\n", x, y, pressed ? "" : " (swallowed)"); }
    else Serial.printf("MeshSyd: touch up after %lums\n", millis() - t0);
    was = raw;
  }
#endif
}

static lv_obj_t* screen_root() {
  memset(g_key_hex, 0, sizeof(g_key_hex));
  lv_obj_t* scr = lv_scr_act();
  lv_obj_clean(scr);
  lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  // the default font for anything that doesn't set one (lv_conf's LV_FONT_DEFAULT is the 1x font)
  lv_obj_set_style_text_font(scr, &inter_12, 0);
  lv_obj_set_style_text_font(lv_layer_top(), &inter_12, 0);
  lv_obj_t* root = col(scr, lv_pct(100), lv_pct(100));
  return root;
}

// =====================================================================
// shared chrome: tab bar, headers, toast
// =====================================================================
static void nav_cb(lv_event_t* e) {
  g_ui->show((CydScreen)(intptr_t)lv_event_get_user_data(e));
}
// Where the current screen's back / close button goes (recorded by icon_btn), for the BOOT button.
static bool g_has_back = false;
static CydScreen g_back = CydScreen::Home;

// Containers from box()/row()/col() are clickable (LVGL default), so a tap on the text column inside a
// pressable row hit that column and never reached the row's handler: only the avatar/padding worked.
// click_target(): make everything inside a tappable object click-through, both what exists now and what's added later
// (LV_EVENT_CHILD_CREATED bubbles up with the new object). A child that wants its own clicks sets
// CLICKABLE after creation, which wins.
static void clear_clickable_tree(lv_obj_t* o) {
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
    lv_obj_t* c = lv_obj_get_child(o, i);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
    clear_clickable_tree(c);
  }
}
static void click_through_cb(lv_event_t* e) {
  lv_obj_t* child = (lv_obj_t*)lv_event_get_param(e);
  if (child) lv_obj_clear_flag(child, LV_OBJ_FLAG_CLICKABLE);
}
static void click_target(lv_obj_t* o) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  clear_clickable_tree(o);
  lv_obj_add_event_cb(o, click_through_cb, LV_EVENT_CHILD_CREATED, nullptr);
}

static void tab_bar(lv_obj_t* root, CydScreen active, int unread) {
  lv_obj_t* bar = box(root, lv_pct(100), 46, C_CARD);
  lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(bar, DPS(1), 0);
  lv_obj_set_style_border_color(bar, lv_color_hex(C_BORDER), 0);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  struct T { CydScreen s; const char* icon; const char* name; } tabs[] = {
    { CydScreen::Home, I_HOME, "Home" }, { CydScreen::Chats, I_CHAT, "Chats" },
    { CydScreen::Contacts, I_USERS, "Contacts" }, { CydScreen::Settings, I_SLIDERS, "Settings" },
  };
  T rtabs[] = {   // repeater mode: its console is the link
    { CydScreen::Home, I_HOME, "Home" }, { CydScreen::Repeater, I_TOWER, "Repeater" }, { CydScreen::Settings, I_SLIDERS, "Settings" },
  };
  T otabs[] = {   // a room server's: its posts too
    { CydScreen::Home, I_HOME, "Home" }, { CydScreen::Conversation, I_CHAT, "Posts" }, { CydScreen::Repeater, I_TOWER, "Room" },
    { CydScreen::Settings, I_SLIDERS, "Settings" },
  };
  const bool rpt = g_ui->rptMode(), room = g_ui->rptRoom();
  const int ntabs = rpt && !room ? 3 : 4;
  for (int ti = 0; ti < ntabs; ti++) {
    T& t = room ? otabs[ti] : rpt ? rtabs[ti] : tabs[ti];
    bool on = t.s == active;
    uint32_t c = on ? C_ACCENT : C_TXT2;
    lv_obj_t* b = col(bar, SW() / ntabs, 46, 2);   // four (repeater mode: three) equal tabs (60 px on the CYD; screens rebuild on resize)
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    click_target(b);   // the unread badge inside must not swallow taps
    lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)t.s);
    label(b, t.icon, &icons_18, c);
    lv_obj_t* l = label(b, t.name, &F10, c);
    lv_obj_set_style_text_font(l, &inter_10, 0);
    if ((t.s == CydScreen::Chats || t.s == CydScreen::Conversation) && unread > 0) {
      lv_obj_t* bd = badge(b, unread);
      lv_obj_add_flag(bd, LV_OBJ_FLAG_IGNORE_LAYOUT);
      lv_obj_align(bd, LV_ALIGN_TOP_MID, DPS(12), DPS(4));
    }
  }
}

static lv_obj_t* title_bar(lv_obj_t* root, const char* title) {
  lv_obj_t* r = row(root, 32);
  lv_obj_set_style_pad_hor(r, DPS(10), 0);
  label(r, title, &F16B, C_TXT);
  spacer(r);
  return r;
}

static lv_obj_t* icon_btn(lv_obj_t* p, const char* icon, lv_coord_t w, lv_coord_t h, uint32_t bg, uint32_t fg,
                          lv_event_cb_t cb, void* ud, lv_coord_t radius = 8) {
  lv_obj_t* b = box(p, w, h, bg, radius, bg != 0);
  click_target(b);
  lv_obj_set_style_bg_color(b, lv_color_hex(bg ? (bg == C_ACCENT ? 0x8AD8FF : C_KEY) : C_CARD2), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_t* l = label(b, icon, &icons_14, fg);
  lv_obj_center(l);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  if (cb == nav_cb && (icon == I_LEFT || icon == I_CLOSE)) { g_has_back = true; g_back = (CydScreen)(intptr_t)ud; }
  return b;
}

static void pressable(lv_obj_t* o, uint32_t pressed_bg) {
  click_target(o);
  lv_obj_set_style_bg_color(o, lv_color_hex(pressed_bg), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_STATE_PRESSED);
}

void UITask::toast(const char* text) {
  if (g_toast) { lv_obj_del(g_toast); g_toast = nullptr; }
  g_toast = box(lv_layer_top(), LV_SIZE_CONTENT, 30, C_KEY, 15);
  lv_obj_set_style_pad_hor(g_toast, DPS(14), 0);
  lv_obj_t* l = label(g_toast, text, &F12B, C_TXT);
  lv_obj_center(l);
  lv_obj_align(g_toast, LV_ALIGN_BOTTOM_MID, 0, DPS(-56));
  _toast_until = millis() + 1800;
}

// ---- message LED: common-anode RGB (active LOW). GPIO4 red, GPIO17 green, GPIO16 blue.
// Green is far brighter than red, so colours are mixed with PWM (LEDC ch 4/5; the backlight uses ch 7).
#ifndef CYD_LED_AMBER_GREEN
  #define CYD_LED_AMBER_GREEN 18   // green level (of 255) mixed into amber
#endif
#ifndef CYD_LED_GREEN_LEVEL
  #define CYD_LED_GREEN_LEVEL 120  // green alone is bright; tone it down
#endif
static bool g_led_pwm = false;

static void led_pwm_init() {
  ledcSetup(4, 5000, 8); ledcAttachPin(PIN_LED_R, 4);
  ledcSetup(5, 5000, 8); ledcAttachPin(PIN_LED_G, 5);
  ledcWrite(4, 255); ledcWrite(5, 255);   // active LOW: 255 = off
  pinMode(PIN_LED_B, OUTPUT); digitalWrite(PIN_LED_B, HIGH);
  g_led_pwm = true;
}

void UITask::ledSet(uint8_t color) {
  if (!g_led_pwm) led_pwm_init();
  uint8_t r = (color & LED_RED) ? 255 : 0;
  uint8_t g = (color == LED_AMBER) ? CYD_LED_AMBER_GREEN : (color & LED_GREEN) ? CYD_LED_GREEN_LEVEL : 0;
  ledcWrite(4, 255 - r);
  ledcWrite(5, 255 - g);
}

// =====================================================================
// screens
// =====================================================================
// Live radio values on Home (updated in loop() without rebuilding the screen).
static lv_obj_t* g_noise_lbl = nullptr;
static lv_obj_t* g_rx_lbl = nullptr;
static int g_noise_shown = 1, g_rx_shown = 1;
static lv_obj_t* g_feed_lbl = nullptr;   // Home: MQTT feed summary (host)
static lv_obj_t* g_feed_sec[2] = { nullptr, nullptr };   // MQTT settings: the feed's / observer's status (host)
static lv_obj_t* g_feed_chip = nullptr;  // Home status bar: MQTT feed state (host)
#ifdef MESHSYD_HOST
static void feed_chip_style(lv_obj_t* chip) {
  int st = meshsyd_feed_state();
  static const uint32_t FG[] = { C_TXT3, C_AMBER_TXT, C_GREEN, C_RED }, BG[] = { C_CARD2, 0x3A2E10, 0x123A24, 0x3A1414 };
  lv_obj_set_style_bg_color(chip, lv_color_hex(BG[st]), 0);
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(chip); i++)
    lv_obj_set_style_text_color(lv_obj_get_child(chip, i), lv_color_hex(FG[st]), 0);
}
#endif
static lv_obj_t* g_gps_lbl = nullptr;   // Home: the node's GPS position (host; nodes that have a GPS)
// "GPS 35.4671, -97.5162 · 312 m", "GPS on · no fix yet", "GPS off"; false: the node has no GPS (or firmware)
static bool gps_text(char* buf, size_t n) {
#ifdef MESHSYD_HOST
  double lat, lon, alt; uint32_t age;
  switch (the_mesh.uiGps(&lat, &lon, &alt, &age)) {
    case 1: snprintf(buf, n, "GPS off"); return true;
    case 2: snprintf(buf, n, "GPS on \xC2\xB7 no fix yet"); return true;
    case 3: snprintf(buf, n, "GPS %.4f, %.4f \xC2\xB7 %.0f m", lat, lon, alt); return true;
  }
#endif
  return false;
}
static lv_obj_t* g_spark[2] = { nullptr, nullptr };   // Home: noise, battery
static SparkCtx g_spark_ctx[2];
static void radio_refresh_labels(float bw) {
  static uint32_t next_spark = 0;
  if (millis() >= next_spark) {   // new samples come every 15 s / 60 s
    next_spark = millis() + 5000;
    for (auto o : g_spark) if (o) lv_obj_invalidate(o);
    if (g_feed_lbl) { char fs[160]; g_ui->feedSummary(fs, sizeof(fs)); lv_label_set_text(g_feed_lbl, fs); }
#ifdef MESHSYD_HOST
    for (int k = 0; k < 2; k++) if (g_feed_sec[k]) {
      char st[96]; meshsyd_feed_status(st, sizeof(st), k == 1);
      lv_label_set_text(g_feed_sec[k], st);
      lv_obj_set_style_text_color(g_feed_sec[k], lv_color_hex(strncmp(st, "Error", 5) == 0 ? C_RED : C_TXT2), 0);
    }
#endif
    if (g_gps_lbl) {
      char gt[64];
      if (gps_text(gt, sizeof(gt))) { lv_label_set_text(g_gps_lbl, gt); lv_obj_clear_flag(g_gps_lbl, LV_OBJ_FLAG_HIDDEN); }
      else lv_obj_add_flag(g_gps_lbl, LV_OBJ_FLAG_HIDDEN);
    }
#ifdef MESHSYD_HOST
    if (g_feed_chip) feed_chip_style(g_feed_chip);
#endif
  }
  if (g_noise_lbl) {
    int nf = noise_floor_dbm();
    if (nf != g_noise_shown) {
      g_noise_shown = nf;
      char b[12]; fmt_dbm(b, sizeof(b), nf, false);
      lv_label_set_text(g_noise_lbl, b);
      lv_obj_set_style_text_color(g_noise_lbl, lv_color_hex(noise_color(nf, bw)), 0);
    }
  }
  if (g_rx_lbl) {
    float r = radio_driver.getLastRSSI();
    int v = r < -0.5f ? (int)(r - 0.5f) : 0;
    if (v != g_rx_shown) {
      g_rx_shown = v;
      char b[12]; fmt_dbm(b, sizeof(b), v, false);
      lv_label_set_text(g_rx_lbl, b);
    }
  }
}

void UITask::buildHome() {
  if (rptMode()) { buildRptHome(); return; }
  lv_obj_t* root = screen_root();

  // status bar
  lv_obj_t* sb = row(root, 20, 5);
  lv_obj_set_style_pad_hor(sb, DPS(8), 0);
  lv_obj_t* nml = label(sb, _node_prefs->node_name, &F12B, C_TXT);
  one_line(nml);
  lv_obj_set_style_max_width(nml, DPS(SW() - (repeatOn() ? 150 : 90) - (regionName()[0] ? 60 : 0) - (offline() ? 60 : 0)), 0);
  if (offline()) {   // a node's saved data, no link: read-only
    lv_obj_t* oc = row(sb, 16, 3);
    lv_obj_set_width(oc, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(oc, DPS(6), 0);
    lv_obj_set_style_radius(oc, DPS(8), 0);
    lv_obj_set_style_bg_color(oc, lv_color_hex(0x3A2E10), 0);
    lv_obj_set_style_bg_opa(oc, LV_OPA_COVER, 0);
    lv_obj_t* ol = label(oc, "Offline", &F10, C_AMBER_TXT);
    lv_obj_set_style_text_font(ol, &inter_10, 0);
  }
  spacer(sb);
  if (regionName()[0]) {   // floods are scoped to a region
    label(sb, I_TOWER, &icons_14, C_ACCENT);
    lv_obj_t* rl = label(sb, regionName(), &F10, C_ACCENT);
    lv_obj_set_style_text_font(rl, &inter_10, 0);
    one_line(rl);
    lv_obj_set_style_max_width(rl, DPS(64), 0);
  }
  if (repeatOn()) {   // client repeat on: a small green chip, with the count forwarded (firmware)
    lv_obj_t* rc = row(sb, 16, 3);
    lv_obj_set_width(rc, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(rc, DPS(6), 0);
    lv_obj_set_style_radius(rc, DPS(8), 0);
    lv_obj_set_style_bg_color(rc, lv_color_hex(0x123A24), 0);
    lv_obj_set_style_bg_opa(rc, LV_OPA_COVER, 0);
    label(rc, I_SYNC, &icons_14, C_GREEN);
    char rt[24];
    if (repeatCount()) snprintf(rt, sizeof(rt), "Repeat %lu", (unsigned long)repeatCount()); else snprintf(rt, sizeof(rt), "Repeat");
    lv_obj_t* rl = label(rc, rt, &F10, C_GREEN);
    lv_obj_set_style_text_font(rl, &inter_10, 0);
  }
#ifdef MESHSYD_HOST
  if (meshsyd_feed_any()) {   // MQTT chip: green = feed or observer up, amber = connecting, red = error; tap: settings
    lv_obj_t* fc = row(sb, 16, 3);
    lv_obj_set_width(fc, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(fc, DPS(6), 0);
    lv_obj_set_style_radius(fc, DPS(8), 0);
    lv_obj_set_style_bg_opa(fc, LV_OPA_COVER, 0);
    label(fc, I_SYNC, &icons_14, C_TXT3);
    lv_obj_t* fl = label(fc, "MQTT", &F10, C_TXT3);
    lv_obj_set_style_text_font(fl, &inter_10, 0);
    lv_obj_add_flag(fc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(fc, [](lv_event_t* e) { g_ui->show(CydScreen::Settings); }, LV_EVENT_CLICKED, nullptr);
    feed_chip_style(fc);
    g_feed_chip = fc;
  }
#endif
  bool conn = hasConnection();
  if (isBluetoothEnabled()) label(sb, I_BT, &icons_14, conn ? C_ACCENT : C_TXT3);
  uint16_t mv = getBattMilliVolts();
  int pct = batt_percent(mv);
#ifndef MESHSYD_HOST   // host: the computer / tablet shows its own battery; the node's is a Home card
  char b[16]; snprintf(b, sizeof(b), "%d%%", pct);
  lv_obj_t* bl = label(sb, b, &F10, C_TXT2);
  lv_obj_set_style_text_font(bl, &inter_10, 0);
  label(sb, I_BATT[pct > 87 ? 4 : pct > 62 ? 3 : pct > 37 ? 2 : pct > 12 ? 1 : 0], &icons_14, pct > 20 ? C_GREEN : C_RED);
#endif
  if (g_disconnect_cb) {   // host app: back to its connection screen
    lv_obj_t* db = box(sb, 66, 18, C_CARD2, 9);
    pressable(db, C_KEY);
    lv_obj_t* dl = label(db, offline() ? "Close" : "Disconnect", &F10, C_TXT2);
    lv_obj_set_style_text_font(dl, &inter_10, 0);
    lv_obj_center(dl);
    lv_obj_add_event_cb(db, [](lv_event_t* e) {
      if (g_ui->offline()) { if (g_disconnect_cb) g_disconnect_cb(); return; }   // nothing to lose
      confirm_modal("Disconnect?", "Close the link to this node and go back to the connection screen.",
                    "Disconnect", [](lv_event_t* e) { close_modal(); if (g_disconnect_cb) g_disconnect_cb(); }, nullptr);
    }, LV_EVENT_CLICKED, nullptr);
  }

  lv_obj_t* body = col(root, lv_pct(100), 1, 7);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_set_style_pad_top(body, DPS(4), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);   // in case PIN + unread card + radio line don't all fit
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
  // Short landscape screens (CYD turned sideways, phone in landscape): clock on the left, cards and the
  // advert button on the right, so it all fits without scrolling. Otherwise one column.
  lv_obj_t* left = body;
  bool two_col = landscape() && (SH() < 400 || split_view());   // short or wide: clock left, the rest right
  if (two_col) {
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(body, DPS(10), 0);
    left = col(body, lv_pct(45), lv_pct(100), 2);
    lv_obj_set_flex_align(left, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    body = col(body, 1, lv_pct(100), 7);
    lv_obj_set_flex_grow(body, 1);
  }

#ifdef MESHSYD_HOST
  {   // the node's picture (Settings > Node > Picture), above the clock
    const uint8_t* me = the_mesh.selfPubKey();
    if (meshsyd_has_picture(me)) {
      int sz = SH() < 300 ? 56 : 88;
      lv_obj_t* pw = row(left, sz + 6, 0);
      lv_obj_set_flex_align(pw, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      avatar(pw, sz, _node_prefs->node_name, false, false, me);
    }
  }
#endif
  // clock
  lv_obj_t* clk = col(left, lv_pct(100), LV_SIZE_CONTENT, 2);
  lv_obj_set_flex_align(clk, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  char hm[12]; const char* ap;
  fmt_hm_parts(clock_valid() ? now_epoch() : 0, hm, sizeof(hm), &ap);
  if (*ap) {   // 12-hour: "3:05" big, "PM" small beside it
    lv_obj_t* cr = row(clk, LV_SIZE_CONTENT, 4);
    lv_obj_set_width(cr, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(cr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    label(cr, hm, &inter_46b, the_mesh.clock_trusted ? C_TXT : C_TXT3);
    lv_obj_t* al = label(cr, ap, &F16B, the_mesh.clock_trusted ? C_TXT2 : C_TXT3);
    lv_obj_set_style_pad_bottom(al, DPS(8), 0);
  } else label(clk, hm, &inter_46b, the_mesh.clock_trusted ? C_TXT : C_TXT3);
  char date[40];
  if (clock_valid()) {
    static const char* WD[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char* MO[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    struct tm tm; local_tm(now_epoch(), &tm);
    snprintf(date, sizeof(date), "%s, %d %s", WD[tm.tm_wday], tm.tm_mday, MO[tm.tm_mon]);
  } else {
    snprintf(date, sizeof(date), "Clock not set \xE2\x80\x94 waiting for phone or mesh");
  }
  label(clk, date, &F12, C_TXT2);
  if (clock_valid() && !the_mesh.clock_trusted) {
    lv_obj_t* uc = label(clk, "Time from last boot \xE2\x80\x94 not confirmed yet", &F10, C_AMBER_TXT);
    lv_obj_set_style_text_font(uc, &inter_10, 0);
  }
  // radio parameters: freq · bandwidth · SF · CR · TX power
  {
    char bw[12];
    float b = _node_prefs->bw;
    if (b == (int)b) snprintf(bw, sizeof(bw), "%d", (int)b); else snprintf(bw, sizeof(bw), "%.1f", b);
    char rp[64];
    snprintf(rp, sizeof(rp), I_SIGNAL " %.3f MHz \xC2\xB7 BW%s \xC2\xB7 SF%u \xC2\xB7 CR%u \xC2\xB7 %ddBm",
             _node_prefs->freq, bw, _node_prefs->sf, _node_prefs->cr, _node_prefs->tx_power_dbm);
    lv_obj_t* rl = label(clk, rp, &F10, C_TXT2);
    if (two_col) {   // the clock column is narrower than the line: wrap it
      lv_label_set_long_mode(rl, LV_LABEL_LONG_WRAP);
      lv_obj_set_width(rl, lv_pct(100));
      lv_obj_set_style_text_align(rl, LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_set_style_text_font(rl, &F10, 0);
    lv_obj_set_style_pad_top(rl, DPS(2), 0);
    char fs[160]; feedSummary(fs, sizeof(fs));   // host: MQTT feed and how much of it our radio caught
    if (fs[0]) {
      lv_obj_t* fl = label(clk, fs, &F10, C_TXT3);
      lv_label_set_long_mode(fl, LV_LABEL_LONG_WRAP);
      lv_obj_set_width(fl, lv_pct(100));
      lv_obj_set_style_text_align(fl, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_set_style_text_font(fl, &inter_10, 0);
      g_feed_lbl = fl;
    }
    {   // the node's GPS: shown once it says it has one (hidden until then; the refresh fills it in)
      char gt[64];
      bool has = gps_text(gt, sizeof(gt));
      lv_obj_t* gl = label(clk, has ? gt : "", &F10, C_TXT2);
      lv_obj_set_style_text_font(gl, &F10, 0);
      if (!has) lv_obj_add_flag(gl, LV_OBJ_FLAG_HIDDEN);
      g_gps_lbl = gl;
    }
  }
  if (isBluetoothEnabled() && !conn) {
    char pin[40]; snprintf(pin, sizeof(pin), I_BT "  Pair with PIN %06lu", (unsigned long)the_mesh.getBLEPin());
    label(clk, pin, &F12, C_ACCENT);
  }

  // unread card
  int unread = totalUnread();
  if (unread > 0) {
    lv_obj_t* card = row(body, 40, 8);
    lv_obj_set_style_bg_color(card, lv_color_hex(C_AMBER_BG), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(card, DPS(10), 0);
    lv_obj_set_style_pad_hor(card, DPS(10), 0);
    pressable(card, 0x3A2E16);
    lv_obj_add_event_cb(card, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)CydScreen::Chats);
    lv_obj_t* n = box(card, 22, 22, C_AMBER, 11);
    char nb[8]; snprintf(nb, sizeof(nb), "%d", unread > 99 ? 99 : unread);
    lv_obj_center(label(n, nb, &F12B, C_AMBER_INK));
    lv_obj_t* tc = col(card, 1, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(tc, 1);
    label(tc, unread == 1 ? "New message" : "New messages", &F12B, C_AMBER_TXT);
    char who[64] = "";
    for (int i = 0; i < CYD_MAX_CONVS; i++) {
      if (_convs[i].used && _convs[i].unread) {
        if (who[0]) strncat(who, ", ", sizeof(who) - strlen(who) - 1);
        strncat(who, _convs[i].name, sizeof(who) - strlen(who) - 1);
      }
    }
    lv_obj_t* wl = label(tc, who, &F10, 0xC9A45A);
    lv_obj_set_style_text_font(wl, &inter_10, 0);
    one_line(wl);
    lv_obj_set_width(wl, lv_pct(100));
    label(card, I_RIGHT, &icons_14, C_AMBER_TXT);
  }

  // stats
  // Nodes heard in the last 24 h. (MyMesh::getRecentlyHeard() always returns its table size,
  // empty slots included, so it can't be used as a count.)
  int nheard = 0;
  if (clock_valid()) {
    uint32_t since = now_epoch() - 86400UL;
    for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots(); i++) {
      ContactInfo ci;
      if (the_mesh.getContactByIdx(i, ci) && ci.name[0] && ci.lastmod >= since) nheard++;
    }
  } else {
    AdvertPath* heard = (AdvertPath*)malloc(16 * sizeof(AdvertPath));
    if (heard) {
      int n = the_mesh.getRecentlyHeard(heard, 16);
      for (int i = 0; i < n; i++) if (heard[i].recv_timestamp && heard[i].name[0]) nheard++;
      free(heard);
    }
  }
  // cards: nodes heard, RSSI of the last packet, live noise floor (both dBm; unit in the caption) with its
  // history; host: the node's battery too (the computer / tablet shows its own in its status bar)
#ifdef MESHSYD_HOST
  const int ncards = 4;
#else
  const int ncards = 3;
#endif
  const lv_coord_t card_h = 66;   // caption, value, sparkline
  lv_obj_t* stats = row(body, card_h, 6);
  struct S { const char* k; char v[12]; uint32_t col; } st[4] = {
    { "Heard 24h", "", C_TXT }, { "Last RX dBm", "", C_TXT }, { "Noise dBm", "", C_TXT }, { "Node battery", "", C_TXT } };
  if ((two_col && SW() < 480) || SW() < 300 + 80 * (ncards - 3)) {   // narrow cards
    st[0].k = "Heard"; st[1].k = "RX dBm"; st[2].k = "Noise"; st[3].k = "Battery";
  }
  snprintf(st[3].v, sizeof(st[3].v), "%d%%", pct);
  st[3].col = pct > 40 ? C_GREEN : pct > 20 ? C_AMBER_TXT : C_RED;
  if (mv == 0) { snprintf(st[3].v, sizeof(st[3].v), "--"); st[3].col = C_TXT3; }   // not read (yet / offline)
  snprintf(st[0].v, sizeof(st[0].v), "%d", nheard);
  float rssi = radio_driver.getLastRSSI();
  fmt_dbm(st[1].v, sizeof(st[1].v), rssi < -0.5f ? (int)(rssi - 0.5f) : 0, false);
  int nf = noise_floor_dbm();
  fmt_dbm(st[2].v, sizeof(st[2].v), nf, false);
  st[2].col = noise_color(nf, _node_prefs->bw);
  g_spark[0] = g_spark[1] = nullptr;
  for (int i = 0; i < ncards; i++) {
    lv_obj_t* c = col(stats, 1, card_h, 1);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, DPS(10), 0);
    lv_obj_set_style_pad_hor(c, DPS(8), 0);
    lv_obj_set_style_pad_ver(c, DPS(7), 0);
    lv_obj_t* kl = label(c, st[i].k, &F10, C_TXT2);
    lv_obj_set_style_text_font(kl, &inter_10, 0);
    lv_obj_t* vl = label(c, st[i].v, &inter_17b, st[i].col);
    if (i == 1) g_rx_lbl = vl;
    if (i == 2) { g_noise_lbl = vl; g_noise_shown = nf; }
    if (i >= 2) {   // history: now at the right, older to the left on a log scale
      SparkCtx& sc = g_spark_ctx[i - 2];
      sc.s = i == 2 ? &_noise_hist : &_batt_hist; sc.kind = i == 2 ? SPARK_NOISE : SPARK_BATT; sc.bw = _node_prefs->bw;
      lv_obj_t* sp = sparkline(c, &sc, 14);   // the line runs 2 px inside the faint box
      lv_obj_set_style_pad_all(sp, DPS(2), 0);
      g_spark[i - 2] = sp;
    }
  }

  spacer(body);

  // advert button
  lv_obj_t* adv = row(body, 38, 7);
  lv_obj_set_style_bg_color(adv, lv_color_hex(C_ACCENT), 0);
  lv_obj_set_style_bg_opa(adv, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(adv, DPS(10), 0);
  lv_obj_set_flex_align(adv, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  pressable(adv, 0x8AD8FF);
  // tap: nearby (zero hop); hold: choose zero hop / flood, like the MeshCore app's advert menu
  lv_obj_add_event_cb(adv, [](lv_event_t* e) { g_ui->sendAdvert(); }, LV_EVENT_SHORT_CLICKED, nullptr);
  lv_obj_add_event_cb(adv, [](lv_event_t* e) { advert_modal(); }, LV_EVENT_LONG_PRESSED, nullptr);
  hold_mark(adv);
  char as[80];
  if (advertStatus(as, sizeof(as))) {
    // two lines in the button: the action, and what came back from the last advert (details: Settings > Activity)
    lv_obj_set_flex_flow(adv, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(adv, 0, 0);
    lv_obj_t* top = row(adv, LV_SIZE_CONTENT, 7);
    lv_obj_set_width(top, LV_SIZE_CONTENT);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_CLICKABLE);
    label(top, I_TOWER, &icons_14, C_ACC_INK);
    label(top, "Send advert", &F12B, C_ACC_INK);
    lv_obj_t* al = label(adv, as + strlen("Last advert "), &F10, C_ACC_INK);   // "19:42 · flood · heard 3 repeats"
    lv_obj_set_style_text_font(al, &inter_10, 0);
    lv_obj_set_style_text_opa(al, LV_OPA_80, 0);
    one_line(al);
    lv_obj_set_style_max_width(al, lv_pct(100), 0);
  } else {
    label(adv, I_TOWER, &icons_14, C_ACC_INK);
    label(adv, "Send advert", &F12B, C_ACC_INK);
  }

  tab_bar(root, CydScreen::Home, unread);
}

static void conv_click_cb(lv_event_t* e) { g_ui->openConversation((int)(intptr_t)lv_event_get_user_data(e)); }

// Hold a chat in the list: Mute / Unmute, Delete chat (contacts) or Clear messages (channels).
static int g_chat_sel = -1;
static void chat_menu(int k) {
  if (k < 0 || k >= CYD_MAX_CONVS || !g_ui->conv(k).used) return;
  g_chat_sel = k;
  const CydConv& c = g_ui->conv(k);
  static const char* names[2];
  names[0] = c.muted ? "Unmute" : "Mute";
  names[1] = c.is_channel ? "Clear messages" : "Delete chat";
  choice_modal(c.name, c.is_channel ? "Channel chat" : "Chat (the contact stays)", names, 2, [](lv_event_t* e) {
    close_modal();
    int k = g_chat_sel;
    if ((int)(intptr_t)lv_event_get_user_data(e) == 0) { g_ui->toggleMute(k); g_ui->show(g_ui->screen()); return; }
    const CydConv& c = g_ui->conv(k);
    int n = g_ui->convMsgCount(k);
    static char note[128];
    snprintf(note, sizeof(note), c.is_channel ? "Deletes %d message%s on %s from this device."
                                              : "Deletes the chat and %d message%s with %s from this device. The contact stays.",
             n, n == 1 ? "" : "s", c.name);
    confirm_modal(c.is_channel ? "Clear messages?" : "Delete chat?", note, c.is_channel ? "Clear" : "Delete", [](lv_event_t* e) {
      close_modal();
      bool ch = g_ui->conv(g_chat_sel).is_channel;
      g_ui->deleteChat(g_chat_sel);
      g_ui->toast(ch ? "Messages cleared" : "Chat deleted");
      g_ui->show(g_ui->screen() == CydScreen::Conversation && g_ui->openConvIdx() < 0 ? CydScreen::Chats : g_ui->screen());
    }, nullptr, true);
  });
}

// Split view: [chat list | pane] above the tab bar. Returns the right pane; *left gets the left one.
static lv_obj_t* split_panes(lv_obj_t* root, lv_obj_t** left) {
  lv_obj_t* body = row(root, 1, 0);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  *left = col(body, LV_MIN(320, SW() * 2 / 5), lv_pct(100));
  lv_obj_set_style_border_side(*left, LV_BORDER_SIDE_RIGHT, 0);
  lv_obj_set_style_border_width(*left, DPS(1), 0);
  lv_obj_set_style_border_color(*left, lv_color_hex(C_BORDER), 0);
  lv_obj_t* right = col(body, 1, lv_pct(100));
  lv_obj_set_flex_grow(right, 1);
  return right;
}

void UITask::buildChats() {
  refreshChannels();
  if (split_view() && _open_conv >= 0 && _convs[_open_conv].used) { show(CydScreen::Conversation); return; }
  lv_obj_t* root = screen_root();
  if (split_view()) {
    lv_obj_t* left;
    lv_obj_t* right = split_panes(root, &left);
    chatList(left);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    label(right, I_CHAT, &icons_18, C_TXT3);
    label(right, "Pick a chat", &F12, C_TXT3);
  } else chatList(root);
  tab_bar(root, CydScreen::Chats, totalUnread());
}

void UITask::chatList(lv_obj_t* parent) {
  lv_obj_t* tb = title_bar(parent, "Chats");
  char hm[12]; fmt_hm(clock_valid() ? now_epoch() : 0, hm, sizeof(hm));
  lv_obj_t* tl = label(tb, hm, &F10, C_TXT2);
  lv_obj_set_style_text_font(tl, &inter_10, 0);
  icon_btn(tb, I_PLUS, 30, 26, C_CARD2, C_ACCENT, nav_cb, (void*)(intptr_t)CydScreen::ChannelName);

  lv_obj_t* list = col(parent, lv_pct(100), 1, 2);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_hor(list, DPS(6), 0);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  style_scrollbar(list);

  // order: most recent first; channels without messages last
  int order[CYD_MAX_CONVS], n = 0;
  for (int i = 0; i < CYD_MAX_CONVS; i++) if (_convs[i].used) order[n++] = i;
  for (int i = 1; i < n; i++) {
    int v = order[i], j = i - 1;
    while (j >= 0 && _convs[order[j]].last_ts < _convs[v].last_ts) { order[j + 1] = order[j]; j--; }
    order[j + 1] = v;
  }
  if (n == 0) {
    lv_obj_t* e = label(list, "No chats yet.\nAdd channels in the phone app,\nor open a contact.", &F12, C_TXT3);
    lv_obj_set_style_pad_top(e, DPS(20), 0);
    lv_obj_set_style_text_align(e, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(e, lv_pct(100));
  }
  for (int i = 0; i < n; i++) {
    const CydConv& c = _convs[order[i]];
    lv_obj_t* r = row(list, 40, 8);
    lv_obj_set_style_pad_hor(r, DPS(6), 0);
    lv_obj_set_style_radius(r, DPS(9), 0);
    bool sel = order[i] == _open_conv && _screen == CydScreen::Conversation;   // split view: the open one
    if (c.unread || sel) { lv_obj_set_style_bg_color(r, lv_color_hex(sel ? C_CARD2 : C_CARD), 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0); }
    pressable(r, C_CARD2);
    lv_obj_add_event_cb(r, conv_click_cb, LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)order[i]);   // hold: chat_menu
    hold_mark(r);
    lv_obj_add_event_cb(r, [](lv_event_t* e) { chat_menu((int)(intptr_t)lv_event_get_user_data(e)); },
                        LV_EVENT_LONG_PRESSED, (void*)(intptr_t)order[i]);
    avatar(r, 28, c.name, false, c.is_channel, c.is_channel ? nullptr : c.pub_prefix);
    lv_obj_t* tc = col(r, 1, LV_SIZE_CONTENT, 1);
    lv_obj_set_flex_grow(tc, 1);
    lv_obj_t* l1 = row(tc, LV_SIZE_CONTENT, 6);
    lv_obj_t* nm = label(l1, c.name, &F12B, c.muted ? C_TXT3 : C_TXT);
    one_line(nm);
    lv_obj_set_flex_grow(nm, 1);
    lv_obj_set_height(nm, lv_font_get_line_height(&F12B));   // one line: "…" needs a fixed height
    if (c.muted) { lv_obj_t* mu = label(l1, "muted", &F10, C_TXT3); lv_obj_set_style_text_font(mu, &inter_10, 0); }
    char w[12]; fmt_when(c.last_ts, w, sizeof(w));
    lv_obj_t* wl = label(l1, w, &F10, c.unread ? C_AMBER_TXT : C_TXT3);
    lv_obj_set_style_text_font(wl, &inter_10, 0);
    lv_obj_t* l2 = row(tc, LV_SIZE_CONTENT, 6);
    lv_obj_t* last = label(l2, c.last[0] ? c.last : (c.is_channel ? "Channel" : "No messages"), &F12, C_TXT2);
    lv_obj_set_style_text_font(last, &inter_10, 0);
    one_line(last);
    lv_obj_set_flex_grow(last, 1);
    lv_obj_set_height(last, lv_font_get_line_height(&inter_10));   // one line, "…" (long or multi-line messages)
    int missed = convMissed(order[i]);
    if (missed) {   // the feed brought messages our radio missed
      char mt[16]; snprintf(mt, sizeof(mt), "%d missed", missed);
      lv_obj_t* mc = box(l2, LV_SIZE_CONTENT, 15, C_BG, 8);
      lv_obj_set_style_border_width(mc, DPS(1), 0);
      lv_obj_set_style_border_color(mc, lv_color_hex(C_BORDER), 0);
      lv_obj_set_style_pad_hor(mc, DPS(6), 0);
      lv_obj_t* ml = label(mc, mt, &F10, C_TXT3);
      lv_obj_set_style_text_font(ml, &inter_10, 0);
      lv_obj_center(ml);
    }
    if (c.unread) badge(l2, c.unread);
  }
}

void UITask::buildConversation() {
  if (rptRoom()) {   // the room's posts, as a tab
    if (_room_conv < 0) rptPollPosts();
    _open_conv = _room_conv;
    if (_open_conv < 0) { show(CydScreen::Home); return; }
    _convs[_open_conv].unread = 0;
    lv_obj_t* root = screen_root();
    lv_obj_t* pane = col(root, lv_pct(100), 1, 0);   // the tab bar first: the chat scrolls to its end in the room left
    lv_obj_set_flex_grow(pane, 1);
    tab_bar(root, CydScreen::Conversation, totalUnread());
    conversationPane(pane, false);
    return;
  }
  if (_open_conv < 0 || !_convs[_open_conv].used) { _open_conv = -1; show(CydScreen::Chats); return; }
  lv_obj_t* root = screen_root();
  if (!split_view()) { conversationPane(root, true); return; }
  lv_obj_t* left;
  lv_obj_t* right = split_panes(root, &left);
  chatList(left);
  g_conv_w = SW() - LV_MIN(320, SW() * 2 / 5);   // bubbles sized to the pane
  conversationPane(right, false);
  g_conv_w = 0;
  tab_bar(root, CydScreen::Chats, totalUnread());
}

static bool g_keep_top = false;   // next conversation build: stay at the top (older messages just added)

// A room post whose author we couldn't name: the sender is their key prefix, 8 hex digits
static bool room_key_sender(const char* s) {
  for (int i = 0; i < 8; i++) if (!isxdigit((unsigned char)s[i]) || islower((unsigned char)s[i])) return false;
  return s[8] == 0;
}

void UITask::conversationPane(lv_obj_t* parent, bool back) {
  const CydConv& c = _convs[_open_conv];

  // header
  lv_obj_t* hd = row(parent, 34, 6);
  lv_obj_set_style_bg_color(hd, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(hd, LV_OPA_COVER, 0);
  lv_obj_set_style_border_side(hd, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(hd, DPS(1), 0);
  lv_obj_set_style_border_color(hd, lv_color_hex(C_BORDER), 0);
  lv_obj_set_style_pad_left(hd, DPS(2), 0);
  lv_obj_set_style_pad_right(hd, DPS(8), 0);
  if (back) icon_btn(hd, I_LEFT, 30, 30, 0, C_TXT, nav_cb, (void*)(intptr_t)CydScreen::Chats);
  else lv_obj_set_style_pad_left(hd, DPS(10), 0);
  avatar(hd, 24, c.name, false, c.is_channel, c.is_channel ? nullptr : c.pub_prefix);
  lv_obj_t* tc = col(hd, 1, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(tc, 1);
  if (c.is_channel && !rptRoom()) {
    click_target(tc);
    lv_obj_add_event_cb(tc, [](lv_event_t* e) { g_ui->openChannelInfo(); }, LV_EVENT_CLICKED, nullptr);
  }
  lv_obj_t* nm = label(tc, c.name, &F12B, C_TXT);
  one_line(nm);
  lv_obj_set_width(nm, lv_pct(100));
  lv_obj_set_height(nm, lv_font_get_line_height(&F12B));
  char sub[40];
  if (rptRoom()) snprintf(sub, sizeof(sub), "room \xC2\xB7 the posts it keeps");
  else if (c.is_channel) snprintf(sub, sizeof(sub), "channel \xC2\xB7 tap for key");
  else {
    ContactInfo* ci = the_mesh.lookupContactByPubKey(c.pub_prefix, 6);
    if (ci) route_text(*ci, sub, sizeof(sub));
    else snprintf(sub, sizeof(sub), "flood");
  }
  lv_obj_t* sl = label(tc, sub, &F10, c.is_channel ? C_TXT2 : C_GREEN);
  lv_obj_set_style_text_font(sl, &inter_10, 0);
  one_line(sl);
  lv_obj_set_width(sl, lv_pct(100));
  lv_obj_set_height(sl, lv_font_get_line_height(&inter_10));   // one line: "…" needs a fixed height
  if (convMsgCount(_open_conv)) {
    lv_obj_t* cb = box(hd, 44, 24, C_CARD2, 8);
    pressable(cb, C_KEY);
    lv_obj_add_event_cb(cb, [](lv_event_t* e) { clear_chat_modal(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* cl = label(cb, "Clear", &F10, C_TXT2);
    lv_obj_set_style_text_font(cl, &inter_10, 0);
    lv_obj_center(cl);
  }

  // messages
  lv_obj_t* list = col(parent, lv_pct(100), 1, 5);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_hor(list, DPS(8), 0);
  lv_obj_set_style_pad_ver(list, DPS(6), 0);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  style_scrollbar(list);
  // short chats sit at the bottom: a spacer on top takes the free room (not flex END: LVGL can't scroll to
  // content that overflows above the start)
  lv_obj_t* fill = col(list, lv_pct(100), 0, 0);
  lv_obj_set_flex_grow(fill, 1);
  lv_obj_clear_flag(fill, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t* last = nullptr;
  int shown = 0;
  // the newest messages only (rebuilt on each new one); "Show older" adds a page, read from the archive
#ifdef MESHSYD_HOST
  const int PAGE = 150;
#else
  const int PAGE = 40;
#endif
  if (_view_conv != _open_conv) { _view_conv = _open_conv; _view_max = PAGE; }
  bool more = false;
  int* hs = (int*)malloc(sizeof(int) * _view_max);
  int nh = hs ? convView(_open_conv, _view_max, hs, &more) : 0;
  if (more) {
    lv_obj_t* ob = row(list, 26, 0);
    lv_obj_set_width(ob, lv_pct(100));
    lv_obj_set_flex_align(ob, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* l = label(ob, "Show older messages", &F12, C_ACCENT);
    (void)l;
    pressable(ob, C_CARD2);
    lv_obj_add_event_cb(ob, [](lv_event_t* e) { g_ui->_view_max += (int)(intptr_t)lv_event_get_user_data(e); g_keep_top = true;
                                                g_ui->show(CydScreen::Conversation); }, LV_EVENT_CLICKED, (void*)(intptr_t)PAGE);
  }
  for (int i = 0; i < nh; i++) {
    int slot = hs[i];
    const CydMsg* mp = msgAt(slot);
    if (!mp) continue;
    const CydMsg m = *mp;   // an archived message is a copy that the next msgAt() replaces
    shown++;
    lv_obj_t* b = col(list, LV_SIZE_CONTENT, LV_SIZE_CONTENT, 2);
    const bool missed = !m.out && m.route == 3;   // only via the MQTT feed: dimmed, an outline instead of a fill
    lv_obj_set_style_bg_color(b, lv_color_hex(m.out ? C_OUT : missed ? C_BG : C_CARD2), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    if (missed) {
      lv_obj_set_style_border_width(b, DPS(1), 0);
      lv_obj_set_style_border_color(b, lv_color_hex(C_BORDER), 0);
    }
    // hold a bubble to delete it (a drag still scrolls the list)
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, lv_color_hex(m.out ? 0x16507A : C_KEY), LV_STATE_PRESSED);
    hold_mark(b);
    lv_obj_add_event_cb(b, [](lv_event_t* e) { msg_menu((int)(intptr_t)lv_event_get_user_data(e)); },
                        LV_EVENT_LONG_PRESSED, (void*)(intptr_t)slot);
    lv_obj_set_style_radius(b, DPS(12), 0);
    lv_obj_set_style_pad_hor(b, DPS(9), 0);
    lv_obj_set_style_pad_ver(b, DPS(6), 0);
    if ((c.is_channel || c.type == ADV_TYPE_ROOM) && !m.out && m.sender[0]) {   // channel / room post: who said it
      const char* who = m.sender;
      if (!c.is_channel && room_key_sender(who)) {   // an author we had no name for then: maybe we do now
        uint8_t k[4];
        for (int i = 0; i < 4; i++) { unsigned v; sscanf(who + 2 * i, "%2X", &v); k[i] = v; }
        if (const char* nm = nameForKey(k, 4)) who = nm;
      }
      lv_obj_t* sn = label(b, who, &F10, missed ? 0x2F7EA8 : C_ACCENT);
      lv_obj_set_style_text_font(sn, &inter_10, 0);
    }
    if (c.is_channel && !m.out && mentionsMe(m.text)) {   // mentions us: amber outline
      lv_obj_set_style_border_width(b, DPS(2), 0);
      lv_obj_set_style_border_color(b, lv_color_hex(C_AMBER), 0);
    }
    char fm[2 * CYD_MSG_LEN];
    bool rc = c.is_channel && fmtMentions(m.text, fm, sizeof(fm));
    const char* shown_txt = rc ? fm : m.text;
    lv_obj_t* t = label(b, shown_txt, &F12, missed ? C_TXT3 : C_TXT);
    if (rc) lv_label_set_recolor(t, true);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_point_t sz;   // labels sized to content ignore max_width, so size explicitly
    lv_txt_get_size(&sz, shown_txt, &F12, 0, 0, LV_COORD_MAX, rc ? LV_TEXT_FLAG_RECOLOR : LV_TEXT_FLAG_NONE);
    lv_obj_set_width(t, LV_MIN(sz.x + 1, DP(bubble_text_w())));   // sz is in real pixels
    char meta[72]; char hm[12]; fmt_hm(m.ts, hm, sizeof(hm));
    if (m.out) {
      char st[56];
      if (m.status == 3) snprintf(st, sizeof(st), "failed");
      else if (c.is_channel) {
        if (m.echoes) snprintf(st, sizeof(st), "heard %u repeat%s", m.echoes, m.echoes == 1 ? "" : "s");
        else snprintf(st, sizeof(st), "sent");
#ifdef MESHSYD_HOST
        if (m.attempts == 1) strncat(st, " \xC2\xB7 seen on MQTT", sizeof(st) - strlen(st) - 1);   // observers heard it
        else if (m.attempts > 1) { size_t l = strlen(st); snprintf(st + l, sizeof(st) - l, " \xC2\xB7 seen by %u on MQTT", m.attempts); }
#endif
      } else if (m.status == 2) {
        if (m.hops == 1) snprintf(st, sizeof(st), "delivered \xE2\x9C\x93 \xC2\xB7 direct");
        else if (m.hops > 1 && m.hops <= 65) snprintf(st, sizeof(st), "delivered \xE2\x9C\x93 \xC2\xB7 %u hop%s", m.hops - 1, m.hops == 2 ? "" : "s");
        else snprintf(st, sizeof(st), "delivered \xE2\x9C\x93");
      }
      else if (m.status == 0) snprintf(st, sizeof(st), "sent");
      else if (m.status == 4) snprintf(st, sizeof(st), "not confirmed");
      else if (retryAttempt(m.tag) > 1) snprintf(st, sizeof(st), "retry %d/%d\xE2\x80\xA6", retryAttempt(m.tag), retryTotal(m.tag));
      else if (m.echoes) snprintf(st, sizeof(st), "heard %u repeat%s", m.echoes, m.echoes == 1 ? "" : "s");
      else snprintf(st, sizeof(st), "sending\xE2\x80\xA6");
      snprintf(meta, sizeof(meta), "%s \xC2\xB7 %s", hm, st);
    } else if (missed && m.attempts > 1) snprintf(meta, sizeof(meta), "%s \xC2\xB7 missed \xC2\xB7 seen by %u on MQTT", hm, m.attempts);
    else if (missed) snprintf(meta, sizeof(meta), "%s \xC2\xB7 missed \xC2\xB7 via MQTT", hm);
#ifdef MESHSYD_HOST
    else if (c.is_channel && m.attempts > 1) snprintf(meta, sizeof(meta), "%s \xC2\xB7 seen by %u on MQTT", hm, m.attempts);
    else if (c.is_channel && m.attempts) snprintf(meta, sizeof(meta), "%s \xC2\xB7 seen on MQTT", hm);
#endif
    else snprintf(meta, sizeof(meta), "%s", hm);
    if (!m.out && !c.is_channel && strncmp(m.text, INVITE_PREFIX, strlen(INVITE_PREFIX)) == 0) {
      lv_obj_t* jb = row(b, 28, 6);
      lv_obj_set_width(jb, LV_SIZE_CONTENT);
      lv_obj_set_style_bg_color(jb, lv_color_hex(C_ACCENT), 0);
      lv_obj_set_style_bg_opa(jb, LV_OPA_COVER, 0);
      lv_obj_set_style_radius(jb, DPS(8), 0);
      lv_obj_set_style_pad_hor(jb, DPS(12), 0);
      pressable(jb, 0x8AD8FF);
      lv_obj_add_event_cb(jb, [](lv_event_t* e) {
                            const CydMsg* im = g_ui->msgAt((int)(intptr_t)lv_event_get_user_data(e));
                            if (im) g_ui->joinChannelFromText(im->text); },
                          LV_EVENT_CLICKED, (void*)(intptr_t)slot);
      label(jb, I_PLUS, &icons_14, C_ACC_INK);
      label(jb, "Join channel", &F12B, C_ACC_INK);
    }
    lv_obj_t* ml = label(b, meta, &F10, m.out ? (m.status == 3 ? C_RED : m.status == 4 ? C_AMBER_TXT : C_OUT_META) : C_TXT3);
    lv_obj_set_style_text_font(ml, &inter_10, 0);
    if (m.out) lv_obj_set_style_text_align(ml, LV_TEXT_ALIGN_RIGHT, 0);
    // right-align our own bubbles inside the column
    if (m.out) {
      lv_obj_t* wrap = row(list, LV_SIZE_CONTENT, 0);
      lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
      lv_obj_set_parent(b, wrap);
      last = wrap;
    } else last = b;
  }
  free(hs);
  if (!shown) {
    lv_obj_t* e = label(list, rptRoom() ? "No posts in this room yet" : c.is_channel ? "No messages on this channel yet" : "Say hello \xE2\x80\x94 messages appear here", &F12, C_TXT3);
    lv_obj_set_width(e, lv_pct(100));
    lv_obj_set_style_text_align(e, LV_TEXT_ALIGN_CENTER, 0);
  }

  // input bar
  lv_obj_t* ib = row(parent, 40, 6);
  lv_obj_set_style_bg_color(ib, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(ib, LV_OPA_COVER, 0);
  lv_obj_set_style_border_side(ib, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(ib, DPS(1), 0);
  lv_obj_set_style_border_color(ib, lv_color_hex(C_BORDER), 0);
  lv_obj_set_style_pad_hor(ib, DPS(6), 0);
  lv_obj_t* fake = row(ib, 30, 0);
  lv_obj_set_flex_grow(fake, 1);
  lv_obj_set_style_bg_color(fake, lv_color_hex(C_BG), 0);
  lv_obj_set_style_bg_opa(fake, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(fake, DPS(15), 0);
  lv_obj_set_style_border_width(fake, DPS(1), 0);
  lv_obj_set_style_border_color(fake, lv_color_hex(0x2D3640), 0);
  lv_obj_set_style_pad_hor(fake, DPS(12), 0);
  pressable(fake, C_CARD2);
  lv_obj_add_event_cb(fake, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)CydScreen::Compose);
  char ph[48]; snprintf(ph, sizeof(ph), "Message %s\xE2\x80\xA6", c.name);
  lv_obj_t* pl = label(fake, ph, &F12, C_TXT3);
  one_line(pl);
  lv_obj_set_flex_grow(pl, 1);
  icon_btn(ib, I_SEND, 36, 30, C_ACCENT, C_ACC_INK, nav_cb, (void*)(intptr_t)CydScreen::Compose, 15);

  if (g_keep_top) { g_keep_top = false; lv_obj_update_layout(list); lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF); }   // "Show older"
  else if (last) { lv_obj_update_layout(list); lv_obj_scroll_to_view(last, LV_ANIM_OFF); }
}

// ---- keyboard (shared by Compose and EditName) ----
static const char* KB_LOWER[] = { "q","w","e","r","t","y","u","i","o","p","\n",
                                  "a","s","d","f","g","h","j","k","l","\n",
                                  I_SHIFT,"z","x","c","v","b","n","m",I_BKSP,"\n",
                                  "123",",","space",".",I_ENTER,"" };
static const char* KB_UPPER[] = { "Q","W","E","R","T","Y","U","I","O","P","\n",
                                  "A","S","D","F","G","H","J","K","L","\n",
                                  I_SHIFT,"Z","X","C","V","B","N","M",I_BKSP,"\n",
                                  "123",",","space",".",I_ENTER,"" };
static const char* KB_NUMS[]  = { "1","2","3","4","5","6","7","8","9","0","\n",
                                  "-","/",":",";","(",")","@","&","\"","\n",
                                  "#+=","?","!","'","*","%","+","=",I_BKSP,"\n",
                                  "abc",",","space",".",I_ENTER,"" };
static const char* KB_SYMS[]  = { "[","]","{","}","#","^","_","\\","|","~","\n",
                                  "<",">","$","`","\xC2\xA3","\xC2\xA5","\xC2\xA7","\xC2\xB0","\xC2\xB7","\n",
                                  "123","-","/",":",";","@","&","\"",I_BKSP,"\n",
                                  "abc",",","space",".",I_ENTER,"" };

static const char* KB_HEX[] = { "1","2","3","4","5","6","\n",
                                "7","8","9","0","a","b","\n",
                                "c","d","e","f","space",I_BKSP,"\n",
                                I_ENTER,"" };
static bool g_hex = false;

static void kb_apply_widths(lv_obj_t* kb) {
  if (g_hex) {
    lv_btnmatrix_set_btn_width(kb, 16, 2);   // space
    lv_btnmatrix_set_btn_width(kb, 17, 2);   // backspace
    return;
  }
  // rows 1-2: equal; row 3: shift/backspace wider; row 4: space wide
  lv_btnmatrix_set_btn_width(kb, 19, 3);   // shift / '#'
  lv_btnmatrix_set_btn_width(kb, 27, 3);   // backspace
  lv_btnmatrix_set_btn_width(kb, 28, 3);   // 123 / abc
  lv_btnmatrix_set_btn_width(kb, 29, 2);   // ,
  lv_btnmatrix_set_btn_width(kb, 30, 8);   // space
  lv_btnmatrix_set_btn_width(kb, 31, 2);   // .
  lv_btnmatrix_set_btn_width(kb, 32, 3);   // enter
}

static void kb_set_map(lv_obj_t* kb) {
  lv_btnmatrix_set_map(kb, g_hex ? KB_HEX : g_syms ? KB_SYMS : g_nums ? KB_NUMS : (g_shift ? KB_UPPER : KB_LOWER));
  kb_apply_widths(kb);
}

static void update_count() {
  if (!g_count || !g_ta) return;
  char b[16]; snprintf(b, sizeof(b), "%d / 140", (int)strlen(lv_textarea_get_text(g_ta)));
  lv_label_set_text(g_count, b);
}

// screen user_data = input mode: 1 message, 2 node name, 3 admin password, 4 console command
static void submit_text() {
  if (!g_ta) return;
  static char buf[CYD_MSG_LEN];
  strncpy(buf, lv_textarea_get_text(g_ta), sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;
  int mode = (int)(intptr_t)lv_obj_get_user_data(lv_scr_act());
  int n = strlen(buf);
  while (n && buf[n - 1] == ' ') buf[--n] = 0;
  // empty allowed: password (guest), route (direct), channel key (generate one), region (none), search (all),
  // MQTT field (clears a user / password; the feed checks the others)
  if (!n && mode != 3 && mode != 5 && mode != 7 && mode != 10 && mode != 11 && mode != 12 && mode != 16) return;
  g_ta = nullptr; g_count = nullptr;
  switch (mode) {
    case 1: { uint8_t r = g_route; g_route = CYD_ROUTE_AUTO; g_ui->sendCompose(buf, r); break; }
    case 2: g_ui->setNodeName(buf); g_ui->show(g_ui->rptMode() ? CydScreen::Settings : CydScreen::NodeInfo); break;
    case 16: g_ui->rptSetPassword(buf); memset(buf, 0, sizeof(buf)); g_ui->show(CydScreen::Settings); break;
    case 3: g_ui->submitLogin(buf); break;
    case 4: g_ui->sendCli(buf); break;
    case 5: g_ui->pathEditTyped(buf); break;
    case 6: g_ui->channelNameEntered(buf); break;
    case 7: g_ui->channelKeyEntered(buf); break;
    case 8: g_ui->contactNameEntered(buf); break;
    case 9: g_ui->contactKeyEntered(buf); break;
    case 10: g_ui->setRegion(buf); g_ui->show(CydScreen::Settings); break;
    case 11: g_ui->setContactSearch(buf); break;
    case 13: {   // radio: frequency, MHz
      float f = strtof(buf, nullptr);
      if (f < 150.0f || f > 2500.0f) { g_ui->toast("Frequency: 150 to 2500 MHz"); break; }
      g_ui->_rf_freq = f; g_ui->show(CydScreen::RadioSettings); break;
    }
    case 14: {   // radio: TX power, dBm
      char* end; long p = strtol(buf, &end, 10);
      if (end == buf || p < -9 || p > g_ui->maxTxPower()) {
        char t[40]; snprintf(t, sizeof(t), "TX power: -9 to %d dBm", g_ui->maxTxPower()); g_ui->toast(t); break;
      }
      g_ui->_rf_tx = (int8_t)p; g_ui->show(CydScreen::RadioSettings); break;
    }
    case 15: g_ui->nodeKeyImport(buf); memset(buf, 0, sizeof(buf)); g_ui->show(CydScreen::NodeInfo); break;   // (a private key)
#ifdef MESHSYD_HOST
    case 12: meshsyd_feed_set(g_ui->feedField(), buf); g_ui->show(CydScreen::FeedSettings); break;
#endif
  }
}

static void kb_cb(lv_event_t* e) {
  lv_obj_t* kb = lv_event_get_target(e);
  uint16_t id = lv_btnmatrix_get_selected_btn(kb);
  if (id == LV_BTNMATRIX_BTN_NONE || !g_ta) return;
  const char* t = lv_btnmatrix_get_btn_text(kb, id);
  if (!t) return;
  if (!strcmp(t, I_SHIFT)) { g_shift = !g_shift; kb_set_map(kb); return; }
  if (!strcmp(t, "123")) { g_nums = true; g_syms = false; kb_set_map(kb); return; }
  if (!strcmp(t, "#+=")) { g_syms = true; kb_set_map(kb); return; }
  if (!strcmp(t, "abc")) { g_nums = false; g_syms = false; kb_set_map(kb); return; }
  if (!strcmp(t, I_BKSP)) { lv_textarea_del_char(g_ta); update_count(); return; }
  if (!strcmp(t, I_ENTER)) { submit_text(); return; }
  if (!strcmp(t, "space")) lv_textarea_add_char(g_ta, ' ');
  else lv_textarea_add_text(g_ta, t);
  if (g_shift && !g_nums && !g_syms) { g_shift = false; kb_set_map(kb); }
  update_count();
}

static bool g_dev_kb = false;       // typing through the device keyboard: no on-screen keyboard
static bool g_hw_kb = false;        // a physical keyboard exists or was used
static bool g_kb_request = false;   // text field tapped (host re-shows the system keyboard)

static lv_obj_t* make_keyboard(lv_obj_t* root, bool hex = false) {
  if (g_dev_kb) return nullptr;
  lv_obj_t* kb = lv_btnmatrix_create(root);
  lv_obj_set_size(kb, lv_pct(100), DPS(kb_height()));
  lv_obj_set_style_bg_color(kb, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(kb, 0, 0);
  lv_obj_set_style_radius(kb, 0, 0);
  lv_obj_set_style_pad_all(kb, DPS(4), 0);
  lv_obj_set_style_pad_row(kb, DPS(5), 0);
  lv_obj_set_style_pad_column(kb, DPS(3), 0);
  lv_obj_set_style_bg_color(kb, lv_color_hex(C_KEY), LV_PART_ITEMS);
  lv_obj_set_style_bg_opa(kb, LV_OPA_COVER, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(kb, lv_color_hex(0x46505C), LV_PART_ITEMS | LV_STATE_PRESSED);
  lv_obj_set_style_radius(kb, DPS(6), LV_PART_ITEMS);
  lv_obj_set_style_border_width(kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_shadow_width(kb, 0, LV_PART_ITEMS);
  lv_obj_set_style_text_color(kb, lv_color_hex(C_TXT), LV_PART_ITEMS);
  lv_obj_set_style_text_font(kb, &F14, LV_PART_ITEMS);
  lv_obj_set_style_outline_width(kb, 0, LV_PART_ITEMS | LV_STATE_FOCUS_KEY);
  lv_obj_set_style_outline_width(kb, 0, LV_PART_ITEMS | LV_STATE_FOCUSED);
  g_shift = false; g_nums = false; g_syms = false; g_hex = hex;
  if (hex) lv_obj_set_style_text_font(kb, &F16B, LV_PART_ITEMS);
  kb_set_map(kb);
  lv_obj_add_event_cb(kb, kb_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  return kb;
}

#ifdef MESHSYD_HOST
// Hold the text field: Paste, Copy all, Cut all (LVGL has no text selection here; touch screens have no
// Ctrl+V, and some keyboards, like the Fire's, no clipboard button).
static void field_menu() {
  if (!g_ta || g_modal) return;
  const char* t = lv_textarea_get_text(g_ta);
  bool has = t && *t && !lv_textarea_get_password_mode(g_ta);
  static const char* const names[] = { "Paste", "Copy all", "Cut all" };
  choice_modal("Text", has ? "Paste from the clipboard, or copy the whole field." : "Paste from the clipboard.",
               names, has ? 3 : 1, [](lv_event_t* e) {
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    close_modal();
    if (k == 0) { meshsyd_paste(); return; }
    if (const char* t = g_ui->textValue()) {
      meshsyd_copy(t);
      if (k == 2) g_ui->textClear();
      g_ui->toast(k == 2 ? "Cut" : "Copied");
    }
  });
}
#endif

static lv_obj_t* make_textarea(lv_obj_t* p, lv_coord_t h, const char* initial, int max_len) {
  lv_obj_t* ta = lv_textarea_create(p);
#ifdef MESHSYD_HOST
  lv_obj_add_event_cb(ta, [](lv_event_t* e) { field_menu(); }, LV_EVENT_LONG_PRESSED, nullptr);
#endif
  lv_obj_set_height(ta, DPS(h));
  lv_obj_set_flex_grow(ta, 1);
  lv_obj_set_style_bg_color(ta, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_border_color(ta, lv_color_hex(C_ACCENT), 0);
  lv_obj_set_style_border_width(ta, DPS(1), 0);
  lv_obj_set_style_radius(ta, DPS(10), 0);
  lv_obj_set_style_pad_all(ta, DPS(7), 0);
  lv_obj_set_style_text_color(ta, lv_color_hex(C_TXT), 0);
  lv_obj_set_style_text_font(ta, &F12, 0);
  lv_obj_set_style_bg_color(ta, lv_color_hex(C_ACCENT), LV_PART_CURSOR);
  lv_obj_set_style_border_color(ta, lv_color_hex(C_ACCENT), LV_PART_CURSOR);
  lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);   // a bar, wide enough to see when scaled up
  lv_obj_set_style_border_width(ta, DPS(2) > 2 ? DPS(2) : 2, LV_PART_CURSOR);
  lv_obj_set_style_bg_opa(ta, LV_OPA_TRANSP, LV_PART_CURSOR);
  lv_obj_set_style_text_color(ta, lv_color_hex(C_TXT3), LV_PART_TEXTAREA_PLACEHOLDER);
  style_scrollbar(ta);
  lv_textarea_set_max_length(ta, max_len);
  lv_textarea_set_text(ta, initial);
  lv_obj_add_state(ta, LV_STATE_FOCUSED);   // keeps the cursor visible
  lv_obj_add_event_cb(ta, [](lv_event_t* e) {   // the textarea drops FOCUSED on release: keep the cursor
    lv_obj_add_state(lv_event_get_target(e), LV_STATE_FOCUSED);
    g_kb_request = true;
  }, LV_EVENT_CLICKED, nullptr);
  return ta;
}

void UITask::buildCompose() {
  if (_open_conv < 0) { show(CydScreen::Chats); return; }
  const CydConv& c = _convs[_open_conv];
  lv_obj_t* root = screen_root();
  lv_obj_set_user_data(lv_scr_act(), (void*)1);

  lv_obj_t* hd = row(root, 26, 6);
  lv_obj_set_style_pad_left(hd, DPS(2), 0);
  lv_obj_set_style_pad_right(hd, DPS(8), 0);
  icon_btn(hd, I_CLOSE, 28, 24, 0, C_TXT2, nav_cb, (void*)(intptr_t)CydScreen::Conversation);
  char to[48];
  if (_reply_to[0]) snprintf(to, sizeof(to), "Reply to  %s", _reply_to);
  else snprintf(to, sizeof(to), "To  %s", c.name);
  lv_obj_t* tl = label(hd, to, &F12B, C_TXT);
  one_line(tl);
  lv_obj_set_flex_grow(tl, 1);
  g_count = label(hd, "0 / 140", &F10, C_TXT3);
  lv_obj_set_style_text_font(g_count, &inter_10, 0);

  // with the on-screen keyboard the input fills what's left above it; with the device keyboard it's a
  // fixed box (the system keyboard, if any, takes the bottom of the window)
  lv_obj_t* in = row(root, g_dev_kb ? LV_MIN(132, SH() / 2) : 1, 6);
  if (!g_dev_kb) lv_obj_set_flex_grow(in, 1);
  lv_obj_set_style_pad_hor(in, DPS(6), 0);
  lv_obj_set_style_pad_bottom(in, DPS(6), 0);
  lv_obj_set_flex_align(in, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  char pre[36]; replyPrefix(pre, sizeof(pre));
  g_ta = make_textarea(in, lv_pct(100), pre, 140);
  update_count();
  // tap: send (auto route); hold, in a DM: choose the route for this message
  lv_obj_t* send = icon_btn(in, I_SEND, 42, lv_pct(100), C_ACCENT, C_ACC_INK, nullptr, nullptr, 10);
  lv_obj_add_event_cb(send, [](lv_event_t* e) { submit_text(); }, LV_EVENT_SHORT_CLICKED, nullptr);
  lv_obj_add_event_cb(send, [](lv_event_t* e) { if (g_ui->openConvIsDm()) route_modal(); }, LV_EVENT_LONG_PRESSED, nullptr);
  if (g_ui->openConvIsDm()) hold_mark(send);
  make_keyboard(root);
}

static void input_screen(const char* title, const char* initial, int max_len, bool password, int mode,
                         CydScreen back, const char* hint) {
  lv_obj_t* root = screen_root();
  lv_obj_set_user_data(lv_scr_act(), (void*)(intptr_t)mode);
  lv_obj_t* hd = row(root, 26, 6);
  lv_obj_set_style_pad_left(hd, DPS(2), 0);
  lv_obj_set_style_pad_right(hd, DPS(8), 0);
  icon_btn(hd, I_CLOSE, 28, 24, 0, C_TXT2, nav_cb, (void*)(intptr_t)back);
  lv_obj_t* tl = label(hd, title, &F12B, C_TXT);
  one_line(tl);
  lv_obj_set_flex_grow(tl, 1);
  g_count = nullptr;
  lv_obj_t* area = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(area, 1);
  lv_obj_set_style_pad_hor(area, DPS(6), 0);
  lv_obj_t* in = row(area, 36, 6);
  g_ta = make_textarea(in, 36, initial, max_len);
  lv_textarea_set_one_line(g_ta, true);
  if (password) {
    lv_textarea_set_password_mode(g_ta, true);
    lv_obj_t* sh = box(hd, 46, 22, C_CARD2, 11);
    pressable(sh, C_KEY);
    lv_obj_t* sl = label(sh, "Show", &F10, C_ACCENT);
    lv_obj_set_style_text_font(sl, &inter_10, 0);
    lv_obj_center(sl);
    lv_obj_add_event_cb(sh, [](lv_event_t* e) {
      if (!g_ta) return;
      bool hidden = lv_textarea_get_password_mode(g_ta);
      lv_textarea_set_password_mode(g_ta, !hidden);
      lv_label_set_text((lv_obj_t*)lv_event_get_user_data(e), hidden ? "Hide" : "Show");
    }, LV_EVENT_CLICKED, sl);
  }
  icon_btn(in, I_CHECK, 42, 36, C_ACCENT, C_ACC_INK, [](lv_event_t* e) { submit_text(); }, nullptr, 10);
  if (hint && hint[0]) {
    lv_obj_t* h = label(area, hint, &F10, C_TXT2);
    lv_obj_set_style_text_font(h, &inter_10, 0);
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(h, lv_pct(100));
  }
  bool hex = mode == 5 || mode == 7 || mode == 9;   // route IDs and channel/contact keys
  if (hex) lv_textarea_set_accepted_chars(g_ta, "0123456789abcdefABCDEF ");
  make_keyboard(root, hex);   // hex keypad
}

void UITask::buildPathInput() {
  char cur[64] = ""; size_t len = 0;
  for (int i = 0; i < _pe_n && len < sizeof(cur) - 10; i++) {
    if (i) cur[len++] = ' ';
    for (int b = 0; b < _pe_hsz; b++) len += snprintf(cur + len, sizeof(cur) - len, "%02x", _pe_path[i][b]);
  }
  cur[len] = 0;
  input_screen("Route IDs", cur, 60, false, 5, CydScreen::PathEdit,
               "Hex IDs in order, separated by spaces: e.g. a3 5f 1c. Empty = direct.");
}

void UITask::buildContactSearch() {
  input_screen("Find contact", _ct_search, 20, false, 11, CydScreen::Contacts, "Part of a name, or the start of the key in hex (e.g. 3a7f). Empty = show all.");
}

void UITask::buildRegionName() {
  input_screen("Region", regionName(), 29, false, 10, CydScreen::Settings, rptMode()
               ? "Its default scope: its own floods (adverts, replies, a room's posts) carry this region. Repeaters set up with regions pass only floods of regions they allow. Empty = none."
               : "Floods (adverts, flooded DMs, channels) carry this region. Repeaters set up with regions pass only floods of regions they allow. Empty = none.");
}

void UITask::buildFeedInput() {
#ifdef MESHSYD_HOST
  static const char* T[] = { "Feed server", "Feed user", "Feed password", "Feed IATA (region code)",
                             "Observer server", "Observer user", "Observer password", "Observer IATA (region code)" };
  static const char* SRV = "host[:port] (plain MQTT, 1883), mqtts://host[:port] (TLS, 8883) or wss://host[:port][/path] "
                           "(WebSocket over TLS, 443, /mqtt).";
  static const char* IATA = "Observers publish under meshcore/<IATA>/..., e.g. OKC.";
  static const char* HINT[] = { SRV, "", "", IATA, SRV, "", "", IATA };
  int f = feedField();
  char cur[128]; meshsyd_feed_get(f, cur, sizeof(cur));
  input_screen(T[f], cur, f % 4 == 3 ? 8 : 120, f % 4 == 2, 12, CydScreen::FeedSettings, HINT[f]);
#endif
}

void UITask::buildEditName() {
  input_screen(rptMode() ? "Name" : "Node name", _node_prefs->node_name, 31, false, 2,
               rptMode() ? CydScreen::Settings : CydScreen::NodeInfo, rptMode() ? "Other nodes see it in its next advert." : "");
}

void UITask::buildRptPassword() {
  bool admin = _rpt_pw_kind == 1;
  input_screen(admin ? "Admin password" : "Guest password", admin ? "" : _rpt.guest, 15, true, 16, CydScreen::Settings,
               admin ? "Logging in with it gives full control (settings, console). Must differ from the guest password."
               : rptRoom() ? "Members join the room with it. Empty = anyone can join and post."
                           : "Guests log in with it (status, read only). Empty = no guest password.");
}

void UITask::buildLogin() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  bool room = ci && ci->type == ADV_TYPE_ROOM;
  char t[48]; snprintf(t, sizeof(t), room ? "Join %s" : "Log in to %s", ci ? ci->name : "node");
  input_screen(t, "", sizeof(_admin_pw) - 1, true, 3, CydScreen::ContactDetail,
               _login_msg[0] ? _login_msg : room ? "Room password. Leave empty for an open room."
                                                 : "Admin password. Leave empty for guest access.");
}

void UITask::buildCliInput() {
  input_screen("Command", "", 120, false, 4, CydScreen::Console, "e.g. ver, clock, neighbors, get radio, set tx 22");
}

static void contact_click_cb(lv_event_t* e) { g_ui->openContact((int)(intptr_t)lv_event_get_user_data(e)); }
static void filter_cb(lv_event_t* e) { g_ui->setContactFilter((int)(intptr_t)lv_event_get_user_data(e)); }

void UITask::buildContacts() {
  lv_obj_t* root = screen_root();
  int total = the_mesh.getNumContacts();
  lv_obj_t* tb = title_bar(root, "Contacts");
  icon_btn(tb, I_TOWER, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { share_me_modal(); }, nullptr);
#ifdef MESHSYD_HOST
  if (meshsyd_can_scan_qr())   // a camera: scan their QR code, or type the key
    icon_btn(tb, I_PLUS, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) {
      static const char* const names[] = { "Scan QR code", "Enter the key" };
      choice_modal("Add contact", "Scan the QR code their MeshCore app shows (Share contact), or type the key.", names, 2,
                   [](lv_event_t* e) {
        close_modal();
        if ((intptr_t)lv_event_get_user_data(e) == 0) meshsyd_scan_qr(); else g_ui->show(CydScreen::ContactName);
      });
    }, nullptr);
  else
#endif
  icon_btn(tb, I_PLUS, 30, 26, C_CARD2, C_ACCENT, nav_cb, (void*)(intptr_t)CydScreen::ContactName);

  // segmented filter
  lv_obj_t* segw = row(root, 32, 0);
  lv_obj_set_style_pad_hor(segw, DPS(8), 0);
  lv_obj_set_style_pad_bottom(segw, DPS(6), 0);
  lv_obj_t* seg = row(segw, 26, 0);
  lv_obj_set_style_bg_color(seg, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(seg, DPS(8), 0);
  lv_obj_set_style_pad_all(seg, DPS(2), 0);
  char all[16]; snprintf(all, sizeof(all), "All %d", total);
  const char* names[] = { all, "People", "Repeaters" };
  for (int i = 0; i < 3; i++) {
    bool on = i == _contact_filter;
    lv_obj_t* s = box(seg, 1, 22, on ? C_KEY : 0, 6, on);
    lv_obj_set_flex_grow(s, 1);
    pressable(s, C_CARD2);
    lv_obj_add_event_cb(s, filter_cb, LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)i);
    if (i == 0) {   // hold All: find by name or key
      lv_obj_add_event_cb(s, [](lv_event_t* e) { g_ui->setContactFilter(0); g_ui->show(CydScreen::ContactSearch); }, LV_EVENT_LONG_PRESSED, nullptr);
      hold_mark(s);
    }
    lv_obj_t* l = label(s, names[i], &F10, on ? C_TXT : C_TXT2);
    lv_obj_set_style_text_font(l, &inter_10, 0);
    lv_obj_center(l);
  }
  if (_ct_search[0]) {   // active search: tap to clear
    lv_obj_t* sr = row(root, 26, 6);
    lv_obj_set_style_pad_hor(sr, DPS(12), 0);
    pressable(sr, C_CARD);
    lv_obj_add_event_cb(sr, [](lv_event_t* e) { g_ui->setContactSearch(""); }, LV_EVENT_CLICKED, nullptr);
    char q[48]; snprintf(q, sizeof(q), "Matching \xE2\x80\x9C%s\xE2\x80\x9D", _ct_search);
    lv_obj_t* ql = label(sr, q, &F12, C_ACCENT);
    one_line(ql);
    lv_obj_set_flex_grow(ql, 1);
    label(sr, I_CLOSE, &icons_14, C_TXT2);
  }

  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_hor(list, DPS(6), 0);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  style_scrollbar(list);

  // collect + sort by lastmod (newest first), cap for RAM
  const int CAP = 24;   // each row is ~6 LVGL objects; keep the screen well inside the heap
  static int idx[CAP]; static uint64_t mod[CAP];   // sort key: favourite, then last heard
  int n = 0;
  // contacts[] starts with MAX_ANON_CONTACTS reserved slots; getContactByIdx() takes raw slot indexes
  for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots(); i++) {
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(i, ci) || !ci.name[0]) continue;
    if (!contactShown(ci)) continue;
    uint64_t key = ((uint64_t)(ci.flags & 0x01) << 32) | ci.lastmod;
    if (n < CAP) { idx[n] = i; mod[n] = key; n++; }
    else {
      int w = 0; for (int k = 1; k < CAP; k++) if (mod[k] < mod[w]) w = k;
      if (key > mod[w]) { idx[w] = i; mod[w] = key; }
    }
  }
  for (int i = 1; i < n; i++) {
    int vi = idx[i]; uint64_t vm = mod[i]; int j = i - 1;
    while (j >= 0 && mod[j] < vm) { idx[j + 1] = idx[j]; mod[j + 1] = mod[j]; j--; }
    idx[j + 1] = vi; mod[j + 1] = vm;
  }
  if (n == 0) {
    lv_obj_t* e = label(list, _ct_search[0] ? "No contact matches." : "Nobody heard yet.\nSend an advert from Home.", &F12, C_TXT3);
    lv_obj_set_width(e, lv_pct(100));
    lv_obj_set_style_text_align(e, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(e, DPS(20), 0);
  }
  for (int i = 0; i < n; i++) {
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(idx[i], ci)) continue;
    lv_obj_t* r = row(list, 38, 8);
    lv_obj_set_style_pad_hor(r, DPS(6), 0);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, DPS(1), 0);
    lv_obj_set_style_border_color(r, lv_color_hex(C_DIVIDER), 0);
    pressable(r, C_CARD);
    lv_obj_add_event_cb(r, contact_click_cb, LV_EVENT_CLICKED, (void*)(intptr_t)idx[i]);
    bool person = ci.type == ADV_TYPE_CHAT;
    avatar(r, 26, ci.name, !person, false, ci.id.pub_key);
    lv_obj_t* tc = col(r, 1, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(tc, 1);
    bool fav = ci.flags & 0x01;
    lv_obj_t* nm = label(tc, ci.name, &F12B, fav ? C_AMBER_TXT : C_TXT);
    one_line(nm);
    lv_obj_set_width(nm, lv_pct(100));
    const char* kind = ci.type == ADV_TYPE_REPEATER ? "Repeater \xC2\xB7 " : ci.type == ADV_TYPE_ROOM ? "Room \xC2\xB7 " : ci.type == ADV_TYPE_SENSOR ? "Sensor \xC2\xB7 " : "";
    char route[40], meta[56];
    route_text(ci, route, sizeof(route));
    snprintf(meta, sizeof(meta), "%s%s%s%s", fav ? "Favourite \xC2\xB7 " : "", isIgnored(ci.id.pub_key) ? "Ignored \xC2\xB7 " : "", kind, route);
    lv_obj_t* ml = label(tc, meta, &F10, C_TXT2);
    lv_obj_set_style_text_font(ml, &inter_10, 0);
    one_line(ml);
    lv_obj_set_width(ml, lv_pct(100));
    char ago[12]; fmt_ago(ci.lastmod, ago, sizeof(ago));
    lv_obj_t* al = label(r, ago, &F10, C_TXT3);
    lv_obj_set_style_text_font(al, &inter_10, 0);
  }
  tab_bar(root, CydScreen::Contacts, totalUnread());
}

static lv_obj_t* action_btn(lv_obj_t* p, const char* icon, const char* text, uint32_t bg, uint32_t fg, lv_event_cb_t cb) {
  lv_obj_t* b = row(p, 40, 6);
  // two per row: half the width (110 on the CYD), capped on big screens; some callers set their own width
  lv_obj_set_width(b, DPS(LV_MAX(110, LV_MIN(SW() / 2 - 14, 240))));
  lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(b, DPS(10), 0);
  lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  pressable(b, bg == C_ACCENT ? 0x8AD8FF : C_KEY);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  label(b, icon, &icons_14, fg);
  label(b, text, &F12B, fg);
  return b;
}

static lv_obj_t* settings_row(lv_obj_t* group, const char* icon, uint32_t icon_bg, const char* text, const char* value,
                              bool last, lv_event_cb_t cb, bool chevron);
static lv_obj_t* group_box(lv_obj_t* p);
static void perms_modal();

void UITask::buildContactDetail() {
  ContactInfo* cp = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!cp) { show(CydScreen::Contacts); return; }
  ContactInfo ci = *cp;
  lv_obj_t* root = screen_root();

  lv_obj_t* hd = row(root, 34, 4);
  lv_obj_set_style_pad_left(hd, DPS(2), 0);
  icon_btn(hd, I_LEFT, 30, 30, 0, C_TXT, nav_cb, (void*)(intptr_t)CydScreen::Contacts);
  label(hd, "Contact", &F16B, C_TXT);

  lv_obj_t* body = col(root, lv_pct(100), 1, 8);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

  bool person = ci.type == ADV_TYPE_CHAT;
  lv_obj_t* top = row(body, 52, 10);
  lv_obj_t* av = avatar(top, 48, ci.name, !person, false, ci.id.pub_key);
#ifdef MESHSYD_HOST
  if (meshsyd_can_pick_picture()) {   // tap the avatar: set / change / remove its picture
    lv_obj_add_flag(av, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(av, [](lv_event_t* e) { picture_modal(g_ui->detailKey()); }, LV_EVENT_CLICKED, nullptr);
  }
#endif
  lv_obj_t* tc = col(top, 1, LV_SIZE_CONTENT, 2);
  lv_obj_set_flex_grow(tc, 1);
  lv_obj_t* nm = label(tc, ci.name, &F16B, C_TXT);
  one_line(nm);
  lv_obj_set_width(nm, lv_pct(100));
  const char* kind = ci.type == ADV_TYPE_REPEATER ? "Repeater" : ci.type == ADV_TYPE_ROOM ? "Room server" : ci.type == ADV_TYPE_SENSOR ? "Sensor" : "Person";
  label(tc, kind, &F12, C_TXT2);

  // facts card
  lv_obj_t* card = col(body, lv_pct(100), LV_SIZE_CONTENT, 0);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(10), 0);
  lv_obj_set_style_pad_hor(card, DPS(10), 0);
  char route[48]; route_text(ci, route, sizeof(route));
  char ago[16]; fmt_ago(ci.lastmod, ago, sizeof(ago));
  char key[20]; snprintf(key, sizeof(key), "%02X%02X%02X%02X", ci.id.pub_key[0], ci.id.pub_key[1], ci.id.pub_key[2], ci.id.pub_key[3]);
  const char* rows_k[] = { "Key", "Route", "Last heard", "Ping" };
  char heard[64], fe[40];   // last heard + the node's frequency error (radios that measure it)
  snprintf(heard, sizeof(heard), "%s", ago[0] ? ago : "\xE2\x80\x94");
  if (freqError(ci.id.pub_key, fe, sizeof(fe), false)) snprintf(heard + strlen(heard), sizeof(heard) - strlen(heard), " \xC2\xB7 %s", fe);
  const char* rows_v[] = { key, route, heard, _ping_result[0] ? _ping_result : "\xE2\x80\x94" };
  // Ping: repeaters / rooms only (people and sensors don't forward traces: they have Telemetry)
  int nrows = ci.type == ADV_TYPE_REPEATER || ci.type == ADV_TYPE_ROOM ? 4 : 3;
  for (int i = 0; i < nrows; i++) {
    lv_obj_t* r = row(card, 28, 8);
    if (i < nrows - 1) {
      lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
      lv_obj_set_style_border_width(r, DPS(1), 0);
      lv_obj_set_style_border_color(r, lv_color_hex(C_BORDER), 0);
    }
    lv_obj_t* k = label(r, rows_k[i], &F12, C_TXT2);
    lv_obj_set_width(k, DPS(70));
    lv_obj_t* v = label(r, rows_v[i], &F12, i == 3 && _ping_result[0] ? C_ACCENT : C_TXT);
    lv_label_set_long_mode(v, i == 3 ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);   // ping: RTT, SNRs, freq error
    lv_obj_set_flex_grow(v, 1);
    if (i == 3) { lv_obj_set_height(r, LV_SIZE_CONTENT); lv_obj_set_style_min_height(r, DPS(28), 0); lv_obj_set_style_pad_ver(r, DPS(5), 0); }
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
  }

  if (ci.type != ADV_TYPE_REPEATER && ci.type != ADV_TYPE_ROOM) {   // what this contact may ask us for (telemetry
    // permissions, per contact); repeaters and rooms never ask
    char pt[40];
    lv_obj_t* gp = group_box(body);
    settings_row(gp, I_BOLT, C_GREEN, "Can see my telemetry", contactPermsText(pt, sizeof(pt)), true,
                 [](lv_event_t* e) { perms_modal(); }, true);
  }

  // actions: two per row
  bool node = ci.type == ADV_TYPE_REPEATER || ci.type == ADV_TYPE_ROOM;
  auto pair = [&](void) {
    lv_obj_t* r = row(body, 40, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
  };
  bool room = ci.type == ADV_TYPE_ROOM;
  if (room) {   // a room is for its chat; Status / Console are its admin's
    lv_obj_t* r0 = pair();
    action_btn(r0, I_CHAT, "Open room", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->contactMessage(); });
    action_btn(r0, I_TOWER, "Ping", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->contactPing(); });
    lv_obj_t* r1 = pair();
    action_btn(r1, I_INFO, "Status", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(CydScreen::Status); });
    action_btn(r1, I_SLIDERS, "Console", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(CydScreen::Console); });
  } else if (node) {
    lv_obj_t* a0 = pair();
    action_btn(a0, I_INFO, "Status", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->adminOpen(CydScreen::Status); });
    action_btn(a0, I_SLIDERS, "Console", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->adminOpen(CydScreen::Console); });
    if (ci.type == ADV_TYPE_REPEATER) {
      lv_obj_t* a3 = pair();
      action_btn(a3, I_USERS, "Neighbors", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(CydScreen::Neighbors); });
      action_btn(a3, I_TOWER, "Advert", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->repeaterAdvert(); });
    }
  }
  if (!room) {
    lv_obj_t* a1 = pair();
    if (person)
      action_btn(a1, I_CHAT, "Message", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->contactMessage(); });
    if (node) action_btn(a1, I_TOWER, "Ping", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->contactPing(); });
    else action_btn(a1, I_INFO, "Telemetry", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->telemetryOpen(); });
  }
  lv_obj_t* a2 = pair();
  action_btn(a2, I_SYNC, "Reset path", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->contactResetPath(); });
  action_btn(a2, I_SIGNAL, "Edit path", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->pathEditOpen(); });
  a2 = pair();
  if (_delete_armed)
    action_btn(a2, I_CLOSE, "Confirm", 0x5A1F1F, C_RED, [](lv_event_t* e) { g_ui->contactDelete(); });
  else
    action_btn(a2, I_CLOSE, "Delete", C_CARD2, C_RED, [](lv_event_t* e) { g_ui->contactDelete(); });
  if (isIgnored(ci.id.pub_key))
    action_btn(a2, I_BELL, "Unignore", 0x3A2E12, C_AMBER_TXT, [](lv_event_t* e) { g_ui->toggleIgnore(); });
  else
    action_btn(a2, I_BELL, "Ignore", C_CARD2, C_TXT2, [](lv_event_t* e) { g_ui->toggleIgnore(); });
  {
    lv_obj_t* a4 = pair();
    if (ci.flags & 0x01)
      action_btn(a4, I_CHECK, "Favourite", 0x3A2E12, C_AMBER_TXT, [](lv_event_t* e) { g_ui->toggleFavourite(); });
    else
      action_btn(a4, I_PLUS, "Favourite", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->toggleFavourite(); });
  }
  if (node && (hasSavedPassword(ci.id.pub_key) || isAdminFor(ci.id.pub_key))) {
    lv_obj_t* fr = row(body, 34, 6);
    lv_obj_set_flex_align(fr, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_radius(fr, DPS(10), 0);
    pressable(fr, C_CARD);
    lv_obj_add_event_cb(fr, [](lv_event_t* e) { g_ui->forgetPassword(); }, LV_EVENT_CLICKED, nullptr);
    label(fr, I_LOCK, &icons_14, C_TXT2);
    label(fr, hasSavedPassword(ci.id.pub_key) ? (room ? "Forget room password" : "Forget saved password") : "Log out", &F12, C_TXT2);
  }

  tab_bar(root, CydScreen::Contacts, totalUnread());
}

static lv_obj_t* sub_header(lv_obj_t* root, const char* title, CydScreen back) {
  lv_obj_t* hd = row(root, 34, 4);
  lv_obj_set_style_pad_left(hd, DPS(2), 0);
  lv_obj_set_style_pad_right(hd, DPS(8), 0);
  icon_btn(hd, I_LEFT, 30, 30, 0, C_TXT, nav_cb, (void*)(intptr_t)back);
  lv_obj_t* t = label(hd, title, &F16B, C_TXT);
  one_line(t);
  lv_obj_set_flex_grow(t, 1);
  return hd;
}

// Activity log: adverts sent (and the repeats heard), paths learned, new contacts. Newest first; RAM only.
void UITask::buildActivity() {
  lv_obj_t* root = screen_root();
  sub_header(root, "Activity", CydScreen::Settings);
  lv_obj_t* body = col(root, lv_pct(100), 1, 4);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
  if (!_ev_count) {
    lv_obj_t* l = label(body, "Nothing yet. Adverts you send, paths learned, new contacts, and adverts and traces heard show up here.", &F12, C_TXT2);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_pad_top(l, DPS(20), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  }
  for (int i = 0; i < _ev_count; i++) {
    const CydEvent& e = eventAt(i);
    lv_obj_t* r = row(body, LV_SIZE_CONTENT, 8);
    lv_obj_set_style_pad_ver(r, DPS(5), 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, DPS(1), 0);
    lv_obj_set_style_border_color(r, lv_color_hex(C_DIVIDER), 0);
    const char* ic = e.kind == EV_ADVERT || e.kind == EV_HEARD_ADVERT ? I_TOWER : e.kind == EV_PATH || e.kind == EV_HEARD_TRACE ? I_SIGNAL : I_USER;
    uint32_t icc = e.kind == EV_HEARD_ADVERT || e.kind == EV_HEARD_TRACE ? C_TXT3 : e.kind == EV_ADVERT ? C_ACCENT : e.kind == EV_PATH ? C_GREEN : C_AMBER;
    label(r, ic, &icons_14, icc);
    char t[96]; eventText(e, t, sizeof(t));
    lv_obj_t* tl = label(r, t, &F12, C_TXT);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(tl, 1);
    char hm[12]; fmt_hm(e.ts, hm, sizeof(hm));
    lv_obj_t* tm = label(r, e.ts ? hm : "--:--", &F10, C_TXT3);
    lv_obj_set_style_text_font(tm, &inter_10, 0);
  }
  tab_bar(root, CydScreen::Settings, totalUnread());
}

// A message's Details: how it went out (attempts, route), the repeats heard, the ACK; or how it arrived.
void UITask::buildMsgInfo() {
  lv_obj_t* root = screen_root();
  sub_header(root, "Message details", CydScreen::Conversation);
  lv_obj_t* body = col(root, lv_pct(100), 1, 4);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
  static char lines[24][96]; uint8_t kinds[24];
  int n = msgInfo(lines, kinds, 24);
  const CydMsg* m = msgAt(_info_slot);
  if (n && m) {   // the message itself, as a quote
    lv_obj_t* q = label(body, m->text, &F12, C_TXT);
    lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(q, lv_pct(100));
    lv_obj_set_style_pad_bottom(q, DPS(4), 0);
  } else label(body, "Message no longer here", &F12, C_TXT2);
  for (int i = 0; i < n; i++) {
    lv_obj_t* r = row(body, LV_SIZE_CONTENT, 8);
    lv_obj_set_style_pad_ver(r, DPS(4), 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, DPS(1), 0);
    lv_obj_set_style_border_color(r, lv_color_hex(C_DIVIDER), 0);
    static const char* IC[] = { I_INFO, I_SEND, I_TOWER, I_CHECK };
    static const uint32_t CO[] = { C_TXT2, C_ACCENT, C_AMBER, C_GREEN };
    label(r, IC[kinds[i] & 3], &icons_14, CO[kinds[i] & 3]);
    lv_obj_t* t = label(r, lines[i], kinds[i] ? &F10 : &F12, kinds[i] ? C_TXT2 : C_TXT);
    if (kinds[i]) lv_obj_set_style_text_font(t, &inter_10, 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(t, 1);
  }
  tab_bar(root, CydScreen::Chats, totalUnread());
}

// A repeater's neighbours: name (or key prefix), SNR, last heard. Strongest first.
static void choice_modal(const char* title, const char* note, const char* const* names, int n, lv_event_cb_t cb,
                         int accent);
// Tap a neighbour: what we know, then Open contact / Route via the repeater, or Add (full key from the repeater).
static int g_nb_sel = -1;
static uint8_t g_nb_act[3];   // the menu's buttons: 1 open, 2 route via, 3 add + route, 4 add
static void neighbor_menu(int i) {
  if (i < 0 || i >= g_ui->neighborCount()) return;
  g_nb_sel = i;
  const CydNeighbor& nb = g_ui->neighborAt(i);
  int k = g_ui->neighborContactIdx(i);
  ContactInfo ci; bool known = k >= 0 && the_mesh.getContactByIdx(k, ci);
  ContactInfo* rep = the_mesh.lookupContactByPubKey(g_ui->detailPub(), 32);
  const char* rn = rep ? rep->name : "the repeater";
  char ago[16]; uint32_t a = nb.ago;
  if (a < 60) snprintf(ago, sizeof(ago), "just now");
  else if (a < 3600) snprintf(ago, sizeof(ago), "%lu min ago", (unsigned long)(a / 60));
  else if (a < 86400) snprintf(ago, sizeof(ago), "%lu h ago", (unsigned long)(a / 3600));
  else snprintf(ago, sizeof(ago), "%lu d ago", (unsigned long)(a / 86400));
  char note[160];
  snprintf(note, sizeof(note), "%02X%02X%02X%02X%02X%02X\xE2\x80\xA6 \xC2\xB7 %s hears it at %.1f dB SNR, %s.%s",
           nb.pub[0], nb.pub[1], nb.pub[2], nb.pub[3], nb.pub[4], nb.pub[5], rn, nb.snr4 / 4.0f, ago,
           known ? "" : " Not in your contacts: adding asks the repeater for its full key.");
  static char lbl[3][40];
  static const char* names[3];
  int n = 0;
  bool route = g_ui->neighborRouteOk();
  if (known) {
    g_nb_act[n] = 1; snprintf(lbl[n], sizeof(lbl[n]), "Open contact"); n++;
    if (route) { g_nb_act[n] = 2; snprintf(lbl[n], sizeof(lbl[n]), "Route via %.24s", rn); n++; }
  } else {
    if (route) { g_nb_act[n] = 3; snprintf(lbl[n], sizeof(lbl[n]), "Add, route via %.18s", rn); n++; }
    g_nb_act[n] = 4; snprintf(lbl[n], sizeof(lbl[n]), "Add"); n++;
  }
  for (int j = 0; j < n; j++) names[j] = lbl[j];
  choice_modal(known ? ci.name : "Neighbor", note, names, n, [](lv_event_t* e) {
    close_modal();
    int j = (int)(intptr_t)lv_event_get_user_data(e);
    switch (g_nb_act[j]) {
      case 1: { int k = g_ui->neighborContactIdx(g_nb_sel); if (k >= 0) g_ui->openContact(k); break; }
      case 2: g_ui->neighborRoute(g_nb_sel); break;
      case 3: g_ui->neighborName(g_nb_sel, true); break;
      case 4: g_ui->neighborName(g_nb_sel, false); break;
    }
  });
}

void UITask::buildNeighbors() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s", rptMode() ? "Neighbors" : ci ? ci->name : "Neighbors");
  lv_obj_t* hd = sub_header(root, t, rptMode() ? CydScreen::Repeater : CydScreen::ContactDetail);
  icon_btn(hd, I_SYNC, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { g_ui->requestNeighbors(); }, nullptr);
  lv_obj_t* body = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
  bool mine = memcmp(_nb_pub, _detail_pub, 6) == 0;
  int n = mine ? _nb_n : 0;
  char h[64];
  if (_nb_pending && !n) snprintf(h, sizeof(h), "Asking for its neighbors\xE2\x80\xA6");
  else if (!n) snprintf(h, sizeof(h), mine && _nb_at ? "It hasn't heard any neighbors yet" : "No list yet \xE2\x80\x94 tap refresh");
  else if (_nb_total > n) snprintf(h, sizeof(h), "Heard directly: %u \xC2\xB7 strongest %d", _nb_total, n);
  else snprintf(h, sizeof(h), "Heard directly: %u", _nb_total);
  lv_obj_t* hl = label(body, h, &F12, C_TXT2);
  lv_obj_set_style_pad_ver(hl, DPS(6), 0);
  for (int i = 0; i < n; i++) {
    const CydNeighbor& nb = _nb[i];
    lv_obj_t* r = row(body, 34, 8);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, DPS(1), 0);
    lv_obj_set_style_border_color(r, lv_color_hex(C_DIVIDER), 0);
    if (!rptMode()) {   // (repeater mode: no contacts to open or add)
      click_target(r);
      pressable(r, C_KEY);
      lv_obj_add_event_cb(r, [](lv_event_t* e) { neighbor_menu((int)(intptr_t)lv_event_get_user_data(e)); },
                          LV_EVENT_CLICKED, (void*)(intptr_t)i);
    }
    ContactInfo* c = the_mesh.lookupContactByPubKey(nb.pub, 6);
    char nm[40];
    if (c && c->name[0]) snprintf(nm, sizeof(nm), "%s", c->name);
    else snprintf(nm, sizeof(nm), "%02X%02X%02X%02X\xE2\x80\xA6", nb.pub[0], nb.pub[1], nb.pub[2], nb.pub[3]);
    avatar(r, 22, nm, !c || c->type != ADV_TYPE_CHAT, false, nb.pub);
    lv_obj_t* nl = label(r, nm, &F12, c ? C_TXT : C_TXT2);
    one_line(nl);
    lv_obj_set_flex_grow(nl, 1);
    char v[32], ago[12];
    uint32_t a = nb.ago;
    if (a < 60) snprintf(ago, sizeof(ago), "now");
    else if (a < 3600) snprintf(ago, sizeof(ago), "%lum", (unsigned long)(a / 60));
    else if (a < 86400) snprintf(ago, sizeof(ago), "%luh", (unsigned long)(a / 3600));
    else snprintf(ago, sizeof(ago), "%lud", (unsigned long)(a / 86400));
    snprintf(v, sizeof(v), "%.1f dB \xC2\xB7 %s", nb.snr4 / 4.0f, ago);
    lv_obj_t* vl = label(r, v, &F10, nb.snr4 >= 0 ? C_GREEN : nb.snr4 > -40 ? C_AMBER_TXT : C_RED);
    lv_obj_set_style_text_font(vl, &inter_10, 0);
  }
  tab_bar(root, rptMode() ? CydScreen::Repeater : CydScreen::Contacts, totalUnread());
}

static void fmt_dur(uint32_t s, char* b, size_t n) {
  if (s >= 86400) snprintf(b, n, "%lud %luh", (unsigned long)(s / 86400), (unsigned long)(s % 86400 / 3600));
  else if (s >= 3600) snprintf(b, n, "%luh %lum", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
  else snprintf(b, n, "%lum %lus", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

void UITask::buildTelemetry() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s", ci ? ci->name : "Telemetry");
  lv_obj_t* hd = sub_header(root, t, CydScreen::ContactDetail);
  icon_btn(hd, I_SYNC, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { g_ui->requestTelemetry(); }, nullptr);

  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

  if (_tm_state != 2) {
    const char* m = _tm_state == 1 ? "Asking for telemetry\xE2\x80\xA6"
                  : _tm_state == 3 ? "No reply. They may be out of reach, or not share telemetry: MeshCore nodes don't, until their owner allows it."
                  : _tm_state == 4 ? "The request couldn't be sent." : "Tap refresh to ask for their telemetry.";
    lv_obj_t* l = label(body, m, &F12, C_TXT2);
    lv_obj_set_style_pad_top(l, DPS(20), 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    tab_bar(root, CydScreen::Contacts, totalUnread());
    return;
  }
  lv_obj_t* card = col(body, lv_pct(100), LV_SIZE_CONTENT, 0);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(10), 0);
  lv_obj_set_style_pad_hor(card, DPS(10), 0);
  auto add = [&](const char* k, const char* v) {
    lv_obj_t* r = row(card, 28, 8);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(r, lv_obj_get_child_cnt(card) > 1 ? DPS(1) : 0, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(C_BORDER), 0);
    lv_obj_t* kl = label(r, k, &F12, C_TXT2);
    lv_obj_set_width(kl, DPS(84));
    lv_obj_t* vl = label(r, v, &F12, C_TXT);
    one_line(vl);   // (a long value, e.g. a location, ends in "..." instead of wrapping)
    lv_obj_set_flex_grow(vl, 1);
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, 0);
  };
  char v[48];
  int n = snprintf(v, sizeof(v), "%lu.%lu s", _tm_rtt / 1000, (_tm_rtt % 1000) / 100);
  if (_tm_has_snr) snprintf(v + n, sizeof(v) - n, " \xC2\xB7 SNR %d dB", _tm_snr);
  add("Round trip", v);
  int items = 0;
  for (int i = 0; i + 2 <= _tm_len; ) {   // [channel][type][value...]; channel 1 = the node itself
    if (_tm_data[i] == 0) break;   // channel 0: the encryption's zero padding after the data (MeshCore uses 1 and up)
    char k[24], kk[32];
    int sz = meshsyd_lpp_item(_tm_data[i + 1], &_tm_data[i + 2], k, sizeof(k), v, sizeof(v));
    if (sz == 0 || i + 2 + sz > _tm_len) break;
    uint8_t ch = _tm_data[i];
    if (ch == 1 && _tm_data[i + 1] == 116) snprintf(k, sizeof(k), "Battery");
    if (ch == 1 && _tm_data[i + 1] == 103) snprintf(k, sizeof(k), "Temperature");
    if (ch > 1) snprintf(kk, sizeof(kk), "%s %u", k, ch); else snprintf(kk, sizeof(kk), "%s", k);
    add(kk, v);
    items++;
    i += 2 + sz;
  }
  if (items <= 1) {   // battery only (or nothing): what they allow us
    lv_obj_t* l = label(body, "They share only what's above.", &F10, C_TXT2);
    lv_obj_set_style_text_font(l, &inter_10, 0);
  }
  tab_bar(root, CydScreen::Contacts, totalUnread());
}

void UITask::buildStatus() {
  if (rptMode()) { buildRptStatus(); return; }
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s", ci ? ci->name : "Status");
  lv_obj_t* hd = sub_header(root, t, CydScreen::ContactDetail);
  icon_btn(hd, I_SYNC, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { g_ui->requestStatus(); }, nullptr);

  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

  if (_status_len < 48) {
    lv_obj_t* l = label(body, _status_pending ? "Requesting status\xE2\x80\xA6" : "No status yet \xE2\x80\x94 tap refresh", &F12, C_TXT2);
    lv_obj_set_style_pad_top(l, DPS(20), 0);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    tab_bar(root, CydScreen::Contacts, totalUnread());
    return;
  }
  // RepeaterStats layout (simple_repeater/MyMesh.h)
  auto u16 = [&](int o) { uint16_t v; memcpy(&v, &_status[o], 2); return v; };
  auto i16 = [&](int o) { int16_t v; memcpy(&v, &_status[o], 2); return v; };
  auto u32 = [&](int o) { uint32_t v; memcpy(&v, &_status[o], 4); return v; };
  char v[12][24];
  snprintf(v[0], 24, "%u.%02u V", u16(0) / 1000, u16(0) % 1000 / 10);
  fmt_dur(u32(20), v[1], 24);
  snprintf(v[2], 24, "%d dBm", i16(4));
  snprintf(v[3], 24, "%d dBm", i16(6));
  snprintf(v[4], 24, "%d dB", i16(42) / 4);
  fmt_dur(u32(16), v[5], 24);
  snprintf(v[6], 24, "%lu", (unsigned long)u32(8));
  snprintf(v[7], 24, "%lu", (unsigned long)u32(12));
  snprintf(v[8], 24, "%lu / %lu", (unsigned long)u32(24), (unsigned long)u32(28));
  snprintf(v[9], 24, "%lu / %lu", (unsigned long)u32(32), (unsigned long)u32(36));
  snprintf(v[10], 24, "%u / %u", u16(44), u16(46));
  snprintf(v[11], 24, "%u \xC2\xB7 q %u", u16(40), u16(2));
  const char* k[12] = { "Battery", "Uptime", "Noise floor", "Last RSSI", "Last SNR", "TX airtime",
                        "Packets in", "Packets out", "Sent fl / dir", "Recv fl / dir", "Dups dir / fl", "Errors \xC2\xB7 queue" };
  for (int i = 0; i < 12; i += 2) {
    lv_obj_t* r = row(body, 46, 6);
    for (int j = i; j < i + 2; j++) {
      lv_obj_t* c = col(r, 1, 46, 1);
      lv_obj_set_flex_grow(c, 1);
      lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), 0);
      lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
      lv_obj_set_style_radius(c, DPS(10), 0);
      lv_obj_set_style_pad_hor(c, DPS(8), 0);
      lv_obj_set_style_pad_ver(c, DPS(6), 0);
      lv_obj_t* kl = label(c, k[j], &F10, C_TXT2);
      lv_obj_set_style_text_font(kl, &inter_10, 0);
      label(c, v[j], &F12B, C_TXT);
    }
  }
  char upd[40]; unsigned long ago = (millis() - _status_at) / 1000;
  snprintf(upd, sizeof(upd), _status_pending ? "Refreshing\xE2\x80\xA6" : "Updated %lus ago", ago);
  lv_obj_t* ul = label(body, upd, &F10, C_TXT3);
  lv_obj_set_style_text_font(ul, &inter_10, 0);
  tab_bar(root, CydScreen::Contacts, totalUnread());
}

static void cli_chip_cb(lv_event_t* e) { g_ui->sendCli((const char*)lv_event_get_user_data(e)); }

void UITask::buildConsole() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Console \xC2\xB7 %s", rptMode() ? _node_prefs->node_name : ci ? ci->name : "");
  sub_header(root, t, rptMode() ? CydScreen::Repeater : CydScreen::ContactDetail);

  lv_obj_t* log = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(log, 1);
  lv_obj_set_style_bg_color(log, lv_color_hex(0x080B10), 0);
  lv_obj_set_style_bg_opa(log, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(log, DPS(8), 0);
  lv_obj_add_flag(log, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(log, LV_DIR_VER);
  style_scrollbar(log);
  lv_obj_t* last = nullptr;
  if (!_console || !_console[0]) {
    last = label(log, "Run a command on this node.\nReplies appear here.", &F12, C_TXT3);
  } else {
    // one label per line so commands can be coloured
    const char* p = _console;
    while (*p) {
      const char* nl = strchr(p, '\n');
      size_t n = nl ? (size_t)(nl - p) : strlen(p);
      char line[200]; if (n >= sizeof(line)) n = sizeof(line) - 1;
      memcpy(line, p, n); line[n] = 0;
      bool cmd = line[0] == '>' && line[1] == ' ';
      lv_obj_t* l = label(log, line, &F12, cmd ? C_ACCENT : C_TXT);
      lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
      lv_obj_set_width(l, lv_pct(100));
      if (cmd) lv_obj_set_style_pad_top(l, DPS(4), 0);
      last = l;
      p += n + (nl ? 1 : 0);
    }
    if (_cli_pending) last = label(log, "\xE2\x80\xA6", &F12, C_TXT3);
  }

  // quick commands
  lv_obj_t* chips = row(root, 34, 6);
  lv_obj_set_style_pad_hor(chips, DPS(6), 0);
  lv_obj_add_flag(chips, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(chips, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(chips, LV_SCROLLBAR_MODE_OFF);
  static const char* CMDS[] = { "ver", "clock", "neighbors", "get radio", "advert", "clock sync" };
  static const char* RCMDS[] = { "ver", "clock", "neighbors", "get radio", "get tx", "stats-core", "stats-radio", "stats-packets" };
  const char* const* cmds = rptMode() ? RCMDS : CMDS;
  int ncmds = rptMode() ? int(sizeof(RCMDS) / sizeof(*RCMDS)) : int(sizeof(CMDS) / sizeof(*CMDS));
  for (int ci2 = 0; ci2 < ncmds; ci2++) {
    const char* c = cmds[ci2];
    lv_obj_t* b = box(chips, LV_SIZE_CONTENT, 26, C_CARD2, 13);
    lv_obj_set_style_pad_hor(b, DPS(10), 0);
    pressable(b, C_KEY);
    lv_obj_add_event_cb(b, cli_chip_cb, LV_EVENT_CLICKED, (void*)c);
    lv_obj_center(label(b, c, &F12, C_TXT));
  }

  lv_obj_t* ib = row(root, 40, 6);
  lv_obj_set_style_bg_color(ib, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(ib, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_hor(ib, DPS(6), 0);
  lv_obj_t* fake = row(ib, 30, 0);
  lv_obj_set_flex_grow(fake, 1);
  lv_obj_set_style_bg_color(fake, lv_color_hex(C_BG), 0);
  lv_obj_set_style_bg_opa(fake, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(fake, DPS(15), 0);
  lv_obj_set_style_border_width(fake, DPS(1), 0);
  lv_obj_set_style_border_color(fake, lv_color_hex(0x2D3640), 0);
  lv_obj_set_style_pad_hor(fake, DPS(12), 0);
  pressable(fake, C_CARD2);
  lv_obj_add_event_cb(fake, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)CydScreen::CliInput);
  label(fake, "Type a command\xE2\x80\xA6", &F12, C_TXT3);

  if (last) { lv_obj_update_layout(log); lv_obj_scroll_to_view(last, LV_ANIM_OFF); }
}

static void pe_add_cb(lv_event_t* e) { g_ui->pathEditAdd((int)(intptr_t)lv_event_get_user_data(e)); }
static void pe_rm_cb(lv_event_t* e) { g_ui->pathEditRemove((int)(intptr_t)lv_event_get_user_data(e)); }

static lv_obj_t* chip(lv_obj_t* p, const char* text, uint32_t bg, uint32_t fg) {
  lv_obj_t* c = box(p, LV_SIZE_CONTENT, 24, bg, 12);
  lv_obj_set_style_pad_hor(c, DPS(9), 0);
  lv_obj_t* l = label(c, text, &F12, fg);
  lv_obj_center(l);
  return c;
}

void UITask::buildPathEdit() {
  ContactInfo* cp = _pe_trace ? nullptr : the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!cp && !_pe_trace) { show(CydScreen::Contacts); return; }
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Route to %s", cp ? cp->name : "");
  sub_header(root, _pe_trace ? "Trace route" : t, _pe_trace ? CydScreen::Settings : CydScreen::ContactDetail);

  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);

  // current route as chips (tap a hop to remove it)
  lv_obj_t* rc = box(body, lv_pct(100), LV_SIZE_CONTENT, C_CARD, 10);
  lv_obj_set_flex_flow(rc, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_flex_align(rc, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(rc, DPS(8), 0);
  lv_obj_set_style_pad_row(rc, DPS(6), 0);
  lv_obj_set_style_pad_column(rc, DPS(4), 0);
  chip(rc, "You", C_ACC_SOFT, C_ACCENT);
  for (int i = 0; i < _pe_n; i++) {
    label(rc, I_RIGHT, &icons_14, C_TXT3);
    char nm[28];
    ContactInfo* r = the_mesh.lookupContactByPubKey(_pe_path[i], _pe_hsz);
    if (r && r->name[0]) snprintf(nm, sizeof(nm), "%s " I_CLOSE, r->name);
    else snprintf(nm, sizeof(nm), "%02X " I_CLOSE, _pe_path[i][0]);
    lv_obj_t* c = chip(rc, nm, C_KEY, C_TXT);
    pressable(c, 0x5A1F1F);
    lv_obj_add_event_cb(c, pe_rm_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
  }
  label(rc, I_RIGHT, &icons_14, C_TXT3);
  if (_pe_trace) {   // tap: and back / finish (at the last hop)
    lv_obj_t* end = chip(rc, _trace_back ? "and back " I_SYNC : "finish " I_SYNC, C_ACC_SOFT, C_ACCENT);
    pressable(end, C_CARD2);
    lv_obj_add_event_cb(end, [](lv_event_t* e) { g_ui->traceToggleBack(); }, LV_EVENT_CLICKED, nullptr);
  } else chip(rc, cp->name, C_CARD2, C_TXT);

  if (_pe_trace && _trace_result[0]) {
    lv_obj_t* res = label(body, _trace_result, &F12, _trace_tag ? C_TXT2 : C_ACCENT);
    lv_label_set_long_mode(res, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(res, lv_pct(100));
  }
  lv_obj_t* hint = label(body, _pe_trace ? (!_pe_n ? "Add repeaters in order, or type IDs:"
                                       : _trace_back ? "Tap a hop to remove it. The trace turns around at the last one; tap \"and back\" to finish there."
                                                     : "Tap a hop to remove it. The trace finishes at the last one: you get it only if you hear that hop (or see it on MQTT).")
                         : _pe_n ? "Tap a hop to remove it. Add repeaters, or type IDs:" : "No hops = direct. Add repeaters, or type IDs:", &F10, C_TXT2);
  lv_obj_set_style_text_font(hint, &inter_10, 0);
  lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(hint, lv_pct(100));

  // repeater picker, most recently heard first
  lv_obj_t* list = col(body, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  style_scrollbar(list);
  const int CAP = 16;
  int idx[CAP]; uint64_t mod[CAP]; int n = 0;   // sort key: favourite, then last heard
  for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots(); i++) {
    ContactInfo r;
    if (!the_mesh.getContactByIdx(i, r) || !r.name[0]) continue;
    if (r.type != ADV_TYPE_REPEATER && r.type != ADV_TYPE_ROOM) continue;
    if (!_pe_trace && memcmp(r.id.pub_key, _detail_pub, 32) == 0) continue;
    uint64_t key = ((uint64_t)(r.flags & 0x01) << 32) | r.lastmod;
    if (n < CAP) { idx[n] = i; mod[n] = key; n++; }
    else { int w = 0; for (int k = 1; k < CAP; k++) if (mod[k] < mod[w]) w = k; if (key > mod[w]) { idx[w] = i; mod[w] = key; } }
  }
  for (int i = 1; i < n; i++) { int vi = idx[i]; uint64_t vm = mod[i]; int j = i - 1; while (j >= 0 && mod[j] < vm) { idx[j+1] = idx[j]; mod[j+1] = mod[j]; j--; } idx[j+1] = vi; mod[j+1] = vm; }
  if (!n) label(list, "No repeaters known yet", &F12, C_TXT3);
  for (int i = 0; i < n; i++) {
    ContactInfo r; the_mesh.getContactByIdx(idx[i], r);
    lv_obj_t* row_ = row(list, 34, 8);
    lv_obj_set_style_pad_hor(row_, DPS(6), 0);
    lv_obj_set_style_border_side(row_, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(row_, DPS(1), 0);
    lv_obj_set_style_border_color(row_, lv_color_hex(C_DIVIDER), 0);
    pressable(row_, C_CARD);
    lv_obj_add_event_cb(row_, pe_add_cb, LV_EVENT_CLICKED, (void*)(intptr_t)idx[i]);
    avatar(row_, 22, r.name, true, false, r.id.pub_key);
    lv_obj_t* nm = label(row_, r.name, &F12, (r.flags & 0x01) ? C_AMBER_TXT : C_TXT);
    one_line(nm);
    lv_obj_set_flex_grow(nm, 1);
    char ago[12]; fmt_ago(r.lastmod, ago, sizeof(ago));
    lv_obj_t* al = label(row_, ago, &F10, C_TXT3);
    lv_obj_set_style_text_font(al, &inter_10, 0);
    label(row_, I_PLUS, &icons_14, C_ACCENT);
  }

  // save bar
  lv_obj_t* bar = row(root, 46, 8);
  lv_obj_set_style_pad_hor(bar, DPS(8), 0);
  lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  if (_pe_trace) {
    lv_obj_t* b2 = action_btn(bar, I_HASH, "IDs", C_CARD2, C_TXT, nav_cb);
    lv_obj_remove_event_cb(b2, nav_cb);
    lv_obj_add_event_cb(b2, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)CydScreen::PathInput);
    lv_obj_t* b3 = action_btn(bar, I_TOWER, "Send trace", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->traceSend(); });
    lv_obj_set_width(b2, DPS(70)); lv_obj_set_width(b3, DPS(140));
    return;
  }
  lv_obj_t* b1 = action_btn(bar, I_SYNC, "Flood", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->pathEditSave(true); });
  lv_obj_t* b2 = action_btn(bar, I_HASH, "IDs", C_CARD2, C_TXT, nav_cb);
  lv_obj_remove_event_cb(b2, nav_cb);
  lv_obj_add_event_cb(b2, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)CydScreen::PathInput);
  lv_obj_t* b3 = action_btn(bar, I_CHECK, "Save", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->pathEditSave(false); });
  lv_obj_set_width(b1, DPS(70)); lv_obj_set_width(b2, DPS(64)); lv_obj_set_width(b3, DPS(80));
}

void UITask::buildChannelName() {
  input_screen("New channel: name", "", 31, false, 6, CydScreen::Chats, "Start with # (e.g. #test) to join a public hashtag channel. Any other name: a private channel, key next.");
}

void UITask::buildChannelKey() {
  char t[48]; snprintf(t, sizeof(t), "Key for %s", _new_ch_name);
  input_screen(t, "", 60, false, 7, CydScreen::ChannelName,
               "Shared key: 32 hex digits (spaces OK). Leave empty to create a new private channel with a random key.");
}

void UITask::buildChannelInfo() {
  ChannelDetails cd;
  if (_info_chan < 0 || !the_mesh.getChannel(_info_chan, cd) || !cd.name[0]) { show(CydScreen::Chats); return; }
  lv_obj_t* root = screen_root();
  sub_header(root, cd.name, _open_conv >= 0 ? CydScreen::Conversation : CydScreen::Chats);
  lv_obj_t* body = col(root, lv_pct(100), 1, 8);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);

  bool pub = channelIsPublic(cd);
  lv_obj_t* k = label(body, pub ? "Public channel: anyone can join by its name. Key (hex):" : "Channel key (hex). Share it to let others join:", &F10, C_TXT2);
  lv_obj_set_style_text_font(k, &inter_10, 0);
  lv_label_set_long_mode(k, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(k, lv_pct(100));
  lv_obj_t* card = col(body, lv_pct(100), LV_SIZE_CONTENT, 2);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(10), 0);
  lv_obj_set_style_pad_all(card, DPS(10), 0);
  for (int line = 0; line < 2; line++) {
    char hx[40]; int n = 0;
    for (int i = 0; i < 8; i++) {
      n += snprintf(hx + n, sizeof(hx) - n, "%02x", cd.channel.secret[line * 8 + i]);
      if (i == 3) hx[n++] = ' ';
    }
    hx[n] = 0;
    label(card, hx, &F16B, C_TXT);
  }
#ifdef MESHSYD_QR
  if (!pub) {   // big screens: the channel as a QR code (MeshCore app, or the camera app on another MeshSyd)
    lv_obj_t* qr = row(body, LV_SIZE_CONTENT, 0);
    lv_obj_set_flex_align(qr, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    char link[160];
    channel_link(link, sizeof(link), cd.name, cd.channel.secret);
    qr_code(qr, link, LV_MIN(200, SW() - 60));
  }
#endif

  if (!pub) {   // private channel: its key can be sent to a contact
    lv_obj_t* r0 = row(body, 40, 0);
    lv_obj_set_flex_align(r0, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    action_btn(r0, I_SEND, "Share via DM", C_ACCENT, C_ACC_INK, nav_cb);
    lv_obj_remove_event_cb(lv_obj_get_child(r0, 0), nav_cb);
    lv_obj_add_event_cb(lv_obj_get_child(r0, 0), nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)CydScreen::SharePick);
    lv_obj_set_width(lv_obj_get_child(r0, 0), DPS(160));
  }
  {   // mute: messages still arrive and are kept; no unread count, LED, wake or notification
    lv_obj_t* rm = row(body, 40, 0);
    lv_obj_set_flex_align(rm, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    bool muted = convMuted(infoChanConv());
    action_btn(rm, I_BELL, muted ? "Unmute" : "Mute", C_CARD2, muted ? C_ACCENT : C_TXT2,
               [](lv_event_t* e) { g_ui->toggleMute(g_ui->infoChanConv()); });
    lv_obj_set_width(lv_obj_get_child(rm, 0), DPS(160));
  }
  lv_obj_t* r = row(body, 40, 0);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  if (_leave_armed) action_btn(r, I_CLOSE, "Confirm leave", 0x5A1F1F, C_RED, [](lv_event_t* e) { g_ui->leaveChannel(); });
  else action_btn(r, I_CLOSE, "Leave channel", C_CARD2, C_RED, [](lv_event_t* e) { g_ui->leaveChannel(); });
  lv_obj_set_width(lv_obj_get_child(r, 0), DPS(160));
  tab_bar(root, CydScreen::Chats, totalUnread());
}

void UITask::buildContactType() {
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s is a\xE2\x80\xA6", _new_ct_name);
  sub_header(root, t, CydScreen::ContactKey);
  lv_obj_t* body = col(root, lv_pct(100), 1, 10);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_all(body, DPS(14), 0);
  struct T { const char* icon; const char* name; uint8_t type; } ts[] = {
    { I_USER, "Person", ADV_TYPE_CHAT }, { I_TOWER, "Repeater", ADV_TYPE_REPEATER }, { I_CHAT, "Room server", ADV_TYPE_ROOM } };
  for (auto& x : ts) {
    lv_obj_t* b = row(body, 46, 10);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    lv_obj_set_style_pad_hor(b, DPS(14), 0);
    pressable(b, C_CARD2);
    lv_obj_add_event_cb(b, [](lv_event_t* e) { g_ui->contactTypeChosen((uint8_t)(intptr_t)lv_event_get_user_data(e)); },
                        LV_EVENT_CLICKED, (void*)(intptr_t)x.type);
    label(b, x.icon, &icons_18, C_ACCENT);
    label(b, x.name, &F16B, C_TXT);
  }
}

static void share_pick_cb(lv_event_t* e) { g_ui->shareChannelTo((int)(intptr_t)lv_event_get_user_data(e)); }

void UITask::buildSharePick() {
  ChannelDetails cd;
  if (!the_mesh.getChannel(_info_chan, cd)) { show(CydScreen::Chats); return; }
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Share %s with\xE2\x80\xA6", cd.name);
  sub_header(root, t, CydScreen::ChannelInfo);
  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_hor(list, DPS(6), 0);
  lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  style_scrollbar(list);
  int shown = 0;
  for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots() && shown < 30; i++) {
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(i, ci) || !ci.name[0] || ci.type != ADV_TYPE_CHAT) continue;
    shown++;
    lv_obj_t* r = row(list, 38, 8);
    lv_obj_set_style_pad_hor(r, DPS(6), 0);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, DPS(1), 0);
    lv_obj_set_style_border_color(r, lv_color_hex(C_DIVIDER), 0);
    pressable(r, C_CARD);
    lv_obj_add_event_cb(r, share_pick_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    avatar(r, 26, ci.name, false, false, ci.id.pub_key);
    lv_obj_t* nm = label(r, ci.name, &F12B, C_TXT);
    one_line(nm);
    lv_obj_set_flex_grow(nm, 1);
    label(r, I_SEND, &icons_14, C_ACCENT);
  }
  if (!shown) label(list, "No people in contacts yet", &F12, C_TXT3);
  lv_obj_t* h = label(root, "Sent as an encrypted direct message. Never post a key in a channel.", &F10, C_TXT2);
  lv_obj_set_style_text_font(h, &inter_10, 0);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(95));
  lv_obj_set_style_pad_all(h, DPS(6), 0);
}

// A scanned MeshCore link (Android: the camera app opens it with MeshSyd): confirm, then add / join.
static char g_link_name[32], g_link_key[72];
static uint8_t g_link_type;
void UITask::openLink(const char* url) {
  bool contact = !strncmp(url, "meshcore://contact/add", 22), channel = !strncmp(url, "meshcore://channel/add", 22);
  char type[8] = "1";
  if ((!contact && !channel) || !url_param(url, "name", g_link_name, sizeof(g_link_name)) ||
      !url_param(url, contact ? "public_key" : "secret", g_link_key, sizeof(g_link_key))) {
    toast("Not a MeshCore contact or channel link");
    return;
  }
  char note[120];
  if (contact) {
    url_param(url, "type", type, sizeof(type));
    g_link_type = (uint8_t)atoi(type);
    if (g_link_type < 1 || g_link_type > 4) g_link_type = 1;
    static const char* KIND[] = { "", "Person", "Repeater", "Room server", "Sensor" };
    snprintf(note, sizeof(note), "%s \xC2\xB7 %s\nKey %.8s\xE2\x80\xA6", g_link_name, KIND[g_link_type], g_link_key);
    confirm_modal("Add contact?", note, "Add", [](lv_event_t* e) {
      close_modal();
      g_ui->addContactFromLink(g_link_name, g_link_key, g_link_type);
    }, nullptr, false);
  } else {
    snprintf(note, sizeof(note), "%s\nAnyone with this code can read and post in it.", g_link_name);
    confirm_modal("Join channel?", note, "Join", [](lv_event_t* e) {
      close_modal();
      char text[96];
      snprintf(text, sizeof(text), INVITE_PREFIX "%s\" key %s", g_link_name, g_link_key);
      g_ui->joinChannelFromText(text);   // same as accepting an invite
    }, nullptr, false);
  }
}

// Dimmed overlay + card: title, note, one full-width button per choice (the first one accented, or
// accent: e.g. the current value). The choice's index goes to cb as user data. Tapping outside cancels.
static void choice_modal(const char* title, const char* note, const char* const* names, int n, lv_event_cb_t cb,
                         int accent) {
  close_modal();
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(g_modal, [](lv_event_t* e) { if (lv_event_get_target(e) == g_modal) close_modal(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* card = col(g_modal, 210, LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_max_height(card, lv_pct(94), 0);   // many choices on a short screen: the card scrolls
  lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  label(card, title, &F16B, C_TXT);
  lv_obj_t* h = label(card, note, &F10, C_TXT2);
  lv_obj_set_style_text_font(h, &inter_10, 0);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  for (int i = 0; i < n; i++) {
    lv_obj_t* b = row(card, 38, 6);
    bool acc = i == accent;
    lv_obj_set_style_bg_color(b, lv_color_hex(acc ? C_ACCENT : C_CARD2), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    pressable(b, acc ? 0x8AD8FF : C_KEY);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    label(b, names[i], &F12B, acc ? C_ACC_INK : C_TXT);
  }
}

#ifdef MESHSYD_HOST
// A node's picture: choose one (the platform's picker), or remove it.
static uint8_t g_pic_key[4];
static void picture_modal(const uint8_t* key4) {
  memcpy(g_pic_key, key4, 4);
  bool has = meshsyd_has_picture(key4);
  static const char* const names[] = { "Choose a picture", "Remove the picture" };
  choice_modal("Picture", "Shown instead of the initial, in this app only. Nobody else sees it.", names, has ? 2 : 1,
               [](lv_event_t* e) {
    close_modal();
    if ((intptr_t)lv_event_get_user_data(e) == 0) meshsyd_pick_picture(g_pic_key); else meshsyd_remove_picture(g_pic_key);
  });
}
#endif

// Hold Send in a DM: the route for this one message.
static void route_modal() {
  static const char* const names[] = { "Auto (path, else flood)", "Direct (nearby only)", "Flood (whole mesh)" };
  choice_modal("Send via", "Auto uses the known path and floods on the last retry.", names, 3, [](lv_event_t* e) {
    close_modal();
    g_route = (uint8_t)(intptr_t)lv_event_get_user_data(e);
    submit_text();
  });
}

// Hold Send advert.
static void advert_modal() {
  static const char* const names[] = { "Zero hop (nearby)", "Flood (whole mesh)" };
  choice_modal("Send advert", "Zero hop reaches nodes in radio range; flood goes through every repeater.", names, 2,
               [](lv_event_t* e) { close_modal(); g_ui->sendAdvert((bool)(intptr_t)lv_event_get_user_data(e)); });
}

static void share_me_modal() {
  close_modal();
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(g_modal, [](lv_event_t* e) { if (lv_event_get_target(e) == g_modal) close_modal(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* card = col(g_modal, 210, LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  label(card, "Share my contact", &F16B, C_TXT);
#ifdef MESHSYD_QR
  {   // big screens: a QR code to scan with the MeshCore app (or another MeshSyd: camera app)
    lv_obj_set_width(card, DPS(LV_MIN(260, SW() - 20)));
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    char link[200];
    contact_link(link, sizeof(link), g_ui->nodeName(), the_mesh.selfPubKey(), ADV_TYPE_CHAT);
    qr_code(card, link, LV_MIN(200, LV_MIN(SW() - 60, SH() - 200)));
    lv_obj_t* qh = label(card, "Scan with the MeshCore app, or:", &F10, C_TXT2);
    lv_obj_set_style_text_font(qh, &inter_10, 0);
  }
#endif
  lv_obj_t* h = label(card, "Sends your advert so others can add you.", &F10, C_TXT2);
  lv_obj_set_style_text_font(h, &inter_10, 0);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  const char* names[] = { "Nearby (zero hop)", "Whole mesh (flood)" };
  for (int i = 0; i < 2; i++) {
    lv_obj_t* b = row(card, 38, 6);
    lv_obj_set_style_bg_color(b, lv_color_hex(i ? C_CARD2 : C_ACCENT), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    pressable(b, i ? C_KEY : 0x8AD8FF);
    lv_obj_add_event_cb(b, [](lv_event_t* e) { g_ui->shareMe((bool)(intptr_t)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    label(b, names[i], &F12B, i ? C_TXT : C_ACC_INK);
  }
}
void close_modal_ext() { close_modal(); }

// ---- delete messages (local only) ----
// Dimmed overlay + card with a title, a note, and [Cancel] [<red action>]. Tapping outside cancels.
static lv_obj_t* confirm_modal(const char* title, const char* note, const char* action, lv_event_cb_t cb, void* ud, bool danger) {
  close_modal();
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(g_modal, [](lv_event_t* e) { if (lv_event_get_target(e) == g_modal) close_modal(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* card = col(g_modal, 210, LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  label(card, title, &F16B, C_TXT);
  lv_obj_t* h = label(card, note, &F10, C_TXT2);
  lv_obj_set_style_text_font(h, &inter_10, 0);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  lv_obj_t* r = row(card, 36, 8);
  lv_obj_set_width(r, lv_pct(100));
  for (int i = 0; i < 2; i++) {
    lv_obj_t* b = row(r, 36, 0);
    lv_obj_set_flex_grow(b, 1);
    uint32_t bg = !i ? C_CARD2 : danger ? 0x5A1F1F : C_ACCENT;
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    pressable(b, !i ? C_KEY : danger ? 0x7A2A2A : 0x8AD8FF);
    if (i) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    else lv_obj_add_event_cb(b, [](lv_event_t* e) { close_modal(); }, LV_EVENT_CLICKED, nullptr);
    label(b, i ? action : "Cancel", &F12B, !i ? C_TXT : danger ? C_RED : C_ACC_INK);
  }
  return card;
}

static uint32_t g_del_ts = 0;   // timestamp of the message the modal is about (guards against slot reuse)

// Hold a message: Details (its route, attempts, repeats heard) or Delete (this device only, no question).
static int g_menu_slot = -1;
static void msg_menu(int slot) {
  const CydMsg* m = g_ui->msgAt(slot);
  if (!m) return;
  g_menu_slot = slot; g_del_ts = m->ts;
  char note[64];
  snprintf(note, sizeof(note), "\"%.36s%s\"", m->text, strlen(m->text) > 36 ? "\xE2\x80\xA6" : "");
  // channel messages from others: Reply first
  // actions: 0 Reply, 1 Copy text (host), 2 Details, 3 Delete; g_menu_acts maps the buttons shown to them
  static const char* const all[] = { "Reply", "Copy text", "Details", "Delete" };
  static const char* names[4];
  static int acts[4];
  int n = 0;
  if (g_ui->canReply(slot)) acts[n++] = 0;
#ifdef MESHSYD_HOST
  acts[n++] = 1;
#endif
  acts[n++] = 2; acts[n++] = 3;
  for (int i = 0; i < n; i++) names[i] = all[acts[i]];
  choice_modal("Message", note, names, n, [](lv_event_t* e) {
    close_modal();
    int k = acts[(int)(intptr_t)lv_event_get_user_data(e)];
    int slot = g_ui->findMsg(g_menu_slot, g_del_ts);   // a new message may have moved it (or pushed it out)
    if (slot < 0) { g_ui->toast("Message already gone"); return; }
    g_menu_slot = slot;
    if (k == 0) { g_ui->replyTo(g_menu_slot); return; }
#ifdef MESHSYD_HOST
    if (k == 1) { meshsyd_copy(g_ui->msgAt(g_menu_slot)->text); g_ui->toast("Copied"); return; }
#endif
    if (k == 2) { g_ui->showMsgInfo(g_menu_slot); return; }
    if (!g_ui->deleteMsg(g_menu_slot, g_del_ts)) g_ui->toast("Message already gone");
    g_ui->show(CydScreen::Conversation);
  });
}

static void clear_chat_modal() {
  int k = g_ui->openConvIdx();
  if (k < 0) return;
  int n = g_ui->convMsgCount(k);
  char note[96];
  snprintf(note, sizeof(note), "Deletes %d message%s %s %s from this device. Tip: hold a message to delete just that one.",
           n, n == 1 ? "" : "s", g_ui->conv(k).is_channel ? "on" : "with", g_ui->conv(k).name);
  confirm_modal("Clear chat?", note, "Clear", [](lv_event_t* e) {
    close_modal();
    g_ui->clearConversation(g_ui->openConvIdx());
    g_ui->toast("Chat cleared");
    g_ui->show(CydScreen::Conversation);
  }, nullptr);
}

// ---- settings ----

static lv_obj_t* settings_row(lv_obj_t* group, const char* icon, uint32_t icon_bg, const char* text, const char* value,
                              bool last, lv_event_cb_t cb, bool chevron = true) {
  lv_obj_t* r = row(group, 34, 9);
  lv_obj_set_style_pad_hor(r, DPS(10), 0);
  if (!last) {
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, DPS(1), 0);
    lv_obj_set_style_border_color(r, lv_color_hex(C_BORDER), 0);
  }
  if (cb) { pressable(r, C_CARD2); lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, nullptr); }
  lv_obj_t* ic = box(r, 20, 20, icon_bg, 6);
  lv_obj_center(label(ic, icon, &icons_14, C_BG));
  lv_obj_t* t = label(r, text, &F12, C_TXT);
  lv_obj_set_flex_grow(t, 1);
  lv_obj_t* v = nullptr;
  if (value) {
    v = label(r, value, &F12, C_TXT2);
    lv_obj_set_style_text_font(v, &inter_12, 0);
  }
  lv_obj_t* chev = chevron && cb ? label(r, I_RIGHT, &icons_14, C_TXT3) : nullptr;
  if (v) {   // a long value would squeeze the title into wrapping: cut the value short (one line, "...")
    lv_point_t tz;
    lv_txt_get_size(&tz, text, &F12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_update_layout(r);
    lv_coord_t gap = lv_obj_get_style_pad_column(r, 0);
    lv_coord_t room = lv_obj_get_content_width(r) - lv_obj_get_width(ic) - tz.x - 2 * gap -
                      (chev ? lv_obj_get_width(chev) + gap : 0);
    if (lv_obj_get_width(v) > room && room > 0) {
      one_line(v);
      lv_obj_set_size(v, room, lv_font_get_line_height(&inter_12));
    }
  }
  return r;
}

static lv_obj_t* group_box(lv_obj_t* p) {
  lv_obj_t* g = col(p, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(g, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(g, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(g, DPS(10), 0);
  lv_obj_set_style_clip_corner(g, true, 0);
  return g;
}


// A contact's "Can see my telemetry": what it gets when it asks (MeshCore per-contact telemetry permissions).
static void perms_modal() {
  static const char* const names[] = { "Nothing", "Battery", "Battery, location" };
  int cur = g_ui->contactPermsIdx();
  choice_modal("Can see my telemetry", "When they ask, e.g. to see you're reachable. With nothing, they get no answer.",
               names, 3, [](lv_event_t* e) {
    close_modal();
    g_ui->setContactPerms((int)(intptr_t)lv_event_get_user_data(e));
    g_ui->show(CydScreen::ContactDetail);
  }, cur);
}

static lv_obj_t* g_time_lbl = nullptr;
static lv_obj_t* g_tz_lbl = nullptr;
static uint32_t rpt_now(const CydRpt& t) {   // its clock now (read every 5 s; counted on in between)
  return t.clock_epoch ? t.clock_epoch + uint32_t((millis() - t.at) / 1000) : 0;
}

// "Its clock is 5 min behind" (nothing within 2 min); returns d = its clock - ours, s
static long rpt_clock_off(uint32_t rn, char* out, size_t n) {
  out[0] = 0;
  if (!rn || !clock_valid()) return 0;
  long d = long(rn) - long(now_epoch());
  if (d <= 120 && d >= -120) return d;
  long a = d < 0 ? -d : d;
  if (a < 3600) snprintf(out, n, "Its clock is %ld min %s", a / 60, d < 0 ? "behind" : "ahead");
  else if (a < 172800) snprintf(out, n, "Its clock is %ld h %s", a / 3600, d < 0 ? "behind" : "ahead");
  else snprintf(out, n, "Its clock is %ld days %s", a / 86400, d < 0 ? "behind" : "ahead");
  return d;
}

static lv_obj_t* g_rpt_clk_lbl = nullptr;   // Settings > Clock, repeater mode: its clock

static void time_refresh_label() {
  if (!g_modal) { g_time_lbl = g_tz_lbl = nullptr; return; }   // the clock dialog was closed some other way
  if (g_tz_lbl) {
    char z[12]; int h = g_ui->prefs().tz_hours;
    snprintf(z, sizeof(z), h == 0 ? "UTC" : "UTC%+d", h);
    lv_label_set_text(g_tz_lbl, z);
  }
  if (!g_time_lbl) return;
  char b[24], hm[16]; const char* ap;
  fmt_hm_parts(clock_valid() ? now_epoch() : 0, hm, sizeof(hm), &ap, clock_valid());
  snprintf(b, sizeof(b), "%s%s%s", hm, *ap ? " " : "", ap);
  lv_label_set_text(g_time_lbl, b);
  if (g_rpt_clk_lbl) {
    uint32_t rn = rpt_now(g_ui->rpt());
    fmt_hm_parts(rn, hm, sizeof(hm), &ap, rn != 0);
    snprintf(b, sizeof(b), "%s%s%s", rn ? hm : "--:--", *ap ? " " : "", ap);
    lv_label_set_text(g_rpt_clk_lbl, b);
  }
}

static void time_adjust_cb(lv_event_t* e) {
  int32_t d = (int32_t)(intptr_t)lv_event_get_user_data(e);
  rtc_clock.setCurrentTime(now_epoch() + d);
  the_mesh.clock_trusted = true;
  time_refresh_label();
}

static void tz_step_cb(lv_event_t* e) {   // time zone - / +: whole hours, UTC-12 .. UTC+14
  int h = g_ui->prefs().tz_hours + (int)(intptr_t)lv_event_get_user_data(e);
  if (h < -12 || h > 14) return;
  g_ui->prefs().tz_hours = (int8_t)h;
  g_ui->prefsChanged();
  time_refresh_label();
}

// A labelled row of the clock dialog: "Time zone" ........ [controls]
static lv_obj_t* clock_row(lv_obj_t* card, const char* name) {
  lv_obj_t* r = row(card, 34, 6);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* l = label(r, name, &F12, C_TXT2);
  one_line(l);
  lv_obj_set_flex_grow(l, 1);
  return r;
}
static lv_obj_t* clock_btn(lv_obj_t* r, const char* t, lv_coord_t w, bool on, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = box(r, w, 30, on ? C_ACCENT : C_CARD2, 8);
  pressable(b, on ? 0x8AD8FF : C_KEY);
  lv_obj_center(label(b, t, &F12B, on ? C_ACC_INK : C_TXT));
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  return b;
}

// Settings > Clock: the time (adjust, mesh time), time zone and 12/24 hour.
static void time_modal() {
  close_modal();
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* card = col(g_modal, 230, LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_max_height(card, lv_pct(94), 0);   // short screens: the card scrolls
  lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* hr = row(card, LV_SIZE_CONTENT, 6);
  lv_obj_set_flex_align(hr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  const bool rpt = g_ui->rptMode();
  label(hr, rpt ? "This device" : "Clock", &F16B, C_TXT);
  g_time_lbl = label(hr, "", &inter_17b, C_ACCENT);
  g_tz_lbl = nullptr;
  g_rpt_clk_lbl = nullptr;
  if (rpt) {   // a repeater / room on USB: its clock, set from ours (ours is the computer's or phone's)
    lv_obj_t* rr = row(card, LV_SIZE_CONTENT, 6);
    lv_obj_set_flex_align(rr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    label(rr, g_ui->rptRoom() ? "The room" : "The repeater", &F16B, C_TXT);
    g_rpt_clk_lbl = label(rr, "", &inter_17b, C_TXT);
    time_refresh_label();
    char off[64];
    long d = rpt_clock_off(rpt_now(g_ui->rpt()), off, sizeof(off));
    if (off[0]) {
      lv_obj_t* ol = label(card, off, &F12, C_AMBER_TXT);
      lv_obj_set_width(ol, lv_pct(100));
    }
    bool ahead = d > 120, can = clock_valid() && !ahead;
    lv_obj_t* sb = row(card, 36, 6);
    lv_obj_set_style_bg_color(sb, lv_color_hex(can ? C_ACCENT : C_CARD2), 0);
    lv_obj_set_style_bg_opa(sb, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(sb, DPS(10), 0);
    lv_obj_set_flex_align(sb, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    label(sb, "Set its clock to this time", &F12B, can ? C_ACC_INK : C_TXT3);
    if (can) {
      pressable(sb, 0x8AD8FF);
      lv_obj_add_event_cb(sb, [](lv_event_t* e) { g_ui->rptAction(2); g_ui->rptRefresh(); time_modal(); }, LV_EVENT_CLICKED, nullptr);
    }
    if (ahead) {
      lv_obj_t* al = label(card, "MeshCore can't move a clock back. A reboot resets it (unless the board keeps time); then set it.", &F10, C_TXT2);
      lv_obj_set_style_text_font(al, &inter_10, 0);
      lv_label_set_long_mode(al, LV_LABEL_LONG_WRAP);
      lv_obj_set_width(al, lv_pct(100));
    }
  }
  time_refresh_label();
  lv_obj_t* r = rpt ? nullptr : row(card, 36, 6);
  if (r) {
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  const char* lbl[] = { "\xE2\x88\x92" "10m", "\xE2\x88\x92" "1m", "+1m", "+10m" };
  const int32_t d[] = { -600, -60, 60, 600 };
  for (int i = 0; i < 4; i++) {
    lv_obj_t* b = box(r, 44, 34, C_CARD2, 8);
    pressable(b, C_KEY);
    lv_obj_center(label(b, lbl[i], &F12B, C_TXT));
    lv_obj_add_event_cb(b, time_adjust_cb, LV_EVENT_CLICKED, (void*)(intptr_t)d[i]);
  }
  }
  int32_t off = 0; int n = 0;
  bool have = !rpt && mesh_time_offset(&off, &n);
  lv_obj_t* mb = rpt ? nullptr : row(card, 36, 6);
  if (mb) {
  lv_obj_set_style_bg_color(mb, lv_color_hex(C_CARD2), 0);
  lv_obj_set_style_bg_opa(mb, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(mb, DPS(10), 0);
  lv_obj_set_flex_align(mb, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  char mt[48];
  if (have) snprintf(mt, sizeof(mt), "Use mesh time (%+ld s, %d nodes)", (long)off, n);
  else snprintf(mt, sizeof(mt), "No recent nodes for mesh time");
  label(mb, mt, &F12, have ? C_TXT : C_TXT3);
  if (have) {
    pressable(mb, C_KEY);
    lv_obj_add_event_cb(mb, [](lv_event_t* e) {
      int32_t o = 0; int k = 0;
      if (mesh_time_offset(&o, &k)) { rtc_clock.setCurrentTime(now_epoch() + o); the_mesh.clock_trusted = true; }
      time_refresh_label();
      g_ui->toast("Clock set to mesh time");
    }, LV_EVENT_CLICKED, nullptr);
  }
  }
  lv_obj_t* zr = clock_row(card, "Time zone");
  clock_btn(zr, "\xE2\x88\x92", 34, false, tz_step_cb, (void*)(intptr_t)-1);
  g_tz_lbl = label(zr, "", &F12B, C_TXT);
  lv_obj_set_width(g_tz_lbl, DPS(52));
  lv_obj_set_style_text_align(g_tz_lbl, LV_TEXT_ALIGN_CENTER, 0);
  clock_btn(zr, "+", 34, false, tz_step_cb, (void*)(intptr_t)1);
  time_refresh_label();
  lv_obj_t* fr = clock_row(card, "Format");
  for (int i = 0; i < 2; i++)
    clock_btn(fr, i ? "24 h" : "12 h", 52, g_ui->prefs().clock_12h == (i ? 0 : 1), [](lv_event_t* e) {
      g_ui->prefs().clock_12h = (int)(intptr_t)lv_event_get_user_data(e) == 0;
      g_ui->prefsChanged();
      time_modal();   // (the buttons show the new choice)
    }, (void*)(intptr_t)i);
  lv_obj_t* hint = rpt ? nullptr : label(card, "After a reboot the phone app or mesh can correct the clock either way. Once confirmed, the app only moves it forward.", &F10, C_TXT2);
  if (hint) {
  lv_obj_set_style_text_font(hint, &inter_10, 0);
  lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(hint, lv_pct(100));
  }
  lv_obj_t* ok = row(card, 36, 0);
  lv_obj_set_style_bg_color(ok, lv_color_hex(C_ACCENT), 0);
  lv_obj_set_style_bg_opa(ok, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(ok, DPS(10), 0);
  lv_obj_set_flex_align(ok, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  pressable(ok, 0x8AD8FF);
  label(ok, "Done", &F12B, C_ACC_INK);
  lv_obj_add_event_cb(ok, [](lv_event_t* e) { g_time_lbl = g_tz_lbl = g_rpt_clk_lbl = nullptr; close_modal(); g_ui->show(CydScreen::Settings); }, LV_EVENT_CLICKED, nullptr);
}

// =====================================================================
// repeater mode (host): the link is a repeater's USB console. Home looks like a companion's Home (its clock,
// radio, cards, advert button), the Repeater tab like a repeater contact's screen (facts, two buttons a row).
// =====================================================================
static void rpt_tile_row(lv_obj_t* body, const char* k1, const char* v1, const char* k2, const char* v2) {
  lv_obj_t* r = row(body, 46, 6);
  const char* k[2] = { k1, k2 }; const char* v[2] = { v1, v2 };
  for (int j = 0; j < 2; j++) {
    lv_obj_t* c = col(r, 1, 46, 1);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, DPS(10), 0);
    lv_obj_set_style_pad_hor(c, DPS(8), 0);
    lv_obj_set_style_pad_ver(c, DPS(6), 0);
    lv_obj_t* kl = label(c, k[j], &F10, C_TXT2);
    lv_obj_set_style_text_font(kl, &inter_10, 0);
    one_line(label(c, v[j], &F12B, C_TXT));
  }
}

static void rpt_disconnect_btn(lv_obj_t* sb) {
  if (!g_disconnect_cb) return;
  lv_obj_t* db = box(sb, 66, 18, C_CARD2, 9);
  pressable(db, C_KEY);
  lv_obj_t* dl = label(db, "Disconnect", &F10, C_TXT2);
  lv_obj_set_style_text_font(dl, &inter_10, 0);
  lv_obj_center(dl);
  lv_obj_add_event_cb(db, [](lv_event_t* e) {
    confirm_modal("Disconnect?", "Close the link to this repeater and go back to the connection screen.",
                  "Disconnect", [](lv_event_t* e) { close_modal(); if (g_disconnect_cb) g_disconnect_cb(); }, nullptr);
  }, LV_EVENT_CLICKED, nullptr);
}

static std::string rpt_role_name(std::string role) {   // "room_server" -> "Room server"
  for (auto& ch : role) if (ch == '_') ch = ' ';
  if (!role.empty()) role[0] = toupper((unsigned char)role[0]);
  return role.empty() ? "Repeater" : role;
}

void UITask::rptAskReboot() {
  confirm_modal("Saved. Reboot to apply?", "It keeps its current radio until it restarts. USB drops for a moment and the app "
                "goes back to the connection screen.", "Reboot", [](lv_event_t* e) { close_modal(); g_ui->rptAction(3); },
                nullptr, false);
}

void UITask::buildRptHome() {
  lv_obj_t* root = screen_root();
  lv_obj_t* sb = row(root, 20, 5);
  lv_obj_set_style_pad_hor(sb, DPS(8), 0);
  lv_obj_t* nml = label(sb, _node_prefs->node_name, &F12B, C_TXT);
  one_line(nml);
  lv_obj_set_flex_grow(nml, 1);
  rpt_disconnect_btn(sb);

  lv_obj_t* body = col(root, lv_pct(100), 1, 7);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_set_style_pad_top(body, DPS(4), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_OFF);
#ifdef MESHSYD_HOST
  const CydRpt& t = _rpt;
  // its clock, as the companion's Home shows the node's (our time zone and 12/24 h)
  lv_obj_t* clk = col(body, lv_pct(100), LV_SIZE_CONTENT, 2);
  lv_obj_set_flex_align(clk, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  uint32_t rn = rpt_now(t);
  char hm[12]; const char* ap;
  fmt_hm_parts(rn, hm, sizeof(hm), &ap);
  if (!rn) snprintf(hm, sizeof(hm), "--:--");
  if (*ap) {
    lv_obj_t* cr = row(clk, LV_SIZE_CONTENT, 4);
    lv_obj_set_width(cr, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(cr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    label(cr, hm, &inter_46b, C_TXT);
    lv_obj_t* al = label(cr, ap, &F16B, C_TXT2);
    lv_obj_set_style_pad_bottom(al, DPS(8), 0);
  } else label(clk, hm, &inter_46b, rn ? C_TXT : C_TXT3);
  char date[48] = "Reading its clock\xE2\x80\xA6";
  if (rn) {
    static const char* WD[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char* MO[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
    struct tm tm; local_tm(rn, &tm);
    snprintf(date, sizeof(date), "%s, %d %s %d", WD[tm.tm_wday], tm.tm_mday, MO[tm.tm_mon], tm.tm_year + 1900);
  }
  label(clk, date, &F12, C_TXT2);
  {   // its clock against ours
    char off[64];
    rpt_clock_off(rn, off, sizeof(off));
    if (off[0]) {
      lv_obj_t* uc = label(clk, off, &F10, C_AMBER_TXT);
      lv_obj_set_style_text_font(uc, &inter_10, 0);
    }
  }
  if (t.radio[0]) {
    char rp[72]; snprintf(rp, sizeof(rp), I_SIGNAL " %s%s%s", t.radio, t.tx[0] ? " \xC2\xB7 " : "", t.tx);
    if (t.tx[0]) strncat(rp, "dBm", sizeof(rp) - strlen(rp) - 1);
    lv_obj_t* rl = label(clk, rp, &F10, C_TXT2);
    lv_obj_set_style_text_font(rl, &F10, 0);
    lv_obj_set_style_pad_top(rl, DPS(2), 0);
  }
  {
    std::string role = rpt_role_name(the_mesh.rptRole());
    std::string ver = the_mesh.rptVer();
    size_t sp = ver.find(' '); if (sp != std::string::npos) ver.resize(sp);   // "v1.19.0 (Build: ...)" -> "v1.19.0"
    char wl[80]; snprintf(wl, sizeof(wl), "%s%s%s \xC2\xB7 %s \xC2\xB7 USB", role.empty() ? "Repeater" : role.c_str(),
                          t.board[0] ? " \xC2\xB7 " : "", t.board, ver.c_str());
    lv_obj_t* l = label(clk, wl, &F10, C_TXT3);
    lv_obj_set_style_text_font(l, &inter_10, 0);
  }

  // cards: neighbours, last RX, noise floor, its battery
  const lv_coord_t card_h = 52;
  lv_obj_t* stats = row(body, card_h, 6);
  struct S { const char* k; char v[12]; uint32_t col; } st[4] = {
    { "Neighbors", "", C_TXT }, { "Last RX dBm", "", C_TXT }, { "Noise dBm", "", C_TXT }, { "Battery", "", C_TXT } };
  if (SW() < 380) { st[0].k = "Heard"; st[1].k = "RX dBm"; st[2].k = "Noise"; }
  bool nbs = _nb_at && memcmp(_nb_pub, the_mesh.selfPubKey(), 6) == 0;
  if (nbs) snprintf(st[0].v, sizeof(st[0].v), "%d", _nb_n); else snprintf(st[0].v, sizeof(st[0].v), "--");
  if (t.have && t.rssi) snprintf(st[1].v, sizeof(st[1].v), "%d", t.rssi); else snprintf(st[1].v, sizeof(st[1].v), "--");
  if (t.have) { snprintf(st[2].v, sizeof(st[2].v), "%d", t.noise); st[2].col = noise_color(t.noise, _node_prefs->bw); }
  else snprintf(st[2].v, sizeof(st[2].v), "--");
  if (t.have && t.batt_mv) {
    int pct = batt_percent(t.batt_mv);
    snprintf(st[3].v, sizeof(st[3].v), "%d%%", pct);
    st[3].col = pct > 40 ? C_GREEN : pct > 20 ? C_AMBER_TXT : C_RED;
  } else { snprintf(st[3].v, sizeof(st[3].v), "--"); st[3].col = C_TXT3; }
  for (int i = 0; i < 4; i++) {
    lv_obj_t* c = col(stats, 1, card_h, 1);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, DPS(10), 0);
    lv_obj_set_style_pad_hor(c, DPS(8), 0);
    lv_obj_set_style_pad_ver(c, DPS(7), 0);
    if (i == 0) {   // tap: the list
      pressable(c, C_CARD2);
      lv_obj_add_event_cb(c, [](lv_event_t* e) { g_ui->requestNeighbors(); g_ui->show(CydScreen::Neighbors); }, LV_EVENT_CLICKED, nullptr);
    }
    lv_obj_t* kl = label(c, st[i].k, &F10, C_TXT2);
    lv_obj_set_style_text_font(kl, &inter_10, 0);
    label(c, st[i].v, &inter_17b, st[i].col);
  }
#endif
  spacer(body);

  // advert button: tap = nearby (zero hop), hold = zero hop / flood (as on a companion's Home)
  lv_obj_t* adv = row(body, 38, 7);
  lv_obj_set_style_bg_color(adv, lv_color_hex(C_ACCENT), 0);
  lv_obj_set_style_bg_opa(adv, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(adv, DPS(10), 0);
  lv_obj_set_flex_align(adv, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  pressable(adv, 0x8AD8FF);
  lv_obj_add_event_cb(adv, [](lv_event_t* e) { g_ui->sendAdvert(false); }, LV_EVENT_SHORT_CLICKED, nullptr);
  lv_obj_add_event_cb(adv, [](lv_event_t* e) { advert_modal(); }, LV_EVENT_LONG_PRESSED, nullptr);
  hold_mark(adv);
  label(adv, I_TOWER, &icons_14, C_ACC_INK);
  label(adv, "Send advert", &F12B, C_ACC_INK);

  tab_bar(root, CydScreen::Home, totalUnread());
}

// Status (repeater mode): everything stats-core / -radio / -packets say
void UITask::buildRptStatus() {
  lv_obj_t* root = screen_root();
  lv_obj_t* hd = sub_header(root, "Status", CydScreen::Repeater);
  icon_btn(hd, I_SYNC, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { g_ui->rptRefresh(); }, nullptr);
  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
#ifdef MESHSYD_HOST
  const CydRpt& t = _rpt;
  char v[12][40];
  if (t.batt_mv) snprintf(v[0], 40, "%lu.%02lu V \xC2\xB7 %d%%", (unsigned long)t.batt_mv / 1000, (unsigned long)t.batt_mv % 1000 / 10, batt_percent(t.batt_mv));
  else snprintf(v[0], 40, "\xE2\x80\x94");
  fmt_dur(t.uptime, v[1], 40);
  snprintf(v[2], 40, "%d dBm", t.noise);
  snprintf(v[3], 40, "%d dBm \xC2\xB7 %.1f dB", t.rssi, t.snr);
  fmt_dur(t.tx_air, v[4], 40);
  fmt_dur(t.rx_air, v[5], 40);
  snprintf(v[6], 40, "%lu", (unsigned long)t.recv);
  snprintf(v[7], 40, "%lu", (unsigned long)t.sent);
  snprintf(v[10], 40, "%lu / %lu", (unsigned long)t.flood_rx, (unsigned long)t.flood_tx);
  snprintf(v[11], 40, "%lu / %lu", (unsigned long)t.direct_rx, (unsigned long)t.direct_tx);
  snprintf(v[8], 40, "%lu \xC2\xB7 queue %lu", (unsigned long)t.errors, (unsigned long)t.queue);
  snprintf(v[9], 40, "%lu", (unsigned long)t.recv_err);
  rpt_tile_row(body, "Battery", v[0], "Uptime", v[1]);
  rpt_tile_row(body, "Noise floor", v[2], "Last packet", v[3]);
  rpt_tile_row(body, "TX airtime", v[4], "RX airtime", v[5]);
  rpt_tile_row(body, "Received", v[6], "Sent", v[7]);
  rpt_tile_row(body, "Flood in / out", v[10], "Direct in / out", v[11]);
  rpt_tile_row(body, "Errors", v[8], "Bad packets", v[9]);
  lv_obj_t* ul = label(body, "Updates every 5 s", &F10, C_TXT3);
  lv_obj_set_style_text_font(ul, &inter_10, 0);
#endif
  tab_bar(root, CydScreen::Repeater, totalUnread());
}

// the Repeater tab: like a repeater contact's screen, run on the console instead of over the mesh
void UITask::buildRepeater() {
  lv_obj_t* root = screen_root();
  title_bar(root, rptRoom() ? "Room" : "Repeater");
  lv_obj_t* body = col(root, lv_pct(100), 1, 8);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
#ifdef MESHSYD_HOST
  const CydRpt& t = _rpt;
  const uint8_t* me = the_mesh.selfPubKey();
  lv_obj_t* top = row(body, 52, 10);
  avatar(top, 48, _node_prefs->node_name, true, false, me);
  lv_obj_t* tc = col(top, 1, LV_SIZE_CONTENT, 2);
  lv_obj_set_flex_grow(tc, 1);
  lv_obj_t* nm = label(tc, _node_prefs->node_name, &F16B, C_TXT);
  one_line(nm);
  lv_obj_set_width(nm, lv_pct(100));
  std::string role = rpt_role_name(the_mesh.rptRole());
  char kind[48]; snprintf(kind, sizeof(kind), "%s \xC2\xB7 USB", role.c_str());
  label(tc, kind, &F12, C_TXT2);

  lv_obj_t* card = col(body, lv_pct(100), LV_SIZE_CONTENT, 0);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(10), 0);
  lv_obj_set_style_pad_hor(card, DPS(10), 0);
  char key[20]; snprintf(key, sizeof(key), "%02X%02X%02X%02X", me[0], me[1], me[2], me[3]);
  std::string ver = the_mesh.rptVer();
  size_t sp = ver.find(' '); if (sp != std::string::npos) ver.resize(sp);
  char up[24]; if (t.have) fmt_dur(t.uptime, up, sizeof(up)); else snprintf(up, sizeof(up), "\xE2\x80\x94");
  const char* rk[] = { "Key", "Firmware", "Board", "Uptime" };
  const char* rv[] = { key, ver.c_str(), t.board[0] ? t.board : "\xE2\x80\x94", up };
  for (int i = 0; i < 4; i++) {
    lv_obj_t* r = row(card, 28, 8);
    if (i < 3) {
      lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
      lv_obj_set_style_border_width(r, DPS(1), 0);
      lv_obj_set_style_border_color(r, lv_color_hex(C_BORDER), 0);
    }
    lv_obj_t* k = label(r, rk[i], &F12, C_TXT2);
    lv_obj_set_width(k, DPS(70));
    lv_obj_t* v = label(r, rv[i], &F12, C_TXT);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(v, 1);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
  }
#endif
  auto pair = [&](void) {
    lv_obj_t* r = row(body, 40, 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
  };
  lv_obj_t* a0 = pair();
  action_btn(a0, I_INFO, "Status", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->show(CydScreen::Status); });
  action_btn(a0, I_SLIDERS, "Console", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->show(CydScreen::Console); });
  lv_obj_t* a1 = pair();
  action_btn(a1, I_USERS, "Neighbors", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->requestNeighbors(); g_ui->show(CydScreen::Neighbors); });
  action_btn(a1, I_TOWER, "Advert", C_CARD2, C_TXT, [](lv_event_t* e) { advert_modal(); });
  lv_obj_t* a2 = pair();
  action_btn(a2, I_CLOCK, "Set clock", C_CARD2, C_TXT, [](lv_event_t* e) {
    confirm_modal("Set its clock?", "To this device's time. (MeshCore can't move a clock back: a clock that's ahead stays.)", "Set",
                  [](lv_event_t* e) { close_modal(); g_ui->rptAction(2); }, nullptr, false);
  });
  action_btn(a2, I_SYNC, "Reboot", C_CARD2, C_RED, [](lv_event_t* e) {
    confirm_modal("Reboot the repeater?", "It restarts; USB drops for a moment and the app goes back to the connection screen.", "Reboot",
                  [](lv_event_t* e) { close_modal(); g_ui->rptAction(3); }, nullptr, true);
  });
  lv_obj_t* hint = label(body, "Its settings: Console, e.g. get name, set name, get radio, set tx 22, set advert.interval 120.", &F10, C_TXT3);
  lv_obj_set_style_text_font(hint, &inter_10, 0);
  lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(hint, lv_pct(100));
  tab_bar(root, CydScreen::Repeater, totalUnread());
}

void UITask::buildSettings() {
  close_modal();
  lv_obj_t* root = screen_root();
  title_bar(root, "Settings");
  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(6), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

  const bool rpt = rptMode();   // repeater mode: its radio, path hash size and repeat (the rest: its console)
  if (rpt) {
    lv_obj_t* g0 = group_box(body);   // who it is, who may log in
    settings_row(g0, I_USER, C_ACCENT, "Name", _node_prefs->node_name, false, [](lv_event_t* e) { g_ui->show(CydScreen::EditName); });
    settings_row(g0, I_LOCK, C_AMBER, "Admin password", "Change", false,
                 [](lv_event_t* e) { g_ui->_rpt_pw_kind = 1; g_ui->show(CydScreen::RptPassword); });
    settings_row(g0, I_LOCK, 0xB392F0, "Guest password", _rpt.guest[0] ? _rpt.guest : rptRoom() ? "Open" : "None", true,
                 [](lv_event_t* e) { g_ui->_rpt_pw_kind = 2; g_ui->show(CydScreen::RptPassword); });
    lv_obj_t* g1 = group_box(body);
    char radio[40];
    snprintf(radio, sizeof(radio), "%.3f \xC2\xB7 SF%d", _node_prefs->freq, _node_prefs->sf);
    settings_row(g1, I_SIGNAL, C_GREEN, "Radio", radio, false,
                 [](lv_event_t* e) { g_ui->radioEditStart(); g_ui->show(CydScreen::RadioSettings); });
    char phs[12]; snprintf(phs, sizeof(phs), "%u byte%s", the_mesh.uiPathHashSize(), the_mesh.uiPathHashSize() == 1 ? "" : "s");
    settings_row(g1, I_HASH, C_GREEN, "Path hash size", phs, false,
                 [](lv_event_t* e) { g_ui->cyclePathHashSize(); g_ui->show(CydScreen::Settings); }, false);
    {   // its default scope (a room server too: its adverts, replies and post pushes)
      char rg[34]; snprintf(rg, sizeof(rg), "%s", regionName()[0] ? regionName() : "None");
      settings_row(g1, I_TOWER, C_ACCENT, "Region", rg, false, [](lv_event_t* e) { g_ui->show(CydScreen::RegionName); });
    }
    // MeshCore's room server can't turn repeat on ("repeat now deprecated"): only turn it off
    if (!rptRoom() || repeatOn())
      settings_row(g1, I_SYNC, C_GREEN, "Repeat packets", repeatOn() ? "On" : "Off", false,
                   [](lv_event_t* e) { g_ui->toggleRepeat(); g_ui->show(CydScreen::Settings); }, false);
    // a restart: a new radio takes effect then
    settings_row(g1, I_SYNC, C_RED, "Restart", "", true, [](lv_event_t* e) {
      confirm_modal(g_ui->rptRoom() ? "Restart the room server?" : "Restart the repeater?",
                    "It reboots; USB drops for a moment and the app goes back to the connection screen.", "Restart",
                    [](lv_event_t* e) { close_modal(); g_ui->rptAction(3); }, nullptr, true);
    }, false);
  }
  if (!rpt) {
  lv_obj_t* g1 = group_box(body);
  settings_row(g1, I_USER, C_ACCENT, "Node", _node_prefs->node_name, false,
               [](lv_event_t* e) { g_ui->show(CydScreen::NodeInfo); });
  char radio[40];
  snprintf(radio, sizeof(radio), "%.3f \xC2\xB7 SF%d", _node_prefs->freq, _node_prefs->sf);
  settings_row(g1, I_SIGNAL, C_GREEN, "Radio", radio, false,
               [](lv_event_t* e) { g_ui->radioEditStart(); g_ui->show(CydScreen::RadioSettings); });
  char rg[34]; snprintf(rg, sizeof(rg), "%s", regionName()[0] ? regionName() : "None");
  settings_row(g1, I_TOWER, C_ACCENT, "Region", rg, false, [](lv_event_t* e) { g_ui->show(CydScreen::RegionName); });
  char phs[12]; snprintf(phs, sizeof(phs), "%u byte%s", the_mesh.uiPathHashSize(), the_mesh.uiPathHashSize() == 1 ? "" : "s");
  settings_row(g1, I_HASH, C_GREEN, "Path hash size", phs, false,
               [](lv_event_t* e) { g_ui->cyclePathHashSize(); g_ui->show(CydScreen::Settings); }, false);
  char bt[24];
  if (!isBluetoothEnabled()) snprintf(bt, sizeof(bt), "Off");
  else if (hasConnection()) snprintf(bt, sizeof(bt), "Connected");
  else snprintf(bt, sizeof(bt), "PIN %06lu", (unsigned long)the_mesh.getBLEPin());
#ifndef MESHSYD_HOST   // the node's own Bluetooth; the apps can't change it (and may be using it)
  settings_row(g1, I_BT, C_AMBER, "Bluetooth", bt, false, [](lv_event_t* e) { g_ui->toggleBluetooth(); }, false);
#else
  (void)bt;
#endif
#ifdef MESHSYD_HOST
  {   // the node's GPS, when it has one (custom var "gps"): tap toggles; the position is on Home
    double la, lo, al; uint32_t age;
    int gs = the_mesh.uiGps(&la, &lo, &al, &age);
    char gv[40];
    if (gs == 1) snprintf(gv, sizeof(gv), "Off");
    else if (gs == 2) snprintf(gv, sizeof(gv), "On \xC2\xB7 no fix yet");
    else if (gs == 3) snprintf(gv, sizeof(gv), "On \xC2\xB7 %.4f, %.4f", la, lo);
    if (gs) settings_row(g1, I_SIGNAL, C_ACCENT, "GPS", gv, false,
                         [](lv_event_t* e) { g_ui->toggleGps(); g_ui->show(CydScreen::Settings); }, false);
  }
#endif
  settings_row(g1, I_SYNC, C_GREEN, "Repeat packets", repeatOn() ? "On" : "Off", true,
               [](lv_event_t* e) { g_ui->toggleRepeat(); g_ui->show(CydScreen::Settings); }, false);
  }

#ifndef MESHSYD_HOST   // desktop/Android: the system's brightness
  // brightness
  lv_obj_t* g2 = group_box(body);
  lv_obj_t* br = row(g2, 36, 9);
  lv_obj_set_style_pad_hor(br, DPS(10), 0);
  lv_obj_t* ic = box(br, 20, 20, 0xB392F0, 6);
  lv_obj_center(label(ic, I_SUN, &icons_14, C_BG));
  label(br, "Brightness", &F12, C_TXT);
  lv_obj_t* sl = lv_slider_create(br);
  lv_obj_set_flex_grow(sl, 1);
  lv_obj_set_height(sl, DPS(6));
  lv_slider_set_range(sl, 10, 255);
  lv_slider_set_value(sl, _prefs.brightness, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(sl, lv_color_hex(0x2D3640), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sl, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sl, lv_color_hex(C_TXT), LV_PART_KNOB);
  lv_obj_set_style_pad_all(sl, DPS(6), LV_PART_KNOB);
  lv_obj_set_ext_click_area(sl, DPS(14));
  lv_obj_add_event_cb(sl, [](lv_event_t* e) {
    lv_obj_t* s = lv_event_get_target(e);
    g_ui->prefs().brightness = lv_slider_get_value(s);
    display.gfx()->setBrightness(g_ui->prefs().brightness);
  }, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(sl, [](lv_event_t* e) { g_ui->prefsChanged(); }, LV_EVENT_RELEASED, nullptr);
#endif

  lv_obj_t* g3 = group_box(body);
#ifndef MESHSYD_HOST   // the apps: the system's screen timeout applies
  settings_row(g3, I_LOCK, 0xB392F0, "Screen off", SCREEN_OFF_TXT[_prefs.screen_off_idx], false, [](lv_event_t* e) {
    g_ui->prefs().screen_off_idx = (g_ui->prefs().screen_off_idx + 1) % 5;
    g_ui->prefsChanged();
    g_ui->show(CydScreen::Settings);
  }, false);
#endif
  char clk[32]; fmt_hm(clock_valid() ? now_epoch() : 0, clk, sizeof(clk));   // "15:37 · UTC-6"
  snprintf(clk + strlen(clk), sizeof(clk) - strlen(clk), _prefs.tz_hours == 0 ? " \xC2\xB7 UTC" : " \xC2\xB7 UTC%+d", _prefs.tz_hours);
  if (rptMode()) {   // its clock, and whether it's off
    uint32_t rn = rpt_now(_rpt);
    fmt_hm(rn, clk, sizeof(clk));
    char off[64];
    long d = rpt_clock_off(rn, off, sizeof(off));
    if (off[0]) snprintf(clk, sizeof(clk), "%s", off + strlen("Its clock is "));   // "3 h behind"
  }
  settings_row(g3, I_CLOCK, C_GREEN, rptMode() ? (rptRoom() ? "Room clock" : "Repeater clock") : "Clock", clk, false,
               [](lv_event_t* e) { time_modal(); });
#ifndef MESHSYD_HOST   // the CYD's RGB LED; the apps have none
  settings_row(g3, I_BELL, C_RED, "Message LED", _prefs.msg_led ? "On" : "Off", true, [](lv_event_t* e) {
    g_ui->prefs().msg_led = !g_ui->prefs().msg_led;
    g_ui->prefsChanged();
    g_ui->show(CydScreen::Settings);
  }, false);
#endif
#ifdef MESHSYD_HOST
  {   // typing: auto = the device keyboard once one is seen (always on desktop), else the on-screen one
    static const char* KB_TXT[] = { "Auto", "On-screen", "Device" };
    char kb[32];
    snprintf(kb, sizeof(kb), _prefs.kb_mode ? "%s" : "%s (%s)", KB_TXT[_prefs.kb_mode % 3],
             g_dev_kb ? "device" : "on-screen");
    settings_row(g3, I_SLIDERS, 0x6E7681, "Keyboard", kb, false, [](lv_event_t* e) {
      g_ui->prefs().kb_mode = (g_ui->prefs().kb_mode + 1) % 3;
      g_ui->prefsChanged();
      g_ui->applyKeyboardMode();
      g_ui->show(CydScreen::Settings);
    }, false);
  }
  {   // the whole UI scales (main_sdl.cpp picks the sharpest fonts for it and rebuilds the screen)
    static const int PCT[] = MESHSYD_TEXT_SIZES;
    char ts[12]; snprintf(ts, sizeof(ts), "%d%%", PCT[_prefs.text_size % MESHSYD_TEXT_SIZE_N]);
    settings_row(g3, I_SLIDERS, C_ACCENT, "Text size", ts, true, [](lv_event_t* e) {
      static const int PCT[] = MESHSYD_TEXT_SIZES;
      static char lab[MESHSYD_TEXT_SIZE_N][16];
      static const char* names[MESHSYD_TEXT_SIZE_N];
      for (int i = 0; i < MESHSYD_TEXT_SIZE_N; i++) {
        snprintf(lab[i], sizeof(lab[i]), "%d%%", PCT[i]);
        names[i] = lab[i];
      }
      choice_modal("Text size", "Everything on screen grows or shrinks with it.", names, MESHSYD_TEXT_SIZE_N, [](lv_event_t* e) {
        close_modal();
        g_ui->prefs().text_size = (uint8_t)(intptr_t)lv_event_get_user_data(e);
        g_ui->prefsChanged();
        g_ui->show(CydScreen::Settings);   // the app loop sees the new size and rebuilds at it
      }, g_ui->prefs().text_size);   // the current size highlighted
    });
  }
#endif

  if (!rpt) {
  lv_obj_t* g5 = group_box(body);
  char nev[12]; snprintf(nev, sizeof(nev), "%d", eventCount());
  settings_row(g5, I_TOWER, C_ACCENT, "Activity", nev, false, [](lv_event_t* e) { g_ui->showActivity(); });
  settings_row(g5, I_SIGNAL, C_GREEN, "Trace route", "", true, [](lv_event_t* e) { g_ui->traceOpen(); });

#ifdef MESHSYD_HOST
  {   // MQTT feed: its own screen
    lv_obj_t* gm = group_box(body);
    char st[64]; meshsyd_feed_short(st, sizeof(st));
    settings_row(gm, I_SYNC, C_ACCENT, "MQTT", st, true, [](lv_event_t* e) { g_ui->show(CydScreen::FeedSettings); });
  }
#endif
  }

  lv_obj_t* g4 = group_box(body);
  char about[48];
  if (rpt) snprintf(about, sizeof(about), "MeshSyd " MESHSYD_VERSION);
  else snprintf(about, sizeof(about), "MeshSyd " MESHSYD_VERSION " \xC2\xB7 %u mV", getBattMilliVolts());
  settings_row(g4, I_INFO, C_TXT2, "About", about, true, [](lv_event_t* e) { g_ui->show(CydScreen::About); });

  tab_bar(root, CydScreen::Settings, totalUnread());
}

// =====================================================================
// navigation + loop
// =====================================================================
// BOOT click / Android back: close a dialog, else do what the screen's back (or close) button does, else
// go Home; on Home the screen goes off (not on desktop/Android: the system handles the display there).
bool UITask::canGoBack() const { return g_modal || g_has_back || _screen != CydScreen::Home; }

void UITask::goBack() {
  if (g_modal) { close_modal(); g_time_lbl = g_tz_lbl = g_rpt_clk_lbl = nullptr; return; }
  if (g_has_back) { show(g_back); return; }
  if (_screen != CydScreen::Home) { show(CydScreen::Home); return; }
#ifndef MESHSYD_HOST
  screenOff();
#endif
}

// A rebuild of the same screen (new data) keeps where the user scrolled: the scroll offsets of its scrollable
// areas, matched by their order in the object tree (a rebuild has the same structure). A list that was at its
// end stays there (a conversation keeps following new messages).
struct ScrollMark { uint16_t idx; lv_coord_t y, bottom; };
static void scroll_walk(lv_obj_t* o, uint16_t& idx, ScrollMark* marks, int& n, int max, bool save) {
  uint16_t me = idx++;
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) {
    if (save) {
      lv_coord_t top = lv_obj_get_scroll_top(o), bot = lv_obj_get_scroll_bottom(o);
      if ((top > 0 || bot > 0) && n < max) marks[n++] = { me, lv_obj_get_scroll_y(o), bot };
    } else {
      for (int i = 0; i < n; i++)
        if (marks[i].idx == me) {
          if (marks[i].bottom <= 2 && lv_obj_get_scroll_bottom(o) <= 2) break;   // at the end before and now
          lv_obj_scroll_to_y(o, marks[i].y, LV_ANIM_OFF);
          break;
        }
    }
  }
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) scroll_walk(lv_obj_get_child(o, i), idx, marks, n, max, save);
}

void UITask::show(CydScreen s) {
  ScrollMark marks[6]; int nmarks = 0;
  const bool rebuild = s == _screen;
  if (rebuild) { uint16_t idx = 0; scroll_walk(lv_scr_act(), idx, marks, nmarks, 6, true); }
  if (g_toast && s != _screen) { /* keep toast across screens */ }
  if (s != CydScreen::ContactName) _nbk_naming = false;
  if (s != CydScreen::Compose) _reply_to[0] = 0;
  _screen = s;
  g_has_back = false;
  g_ta = nullptr; g_count = nullptr;
  g_noise_lbl = nullptr; g_rx_lbl = nullptr; g_rx_shown = 1;
  g_spark[0] = g_spark[1] = nullptr; g_feed_lbl = nullptr; g_feed_chip = nullptr; g_feed_sec[0] = g_feed_sec[1] = nullptr; g_gps_lbl = nullptr;
  lv_obj_set_user_data(lv_scr_act(), nullptr);
  switch (s) {
    case CydScreen::Home:         buildHome(); break;
    case CydScreen::Chats:        buildChats(); break;
    case CydScreen::Conversation: if (_open_conv >= 0) _convs[_open_conv].unread = 0; buildConversation(); break;
    case CydScreen::Compose:      buildCompose(); break;
    case CydScreen::Contacts:     buildContacts(); break;
    case CydScreen::Settings:     buildSettings(); break;
    case CydScreen::EditName:     buildEditName(); break;
    case CydScreen::RptPassword:  buildRptPassword(); break;
    case CydScreen::RegionName:   buildRegionName(); break;
    case CydScreen::FeedInput:    buildFeedInput(); break;
    case CydScreen::ContactSearch: buildContactSearch(); break;
    case CydScreen::About:        buildAbout(); break;
    case CydScreen::FeedSettings: buildFeedSettings(); break;
    case CydScreen::Repeater:     buildRepeater(); break;
    case CydScreen::RadioSettings: buildRadioSettings(); break;
    case CydScreen::NodeInfo:     buildNodeInfo(); break;
    case CydScreen::ContactDetail: buildContactDetail(); break;
    case CydScreen::Login:        buildLogin(); break;
    case CydScreen::Status:       buildStatus(); break;
    case CydScreen::Telemetry:    buildTelemetry(); break;
    case CydScreen::Console:      buildConsole(); break;
    case CydScreen::CliInput:     buildCliInput(); break;
    case CydScreen::PathEdit:     buildPathEdit(); break;
    case CydScreen::PathInput:    buildPathInput(); break;
    case CydScreen::ChannelName:  buildChannelName(); break;
    case CydScreen::ChannelKey:   buildChannelKey(); break;
    case CydScreen::ChannelInfo:  buildChannelInfo(); break;
    case CydScreen::ContactName:
      if (namingNeighbor()) input_screen("Neighbor: name", neighborNameDraft(), 31, false, 8, CydScreen::Neighbors,
                                         "Then the repeater is asked for its key. Its own advert renames it later.");
      else input_screen("New contact: name", "", 31, false, 8, CydScreen::Contacts, "How this contact will appear on your device.");
      break;
    case CydScreen::ContactKey:   input_screen("Public key (64 hex)", "", 80, false, 9, CydScreen::ContactName, "From their app: Settings > public key. Spaces are fine."); break;
    case CydScreen::ContactType:  buildContactType(); break;
    case CydScreen::SharePick:    buildSharePick(); break;
    case CydScreen::Activity:     buildActivity(); break;
    case CydScreen::MsgInfo:      buildMsgInfo(); break;
    case CydScreen::Neighbors:    buildNeighbors(); break;
  }
  if (rebuild && nmarks) { lv_obj_update_layout(lv_scr_act()); uint16_t idx = 0; scroll_walk(lv_scr_act(), idx, marks, nmarks, 6, false); }
  _dirty = false;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: screen %d built, heap free %u, largest %u, min %u\n", (int)s, ESP.getFreeHeap(),
                heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), ESP.getMinFreeHeap());
#endif
}

void UITask::buildAbout() {
  lv_obj_t* root = screen_root();
  sub_header(root, "About", CydScreen::Settings);
  lv_obj_t* body = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
  const char* keys[10]; char vals[10][48];
  int n = aboutRows(keys, vals, 10);
  for (int i = 0; i < n; i++) {
    lv_obj_t* c = col(body, lv_pct(100), LV_SIZE_CONTENT, 1);
    lv_obj_set_style_pad_ver(c, DPS(5), 0);
    lv_obj_set_style_border_side(c, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(c, DPS(1), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(C_DIVIDER), 0);
    lv_obj_t* k = label(c, keys[i], &F10, C_TXT2);
    lv_obj_set_style_text_font(k, &inter_10, 0);
    lv_obj_t* v = label(c, vals[i], &F12, C_TXT);
    lv_label_set_long_mode(v, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(v, lv_pct(100));
  }
  tab_bar(root, CydScreen::Settings, totalUnread());
}

static void splash() {
  lv_obj_t* root = screen_root();
  lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(root, DPS(8), 0);
  lv_obj_t* logo = box(root, 64, 64, C_ACC_SOFT, 18);
  lv_obj_center(label(logo, I_TOWER, &icons_18, C_ACCENT));
  label(root, "MeshSyd", &F16B, C_TXT);
  char ver[64]; snprintf(ver, sizeof(ver), "MeshSyd " MESHSYD_VERSION " \xC2\xB7 MeshCore %s", the_mesh.uiFwVersion());
  lv_obj_t* v = label(root, ver, &F10, C_TXT3);
  lv_obj_set_style_text_font(v, &inter_10, 0);
  lv_refr_now(NULL);
}

void UITask::begin(DisplayDriver* disp, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
                   BaseChatMesh* mesh, uint32_t ble_pin, const char* ver, const char* build_date) {
  _interfaceManager = serial;
  coreBegin(disp, sensors, node_prefs);
  // draw buffer: BUF_LINES rows of the widest screen this build can get (any width works, LVGL just
  // draws fewer rows per flush on a wider screen)
  buf1 = (lv_color_t*)heap_caps_malloc(MESHSYD_MAX_W * BUF_LINES * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
  lv_init();
  lv_disp_draw_buf_init(&draw_buf, buf1, nullptr, MESHSYD_MAX_W * BUF_LINES);
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = 240;   // the CYD panel; desktop/Android call resize() with the window size
  disp_drv.ver_res = 320;
  disp_drv.flush_cb = flush_cb;
  disp_drv.draw_buf = &draw_buf;
  lv_disp_drv_register(&disp_drv);
  lv_indev_drv_init(&indev_drv);
  indev_drv.type = LV_INDEV_TYPE_POINTER;
  indev_drv.read_cb = touch_cb;
  indev_drv.scroll_limit = DP(6);   // start scrolling sooner on the resistive panel
  g_indev = lv_indev_drv_register(&indev_drv);

  user_btn.begin();
  applyBrightness();
  splash();
  refreshChannels();
  _last_touch = millis();
  _next_tick = millis() + 1200;   // let the splash breathe
  _screen = CydScreen::Home;
  _dirty = true;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: heap free %u, largest %u, min %u\n", ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), ESP.getMinFreeHeap());
#endif
}

// New screen size (desktop window resized, phone/tablet rotated): relayout the current screen.
// Text being typed survives the rebuild; an open modal is closed (it was laid out for the old size).
void UITask::resize(int w, int h, bool force) {
  if (!force && w == disp_drv.hor_res && h == disp_drv.ver_res) return;
  if (force) makeFonts();   // a new density: F12 etc. copy the newly picked fonts
  disp_drv.hor_res = w;
  disp_drv.ver_res = h;
  lv_disp_drv_update(lv_disp_get_default(), &disp_drv);
  close_modal();
  rebuildKeepText();
}

// Rebuild the current screen; a text field being typed in keeps its text.
void UITask::rebuildKeepText() {
  char* typed = g_ta ? strdup(lv_textarea_get_text(g_ta)) : nullptr;
  show(_screen);
  if (typed) {
    if (g_ta) { lv_textarea_set_text(g_ta, typed); update_count(); }
    free(typed);
  }
}

// ---- device keyboard (desktop/Android; see UITask.h) ----
void UITask::applyKeyboardMode() {
#ifdef __ANDROID__
  bool dev = _prefs.kb_mode != 1;   // auto = the system keyboard (swipe, languages, suggestions)
#else
  bool dev = _prefs.kb_mode == 2 || (_prefs.kb_mode == 0 && g_hw_kb);
#endif
  if (dev == g_dev_kb) return;
  g_dev_kb = dev;
  if (g_ta && !g_modal) rebuildKeepText();   // add/remove the on-screen keyboard
}
bool UITask::textInputActive() const { return g_ta != nullptr; }
int UITask::textInputKind() const { return _screen == CydScreen::Compose ? 1 : 0; }
bool UITask::deviceKeyboard() const { return g_dev_kb; }
void UITask::setHardwareKeyboard(bool present) { g_hw_kb = present; applyKeyboardMode(); }
void UITask::setDisconnectHandler(void (*cb)()) { g_disconnect_cb = cb; if (_screen == CydScreen::Home) _dirty = true; }
bool UITask::takeKeyboardRequest() { bool r = g_kb_request; g_kb_request = false; return r; }
void UITask::textInput(const char* utf8) {
  if (!g_ta || g_modal) return;
  onTouchActivity();
  lv_textarea_add_text(g_ta, utf8);   // max length, one-line and accepted chars apply
  update_count();
}
const char* UITask::textValue() const { return g_ta && !g_modal ? lv_textarea_get_text(g_ta) : nullptr; }
void UITask::textClear() {
  if (!g_ta || g_modal) return;
  onTouchActivity();
  lv_textarea_set_text(g_ta, "");
  update_count();
}
void UITask::textKey(int key) {
  if (!g_ta || g_modal) return;
  onTouchActivity();
  switch (key) {
    case TK_BACKSPACE: lv_textarea_del_char(g_ta); break;
    case TK_DELETE:    lv_textarea_del_char_forward(g_ta); break;
    case TK_LEFT:      lv_textarea_cursor_left(g_ta); break;
    case TK_RIGHT:     lv_textarea_cursor_right(g_ta); break;
    case TK_HOME:      lv_textarea_set_cursor_pos(g_ta, 0); break;
    case TK_END:       lv_textarea_set_cursor_pos(g_ta, LV_TEXTAREA_CURSOR_LAST); break;
    case TK_ENTER:     submit_text(); return;
  }
  update_count();
}

// Screens with typed input or an open modal: a rebuild would throw away what's being edited.
bool UITask::isTypingScreen() const {
  return _screen == CydScreen::Compose || _screen == CydScreen::EditName || _screen == CydScreen::Login ||
         _screen == CydScreen::RegionName || _screen == CydScreen::ContactSearch || _screen == CydScreen::FeedInput ||
         _screen == CydScreen::RadioSettings || _screen == CydScreen::RptPassword ||
         _screen == CydScreen::CliInput || _screen == CydScreen::PathInput ||
         _screen == CydScreen::ChannelName || _screen == CydScreen::ChannelKey ||
         _screen == CydScreen::ContactName || _screen == CydScreen::ContactKey || g_modal;
}

void UITask::loop() {
  if (!_screen_on && !_wake_pending) delay(1);   // dark: let the idle task halt the CPU between events
  lv_timer_handler();
  unsigned long now = millis();

  ledLoop(now);

  // BOOT button (like the pocket): click = back (on Home: screen off; when dark: wake), hold = wake and go Home
  int ev = user_btn.check();
  if (ev == BUTTON_EVENT_CLICK) {
    if (_screen_on) goBack();
    else wake();
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    wake();
    show(CydScreen::Home);
  }

  // Screen just woke: bring the content up to date (clock, "ago" labels, new messages) and push it to
  // the panel before the backlight comes on, so the old frame from when it went dark is never shown.
  if (_wake_pending) {
    _wake_pending = false;
    if (!isTypingScreen()) show(_screen);
    else if (g_time_lbl) time_refresh_label();
    _last_minute = now_epoch() / 60;
    lv_refr_now(NULL);
    display.gfx()->setBrightness(UI_BRIGHTNESS(_prefs.brightness));
  }

  if (now < _next_tick) return;
  _next_tick = now + 5;

  if (g_toast && now > _toast_until) { lv_obj_del(g_toast); g_toast = nullptr; }
  static unsigned long tl = 0;
  if (g_time_lbl && now - tl > 1000) { tl = now; time_refresh_label(); }
  static unsigned long rl = 0;
  sampleHistory();
  if (_screen_on && now - rl > 1000) { rl = now; radio_refresh_labels(_node_prefs->bw); }
  coreTick(now);

  // While dark, poll the touch controller directly (not via LVGL) so any press wakes the screen.
  if (!_screen_on) {
    static unsigned long next_poll = 0;
    if (now >= next_poll) {
      next_poll = now + 50;
      uint16_t tx, ty;
      if (display.gfx()->getTouch(&tx, &ty) > 0) {
#ifdef MESH_DEBUG
        Serial.printf("MeshSyd: wake by touch %u,%u\n", tx, ty);
#endif
        wake();
        _swallow_touch = true;   // the waking press must not click whatever is under it
      }
    }
  }

  // screen timeout
  unsigned long off = screenOffMillis();
  if (_screen_on && off && now - _last_touch > off) {
    screenOff();
    if (_screen == CydScreen::Compose || _screen == CydScreen::EditName) { /* keep */ }
  }

#ifdef MESH_DEBUG
  static unsigned long hb = 0;
  if (now - hb > 30000) {
    hb = now;
    uint16_t tx, ty; uint8_t t = display.gfx()->getTouch(&tx, &ty);
    Serial.printf("MeshSyd: alive, screen %d %s, touch %u, reads %lu, heap %u (min %u)\n", (int)_screen, _screen_on ? "on" : "off",
                  t, (unsigned long)g_touch_reads, ESP.getFreeHeap(), ESP.getMinFreeHeap());
    g_touch_reads = 0;
  }
#endif

  // room server: new posts every 5 s (one short command)
  if (rptRoom() && now >= _room_next) { _room_next = now + 5000; rptPollPosts(); }
  if (_names_dirty && (int32_t)(now - _names_save) >= 0) saveNames();
  // repeater mode: its stats on Home every 5 s (the console answers in milliseconds)
  if (rptMode() && (_screen == CydScreen::Home || _screen == CydScreen::Status) && _screen_on && !g_modal && !isTypingScreen() && now >= _rpt_next) {
    _rpt_next = now + 5000;
    rptRefresh();
  }

  // rebuild on data changes, but never under the user's finger or while typing
  static unsigned long last_build = 0;
  if (_dirty && _screen_on && !isTypingScreen() && now - _last_touch > 600 && now - last_build > 400) {
    last_build = now;
    show(_screen);
  }
}

// Settings > MQTT feed: on/off, broker, login, region; what it does; live status.
#ifdef MESHSYD_HOST
// Broker presets (MeshCore observer brokers, from MeshCore-observer's MQTTPresets.h; all take a node-key login
// for observers; reading usually needs an account).
struct FeedPreset { const char* name; const char* url; };
static const FeedPreset FEED_PRESETS[] = {
  { "Oklahoma Mesh", "wss://mqtt.oklahomamesh.org/mqtt" },
  { "LetsMesh US",   "wss://mqtt-us-v1.letsmesh.net/mqtt" },
  { "LetsMesh EU",   "wss://mqtt-eu-v1.letsmesh.net/mqtt" },
  { "MeshMapper",    "wss://mqtt.meshmapper.net/mqtt" },
  { "OKI Mesh",      "wss://mqtt1.okimesh.org:9002/mqtt" },
  { "Mesh Texas",    "wss://mqtt.meshtexas.org/mqtt" },
  { "Cascadia Mesh", "wss://mqtt-v1.cascadiamesh.org/mqtt" },
};
static const int N_FEED_PRESETS = sizeof(FEED_PRESETS) / sizeof(FEED_PRESETS[0]);
static const char* feed_server_name(const char* url) {   // a preset's name, else the URL
  for (int i = 0; i < N_FEED_PRESETS; i++) if (!strcmp(url, FEED_PRESETS[i].url)) return FEED_PRESETS[i].name;
  return url;
}
static bool g_srv_obs = false;   // the server picker is for the observer's section
static void feed_server_modal(bool obs) {
  g_srv_obs = obs;
  static const char* names[N_FEED_PRESETS + 1];
  for (int i = 0; i < N_FEED_PRESETS; i++) names[i] = FEED_PRESETS[i].name;
  names[N_FEED_PRESETS] = "Custom\xE2\x80\xA6";
  char cur[128]; meshsyd_feed_get(obs ? 4 : 0, cur, sizeof(cur));
  int sel = N_FEED_PRESETS;
  for (int i = 0; i < N_FEED_PRESETS; i++) if (!strcmp(cur, FEED_PRESETS[i].url)) sel = i;
  choice_modal(obs ? "Observer server" : "Feed server",
               obs ? "Where to publish what your radio hears. These brokers take the node key." 
                   : "Where to read what other observers heard. Reading usually needs an account (User, Password).",
               names, N_FEED_PRESETS + 1, [](lv_event_t* e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    close_modal();
    if (i >= N_FEED_PRESETS) { g_ui->feedEdit(g_srv_obs ? 4 : 0); return; }
    meshsyd_feed_set(g_srv_obs ? 4 : 0, FEED_PRESETS[i].url);
    if (g_srv_obs) meshsyd_feed_set_obs_node_key(true);
    g_ui->show(CydScreen::FeedSettings);
  }, sel);
}
static void section_title(lv_obj_t* body, const char* t) {
  lv_obj_t* l = label(body, t, &F12B, C_TXT2);
  lv_obj_set_style_pad_top(l, DPS(6), 0);
  lv_obj_set_style_pad_left(l, DPS(4), 0);
}
static void section_status(lv_obj_t* body, bool obs) {
  char st[96]; meshsyd_feed_status(st, sizeof(st), obs);
  lv_obj_t* l = label(body, st, &F10, strncmp(st, "Error", 5) == 0 ? C_RED : C_TXT2);
  lv_obj_set_style_text_font(l, &inter_10, 0);
  lv_obj_set_style_pad_left(l, DPS(4), 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, lv_pct(100));
  g_feed_sec[obs ? 1 : 0] = l;   // kept live (radio_refresh_labels)
}
static void section_hint(lv_obj_t* body, const char* t) {
  lv_obj_t* h = label(body, t, &F10, C_TXT3);
  lv_obj_set_style_text_font(h, &inter_10, 0);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
}
#endif

void UITask::buildFeedSettings() {
#ifdef MESHSYD_HOST
  lv_obj_t* root = screen_root();
  sub_header(root, "MQTT", CydScreen::Settings);
  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_set_style_pad_top(body, DPS(4), 0);
  lv_obj_set_style_pad_bottom(body, DPS(10), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
  char v[8][128];
  for (int f = 0; f < 8; f++) meshsyd_feed_get(f, v[f], sizeof(v[f]));
  const char* dots = "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";
  bool shared = meshsyd_feed_shared();

  // ---- read the feed ----
  section_title(body, "Read the feed");
  lv_obj_t* g1 = group_box(body);
  settings_row(g1, I_SYNC, C_ACCENT, "Read the feed", !v[0][0] ? "Set a server" : meshsyd_feed_on() ? "On" : "Off", false, [](lv_event_t* e) {
    char s[128]; meshsyd_feed_get(0, s, sizeof(s));
    if (!s[0]) { feed_server_modal(false); return; }
    meshsyd_feed_enable(!meshsyd_feed_on()); g_ui->show(CydScreen::FeedSettings);
  }, false);
  settings_row(g1, I_TOWER, C_GREEN, "Server", v[0][0] ? feed_server_name(v[0]) : "not set", false, [](lv_event_t* e) { feed_server_modal(false); });
  settings_row(g1, I_USER, C_GREEN, "User", v[1][0] ? v[1] : "none", false, [](lv_event_t* e) { g_ui->feedEdit(1); });
  settings_row(g1, I_LOCK, C_GREEN, "Password", v[2][0] ? dots : "none", false, [](lv_event_t* e) { g_ui->feedEdit(2); });
  settings_row(g1, I_HASH, C_GREEN, "IATA", v[3], true, [](lv_event_t* e) { g_ui->feedEdit(3); });
  if (meshsyd_feed_on()) section_status(body, false);
  section_hint(body, "Packets other observers heard (meshcore/<IATA>/+/packets). Channel messages your radio missed show "
                     "dimmed in their chats; messages observers heard show it in their details. Nothing from the feed is "
                     "sent on the mesh.");

  // ---- act as observer ----
  section_title(body, "Act as observer");
  lv_obj_t* g2 = group_box(body);
  settings_row(g2, I_TOWER, C_AMBER, "Act as observer", !v[4][0] ? "Set a server" : meshsyd_feed_observing() ? "On" : "Off", false, [](lv_event_t* e) {
    char s[128]; meshsyd_feed_get(4, s, sizeof(s));
    if (!s[0]) { feed_server_modal(true); return; }
    meshsyd_feed_set_observe(!meshsyd_feed_observing()); g_ui->show(CydScreen::FeedSettings);
  }, false);
  settings_row(g2, I_TOWER, C_GREEN, "Server", v[4][0] ? feed_server_name(v[4]) : "not set", false, [](lv_event_t* e) { feed_server_modal(true); });
  bool nk = meshsyd_feed_obs_node_key();
  settings_row(g2, I_LOCK, C_AMBER, "Login", nk ? "Node key" : "User and password", false, [](lv_event_t* e) {
    meshsyd_feed_set_obs_node_key(!meshsyd_feed_obs_node_key()); g_ui->show(CydScreen::FeedSettings);
  }, false);
  if (!nk) {
    settings_row(g2, I_USER, C_GREEN, "User", v[5][0] ? v[5] : "none", false, [](lv_event_t* e) { g_ui->feedEdit(5); });
    settings_row(g2, I_LOCK, C_GREEN, "Password", v[6][0] ? dots : "none", false, [](lv_event_t* e) { g_ui->feedEdit(6); });
  }
  settings_row(g2, I_HASH, C_GREEN, "IATA", v[7], true, [](lv_event_t* e) { g_ui->feedEdit(7); });
  if (meshsyd_feed_observing()) section_status(body, true);
  section_hint(body, shared ? "Publishes every packet your radio hears to meshcore/<IATA>/<node key>/packets. Same broker and "
                              "login as the feed: one connection does both."
                            : "Publishes every packet your radio hears to meshcore/<IATA>/<node key>/packets, like other "
                              "observers. Node key: logs in with the node's key (the node signs a token), as public brokers "
                              "want; brokers often allow that without read access. Same broker, IATA and user/password as "
                              "the feed: one connection does both.");
#ifdef __ANDROID__
  lv_obj_t* g3 = group_box(body);
  settings_row(g3, I_SUN, 0xB392F0, "Stay awake", meshsyd_feed_awake() ? "On" : "Off", true, [](lv_event_t* e) {
    meshsyd_feed_set_awake(!meshsyd_feed_awake()); g_ui->show(CydScreen::FeedSettings);
  }, false);
  section_hint(body, "While connected with MQTT on, keep the tablet's CPU and Wi-Fi running with the screen off, so "
                     "MQTT doesn't drop when it sleeps (uses more battery).");
#endif
#endif
}

// Hex in lines of 32 digits, 16 on narrow screens (the CYD)
static void hex_lines(const char* hex, char* out, size_t n) {
  int chunk = SW() >= 320 ? 32 : 16; size_t j = 0;
  for (int i = 0; hex[i] && j + 2 < n; i++) { if (i && i % chunk == 0) out[j++] = '\n'; out[j++] = hex[i]; }
  out[j] = 0;
}

// A full-width button (Apply / Revert ...)
static lv_obj_t* wide_btn(lv_obj_t* p, const char* text, bool primary, lv_event_cb_t cb, void* ud = nullptr) {
  lv_obj_t* b = row(p, 38, 6);
  lv_obj_set_style_bg_color(b, lv_color_hex(primary ? C_ACCENT : C_CARD2), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(b, DPS(10), 0);
  lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  pressable(b, primary ? 0x8AD8FF : C_KEY);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  label(b, text, &F12B, primary ? C_ACC_INK : C_TXT);
  return b;
}

static lv_obj_t* note_label(lv_obj_t* p, const char* text, uint32_t color) {
  lv_obj_t* h = label(p, text, &F10, color);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  lv_obj_set_style_text_font(h, &inter_10, 0);
  return h;
}

static lv_obj_t* scroll_body(lv_obj_t* root) {
  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_set_style_pad_top(body, DPS(4), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
  return body;
}

// Settings > Radio: preset, or frequency / bandwidth / SF / CR one by one, and TX power. Staged; Apply sends
// them to the node (after a warning when it changes which mesh we're on).
void UITask::buildRadioSettings() {
  if (_rf_sf == 0) radioEditStart();
  lv_obj_t* root = screen_root();
  sub_header(root, "Radio", CydScreen::Settings);
  lv_obj_t* body = scroll_body(root);
  int pm = radioPresetMatch(), np; const RadioPreset* pre = radioPresets(&np);
  lv_obj_t* g1 = group_box(body);
  settings_row(g1, I_TOWER, C_ACCENT, "Preset", pm >= 0 ? pre[pm].name : "Custom", true, [](lv_event_t* e) {
    static const char* names[8]; int n; const RadioPreset* p = radioPresets(&n);
    for (int i = 0; i < n && i < 8; i++) names[i] = p[i].name;
    choice_modal("Preset", "Frequency, bandwidth, SF and CR used by meshes in that region.", names, n, [](lv_event_t* e) {
      close_modal();
      int n; const RadioPreset* p = radioPresets(&n);
      int i = (int)(intptr_t)lv_event_get_user_data(e);
      g_ui->_rf_freq = p[i].freq; g_ui->_rf_bw = p[i].bw; g_ui->_rf_sf = p[i].sf; g_ui->_rf_cr = p[i].cr;
      g_ui->show(CydScreen::RadioSettings);
    });
  });
  lv_obj_t* g2 = group_box(body);
  char v[5][24];
  snprintf(v[0], sizeof(v[0]), "%.3f MHz", _rf_freq);
  if (_rf_bw == (int)_rf_bw) snprintf(v[1], sizeof(v[1]), "%d kHz", (int)_rf_bw); else snprintf(v[1], sizeof(v[1]), "%g kHz", _rf_bw);
  snprintf(v[2], sizeof(v[2]), "%u", _rf_sf);
  snprintf(v[3], sizeof(v[3]), "4/%u", _rf_cr);
  snprintf(v[4], sizeof(v[4]), "%d dBm", _rf_tx);
  settings_row(g2, I_SIGNAL, C_GREEN, "Frequency", v[0], false, [](lv_event_t* e) {
    char b[16]; snprintf(b, sizeof(b), "%.3f", g_ui->_rf_freq);
    input_screen("Frequency, MHz", b, 10, false, 13, CydScreen::RadioSettings, "e.g. 910.525");
  });
  settings_row(g2, I_SIGNAL, C_GREEN, "Bandwidth", v[1], false, [](lv_event_t* e) { g_ui->radioStep(0); g_ui->show(CydScreen::RadioSettings); }, false);
  settings_row(g2, I_SIGNAL, C_GREEN, "Spreading factor", v[2], false, [](lv_event_t* e) { g_ui->radioStep(1); g_ui->show(CydScreen::RadioSettings); }, false);
  settings_row(g2, I_SIGNAL, C_GREEN, "Coding rate", v[3], false, [](lv_event_t* e) { g_ui->radioStep(2); g_ui->show(CydScreen::RadioSettings); }, false);
  settings_row(g2, I_BOLT, C_AMBER, "TX power", v[4], true, [](lv_event_t* e) {
    char b[8], h[48]; snprintf(b, sizeof(b), "%d", g_ui->_rf_tx);
    snprintf(h, sizeof(h), "-9 to %d dBm", g_ui->maxTxPower());
    input_screen("TX power, dBm", b, 4, false, 14, CydScreen::RadioSettings, h);
  });
  note_label(body, "Tap bandwidth, SF or CR for the next value. Every node in a mesh uses the same frequency, "
                   "bandwidth, SF and CR: change them only to join another mesh.", C_TXT3);
  if (radioChanged()) {   // a bar under the list: what the node has now, Revert / Apply
    char cur[96];
    snprintf(cur, sizeof(cur), "Not applied. Now: %.3f MHz \xC2\xB7 BW%g \xC2\xB7 SF%u \xC2\xB7 CR%u \xC2\xB7 %d dBm",
             _node_prefs->freq, _node_prefs->bw, _node_prefs->sf, _node_prefs->cr, _node_prefs->tx_power_dbm);
    lv_obj_t* bar = col(root, lv_pct(100), LV_SIZE_CONTENT, 4);
    lv_obj_set_style_pad_hor(bar, DPS(10), 0);
    lv_obj_set_style_pad_ver(bar, DPS(6), 0);
    lv_obj_set_style_bg_color(bar, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    note_label(bar, cur, C_AMBER_TXT);
    lv_obj_t* br = row(bar, LV_SIZE_CONTENT, 8);
    lv_obj_t* rv = wide_btn(br, "Revert", false, [](lv_event_t* e) { g_ui->radioEditStart(); g_ui->show(CydScreen::RadioSettings); });
    lv_obj_t* ap = wide_btn(br, "Apply", true, [](lv_event_t* e) {
      const NodePrefs* p = g_ui->nodePrefs();
      bool mesh_change = g_ui->_rf_freq != p->freq || g_ui->_rf_bw != p->bw || g_ui->_rf_sf != p->sf || g_ui->_rf_cr != p->cr;
      if (!mesh_change) { g_ui->radioApply(); g_ui->show(CydScreen::RadioSettings); return; }
      confirm_modal("Change radio settings?", "Nodes on other settings can't hear this one: it leaves the current "
                    "mesh unless the others change too.", "Apply", [](lv_event_t* e) {
        close_modal(); g_ui->radioApply(); g_ui->show(CydScreen::RadioSettings);
      }, nullptr);
    });
    lv_obj_set_width(rv, 1); lv_obj_set_flex_grow(rv, 1);
    lv_obj_set_width(ap, 1); lv_obj_set_flex_grow(ap, 1);
  }
}

// The private key, after the warning: hex, and on the desktop / Android a Copy button.
static void key_modal() {
  if (g_modal) { lv_obj_del(g_modal); g_modal = nullptr; }   // (not close_modal(): that wipes the key)
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* card = col(g_modal, LV_MIN(300, SW() - 20), LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  label(card, "Private key", &F16B, C_TXT);
  note_label(card, "Keep it secret: anyone with it can read this node's messages and pose as it.", C_AMBER_TXT);
  char shown[132 + 10]; hex_lines(g_key_hex, shown, sizeof(shown));
  lv_obj_t* k = label(card, shown, &F12, C_TXT);
  lv_label_set_long_mode(k, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(k, lv_pct(100));
#ifdef MESHSYD_HOST
  wide_btn(card, "Copy", true, [](lv_event_t* e) { meshsyd_copy(g_key_hex); g_ui->toast("Private key copied"); });
#endif
  wide_btn(card, "Close", false, [](lv_event_t* e) { memset(g_key_hex, 0, sizeof(g_key_hex)); close_modal(); });
}

// Settings > Node: name, public key (share / copy), private key (show / import).
void UITask::buildNodeInfo() {
  lv_obj_t* root = screen_root();
  sub_header(root, "Node", CydScreen::Settings);
  lv_obj_t* body = scroll_body(root);
  lv_obj_t* g1 = group_box(body);
#ifdef MESHSYD_HOST
  bool pick = meshsyd_can_pick_picture();
#else
  bool pick = false;
#endif
  settings_row(g1, I_USER, C_ACCENT, "Name", _node_prefs->node_name, !pick, [](lv_event_t* e) { g_ui->show(CydScreen::EditName); });
#ifdef MESHSYD_HOST
  if (pick)
    settings_row(g1, I_USER, C_GREEN, "Picture", meshsyd_has_picture(the_mesh.selfPubKey()) ? "Set" : "None", true,
                 [](lv_event_t* e) { picture_modal(the_mesh.selfPubKey()); });
#endif

  lv_obj_t* g2 = group_box(body);
  lv_obj_t* kc = col(g2, lv_pct(100), LV_SIZE_CONTENT, 3);
  lv_obj_set_style_pad_hor(kc, DPS(10), 0);
  lv_obj_set_style_pad_ver(kc, DPS(8), 0);
  lv_obj_set_style_border_side(kc, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(kc, DPS(1), 0);
  lv_obj_set_style_border_color(kc, lv_color_hex(C_DIVIDER), 0);
  note_label(kc, "Public key (your identity on the mesh)", C_TXT2);
  static char pub[72];
  const uint8_t* k = the_mesh.selfPubKey();
  for (int i = 0; i < 32; i++) snprintf(pub + i * 2, 3, "%02X", k[i]);
  char shown[80]; hex_lines(pub, shown, sizeof(shown));
  lv_obj_t* pl = label(kc, shown, &F12, C_TXT);
  lv_label_set_long_mode(pl, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(pl, lv_pct(100));
  settings_row(g2, I_SEND, C_ACCENT, "Share my contact", "", false, [](lv_event_t* e) { share_me_modal(); });
#ifdef MESHSYD_HOST
  settings_row(g2, I_CHECK, C_GREEN, "Copy public key", "", true, [](lv_event_t* e) {
    char h[72]; const uint8_t* k = the_mesh.selfPubKey();
    for (int i = 0; i < 32; i++) snprintf(h + i * 2, 3, "%02X", k[i]);
    meshsyd_copy(h); g_ui->toast("Public key copied");
  }, false);
#endif

  lv_obj_t* g3 = group_box(body);
  settings_row(g3, I_LOCK, C_AMBER, "Show private key", "", false, [](lv_event_t* e) {
    confirm_modal("Show the private key?", "Anyone who sees it can read this node's messages and pose as it. "
                  "Use it to back up the node or move its identity to another one.", "Show", [](lv_event_t* e) {
      close_modal();
      if (g_ui->nodeKeyHex(g_key_hex, sizeof(g_key_hex))) key_modal();
    }, nullptr);
  });
  settings_row(g3, I_LOCK, C_RED, "Import private key", "", true, [](lv_event_t* e) {
    confirm_modal("Replace this node's identity?", "The node takes the identity of the imported key. Contacts "
                  "know it by that key; back up the current one first if you may want it back.", "Continue", [](lv_event_t* e) {
      close_modal();
      input_screen("Private key", "", 140, false, 15, CydScreen::NodeInfo, "128 hex digits (64 bytes), as Show private key gives it.");
    }, nullptr);
  });
}
