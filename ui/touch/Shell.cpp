// MeshSyd touch view (ui/touch/): the LVGL UI of the CYD, desktop, Android and web. Data and mesh logic are
// the core's (ui/core/). This part: display and touch glue, the tab bar and headers, toast, LED, navigation,
// begin / loop, the device keyboard.
#include "meshsyd_ui.h"
#include "touch.h"
#include <SPIFFS.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/TxtDataHelpers.h>


static lv_obj_t* g_toast = nullptr;
lv_obj_t* g_ta = nullptr;       // compose / edit textarea
lv_obj_t* g_count = nullptr;    // compose char counter
lv_obj_t* g_modal = nullptr;
void (*g_disconnect_cb)() = nullptr;   // host app: Home > Disconnect
char g_key_hex[132];   // Node: the private key while its modal shows (wiped when any modal closes / the screen changes)
void close_modal() {
  memset(g_key_hex, 0, sizeof(g_key_hex));
  g_time_lbl = g_tz_lbl = g_rpt_clk_lbl = nullptr;   // the clock dialog's, which loop() writes to
  if (g_modal) { lv_obj_del(g_modal); g_modal = nullptr; }
}

// ---- responsive layout: the screen is whatever size the display is (CYD 240x320; desktop/Android any
// size and orientation, see UITask::resize). Layout is relative; these give the few derived sizes.
lv_coord_t g_conv_w = 0;   // width the conversation is laid out in (0 = the screen)
// widest a message bubble's text may get: 172 px on the 240-wide CYD, ~72% of the width, capped for big screens
// Wide landscape (tablet, desktop window): Chats and the open conversation side by side.
// on-screen keyboard height: 176 px in portrait (CYD), half the height in landscape
#ifdef MESHSYD_HOST
#endif
uint8_t g_route = SYD_ROUTE_AUTO;   // route for the next typed message (set by route_modal)
bool g_shift = false;
bool g_nums = false;
bool g_syms = false;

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
void contact_link(char* out, int cap, const char* name, const uint8_t* pub, uint8_t type) {
  int n = snprintf(out, cap, "meshcore://contact/add?name=");
  n += url_enc(out + n, cap - n, name);
  n += snprintf(out + n, cap - n, "&public_key=");
  hex_append(out, cap, n, pub, 32);
  snprintf(out + n, cap - n, "&type=%u", type);
}
void channel_link(char* out, int cap, const char* name, const uint8_t* secret) {
  int n = snprintf(out, cap, "meshcore://channel/add?name=");
  n += url_enc(out + n, cap - n, name);
  n += snprintf(out + n, cap - n, "&secret=");
  hex_append(out, cap, n, secret, 16);
}
// value of ?k=v&... in a URL, %xx and '+' decoded; false if absent
bool url_param(const char* url, const char* key, char* out, int cap) {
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
lv_obj_t* qr_code(lv_obj_t* p, const char* text, lv_coord_t size) {
  lv_obj_t* frame = box(p, size + 20, size + 20, 0xFFFFFF, 12);
  lv_obj_t* q = lv_qrcode_create(frame, DP(size), lv_color_hex(0x000000), lv_color_hex(0xFFFFFF));
  lv_qrcode_update(q, text, strlen(text));
  lv_obj_center(q);
  return frame;
}
#endif



// =====================================================================
// display + touch glue (LovyanGFX)
// =====================================================================
#define BUF_LINES 24
#ifndef MESHSYD_SCREEN_W      // the device's panel (desktop/Android call resize() with the window size)
  #define MESHSYD_SCREEN_W 240
  #define MESHSYD_SCREEN_H 320
#endif
#ifndef MESHSYD_MAX_W
  #define MESHSYD_MAX_W 240   // widest screen (desktop/Android builds raise it)
#endif
static lv_disp_draw_buf_t draw_buf;
static lv_color_t* buf1 = nullptr;   // heap (DMA-capable)
static lv_disp_drv_t disp_drv;
static lv_indev_drv_t indev_drv;
static lv_indev_t* g_indev = nullptr;

#ifdef MESHSYD_DEVTOOLS   // debug builds: screenshots and taps over serial (variants/lilygo_tdeck/devtools.cpp)
uint16_t* g_dev_shot = nullptr;   // being filled with the screen
int16_t g_dev_tap[2] = { -1, -1 };
#endif
static void flush_cb(lv_disp_drv_t* drv, const lv_area_t* a, lv_color_t* px) {
#ifdef MESHSYD_DEVTOOLS
  if (g_dev_shot) for (int y = a->y1; y <= a->y2; y++)
    memcpy(g_dev_shot + y * MESHSYD_SCREEN_W + a->x1, px + (y - a->y1) * (a->x2 - a->x1 + 1), (a->x2 - a->x1 + 1) * 2);
#endif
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
#ifdef MESHSYD_DEVTOOLS
  if (g_dev_tap[0] >= 0) { pressed = true; x = g_dev_tap[0]; y = g_dev_tap[1]; }
#endif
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

lv_obj_t* screen_root() {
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
void nav_cb(lv_event_t* e) {
  g_ui->show((SydScreen)(intptr_t)lv_event_get_user_data(e));
}
// Where the current screen's back / close button goes (recorded by icon_btn), for the BOOT button.
static bool g_has_back = false;
static SydScreen g_back = SydScreen::Home;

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
void click_target(lv_obj_t* o) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  clear_clickable_tree(o);
  lv_obj_add_event_cb(o, click_through_cb, LV_EVENT_CHILD_CREATED, nullptr);
}

void tab_bar(lv_obj_t* root, SydScreen active, int unread) {
  lv_obj_t* bar = box(root, lv_pct(100), 46, C_CARD);
  lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(bar, DPS(1), 0);
  lv_obj_set_style_border_color(bar, lv_color_hex(C_BORDER), 0);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  struct T { SydScreen s; const char* icon; const char* name; } tabs[] = {
    { SydScreen::Home, I_HOME, "Home" }, { SydScreen::Chats, I_CHAT, "Chats" },
    { SydScreen::Contacts, I_USERS, "Contacts" },
#ifdef MESHSYD_OFFLINE_MAP
    { SydScreen::OfflineMap, I_MAP, "Map" },   // only with map files there
#endif
    { SydScreen::Settings, I_SLIDERS, "Settings" },
  };
  T rtabs[] = {   // repeater mode: its console is the link
    { SydScreen::Home, I_HOME, "Home" }, { SydScreen::Repeater, I_TOWER, "Repeater" }, { SydScreen::Settings, I_SLIDERS, "Settings" },
  };
  T otabs[] = {   // a room server's: its posts too
    { SydScreen::Home, I_HOME, "Home" }, { SydScreen::Conversation, I_CHAT, "Posts" }, { SydScreen::Repeater, I_TOWER, "Room" },
    { SydScreen::Settings, I_SLIDERS, "Settings" },
  };
  T stabs[] = {   // a sensor's: its readings and settings too
    { SydScreen::Home, I_HOME, "Home" }, { SydScreen::Sensor, I_THERMO, "Sensor" }, { SydScreen::Repeater, I_TOWER, "Node" },
    { SydScreen::Settings, I_SLIDERS, "Settings" },
  };
  const bool rpt = g_ui->rptMode(), room = g_ui->rptRoom(), sensor = g_ui->rptSensor();
  int ntabs = rpt && !room && !sensor ? 3 : 4;
#ifdef MESHSYD_OFFLINE_MAP
  if (!rpt) { if (meshsyd_map_known()) ntabs = 5; else tabs[3] = tabs[4]; }
#endif
  for (int ti = 0; ti < ntabs; ti++) {
    T& t = room ? otabs[ti] : sensor ? stabs[ti] : rpt ? rtabs[ti] : tabs[ti];
    bool on = t.s == active;
    uint32_t c = on ? C_ACCENT : C_TXT2;
    lv_obj_t* b = col(bar, SW() / ntabs, 46, 2);   // four (repeater mode: three) equal tabs (60 px on the CYD; screens rebuild on resize)
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    click_target(b);   // the unread badge inside must not swallow taps
    lv_obj_add_event_cb(b, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)t.s);
    label(b, t.icon, &icons_18, c);
    lv_obj_t* l = label(b, t.name, &F10, c);
    lv_obj_set_style_text_font(l, &inter_10, 0);
    if ((t.s == SydScreen::Chats || t.s == SydScreen::Conversation) && unread > 0) {
      lv_obj_t* bd = badge(b, unread);
      lv_obj_add_flag(bd, LV_OBJ_FLAG_IGNORE_LAYOUT);
      lv_obj_align(bd, LV_ALIGN_TOP_MID, DPS(12), DPS(4));
    }
  }
}

lv_obj_t* title_bar(lv_obj_t* root, const char* title) {
  lv_obj_t* r = row(root, 32);
  lv_obj_set_style_pad_hor(r, DPS(10), 0);
  label(r, title, &F16B, C_TXT);
  spacer(r);
  return r;
}

lv_obj_t* icon_btn(lv_obj_t* p, const char* icon, lv_coord_t w, lv_coord_t h, uint32_t bg, uint32_t fg,
                          lv_event_cb_t cb, void* ud, lv_coord_t radius) {
  lv_obj_t* b = box(p, w, h, bg, radius, bg != 0);
  click_target(b);
  lv_obj_set_style_bg_color(b, lv_color_hex(bg ? (bg == C_ACCENT ? 0x8AD8FF : C_KEY) : C_CARD2), LV_STATE_PRESSED);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
  lv_obj_t* l = label(b, icon, &icons_14, fg);
  lv_obj_center(l);
  if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
  if (cb == nav_cb && (icon == I_LEFT || icon == I_CLOSE)) { g_has_back = true; g_back = (SydScreen)(intptr_t)ud; }
  return b;
}

void pressable(lv_obj_t* o, uint32_t pressed_bg) {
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

#ifdef MESHSYD_BOARD_LED   // the variant shows it its own way (T-Deck: the keyboard's backlight)
void meshsyd_board_led(uint8_t color);
void UITask::ledSet(uint8_t color) { meshsyd_board_led(color); }
#else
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
#endif

// =====================================================================
// navigation + loop
// =====================================================================
// BOOT click / Android back: close a dialog, else do what the screen's back (or close) button does, else
// go Home; on Home the screen goes off (not on desktop/Android: the system handles the display there).
bool UITask::canGoBack() const { return g_modal || g_has_back || _screen != SydScreen::Home; }

void UITask::goBack() {
  if (g_modal) { close_modal(); g_time_lbl = g_tz_lbl = g_rpt_clk_lbl = nullptr; return; }
  if (g_has_back) { show(g_back); return; }
  if (_screen != SydScreen::Home) { show(SydScreen::Home); return; }
#ifndef MESHSYD_HOST
  screenOff();
#endif
}

// A rebuild of the same screen (new data) keeps where the user scrolled: the scroll offsets of its scrollable
// areas, matched by their order in the object tree (a rebuild has the same structure). A list that was at its
// end stays there (a conversation keeps following new messages).
struct ScrollMark { uint16_t idx; lv_coord_t y, bottom; };
static ScrollMark g_park_marks[6];
static int g_park_n = -1;   // >= 0: the screen is parked (its widgets freed while dark); its scroll positions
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

static void reset_widget_ptrs() {   // every global that points into the screen's widget tree
  g_ta = nullptr; g_count = nullptr;
  g_noise_lbl = nullptr; g_rx_lbl = nullptr; g_rx_shown = 1;
  g_spark[0] = g_spark[1] = nullptr; g_feed_lbl = nullptr; g_feed_chip = nullptr; g_feed_sec[0] = g_feed_sec[1] = nullptr; g_gps_lbl = nullptr; g_gps_icon = nullptr;
}

// Screen off: delete the whole widget tree, so the heap it held (hundreds of small blocks, scattered among
// longer-lived ones) comes back in one piece; the wake rebuilds the screen, scrolled where it was. Not while
// typing (the draft lives in the text area) or with a dialog open.
void UITask::parkScreen() {
  if (g_park_n >= 0 || isTypingScreen() || g_modal) return;
  uint16_t idx = 0; int n = 0;
  scroll_walk(lv_scr_act(), idx, g_park_marks, n, 6, true);
  reset_widget_ptrs();
  lv_obj_clean(lv_scr_act());
  g_park_n = n;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: screen parked, heap free %u, largest %u\n", ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
#endif
}

void UITask::show(SydScreen s) {
  ScrollMark marks[6]; int nmarks = 0;
  const bool rebuild = s == _screen;
  if (rebuild && g_park_n >= 0) { nmarks = g_park_n; memcpy(marks, g_park_marks, sizeof(marks)); }
  else if (rebuild) { uint16_t idx = 0; scroll_walk(lv_scr_act(), idx, marks, nmarks, 6, true); }
  g_park_n = -1;
  if (g_toast && s != _screen) { /* keep toast across screens */ }
  if (s != SydScreen::ContactName) _nbk_naming = false;
  if (s != SydScreen::Compose) _reply_to[0] = 0;
  _screen = s;
  g_has_back = false;
  reset_widget_ptrs();
  lv_obj_set_user_data(lv_scr_act(), nullptr);
  switch (s) {
    case SydScreen::Home:         buildHome(); break;
    case SydScreen::Chats:        buildChats(); break;
    case SydScreen::Conversation: convRead(_open_conv); buildConversation(); break;
    case SydScreen::Compose:      buildCompose(); break;
    case SydScreen::Contacts:     buildContacts(); break;
    case SydScreen::Settings:     buildSettings(); break;
    case SydScreen::EditName:     buildEditName(); break;
    case SydScreen::RptPassword:  buildRptPassword(); break;
    case SydScreen::RegionName:   buildRegionName(); break;
    case SydScreen::FeedInput:    buildFeedInput(); break;
    case SydScreen::ContactSearch: buildContactSearch(); break;
    case SydScreen::About:        buildAbout(); break;
    case SydScreen::FeedSettings: buildFeedSettings(); break;
    case SydScreen::Repeater:     buildRepeater(); break;
    case SydScreen::RadioSettings: buildRadioSettings(); break;
    case SydScreen::NodeInfo:     buildNodeInfo(); break;
    case SydScreen::ContactDetail: buildContactDetail(); break;
    case SydScreen::Login:        buildLogin(); break;
    case SydScreen::Status:       buildStatus(); break;
    case SydScreen::Telemetry:    buildTelemetry(); break;
    case SydScreen::Sensor:       buildSensor(); break;
    case SydScreen::Console:      buildConsole(); break;
    case SydScreen::CliInput:     buildCliInput(); break;
    case SydScreen::PathEdit:     buildPathEdit(); break;
    case SydScreen::PathInput:    buildPathInput(); break;
    case SydScreen::ChannelName:  buildChannelName(); break;
    case SydScreen::ChannelKey:   buildChannelKey(); break;
    case SydScreen::ChannelInfo:  buildChannelInfo(); break;
    case SydScreen::ContactName:
      if (namingNeighbor()) input_screen("Neighbor: name", neighborNameDraft(), 31, false, 8, SydScreen::Neighbors,
                                         "Then the repeater is asked for its key. Its own advert renames it later.");
      else input_screen("New contact: name", "", 31, false, 8, SydScreen::Contacts, "How this contact will appear on your device.");
      break;
    case SydScreen::ContactKey:   input_screen("Public key (64 hex)", "", 80, false, 9, SydScreen::ContactName, "From their app: Settings > public key. Spaces are fine."); break;
    case SydScreen::ContactNote:  buildContactNote(); break;
    case SydScreen::ContactType:  buildContactType(); break;
    case SydScreen::SharePick:    buildSharePick(); break;
    case SydScreen::Activity:     buildActivity(); break;
    case SydScreen::MsgInfo:      buildMsgInfo(); break;
    case SydScreen::Neighbors:    buildNeighbors(); break;
#ifdef MESHSYD_WIFI
    case SydScreen::WifiSettings: buildWifiSettings(); break;
    case SydScreen::WifiInput:    buildWifiInput(); break;
#else
    case SydScreen::WifiSettings: case SydScreen::WifiInput: break;
#endif
#ifdef MESHSYD_HOST
    case SydScreen::MapSettings:  buildMapSettings(); break;
    case SydScreen::MapUrl:       buildMapUrl(); break;
#else
    case SydScreen::MapSettings: case SydScreen::MapUrl: break;
#endif
#ifdef MESHSYD_OFFLINE_MAP
    case SydScreen::OfflineMap:   buildOfflineMap(); break;
    case SydScreen::Terrain:      buildTerrain(); break;
#else
    case SydScreen::OfflineMap: case SydScreen::Terrain: break;
#endif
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
  sub_header(root, "About", SydScreen::Settings);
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
  tab_bar(root, SydScreen::Settings, totalUnread());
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
  disp_drv.hor_res = MESHSYD_SCREEN_W;
  disp_drv.ver_res = MESHSYD_SCREEN_H;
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
#ifdef MESHSYD_OFFLINE_MAP
  meshsyd_map_ready();   // maps on the card: a Map tab
#endif
  refreshChannels();
  _last_touch = millis();
  _next_tick = millis() + 1200;   // let the splash breathe
  _screen = SydScreen::Home;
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
int UITask::textInputKind() const { return _screen == SydScreen::Compose || _screen == SydScreen::ContactNote ? 1 : 0; }
const void* UITask::textInputField() const { return g_ta; }
void UITask::textInputBefore(char* buf, size_t n) const {
  buf[0] = 0;
  if (!g_ta || !n) return;
  const char* t = lv_textarea_get_text(g_ta);
  uint32_t cur = lv_textarea_get_cursor_pos(g_ta);   // characters, not bytes
  uint32_t bytes = _lv_txt_encoded_get_byte_id(t, cur);
  if (bytes >= n) bytes = n - 1;
  memcpy(buf, t, bytes); buf[bytes] = 0;
}
bool UITask::deviceKeyboard() const { return g_dev_kb; }
void UITask::setHardwareKeyboard(bool present) { g_hw_kb = present; applyKeyboardMode(); }
void UITask::setDisconnectHandler(void (*cb)()) { g_disconnect_cb = cb; if (_screen == SydScreen::Home) _dirty = true; }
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
    case TK_ENTER:     if (enter_newline()) { lv_textarea_add_char(g_ta, '\n'); update_count(); } else submit_text(); return;
  }
  update_count();
}

// Screens with typed input or an open modal: a rebuild would throw away what's being edited.
bool UITask::isTypingScreen() const {
  return _screen == SydScreen::Compose || _screen == SydScreen::EditName || _screen == SydScreen::Login ||
         _screen == SydScreen::RegionName || _screen == SydScreen::ContactSearch || _screen == SydScreen::FeedInput ||
         _screen == SydScreen::RadioSettings || _screen == SydScreen::RptPassword || _screen == SydScreen::WifiInput ||
         _screen == SydScreen::CliInput || _screen == SydScreen::PathInput ||
         _screen == SydScreen::ChannelName || _screen == SydScreen::ChannelKey ||
         _screen == SydScreen::ContactName || _screen == SydScreen::ContactKey || _screen == SydScreen::ContactNote || _screen == SydScreen::MapUrl || g_modal;
}

#ifdef MESHSYD_BOARD_INPUT
void meshsyd_board_input();   // the variant's keyboard / trackball: calls the functions below and text*()

// Any input: keeps the screen on; true if it was dark (then it only wakes it).
bool UITask::inputWake() {
  if (_screen_on) { onTouchActivity(); return false; }
  wake();
  return true;
}

static lv_obj_t* find_scrollable(lv_obj_t* o) {   // the tallest one with something to scroll
  lv_obj_t* best = nullptr;
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && (lv_obj_get_scroll_top(o) > 0 || lv_obj_get_scroll_bottom(o) > 0)) best = o;
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
    lv_obj_t* c = find_scrollable(lv_obj_get_child(o, i));
    if (c && (!best || lv_obj_get_height(c) > lv_obj_get_height(best))) best = c;
  }
  return best;
}

void UITask::scrollBy(int dy) {   // + = towards the end
  lv_obj_t* o = find_scrollable(g_modal ? g_modal : lv_scr_act());
  if (o) lv_obj_scroll_by_bounded(o, 0, -dy, LV_ANIM_OFF);
}

void UITask::typeText(const char* t) {   // in an open conversation, typing starts a message
  if (!g_ta && !g_modal && _screen == SydScreen::Conversation && _open_conv >= 0) show(SydScreen::Compose);
  textInput(t);
}
#endif

void UITask::loop() {
  if (!_screen_on && !_wake_pending) delay(1);   // dark: let the idle task halt the CPU between events
  lv_timer_handler();
  unsigned long now = millis();

  ledLoop(now);
#ifdef MESHSYD_BOARD_INPUT
  meshsyd_board_input();
#endif

  // BOOT button (like the pocket): click = back (on Home: screen off; when dark: wake), hold = wake and go Home
  int ev = user_btn.check();
  if (ev == BUTTON_EVENT_CLICK) {
    if (_screen_on) goBack();
    else wake();
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    wake();
    show(SydScreen::Home);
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
  // (not `now`: a touch or key in this very pass is later than it, and the difference would wrap around)
  if (_screen_on && off && millis() - _last_touch > off) {
    screenOff();
    if (_screen == SydScreen::Compose || _screen == SydScreen::EditName) { /* keep */ }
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

#ifdef MESHSYD_HEAPLOG   // measurement builds: the heap every 10 s
  static unsigned long hl = 0;
  if (now - hl > 10000) {
    hl = now;
    Serial.printf("HEAP free %u largest %u min %u contacts %d screen %d %s\n", ESP.getFreeHeap(),
                  heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), ESP.getMinFreeHeap(), the_mesh.getNumContacts(),
                  (int)_screen, _screen_on ? "on" : "off");
  }
#endif

#ifdef MESHSYD_WIFI
  static unsigned long wl = 0;
  if (_screen == SydScreen::WifiSettings && now - wl > 500) { wl = now; if (wifi_screen_changed()) _dirty = true; }
#endif
#ifdef MESHSYD_BOARD_SPEECH
  speech_loop();
  dictate_loop();
#endif

  // room server: new posts every 5 s (one short command)
  if (rptRoom() && now >= _room_next) { _room_next = now + 5000; rptPollPosts(); }
  // a sensor on USB: its Sensor tab reads the settings and the last reading on the first visit
  if (rptSensor() && _screen == SydScreen::Sensor && !_sen_tried && !g_modal) { _sen_tried = true; sensorOpen(); }
  if (_names_dirty && (int32_t)(now - _names_save) >= 0) saveNames();
  // repeater mode: its stats on Home every 5 s (the console answers in milliseconds)
  if (rptMode() && (_screen == SydScreen::Home || _screen == SydScreen::Status) && _screen_on && !g_modal && !isTypingScreen() && now >= _rpt_next) {
    _rpt_next = now + 5000;
    rptRefresh();
  }

  // rebuild on data changes, but never under the user's finger or while typing
  static unsigned long last_build = 0;
  if (_dirty && _screen_on && !isTypingScreen() && millis() - _last_touch > 600 && now - last_build > 400) {
    last_build = now;
    show(_screen);
  }
}
