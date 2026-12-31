// MeshSyd pocket view: Waveshare ESP32-C6-LCD-1.47 (ST7789 320x172 landscape) + rotary encoder; also the
// s3-wio-lora board's 2.9" e-paper (296x128, MESHSYD_EPD: POCKET_PANEL_W/H, 1-bit fonts, slower live labels).
// Turn = move focus, press = select, hold the knob = the focused item's other action (on_hold()).
// BOOT: click = back (on Home: screen off; when dark: wake), hold = Home.
// Data and mesh logic live in ../core/ (shared with the CYD touch view).
#include "meshsyd_ui.h"
#include <SPIFFS.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/TxtDataHelpers.h>
#include "driver/pulse_cnt.h"
#include "driver/gpio.h"

// The panel (display driver only; the layout uses SW()/SH() from meshsyd_ui.h).
#ifndef POCKET_PANEL_W
  #define POCKET_PANEL_W 320
  #define POCKET_PANEL_H 172
#endif
#define PANEL_W POCKET_PANEL_W
#define PANEL_H POCKET_PANEL_H
// How often live values are redrawn: every redraw that changes pixels is a panel refresh on e-paper.
#ifdef MESHSYD_EPD
  #define LIVE_LABELS_MS 30000   // noise / RX labels
  #define SPARK_MS       60000   // noise sparkline
#else
  #define LIVE_LABELS_MS 1000
  #define SPARK_MS       5000
#endif
// The panel has rounded corners: text and icons stay this far from the left/right edges.
#ifndef POCKET_CORNER
  #define POCKET_CORNER 18
#endif
#define PAD_X   POCKET_CORNER
#define RAIL_W  40
#ifndef ENC_COUNTS_PER_STEP
  #define ENC_COUNTS_PER_STEP 4     // quadrature edges per detent (x4 decoding)
#endif
#ifndef ENC_LONG_MS
  #define ENC_LONG_MS 600
#endif
#ifndef POCKET_NEO_SWAP_RG
  #define POCKET_NEO_SWAP_RG 1      // the pixel is wired RGB; rgbLedWrite() sends GRB
#endif

static lv_obj_t* g_toast = nullptr;
static lv_obj_t* g_ta = nullptr;       // text being entered
static lv_obj_t* g_count = nullptr;    // compose char counter
static lv_obj_t* g_modal = nullptr;
static lv_group_t* g_grp = nullptr;
static bool g_typing = false;          // Compose: character wheel instead of quick replies
static int  g_focus_keep = -1;         // focus index to restore after a rebuild of the same screen
// E-paper: a new screen or a dialog opening/closing gets a full refresh (clean, no ghost of the old layout);
// changes within a screen (focus, values) stay partial.
static inline void epd_full() {
#ifdef MESHSYD_EPD
  display.forceFullRefresh();
#endif
}
static void close_modal() { if (g_modal) { lv_obj_del(g_modal); g_modal = nullptr; epd_full(); } }
// Called by the core after a dialog action (e.g. share advert): close it and give the screen its focus back.
void close_modal_ext() { if (g_modal) { close_modal(); if (g_ui) g_ui->show(g_ui->screen()); } }
static void share_me_modal();
static void msg_menu(int slot);
static void input_screen(const char* title, const char* initial, int max_len, int mode, const char* hint);

// =====================================================================
// display + encoder glue
// =====================================================================
#define BUF_LINES 20
static lv_disp_draw_buf_t draw_buf;
static lv_color_t* buf1 = nullptr;
static lv_disp_drv_t disp_drv;
static lv_indev_drv_t indev_drv;

static void flush_cb(lv_disp_drv_t* drv, const lv_area_t* a, lv_color_t* px) {
#ifdef MESHSYD_EPD
  // into the e-paper's 1-bit frame; its own task refreshes the panel once the frame is complete
  display.drawArea(a->x1, a->y1, a->x2, a->y2, &px->full, lv_disp_flush_is_last(drv));
#else
  uint32_t w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
  auto* gfx = display.gfx();
  gfx->startWrite();
  gfx->pushImage(a->x1, a->y1, w, h, (lgfx::swap565_t*)&px->full);
  gfx->endWrite();
#endif
  lv_disp_flush_ready(drv);
}

// Rotary encoder on the PCNT peripheral (x4 quadrature), so no edges are lost while the UI is busy.
static pcnt_unit_handle_t g_pcnt = nullptr;
static int g_enc_last = 0;

static void encoder_init() {
  pcnt_unit_config_t ucfg = {};
  ucfg.low_limit = -30000;
  ucfg.high_limit = 30000;
  if (pcnt_new_unit(&ucfg, &g_pcnt) != ESP_OK) { g_pcnt = nullptr; Serial.println("MeshSyd: PCNT init failed"); return; }
  pcnt_glitch_filter_config_t f = {};
  f.max_glitch_ns = 1000;
  pcnt_unit_set_glitch_filter(g_pcnt, &f);
  pcnt_chan_config_t ca = {}; ca.edge_gpio_num = PIN_ENC_A; ca.level_gpio_num = PIN_ENC_B;
  pcnt_chan_config_t cb = {}; cb.edge_gpio_num = PIN_ENC_B; cb.level_gpio_num = PIN_ENC_A;
  pcnt_channel_handle_t cha, chb;
  pcnt_new_channel(g_pcnt, &ca, &cha);
  pcnt_new_channel(g_pcnt, &cb, &chb);
  pcnt_channel_set_edge_action(cha, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE);
  pcnt_channel_set_level_action(cha, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
  pcnt_channel_set_edge_action(chb, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
  pcnt_channel_set_level_action(chb, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
  gpio_pullup_en((gpio_num_t)PIN_ENC_A);
  gpio_pullup_en((gpio_num_t)PIN_ENC_B);
  pcnt_unit_enable(g_pcnt);
  pcnt_unit_clear_count(g_pcnt);
  pcnt_unit_start(g_pcnt);
  pinMode(PIN_ENC_BTN, INPUT_PULLUP);
}

#ifdef MESHSYD_LIGHT_SLEEP
// The pulse-counter driver holds an APB_FREQ_MAX power lock while the unit is enabled, which blocks light sleep
// entirely: while dark the unit is off, and a turn shows as a change of the A/B levels (polled by the main loop).
// The variant calls this as the screen goes dark / wakes.
static bool g_enc_paused = false;
static int g_enc_ab = 0;
static int enc_ab() { return gpio_get_level((gpio_num_t)PIN_ENC_A) | (gpio_get_level((gpio_num_t)PIN_ENC_B) << 1); }
void meshsyd_encoder_power(bool on) {
  if (!g_pcnt || on == !g_enc_paused) return;
  if (on) {
    pcnt_unit_enable(g_pcnt);
    pcnt_unit_start(g_pcnt);
    pcnt_unit_get_count(g_pcnt, &g_enc_last);
    g_enc_paused = false;
  } else {
    pcnt_unit_stop(g_pcnt);
    pcnt_unit_disable(g_pcnt);
    g_enc_ab = enc_ab();
    g_enc_paused = true;
  }
}
#endif

// whole detents turned since the last call (+ = clockwise, flip with ENC_REVERSE)
static int encoder_steps() {
  if (!g_pcnt) return 0;
#ifdef MESHSYD_LIGHT_SLEEP
  if (g_enc_paused) return enc_ab() != g_enc_ab ? 1 : 0;   // a turn while dark (polled every 100 ms): only wakes (the waking input is swallowed)
#endif
  int c = 0;
  pcnt_unit_get_count(g_pcnt, &c);
  int d = c - g_enc_last;
  int steps = d / ENC_COUNTS_PER_STEP;
  g_enc_last += steps * ENC_COUNTS_PER_STEP;
  if (c > 20000 || c < -20000) { pcnt_unit_clear_count(g_pcnt); g_enc_last -= c; }
#ifdef ENC_REVERSE
  steps = -steps;
#endif
  return steps;
}

static bool encoder_btn() {
  static bool st = false; static unsigned long t = 0;
  bool raw = digitalRead(PIN_ENC_BTN) == LOW;
  if (raw != st && millis() - t > 25) { st = raw; t = millis(); }
  return st;
}

static bool wheel_active();
static void wheel_turn(int steps);
static void wheel_press();
static void wheel_hold();
static void clear_chat_modal(int conv, bool from_list = false);
static void route_modal(const char* text);
static void perms_modal();
static uint8_t g_route = SYD_ROUTE_AUTO;   // route for the next typed message (set by route_modal)

// Holding the knob runs the focused item's other action, if it has one: delete a message, clear a chat,
// message a contact. (Back is the BOOT button.)
static void on_hold(lv_obj_t* o, lv_event_cb_t cb, void* ud = nullptr) {
  hold_mark(o);
  lv_obj_add_event_cb(o, cb, LV_EVENT_LONG_PRESSED, ud);   // LVGL never sends it itself: presses are reported on release
}
static void hold_action() {
  if (wheel_active() && !g_modal) { wheel_hold(); return; }
  lv_obj_t* f = lv_group_get_focused(g_grp);
  if (f) lv_event_send(f, LV_EVENT_LONG_PRESSED, nullptr);
}

// Press is reported to LVGL on release, so a hold can run the other action without also clicking.
static void enc_read_cb(lv_indev_drv_t* drv, lv_indev_data_t* data) {
  static bool down = false, long_fired = false;
  static unsigned long t0 = 0;
  static uint8_t pending = 0;   // 2 = report press now, 1 = report release next
  int steps = encoder_steps();
  bool btn = encoder_btn();
  unsigned long now = millis();
#ifdef ENC_DEBUG   // per-step encoder log
  { static bool pb = false;
    if (steps) Serial.printf("MeshSyd: encoder %+d\n", steps);
    if (btn != pb) { pb = btn; Serial.printf("MeshSyd: knob %s\n", btn ? "down" : "up"); } }
#endif
  data->enc_diff = 0;
  data->state = LV_INDEV_STATE_REL;
  if (!g_ui) return;

  if (steps || btn) {
    g_ui->onTouchActivity();                    // wakes the screen if dark (and arms the swallow)
    if (g_ui->consumeWakeTouch()) {             // the input that woke the screen does nothing else
      if (!btn) g_ui->endWakeTouch();
      down = btn; long_fired = true; pending = 0;
      return;
    }
  } else if (g_ui->consumeWakeTouch()) {
    g_ui->endWakeTouch();
    down = false; return;
  }

  if (steps) {
    if (abs(steps) >= 2) steps *= 2;            // fast spin: go further
    if (wheel_active() && !g_modal) wheel_turn(steps);
    else data->enc_diff = steps;
  }

  if (btn && !down) { down = true; t0 = now; long_fired = false; }
  if (btn && down && !long_fired && now - t0 > ENC_LONG_MS) { long_fired = true; hold_action(); }
  if (!btn && down) {
    down = false;
    if (!long_fired) {
      if (wheel_active() && !g_modal) wheel_press();
      else pending = 2;
    }
  }
  if (pending == 2) { data->state = LV_INDEV_STATE_PR; pending = 1; }
  else if (pending == 1) { pending = 0; }
}

// =====================================================================
// focus + chrome
// =====================================================================
static lv_style_t st_focus, st_ring, st_ring_w;
enum FocusLook : uint8_t { F_TINT, F_RING, F_RING_W };

static void styles_init() {
  lv_style_init(&st_focus);
  lv_style_set_bg_color(&st_focus, lv_color_hex(C_ACC_SOFT));
  lv_style_set_bg_opa(&st_focus, LV_OPA_COVER);
  lv_style_set_border_color(&st_focus, lv_color_hex(C_ACCENT));
  lv_style_set_border_width(&st_focus, 2);
  lv_style_set_border_side(&st_focus, LV_BORDER_SIDE_FULL);
  lv_style_set_border_opa(&st_focus, LV_OPA_COVER);
  lv_style_set_radius(&st_focus, 8);
  lv_style_init(&st_ring);
  lv_style_set_border_color(&st_ring, lv_color_hex(C_ACCENT));
  lv_style_set_border_width(&st_ring, 2);
  lv_style_set_border_side(&st_ring, LV_BORDER_SIDE_FULL);
  lv_style_set_border_opa(&st_ring, LV_OPA_COVER);
  lv_style_init(&st_ring_w);
  lv_style_set_border_color(&st_ring_w, lv_color_hex(C_TXT));
  lv_style_set_border_width(&st_ring_w, 2);
  lv_style_set_border_side(&st_ring_w, LV_BORDER_SIDE_FULL);
  lv_style_set_border_opa(&st_ring_w, LV_OPA_COVER);
}

// LVGL scrolls only as far as the focused item, so text above the first focusable or below the last one (a ping
// result, contact details) could never be seen. Focus on the last item scrolls its lists to the end, on the first
// to the start, as far as the item itself stays in view: turning past the last item shows what follows it.
static void focus_edges_cb(lv_group_t* g) {
  lv_obj_t* f = lv_group_get_focused(g);
  if (!f) return;
  uint32_t n = lv_group_get_obj_count(g);
  if (n < 2) return;
  lv_obj_t** head = (lv_obj_t**)_lv_ll_get_head(&g->obj_ll);   // the group's list holds object pointers
  lv_obj_t** tail = (lv_obj_t**)_lv_ll_get_tail(&g->obj_ll);
  bool first = head && *head == f;
  bool last = tail && *tail == f;
  if (!first && !last) return;
  lv_obj_update_layout(f);
  for (lv_obj_t* p = lv_obj_get_parent(f); p; p = lv_obj_get_parent(p)) {
    if (!lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) continue;
    lv_area_t fa, pa;
    lv_obj_get_coords(f, &fa);
    lv_obj_get_coords(p, &pa);
    if (last) {
      lv_coord_t room = fa.y1 - (pa.y1 + lv_obj_get_style_pad_top(p, 0));   // keep the item's top in view
      lv_coord_t dy = LV_MIN(lv_obj_get_scroll_bottom(p), room);
      if (dy > 0) lv_obj_scroll_by(p, 0, -dy, LV_ANIM_OFF);
    } else {
      lv_coord_t room = (pa.y2 - lv_obj_get_style_pad_bottom(p, 0)) - fa.y2;   // keep its bottom in view
      lv_coord_t dy = LV_MIN(lv_obj_get_scroll_top(p), room);
      if (dy > 0) lv_obj_scroll_by(p, 0, dy, LV_ANIM_OFF);
    }
  }
}

static lv_obj_t* focusable(lv_obj_t* o, lv_event_cb_t cb = nullptr, void* ud = nullptr, FocusLook look = F_TINT) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
  lv_obj_add_style(o, look == F_TINT ? &st_focus : look == F_RING ? &st_ring : &st_ring_w, LV_STATE_FOCUSED);
  if (cb) lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, ud);
  lv_group_add_obj(g_grp, o);
  return o;
}

static int focus_index() {
  lv_obj_t* f = lv_group_get_focused(g_grp);
  if (!f) return -1;
  int i = 0;
  for (lv_obj_t** p = (lv_obj_t**)_lv_ll_get_head(&g_grp->obj_ll); p; p = (lv_obj_t**)_lv_ll_get_next(&g_grp->obj_ll, p), i++)
    if (*p == f) return i;
  return -1;
}

static void focus_nth(int n) {
  int i = 0;
  lv_obj_t* last = nullptr;
  for (lv_obj_t** p = (lv_obj_t**)_lv_ll_get_head(&g_grp->obj_ll); p; p = (lv_obj_t**)_lv_ll_get_next(&g_grp->obj_ll, p), i++) {
    last = *p;
    if (i == n) { lv_group_focus_obj(*p); return; }
  }
  if (last) lv_group_focus_obj(last);
}

static void nav_cb(lv_event_t* e) { g_ui->show((SydScreen)(intptr_t)lv_event_get_user_data(e)); }

static void scroll_list(lv_obj_t* o) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(o, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
}

// Faint lines between the rail, the title and the content (e-paper: no greys, and the rail's dark border comes out as
// paper): dotted, one pixel of ink in three. On the screen itself, so they take no room in the layout.
static void dotted_line(lv_coord_t x, lv_coord_t y, lv_coord_t len, bool vertical) {
#ifdef MESHSYD_EPD
  lv_obj_t* l = box(lv_scr_act(), vertical ? 1 : len, vertical ? len : 1, 0, 0, false);
  lv_obj_set_pos(l, x, y);
  lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(l, [](lv_event_t* e) {
    lv_area_t a; lv_obj_get_coords(lv_event_get_target(e), &a);
    lv_draw_ctx_t* ctx = lv_event_get_draw_ctx(e);
    lv_draw_rect_dsc_t d; lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(C_TXT);
    for (lv_coord_t py = a.y1; py <= a.y2; py++)
      for (lv_coord_t px = a.x1; px <= a.x2; px++)
        if ((px + py) % 3 == 0) { lv_area_t dot = { px, py, px, py }; lv_draw_rect(ctx, &d, &dot); }
  }, LV_EVENT_DRAW_MAIN, nullptr);
#endif
}

// Left icon rail for the four top-level screens. Icons sit in the middle band, clear of the corners.
static void rail(lv_obj_t* parent, SydScreen active, int unread) {
  bool short_scr = SH() < 150;   // e-paper 128 px: 4 x 30 + gaps would overflow and clip the top/bottom items
  lv_obj_t* r = col(parent, RAIL_W, lv_pct(100), short_scr ? 3 : 6);
  lv_obj_set_style_bg_color(r, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_RIGHT, 0);
  lv_obj_set_style_border_width(r, DPS(1), 0);
  lv_obj_set_style_border_color(r, lv_color_hex(C_BORDER), 0);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  struct T { SydScreen s; const char* icon; } tabs[] = {
    { SydScreen::Home, I_HOME }, { SydScreen::Chats, I_CHAT }, { SydScreen::Contacts, I_USERS }, { SydScreen::Settings, I_SLIDERS } };
  for (auto& t : tabs) {
    bool on = t.s == active;
    lv_obj_t* b = box(r, 32, short_scr ? 26 : 30, on ? C_ACC_SOFT : 0, 8, on);
    focusable(b, nav_cb, (void*)(intptr_t)t.s);
    lv_obj_center(label(b, t.icon, &icons_18, on ? C_ACCENT : C_TXT2));
    if (t.s == SydScreen::Chats && unread > 0) {
      lv_obj_t* bd = badge(b, unread);
      lv_obj_align(bd, LV_ALIGN_TOP_RIGHT, DPS(4), DPS(-3));
    }
  }
}

// Clears the screen. With a rail: returns the content column right of it; without: a full-width column.
// Either way the content keeps PAD_X from the right edge (and the left edge when there's no rail).
static lv_obj_t* screen_root(bool with_rail = false, SydScreen active = SydScreen::Home, int unread = 0) {
  lv_obj_t* scr = lv_scr_act();
  lv_group_remove_all_objs(g_grp);
  lv_group_set_editing(g_grp, false);
  lv_obj_clean(scr);
  lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  if (!with_rail) {
    lv_obj_t* root = col(scr, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_hor(root, DPS(PAD_X), 0);
    return root;
  }
  lv_obj_t* base = row(scr, lv_pct(100), 0);
  lv_obj_set_width(base, lv_pct(100));
  lv_obj_set_flex_align(base, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  rail(base, active, unread);
  dotted_line(RAIL_W - 1, SH() / 5, SH() * 3 / 5, true);   // beside the middle icons
  lv_obj_t* content = col(base, SW() - RAIL_W, lv_pct(100));
  lv_obj_set_style_pad_left(content, DPS(6), 0);
  lv_obj_set_style_pad_right(content, DPS(PAD_X), 0);
  return content;
}

// Under the title (y: its row): from its left edge, half the width of the content
static void title_line(lv_coord_t y, bool with_rail) {
  lv_coord_t x = with_rail ? RAIL_W + 6 : PAD_X;
  dotted_line(x, y, (SW() - x) / 2, false);
}

// Title row: optional back chevron (a hint only: BOOT goes back), title, then the caller's extras.
static lv_obj_t* header(lv_obj_t* root, const char* title, bool back) {
  lv_obj_t* r = row(root, 26, 5);
  lv_obj_set_style_pad_top(r, DPS(2), 0);
  if (back) label(r, I_LEFT, &icons_14, C_TXT3);
  lv_obj_t* t = label(r, title, &F16B, C_TXT);
  lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
  lv_obj_set_style_max_width(t, DPS(SW() - 120), 0);
  spacer(r);
  title_line(25, lv_obj_get_parent(root) != lv_scr_act());   // (with a rail, root is the column beside it)
  return r;
}

static lv_obj_t* icon_btn(lv_obj_t* p, const char* icon, lv_coord_t w, lv_coord_t h, lv_event_cb_t cb, void* ud) {
  lv_obj_t* b = box(p, w, h, C_CARD2, 7);
  focusable(b, cb, ud);
  lv_obj_center(label(b, icon, &icons_14, C_ACCENT));
  return b;
}

// Text button. Accent buttons get a white focus ring, the others a tinted fill.
static lv_obj_t* btn(lv_obj_t* p, const char* text, lv_coord_t w, lv_coord_t h, uint32_t bg, uint32_t fg,
                     lv_event_cb_t cb, void* ud = nullptr, const lv_font_t* font = nullptr) {
  lv_obj_t* b = box(p, w, h, bg, 8);
  focusable(b, cb, ud, bg == C_ACCENT ? F_RING_W : F_TINT);
  lv_obj_t* l = label(b, text, font ? font : &F12B, fg);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_style_max_width(l, DPS(w - 8), 0);
  lv_obj_center(l);
  return b;
}

static lv_obj_t* small(lv_obj_t* p, const char* txt, uint32_t color) {
  lv_obj_t* l = label(p, txt, &F10, color);
  lv_obj_set_style_text_font(l, &inter_10, 0);
  return l;
}

void UITask::toast(const char* text) {
  if (g_toast) { lv_obj_del(g_toast); g_toast = nullptr; }
  g_toast = box(lv_layer_top(), LV_SIZE_CONTENT, 26, C_KEY, 13);
  lv_obj_set_style_pad_hor(g_toast, DPS(12), 0);
  lv_obj_set_style_max_width(g_toast, DPS(SW() - 2 * PAD_X - 20), 0);
  lv_obj_t* l = label(g_toast, text, &F12B, C_TXT);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_style_max_width(l, DPS(SW() - 2 * PAD_X - 44), 0);
  lv_obj_center(l);
  lv_obj_align(g_toast, LV_ALIGN_BOTTOM_MID, 0, DPS(-10));
  _toast_until = millis() + 1800;
}

// ---- message LED: one NeoPixel on GPIO8 (pocket), or a single-colour LED (PIN_STATUS_LED: any colour = on) ----
void UITask::ledSet(uint8_t color) {
#if !defined(PIN_NEOPIXEL) && defined(PIN_STATUS_LED)
  digitalWrite(PIN_STATUS_LED, color ? HIGH : LOW);
#endif
#ifdef PIN_NEOPIXEL
  uint8_t r = (color & LED_RED) ? 48 : 0;
  uint8_t g = (color == LED_AMBER) ? 14 : (color & LED_GREEN) ? 36 : 0;
  #if POCKET_NEO_SWAP_RG
    neopixelWrite(PIN_NEOPIXEL, g, r, 0);
  #else
    neopixelWrite(PIN_NEOPIXEL, r, g, 0);
  #endif
#endif
}

// =====================================================================
// character wheel (text entry with the knob)
// =====================================================================
enum WSet : uint8_t { WS_LOWER, WS_UPPER, WS_NUM, WS_SYM, WS_HEX };
static const char* WSET_CHARS[] = {
  "abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "0123456789.,?!-:/@",
  "#.,?!'\"-:;/@&()+=*%_~<>$[]", "0123456789abcdef" };
static const char* WSET_NAME[] = { "abc", "ABC", "123", "#+=" };
#define W_CELLS 9
static bool g_wheel = false;
static uint8_t g_wset = WS_LOWER;
static int g_wsel = 0;
static lv_obj_t* g_wcell[W_CELLS];
static lv_obj_t* g_wlbl[W_CELLS];

static bool wheel_active() { return g_wheel && g_ta; }

// items: the set's characters, space, set switches, OK, delete (OK and delete are 1-2 clicks back from the start)
static int wheel_count() {
  int n = strlen(WSET_CHARS[g_wset]) + 1 + 2;
  if (g_wset != WS_HEX) n += 3;
  return n;
}

// returns item text; *tok: 0 char, 1 space, 2 set switch (*arg = set), 3 OK, 4 delete
static const char* wheel_item(int i, int* tok, int* arg) {
  static char ch[2];
  const char* cs = WSET_CHARS[g_wset];
  int nc = strlen(cs);
  *tok = 0; *arg = 0;
  if (i < nc) { ch[0] = cs[i]; ch[1] = 0; return ch; }
  i -= nc;
  if (i == 0) { *tok = 1; return "spc"; }
  i--;
  if (g_wset != WS_HEX) {
    if (i < 3) {
      static const uint8_t order[4][3] = { { WS_UPPER, WS_NUM, WS_SYM }, { WS_LOWER, WS_NUM, WS_SYM },
                                           { WS_LOWER, WS_UPPER, WS_SYM }, { WS_LOWER, WS_UPPER, WS_NUM } };
      *tok = 2; *arg = order[g_wset][i];
      return WSET_NAME[*arg];
    }
    i -= 3;
  }
  if (i == 0) { *tok = 3; return I_CHECK; }
  *tok = 4; return I_BKSP;
}

static void wheel_draw() {
  int n = wheel_count();
  for (int k = 0; k < W_CELLS; k++) {
    int off = k - W_CELLS / 2;
    int idx = ((g_wsel + off) % n + n) % n;
    int tok, arg;
    const char* t = wheel_item(idx, &tok, &arg);
    bool center = off == 0;
    lv_label_set_text(g_wlbl[k], t);
    lv_obj_set_style_text_font(g_wlbl[k], tok == 0 ? &F16B : tok == 3 || tok == 4 ? &F14 : &F10, 0);
    uint32_t fg = center ? C_ACC_INK : abs(off) >= 3 ? C_TXT3 : C_TXT2;
    if (!center && (tok == 3)) fg = C_GREEN;
    if (!center && (tok == 4)) fg = C_RED;
    lv_obj_set_style_text_color(g_wlbl[k], lv_color_hex(fg), 0);
    lv_obj_set_style_bg_color(g_wcell[k], lv_color_hex(center ? C_ACCENT : C_CARD), 0);
  }
}

static void wheel_turn(int steps) {
  int n = wheel_count();
  g_wsel = ((g_wsel + steps) % n + n) % n;
  wheel_draw();
}

static void update_count() {
  if (!g_count || !g_ta) return;
  char b[20]; snprintf(b, sizeof(b), "%d / %d", (int)strlen(lv_textarea_get_text(g_ta)), (int)lv_textarea_get_max_length(g_ta));
  lv_label_set_text(g_count, b);
}

static void submit_text();

static void wheel_press() {
  int tok, arg;
  const char* t = wheel_item(g_wsel, &tok, &arg);
  switch (tok) {
    case 0:
      lv_textarea_add_text(g_ta, t);
      if (g_wset == WS_UPPER) { g_wset = WS_LOWER; wheel_draw(); }   // one capital, like shift
      break;
    case 1: lv_textarea_add_char(g_ta, ' '); break;
    case 2: g_wset = arg; g_wsel = 0; wheel_draw(); break;
    case 3: submit_text(); return;
    case 4: lv_textarea_del_char(g_ta); break;
  }
  update_count();
}

// Typing wheel: holding the knob deletes the last character (the delete cell stays on the wheel too);
// on OK in a DM it asks for the route instead (like holding Send in the MeshCore app).
static void wheel_hold() {
  int tok, arg;
  wheel_item(g_wsel, &tok, &arg);
  if (tok == 3 && g_typing && g_ui->screen() == SydScreen::Compose && g_ui->openConvIsDm()) { route_modal(nullptr); return; }
  lv_textarea_del_char(g_ta);
  update_count();
}

static void make_wheel(lv_obj_t* root, bool hex) {
  lv_obj_t* strip = row(root, 36, 3);
  lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_bottom(strip, DPS(4), 0);
  for (int k = 0; k < W_CELLS; k++) {
    g_wcell[k] = box(strip, 28, 32, C_CARD, 7);
    g_wlbl[k] = label(g_wcell[k], "", &F16B, C_TXT2);
    lv_obj_center(g_wlbl[k]);
  }
  g_wheel = true;
  g_wset = hex ? WS_HEX : WS_LOWER;
  g_wsel = 0;
  wheel_draw();
}

// screen user_data = input mode: 1 message, 2 node name, 3 admin password, 4 console command,
// 5 route IDs, 6 channel name, 7 channel key, 8 contact name, 9 contact key
static void submit_text() {
  if (!g_ta) return;
  static char buf[SYD_NOTE_LEN];
  strncpy(buf, lv_textarea_get_text(g_ta), sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;
  int mode = (int)(intptr_t)lv_obj_get_user_data(lv_scr_act());
  int n = strlen(buf);
  while (n && buf[n - 1] == ' ') buf[--n] = 0;
  if (!n && mode != 3 && mode != 5 && mode != 7 && mode != 10 && mode != 11 && mode != 18) return;   // empty password (guest), route (direct), key (new) are fine
  g_ta = nullptr; g_count = nullptr; g_wheel = false;
  switch (mode) {
    case 1: { g_typing = false; uint8_t r = g_route; g_route = SYD_ROUTE_AUTO; g_ui->sendCompose(buf, r); break; }
    case 2: g_ui->setNodeName(buf); g_ui->show(SydScreen::Settings); break;
    case 3: g_ui->submitLogin(buf); break;
    case 4: g_ui->sendCli(buf); break;
    case 5: g_ui->pathEditTyped(buf); break;
    case 6: g_ui->channelNameEntered(buf); break;
    case 7: g_ui->channelKeyEntered(buf); break;
    case 8: g_ui->contactNameEntered(buf); break;
    case 9: g_ui->contactKeyEntered(buf); break;
    case 18: g_ui->contactNoteEntered(buf); break;
    case 10: g_ui->setRegion(buf); g_ui->show(SydScreen::Settings); break;
    case 11: g_ui->setContactSearch(buf); break;
  }
}

static lv_obj_t* make_textarea(lv_obj_t* p, lv_coord_t h, const char* initial, int max_len, bool one_line) {
  lv_obj_t* ta = lv_textarea_create(p);
  lv_obj_set_size(ta, lv_pct(100), DPS(h));
  lv_obj_set_style_bg_color(ta, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_border_color(ta, lv_color_hex(C_ACCENT), 0);
  lv_obj_set_style_border_width(ta, DPS(1), 0);
  lv_obj_set_style_radius(ta, DPS(8), 0);
  lv_obj_set_style_pad_all(ta, DPS(6), 0);
  lv_obj_set_style_text_color(ta, lv_color_hex(C_TXT), 0);
  lv_obj_set_style_text_font(ta, &F14, 0);
  lv_obj_set_style_bg_color(ta, lv_color_hex(C_ACCENT), LV_PART_CURSOR);
  lv_obj_set_style_border_color(ta, lv_color_hex(C_ACCENT), LV_PART_CURSOR);
  lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);
  lv_textarea_set_max_length(ta, max_len);
  if (one_line) lv_textarea_set_one_line(ta, true);
  lv_textarea_set_text(ta, initial);
  lv_obj_add_state(ta, LV_STATE_FOCUSED);   // keeps the cursor visible (not in the focus group)
  return ta;
}

// Text entry screen: title, field, hint, wheel. BOOT cancels; holding the knob deletes a character.
static void input_screen(const char* title, const char* initial, int max_len, int mode, const char* hint) {
  lv_obj_t* root = screen_root();
  lv_obj_set_user_data(lv_scr_act(), (void*)(intptr_t)mode);
  lv_obj_t* hd = header(root, title, true);
  if (mode == 1 || mode == 18) {
    g_count = small(hd, "", C_TXT3);
  } else g_count = nullptr;
  lv_obj_t* body = col(root, lv_pct(100), 1, 4);
  lv_obj_set_flex_grow(body, 1);
  g_ta = make_textarea(body, mode == 1 || mode == 18 ? 62 : 32, initial, max_len, mode != 1 && mode != 18);
  lv_obj_t* h = small(body, hint && hint[0] ? hint : "Turn to pick \xC2\xB7 press to add \xC2\xB7 hold to delete", C_TXT2);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  make_wheel(root, mode == 5 || mode == 7 || mode == 9);
  update_count();
}

// =====================================================================
// screens
// =====================================================================
// Live radio values on Home (updated in loop() without rebuilding, so focus isn't disturbed).
static lv_obj_t* g_noise_lbl = nullptr;
static lv_obj_t* g_rx_lbl = nullptr;
static int g_noise_shown = 1, g_rx_shown = 1;
static lv_obj_t* g_spark_nf = nullptr;   // Home: noise history
static SparkCtx g_spark_nf_ctx;
static void radio_refresh_labels(float bw) {
  if (g_noise_lbl) {
    int nf = noise_floor_dbm();
    if (nf != g_noise_shown) {
      g_noise_shown = nf;
      char b[16]; fmt_dbm(b, sizeof(b), nf, true);
      lv_label_set_text(g_noise_lbl, b);
      lv_obj_set_style_text_color(g_noise_lbl, lv_color_hex(noise_color(nf, bw)), 0);
    }
  }
  if (g_rx_lbl) {
    float r = radio_driver.getLastRSSI();
    int v = r < -0.5f ? (int)(r - 0.5f) : 0;
    if (v != g_rx_shown) {
      g_rx_shown = v;
      char b[16]; fmt_dbm(b, sizeof(b), v, true);
      lv_label_set_text(g_rx_lbl, b);
    }
  }
}

void UITask::buildHome() {
  int unread = totalUnread();
  lv_obj_t* root = screen_root(true, SydScreen::Home, unread);

  // status line
  lv_obj_t* sb = row(root, 20, 5);
  lv_obj_set_style_pad_top(sb, DPS(3), 0);
  title_line(19, true);
  lv_obj_t* nm = label(sb, _node_prefs->node_name, &F12B, C_TXT);
  lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
  lv_obj_set_style_max_width(nm, DPS(SW() - 170), 0);   // 150 on the pocket
  spacer(sb);
  if (regionName()[0]) {   // floods are scoped to a region
    label(sb, I_TOWER, &icons_14, C_ACCENT);
    lv_obj_t* rl = small(sb, regionName(), C_ACCENT);
    lv_label_set_long_mode(rl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(rl, DPS(60), 0);
  }
  if (repeatOn()) {   // client repeat on: green icon + count forwarded
    label(sb, I_SYNC, &icons_14, C_GREEN);
    char rt[16]; snprintf(rt, sizeof(rt), "%lu", (unsigned long)repeatCount());
    if (repeatCount()) small(sb, rt, C_GREEN);
  }
  bool conn = bleConnected();
  if (isBluetoothEnabled()) label(sb, I_BT, &icons_14, conn ? C_ACCENT : C_TXT3);
  uint16_t mv = getBattMilliVolts();
  int pct = batt_percent(mv);
  char b[16]; snprintf(b, sizeof(b), "%d%%", pct);
  small(sb, b, C_TXT2);
  label(sb, I_BATT[pct > 87 ? 4 : pct > 62 ? 3 : pct > 37 ? 2 : pct > 12 ? 1 : 0], &icons_14, pct > 20 ? C_GREEN : C_RED);
  bool short_scr = SH() < 150;   // e-paper, 128 px

  lv_obj_t* main = row(root, 1, 8);
  lv_obj_set_flex_grow(main, 1);
  lv_obj_set_flex_align(main, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  // left: watch face
  bool narrow = SW() < 310;   // e-paper 296 px: the stats column needs the room (the clock is ~111 px there)
  lv_obj_t* left = col(main, narrow ? 116 : 132, LV_SIZE_CONTENT, 1);
  char hm[12]; const char* ap;   // 12-hour: AM/PM goes in front of the date (the column is full)
  fmt_hm_parts(clock_valid() ? now_epoch() : 0, hm, sizeof(hm), &ap);
  lv_obj_t* clk = label(left, hm, &inter_46b, the_mesh.clock_trusted ? C_TXT : C_TXT3);
  lv_obj_set_style_text_letter_space(clk, -2, 0);   // "08:08" is ~139 px at 46 px; keep it inside the column
  char date[40];
  if (clock_valid()) {
    static const char* WD[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char* MO[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    struct tm tm; local_tm(now_epoch(), &tm);
    snprintf(date, sizeof(date), "%s%s%s, %d %s", ap, *ap ? " \xC2\xB7 " : "", WD[tm.tm_wday], tm.tm_mday, MO[tm.tm_mon]);
  } else snprintf(date, sizeof(date), "Clock not set");
  label(left, date, &F12, C_TXT2);
  if (clock_valid() && !the_mesh.clock_trusted) small(left, "time not confirmed", C_AMBER_TXT);
  {   // what came back from the last advert (the Activity log, in Settings, has more)
    char as[80];
    if (advertStatus(as, sizeof(as))) {
      lv_obj_t* al = label(left, as + strlen("Last "), &F10, C_TXT2);   // "Advert 19:42 · flood · heard 3 repeats"
      lv_obj_set_style_text_font(al, &inter_10, 0);
      lv_label_set_long_mode(al, LV_LABEL_LONG_WRAP);
      lv_obj_set_width(al, lv_pct(100));
      lv_obj_set_style_pad_top(al, DPS(3), 0);
    }
  }
  if (isBluetoothEnabled() && !conn) {
    char pin[32]; snprintf(pin, sizeof(pin), I_BT " PIN %06lu", (unsigned long)the_mesh.getBLEPin());
    lv_obj_t* pl = label(left, pin, &F12, C_ACCENT);
    lv_obj_set_style_pad_top(pl, DPS(SH() < 150 ? -3 : 3), 0);   // e-paper: tucked under the date, clear of the bottom line
  }

  // right: unread, stats, advert
  lv_obj_t* right = col(main, 1, LV_SIZE_CONTENT, 5);
  lv_obj_set_flex_grow(right, 1);
  lv_obj_t* card = row(right, short_scr ? 26 : 32, 6);
  lv_obj_set_style_radius(card, DPS(8), 0);
  lv_obj_set_style_pad_hor(card, DPS(8), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  if (unread > 0) {
    lv_obj_set_style_bg_color(card, lv_color_hex(C_AMBER_BG), 0);
    focusable(card, nav_cb, (void*)(intptr_t)SydScreen::Chats);
    lv_group_focus_obj(card);   // unread first; otherwise focus stays on the Home rail icon
    lv_obj_t* n = box(card, 20, 20, C_AMBER, 10);
    char nb[8]; snprintf(nb, sizeof(nb), "%d", unread > 99 ? 99 : unread);
    lv_obj_center(label(n, nb, &F12B, C_AMBER_INK));
    char who[48] = "";
    for (int i = 0; i < SYD_MAX_CONVS; i++) {
      if (_convs[i].used && _convs[i].unread) {
        if (who[0]) strncat(who, ", ", sizeof(who) - strlen(who) - 1);
        strncat(who, _convs[i].name, sizeof(who) - strlen(who) - 1);
      }
    }
    lv_obj_t* wl = label(card, who, &F12B, C_AMBER_TXT);
    lv_label_set_long_mode(wl, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(wl, 1);
  } else {
    lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
    small(card, "No new messages", C_TXT3);
  }

  int nheard = 0;
  if (clock_valid()) {
    uint32_t since = now_epoch() - 86400UL;
    for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots(); i++) {
      ContactInfo ci;
      if (the_mesh.getContactByIdx(i, ci) && ci.name[0] && ci.lastmod >= since) nheard++;
    }
  }
  // stats: one compact card (the right column is ~116 px wide)
  lv_obj_t* stats = col(right, lv_pct(100), LV_SIZE_CONTENT, 2);
  lv_obj_set_style_bg_color(stats, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(stats, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(stats, DPS(8), 0);
  lv_obj_set_style_pad_hor(stats, DPS(narrow ? 5 : 7), 0);
  lv_obj_set_style_pad_ver(stats, DPS(5), 0);
  char heard[16], rx[16], nfs[16];
  if (clock_valid()) snprintf(heard, sizeof(heard), "%d", nheard); else snprintf(heard, sizeof(heard), "--");
  float rssi = radio_driver.getLastRSSI();
  fmt_dbm(rx, sizeof(rx), rssi < -0.5f ? (int)(rssi - 0.5f) : 0, true);
  int nf = noise_floor_dbm();
  fmt_dbm(nfs, sizeof(nfs), nf, true);
  const char* sk[3] = { "Heard 24h", "Last RX", "Noise" };
  const char* sv[3] = { heard, rx, nfs };
  for (int i = 0; i < 3; i++) {
    lv_obj_t* r = row(stats, 15, 4);   // 3 rows: keeps the right column within 172 px
    small(r, sk[i], C_TXT2);
    if (i == 2) {   // noise history between the caption and the value
      g_spark_nf_ctx.s = &_noise_hist; g_spark_nf_ctx.kind = SPARK_NOISE; g_spark_nf_ctx.bw = _node_prefs->bw;
      g_spark_nf = sparkline(r, &g_spark_nf_ctx, 9);
      lv_obj_set_width(g_spark_nf, 1);
      lv_obj_set_flex_grow(g_spark_nf, 1);
    } else spacer(r);
    lv_obj_t* vl = label(r, sv[i], &F12B, i == 2 ? noise_color(nf, _node_prefs->bw) : C_TXT);
    if (i == 1) g_rx_lbl = vl;
    if (i == 2) { g_noise_lbl = vl; g_noise_shown = nf; }
  }

  // (No advert button: Contacts -> the tower icon -> Share my contact sends it, nearby or to the whole mesh.)

  // radio parameters
  char bw[12];
  float bwv = _node_prefs->bw;
  if (bwv == (int)bwv) snprintf(bw, sizeof(bw), "%d", (int)bwv); else snprintf(bw, sizeof(bw), "%.1f", bwv);
  char rp[64];
  snprintf(rp, sizeof(rp), "%.3f MHz \xC2\xB7 BW%s \xC2\xB7 SF%u \xC2\xB7 CR%u \xC2\xB7 %ddBm",
           _node_prefs->freq, bw, _node_prefs->sf, _node_prefs->cr, _node_prefs->tx_power_dbm);
  lv_obj_t* rl = small(root, rp, C_TXT3);
  lv_obj_set_style_pad_bottom(rl, DPS(4), 0);
}

static void conv_click_cb(lv_event_t* e) { g_ui->openConversation((int)(intptr_t)lv_event_get_user_data(e)); }

void UITask::buildChats() {
  refreshChannels();
  lv_obj_t* root = screen_root(true, SydScreen::Chats, totalUnread());
  lv_obj_t* hd = header(root, "Chats", false);
  char hm[12]; fmt_hm(clock_valid() ? now_epoch() : 0, hm, sizeof(hm));
  small(hd, hm, C_TXT2);
  lv_obj_t* plus = icon_btn(hd, I_PLUS, 28, 22, nav_cb, (void*)(intptr_t)SydScreen::ChannelName);

  lv_obj_t* list = col(root, lv_pct(100), 1, 2);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);

  int order[SYD_MAX_CONVS], n = 0;
  for (int i = 0; i < SYD_MAX_CONVS; i++) if (_convs[i].used) order[n++] = i;
  for (int i = 1; i < n; i++) {
    int v = order[i], j = i - 1;
    while (j >= 0 && _convs[order[j]].last_ts < _convs[v].last_ts) { order[j + 1] = order[j]; j--; }
    order[j + 1] = v;
  }
  if (n == 0) {
    lv_obj_t* e = label(list, "No chats yet. Add a channel with +,\nor open a contact.", &F12, C_TXT3);
    lv_obj_set_style_pad_top(e, DPS(16), 0);
  }
  lv_obj_t* first = nullptr;
  for (int i = 0; i < n; i++) {
    const SydConv& c = _convs[order[i]];
    lv_obj_t* r = row(list, 34, 7);
    if (!first) first = r;
    lv_obj_set_style_pad_hor(r, DPS(5), 0);
    lv_obj_set_style_radius(r, DPS(8), 0);
    if (c.unread) { lv_obj_set_style_bg_color(r, lv_color_hex(C_CARD), 0); lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0); }
    focusable(r, conv_click_cb, (void*)(intptr_t)order[i]);
    on_hold(r, [](lv_event_t* e) { clear_chat_modal((int)(intptr_t)lv_event_get_user_data(e), true); }, (void*)(intptr_t)order[i]);
    avatar(r, 24, c.name, false, c.is_channel);
    lv_obj_t* tc = col(r, 1, LV_SIZE_CONTENT, 0);
    lv_obj_set_flex_grow(tc, 1);
    lv_obj_t* nm = label(tc, c.name, &F12B, c.muted ? C_TXT3 : C_TXT);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_width(nm, lv_pct(100));
    lv_obj_t* last = small(tc, c.last[0] ? c.last : (c.is_channel ? "Channel" : "No messages"), C_TXT2);
    lv_label_set_long_mode(last, LV_LABEL_LONG_DOT);
    lv_obj_set_width(last, lv_pct(100));
    lv_obj_t* rc = col(r, LV_SIZE_CONTENT, LV_SIZE_CONTENT, 2);
    lv_obj_set_flex_align(rc, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    char w[12]; fmt_when(c.last_ts, w, sizeof(w));
    small(rc, w, c.unread ? C_AMBER_TXT : C_TXT3);
    if (c.unread) badge(rc, c.unread);
    else if (c.muted) small(rc, "muted", C_TXT3);
  }
  // start on the newest chat, or on + when there are none
  lv_group_focus_obj(first ? first : plus);
}

void UITask::buildConversation() {
  if (_open_conv < 0) { show(SydScreen::Chats); return; }
  const SydConv& c = _convs[_open_conv];
  lv_obj_t* root = screen_root();

  lv_obj_t* hd = header(root, c.name, true);
  char sub[40];
  if (c.is_channel) snprintf(sub, sizeof(sub), "channel");
  else {
    ContactInfo* ci = the_mesh.lookupContactByPubKey(c.pub_prefix, 6);
    if (ci) route_text(*ci, sub, sizeof(sub)); else snprintf(sub, sizeof(sub), "flood");
  }
  lv_obj_t* sl = small(hd, sub, c.is_channel ? C_TXT2 : C_GREEN);
  lv_label_set_long_mode(sl, LV_LABEL_LONG_DOT);
  lv_obj_set_style_max_width(sl, DPS(SW() - 210), 0);   // 110 on the pocket

  lv_obj_t* list = col(root, lv_pct(100), 1, 4);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);

  int shown = 0;
  const lv_coord_t BW = SW() - 106;   // max bubble text width (214 on the pocket)
  const int VIEW = 40;                // newest messages shown (older ones stay in the archive)
  int hs[VIEW];
  int nh = convView(_open_conv, VIEW, hs, nullptr);
  for (int i = 0; i < nh; i++) {
    int slot = hs[i];
    const SydMsg* mp = msgAt(slot);
    if (!mp) continue;
    const SydMsg m = *mp;   // an archived message is a copy that the next msgAt() replaces
    shown++;
    lv_obj_t* wrap = row(list, LV_SIZE_CONTENT, 0);
    lv_obj_set_flex_align(wrap, m.out ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t* b = col(wrap, LV_SIZE_CONTENT, LV_SIZE_CONTENT, 1);
    lv_obj_set_style_bg_color(b, lv_color_hex(m.out ? C_OUT : C_CARD2), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    // The focus ring is a 2 px border, and a border takes room inside the object: on a bubble sized to
    // its text it grew the bubble and shifted the history. So the border is always there (transparent
    // until focused) and the padding is 2 px less, keeping the old size.
    lv_obj_set_style_border_width(b, DPS(2), 0);
    lv_obj_set_style_border_side(b, LV_BORDER_SIDE_FULL, 0);
    lv_obj_set_style_border_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_pad_hor(b, DPS(6), 0);
    lv_obj_set_style_pad_ver(b, DPS(2), 0);
    bool invite = !m.out && !c.is_channel && strncmp(m.text, INVITE_PREFIX, strlen(INVITE_PREFIX)) == 0;
    if (invite) focusable(b, [](lv_event_t* e) {
                            const SydMsg* im = g_ui->msgAt((int)(intptr_t)lv_event_get_user_data(e));
                            if (im) g_ui->joinChannelFromText(im->text); },
                          (void*)(intptr_t)slot, F_RING);
    else focusable(b, [](lv_event_t* e) { msg_menu((int)(intptr_t)lv_event_get_user_data(e)); },
                   (void*)(intptr_t)slot, F_RING);   // focus scrolls the history; press: Details / Delete
    on_hold(b, [](lv_event_t* e) { msg_menu((int)(intptr_t)lv_event_get_user_data(e)); }, (void*)(intptr_t)slot);
    if (c.is_channel && !m.out && m.sender[0]) small(b, m.sender, C_ACCENT);
    if (c.is_channel && !m.out && mentionsMe(m.text)) {   // mentions us: amber outline (focus ring recolours it)
      lv_obj_set_style_border_color(b, lv_color_hex(C_AMBER), 0);
      lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
    }
    char fm[2 * SYD_MSG_LEN];
    bool rc = c.is_channel && fmtMentions(m.text, fm, sizeof(fm));
    const char* shown_txt = rc ? fm : m.text;
    lv_obj_t* t = label(b, shown_txt, &F12, C_TXT);
    if (rc) lv_label_set_recolor(t, true);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_point_t sz;
    lv_txt_get_size(&sz, shown_txt, &F12, 0, 0, LV_COORD_MAX, rc ? LV_TEXT_FLAG_RECOLOR : LV_TEXT_FLAG_NONE);
    lv_obj_set_width(t, LV_MIN(sz.x + 1, DP(BW)));   // sz is in real pixels
    char meta[56], hm[12]; fmt_hm(m.ts, hm, sizeof(hm));
    char st[44]; uint8_t tone; msgMeta(m, st, sizeof(st), tone);   // how far it got (core/Relays.cpp)
    if (!m.out && invite) snprintf(meta, sizeof(meta), "%s \xC2\xB7 press to join", hm);
    else if (st[0]) snprintf(meta, sizeof(meta), "%s \xC2\xB7 %s", hm, st);
    else snprintf(meta, sizeof(meta), "%s", hm);
    small(b, meta, m.out ? (tone == 2 ? C_RED : tone == 1 ? C_AMBER_TXT : C_OUT_META) : invite ? C_ACCENT : C_TXT3);
  }
  if (!shown) {
    lv_obj_t* e = label(list, c.is_channel ? "No messages on this channel yet" : "Say hello \xE2\x80\x94 messages appear here", &F12, C_TXT3);
    lv_obj_set_style_pad_top(e, DPS(12), 0);
  }

  // actions at the end of the history: focus starts here (newest)
  lv_obj_t* acts = row(list, 30, 6);
  lv_obj_set_flex_align(acts, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  if (shown) btn(acts, "Clear", 56, 26, C_CARD2, C_TXT2, [](lv_event_t* e) { clear_chat_modal(g_ui->openConvIdx()); });
  if (c.is_channel) {
    ChannelDetails cd;
    bool pub = the_mesh.getChannel(c.chan_idx, cd) && channelIsPublic(cd);
    btn(acts, pub ? "Info" : "Key / share", pub ? 56 : 96, 26, C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->openChannelInfo(); });
  }
  lv_obj_t* reply = btn(acts, I_SEND "  Reply", 96, 26, C_ACCENT, C_ACC_INK,
                        [](lv_event_t* e) { g_typing = false; g_ui->show(SydScreen::Compose); });
  lv_group_focus_obj(reply);
}

// Compose: quick replies first; "Type..." opens the character wheel.
void UITask::buildCompose() {
  if (_open_conv < 0) { show(SydScreen::Chats); return; }
  const SydConv& c = _convs[_open_conv];
  char pre[36]; replyPrefix(pre, sizeof(pre));
  if (g_typing) {
    char t[48]; snprintf(t, sizeof(t), "To %s", _reply_to[0] ? _reply_to : c.name);
    input_screen(t, pre, 140, 1, "");
    return;
  }
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Reply to %s", _reply_to[0] ? _reply_to : c.name);
  header(root, t, true);
  lv_obj_t* grid = box(root, lv_pct(100), 1, 0, 0, false);
  lv_obj_set_flex_grow(grid, 1);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(grid, DPS(6), 0);
  lv_obj_set_style_pad_row(grid, DPS(5), 0);
  lv_obj_set_style_pad_bottom(grid, DPS(6), 0);
  scroll_list(grid);   // follows the focus
  lv_coord_t w = (SW() - 2 * PAD_X - 6) / 2;
  lv_obj_t* first = btn(grid, I_CHAT "  Type\xE2\x80\xA6", w, 29, C_ACCENT, C_ACC_INK,
                        [](lv_event_t* e) { g_typing = true; g_ui->show(SydScreen::Compose); });
  for (int i = 0; i < QUICK_REPLIES_N; i++) {
    const char* q = QUICK_REPLIES[i];
    lv_obj_t* qb = btn(grid, q, w, 29, C_CARD2, C_TXT, [](lv_event_t* e) {
                         static char msg[SYD_MSG_LEN];   // with the mention when replying
                         int k = g_ui->replyPrefix(msg, sizeof(msg));
                         snprintf(msg + k, sizeof(msg) - k, "%s", (const char*)lv_event_get_user_data(e));
                         g_ui->sendCompose(msg);
                       }, (void*)q, &F12);
    if (openConvIsDm()) on_hold(qb, [](lv_event_t* e) { route_modal((const char*)lv_event_get_user_data(e)); }, (void*)q);
  }
  lv_group_focus_obj(first);
}

void UITask::buildContactSearch() {
  input_screen("Find contact", _ct_search, 20, 11, "Part of a name, or key hex start (3a7f). Empty = all.");
}

void UITask::buildRegionName() {
  input_screen("Region", regionName(), 29, 10, "Floods carry this region; region repeaters pass only allowed ones. Empty = none.");
}

void UITask::buildEditName() {
  input_screen("Node name", _node_prefs->node_name, 31, 2, "");
}

void UITask::buildLogin() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  char t[48]; snprintf(t, sizeof(t), "Log in to %s", ci ? ci->name : "node");
  input_screen(t, "", sizeof(_admin_pw) - 1, 3,
               _login_msg[0] ? _login_msg : "Admin password (shown while typing). Empty = guest.");
}

void UITask::buildCliInput() {
  input_screen("Command", "", 120, 4, "e.g. ver, clock, neighbors, get radio, set tx 22");
}

void UITask::buildPathInput() {
  char cur[64] = ""; size_t len = 0;
  for (int i = 0; i < _pe_n && len < sizeof(cur) - 10; i++) {
    if (i) cur[len++] = ' ';
    for (int b = 0; b < _pe_hsz; b++) len += snprintf(cur + len, sizeof(cur) - len, "%02x", _pe_path[i][b]);
  }
  cur[len] = 0;
  input_screen("Route IDs", cur, 60, 5, "Hex IDs in order, spaces between: a3 5f 1c. Empty = direct.");
}

void UITask::buildChannelName() {
  input_screen("New channel: name", "", 31, 6, "#name joins a public hashtag channel (# is first in #+=). Other names: private, key next.");
}

void UITask::buildChannelKey() {
  char t[48]; snprintf(t, sizeof(t), "Key for %s", _new_ch_name);
  input_screen(t, "", 60, 7, "32 hex digits. Empty = new private channel with a random key.");
}

static void contact_click_cb(lv_event_t* e) { g_ui->openContact((int)(intptr_t)lv_event_get_user_data(e)); }

void UITask::buildContacts() {
  lv_obj_t* root = screen_root(true, SydScreen::Contacts, totalUnread());
  lv_obj_t* hd = header(root, "Contacts", false);
  static const char* FN[] = { "All", "People", "Repeaters" };
  lv_obj_t* fb = box(hd, LV_SIZE_CONTENT, 22, C_CARD2, 11);
  lv_obj_set_style_pad_hor(fb, DPS(9), 0);
  focusable(fb, [](lv_event_t* e) {               // press cycles All -> People -> Repeaters
    int* f = (int*)lv_event_get_user_data(e);
    g_ui->setContactFilter((*f + 1) % 3);
  }, &_contact_filter);
  lv_obj_center(small(fb, FN[_contact_filter], C_ACCENT));
  on_hold(fb, [](lv_event_t* e) { g_ui->setContactFilter(0); g_ui->show(SydScreen::ContactSearch); });   // hold: find
  icon_btn(hd, I_TOWER, 28, 22, [](lv_event_t* e) { share_me_modal(); }, nullptr);
  lv_obj_t* plus = icon_btn(hd, I_PLUS, 28, 22, nav_cb, (void*)(intptr_t)SydScreen::ContactName);

  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);
  lv_obj_t* clear = nullptr;
  if (_ct_search[0]) {   // active search: press to clear
    clear = row(list, 22, 5);
    lv_obj_set_style_pad_hor(clear, DPS(5), 0);
    lv_obj_set_style_radius(clear, DPS(6), 0);
    focusable(clear, [](lv_event_t* e) { g_ui->setContactSearch(""); });
    char q[48]; snprintf(q, sizeof(q), "Matching \xE2\x80\x9C%s\xE2\x80\x9D \xC2\xB7 press to clear", _ct_search);
    lv_obj_t* ql = small(clear, q, C_ACCENT);
    lv_label_set_long_mode(ql, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(ql, 1);
  }

  const int CAP = 24;
  static int idx[CAP]; static uint64_t mod[CAP];   // sort key: favourite, then last heard
  int n = 0;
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
    lv_obj_t* e = label(list, _ct_search[0] ? "No contact matches." : "Nobody heard yet. Share your contact (the tower icon above).", &F12, C_TXT3);
    lv_obj_set_style_pad_top(e, DPS(16), 0);
  }
  lv_obj_t* first = nullptr;
  for (int i = 0; i < n; i++) {
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(idx[i], ci)) continue;
    lv_obj_t* r = row(list, 32, 7);
    lv_obj_set_style_pad_hor(r, DPS(5), 0);
    focusable(r, contact_click_cb, (void*)(intptr_t)idx[i]);
    on_hold(r, [](lv_event_t* e) { g_ui->messageContact((int)(intptr_t)lv_event_get_user_data(e)); }, (void*)(intptr_t)idx[i]);
    if (!first) first = r;
    bool person = ci.type == ADV_TYPE_CHAT;
    avatar(r, 22, ci.name, !person, false);
    lv_obj_t* tc = col(r, 1, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(tc, 1);
    bool fav = ci.flags & 0x01;
    lv_obj_t* nm = label(tc, ci.name, &F12B, fav ? C_AMBER_TXT : C_TXT);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_width(nm, lv_pct(100));
    const char* kind = ci.type == ADV_TYPE_REPEATER ? "Repeater \xC2\xB7 " : ci.type == ADV_TYPE_ROOM ? "Room \xC2\xB7 " : ci.type == ADV_TYPE_SENSOR ? "Sensor \xC2\xB7 " : "";
    char route[40], meta[56];
    route_text(ci, route, sizeof(route));
    snprintf(meta, sizeof(meta), "%s%s%s%s", fav ? "Favourite \xC2\xB7 " : "", isIgnored(ci.id.pub_key) ? "Ignored \xC2\xB7 " : "", kind, route);
    lv_obj_t* ml = small(tc, meta, C_TXT2);
    lv_label_set_long_mode(ml, LV_LABEL_LONG_DOT);
    lv_obj_set_width(ml, lv_pct(100));
    char ago[12]; fmt_ago(ci.lastmod, ago, sizeof(ago));
    small(r, ago, C_TXT3);
  }
  lv_group_focus_obj(first ? first : clear ? clear : plus);
}

void UITask::buildContactDetail() {
  ContactInfo* cp = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!cp) { show(SydScreen::Contacts); return; }
  ContactInfo ci = *cp;
  lv_obj_t* root = screen_root();
  bool person = ci.type == ADV_TYPE_CHAT;
  bool node = ci.type == ADV_TYPE_REPEATER || ci.type == ADV_TYPE_ROOM;
  lv_obj_t* hd = header(root, ci.name, true);
  if (_login_pending && memcmp(_admin_pub, ci.id.pub_key, 6) == 0)   // in the header's subtitle until the reply
    small(hd, ci.type == ADV_TYPE_ROOM ? "Joining\xE2\x80\xA6" : "Logging in\xE2\x80\xA6", C_ACCENT);
  else
  small(hd, ci.type == ADV_TYPE_REPEATER ? "Repeater" : ci.type == ADV_TYPE_ROOM ? "Room server" : ci.type == ADV_TYPE_SENSOR ? "Sensor" : "Person", C_TXT2);

  // A short screen (e-paper, 128 px) can't fit the facts beside the buttons: one scrolling column instead, the
  // facts compact (key and value on a line) above the buttons, so focus scrolls everything into view.
  bool stack = SH() < 150;
  lv_obj_t* body = stack ? col(root, lv_pct(100), 1, 5) : row(root, 1, 8);
  lv_obj_set_flex_grow(body, 1);
  if (stack) scroll_list(body);
  else lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_bottom(body, DPS(6), 0);

  // facts
  lv_obj_t* card = stack ? col(body, lv_pct(100), LV_SIZE_CONTENT, 0) : col(body, 120, lv_pct(100), 1);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(8), 0);
  lv_obj_set_style_pad_all(card, DPS(6), 0);
  char route[48]; route_text(ci, route, sizeof(route));
  char ago[16]; fmt_ago(ci.lastmod, ago, sizeof(ago));
  char key[20]; snprintf(key, sizeof(key), "%02X%02X%02X%02X", ci.id.pub_key[0], ci.id.pub_key[1], ci.id.pub_key[2], ci.id.pub_key[3]);
  char heard[64], fe[40];   // last heard + the node's frequency error (radios that measure it)
  snprintf(heard, sizeof(heard), "%s", ago[0] ? ago : "\xE2\x80\x94");
  if (freqError(ci.id.pub_key, fe, sizeof(fe), true)) snprintf(heard + strlen(heard), sizeof(heard) - strlen(heard), " \xC2\xB7 %s", fe);
  const char* ks[] = { "Key", "Route", "Last heard", "Ping" };
  const char* vs[] = { key, route, heard, _ping_result[0] ? _ping_result : "\xE2\x80\x94" };
  for (int i = 0; i < (node ? 4 : 3); i++) {   // Ping: repeaters / rooms (others have Telemetry)
    if (stack) {   // "Key  1A2B3C4D" on one line; the ping result wraps under its caption's width
      lv_obj_t* r = row(card, LV_SIZE_CONTENT, 4);
      lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
      lv_obj_t* k = small(r, ks[i], C_TXT3);
      lv_obj_set_width(k, DPS(64));
      lv_obj_t* v = label(r, vs[i], &F12, i == 3 && _ping_result[0] ? C_ACCENT : C_TXT);
      lv_label_set_long_mode(v, i == 3 ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
      lv_obj_set_width(v, 1);
      lv_obj_set_flex_grow(v, 1);
      continue;
    }
    small(card, ks[i], C_TXT3);
    lv_obj_t* v = label(card, vs[i], &F12, i == 3 && _ping_result[0] ? C_ACCENT : C_TXT);
    lv_label_set_long_mode(v, i == 3 ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);   // ping: RTT, SNRs, freq error
    lv_obj_set_width(v, lv_pct(100));
  }
  static char note[SYD_NOTE_LEN];   // (off the stack)
  bool has_note = contactNote(ci.id.pub_key, note, sizeof(note));
  if (has_note) {
    if (!stack) scroll_list(card);   // a long note scrolls inside the facts (stacked: with the whole column)
    small(card, "Notes", C_TXT3);
    lv_obj_t* v = label(card, note, &F12, C_TXT);
    lv_label_set_long_mode(v, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(v, lv_pct(100));
  }

  // actions: 2-column grid
  lv_obj_t* grid = box(body, stack ? lv_pct(100) : 1, LV_SIZE_CONTENT, 0, 0, false);
  if (!stack) lv_obj_set_flex_grow(grid, 1);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(grid, DPS(5), 0);
  lv_obj_set_style_pad_row(grid, DPS(5), 0);
  const lv_coord_t W = 75, H = 27;
  lv_obj_t* first = nullptr;
  auto add = [&](const char* t, uint32_t bg, uint32_t fg, lv_event_cb_t cb) {
    lv_obj_t* b = btn(grid, t, W, H, bg, fg, cb, nullptr, &F12);
    if (!first) first = b;
  };
  if (person) add("Message", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->contactMessage(); });
  if (ci.type == ADV_TYPE_ROOM) add("Open room", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->contactMessage(); });   // joins, then its chat
  if (node) {
    add("Status", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Status); });
    add("Console", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Console); });
    if (ci.type == ADV_TYPE_REPEATER) {
      add("Neighbors", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Neighbors); });
      add("Advert", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->repeaterAdvert(); });
    }
  }
  if (node) add("Ping", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->contactPing(); });
  else add("Telemetry", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->telemetryOpen(); });
  if (!node && ci.type != ADV_TYPE_SENSOR) add("Can see me", C_CARD2, C_TXT, [](lv_event_t* e) { perms_modal(); });   // their telemetry permissions (sensors never ask)
                                                                                     // (repeaters and rooms never ask)
  add(has_note ? "Edit note" : "Add note", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->show(SydScreen::ContactNote); });
  add("Reset path", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->contactResetPath(); });
  add("Edit path", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->pathEditOpen(); });
  if (_delete_armed) add("Confirm", 0x5A1F1F, C_RED, [](lv_event_t* e) { g_ui->contactDelete(); });
  else add("Delete", C_CARD2, C_RED, [](lv_event_t* e) { g_ui->contactDelete(); });
  if (ci.flags & 0x01) add("Unfavourite", 0x3A2E12, C_AMBER_TXT, [](lv_event_t* e) { g_ui->toggleFavourite(); });
  else add("Favourite", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->toggleFavourite(); });
  if (isIgnored(ci.id.pub_key)) add("Unignore", 0x3A2E12, C_AMBER_TXT, [](lv_event_t* e) { g_ui->toggleIgnore(); });
  else add("Ignore", C_CARD2, C_TXT2, [](lv_event_t* e) { g_ui->toggleIgnore(); });
  if ((node || ci.type == ADV_TYPE_SENSOR) && (hasSavedPassword(ci.id.pub_key) || isAdminFor(ci.id.pub_key)))   // (sensors log in too)
    add(hasSavedPassword(ci.id.pub_key) ? "Forget pw" : "Log out", C_CARD2, C_TXT2, [](lv_event_t* e) { g_ui->forgetPassword(); });
  if (first) lv_group_focus_obj(first);
}

static void fmt_dur(uint32_t s, char* b, size_t n) {
  if (s >= 86400) snprintf(b, n, "%lud %luh", (unsigned long)(s / 86400), (unsigned long)(s % 86400 / 3600));
  else if (s >= 3600) snprintf(b, n, "%luh %lum", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
  else snprintf(b, n, "%lum %lus", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

void UITask::buildTelemetry() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  lv_obj_t* hd = header(root, ci ? ci->name : "Telemetry", true);
  lv_obj_t* rb = icon_btn(hd, I_SYNC, 28, 22, [](lv_event_t* e) { g_ui->requestTelemetry(); }, nullptr);
  lv_group_focus_obj(rb);
  lv_obj_t* body = col(root, lv_pct(100), 1, 2);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  if (_tm_state != 2) {
    lv_obj_t* l = label(body, _tm_state == 1 ? "Asking for telemetry\xE2\x80\xA6"
                            : _tm_state == 3 ? "No reply: out of reach, or they don't share telemetry."
                            : _tm_state == 4 ? "The request couldn't be sent." : "Press refresh to ask.", &F12, C_TXT2);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_pad_top(l, DPS(12), 0);
    return;
  }
  char k[32], v[48];
  auto add = [&](const char* kk, const char* vv) {
    lv_obj_t* r = row(body, 18, 6);
    lv_obj_t* kl = label(r, kk, &F12, C_TXT2);
    lv_obj_set_flex_grow(kl, 1);
    label(r, vv, &F12, C_TXT);
  };
  int n = snprintf(v, sizeof(v), "%lu.%lu s", _tm_rtt / 1000, (_tm_rtt % 1000) / 100);
  if (_tm_has_snr) snprintf(v + n, sizeof(v) - n, " \xC2\xB7 SNR %d dB", _tm_snr);
  add("Round trip", v);
  for (int i = 0; i + 2 <= _tm_len; ) {
    if (_tm_data[i] == 0) break;   // channel 0: the encryption's zero padding after the data
    char nm[24];
    int sz = meshsyd_lpp_item(_tm_data[i + 1], &_tm_data[i + 2], nm, sizeof(nm), v, sizeof(v));
    if (sz == 0 || i + 2 + sz > _tm_len) break;
    uint8_t ch = _tm_data[i];
    if (ch == 1 && _tm_data[i + 1] == 116) snprintf(nm, sizeof(nm), "Battery");
    if (ch > 1) snprintf(k, sizeof(k), "%s %u", nm, ch); else snprintf(k, sizeof(k), "%s", nm);
    add(k, v);
    i += 2 + sz;
  }
}

void UITask::buildStatus() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  lv_obj_t* hd = header(root, ci ? ci->name : "Status", true);
  char upd[32];
  if (_status_pending) snprintf(upd, sizeof(upd), "refreshing\xE2\x80\xA6");
  else if (_status_len >= 48) snprintf(upd, sizeof(upd), "%lus ago", (millis() - _status_at) / 1000);
  else upd[0] = 0;
  small(hd, upd, C_TXT3);
  lv_obj_t* rb = icon_btn(hd, I_SYNC, 28, 22, [](lv_event_t* e) { g_ui->requestStatus(); }, nullptr);
  lv_group_focus_obj(rb);

  lv_obj_t* body = box(root, lv_pct(100), 1, 0, 0, false);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(body, DPS(4), 0);
  lv_obj_set_style_pad_row(body, DPS(4), 0);
  if (_status_len < 48) {
    lv_obj_t* l = label(body, _status_pending ? "Requesting status\xE2\x80\xA6" : "No status yet \xE2\x80\x94 press refresh", &F12, C_TXT2);
    lv_obj_set_style_pad_top(l, DPS(16), 0);
    return;
  }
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
                        "Packets in", "Packets out", "Sent fl/dir", "Recv fl/dir", "Dups dir/fl", "Err \xC2\xB7 queue" };
  lv_coord_t w = (SW() - 2 * PAD_X - 8) / 3;
  for (int i = 0; i < 12; i++) {
    lv_obj_t* c = col(body, w, 31, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, DPS(6), 0);
    lv_obj_set_style_pad_hor(c, DPS(6), 0);
    lv_obj_set_style_pad_top(c, DPS(2), 0);
    small(c, k[i], C_TXT2);
    lv_obj_t* vl = label(c, v[i], &F12B, C_TXT);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(vl, lv_pct(100));
  }
}

static void cli_chip_cb(lv_event_t* e) { g_ui->sendCli((const char*)lv_event_get_user_data(e)); }

void UITask::buildConsole() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Console \xC2\xB7 %s", ci ? ci->name : "");
  header(root, t, true);

  // log: press to scroll it with the knob (amber ring), press again to leave
  lv_obj_t* log = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(log, 1);
  lv_obj_set_style_bg_color(log, lv_color_hex(0x080B10), 0);
  lv_obj_set_style_bg_opa(log, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(log, DPS(6), 0);
  lv_obj_set_style_pad_all(log, DPS(5), 0);
  scroll_list(log);
  lv_obj_add_style(log, &st_ring, LV_STATE_FOCUSED);
  lv_obj_set_style_border_color(log, lv_color_hex(C_AMBER), LV_STATE_FOCUSED | LV_STATE_EDITED);
  lv_obj_add_flag(log, LV_OBJ_FLAG_CLICKABLE);
  lv_group_add_obj(g_grp, log);
  lv_obj_add_event_cb(log, [](lv_event_t* e) { lv_group_set_editing(g_grp, false); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* last = nullptr;
  if (!_console || !_console[0]) {
    last = label(log, "Run a command on this node. Replies appear here.", &F12, C_TXT3);
  } else {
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
      if (cmd) lv_obj_set_style_pad_top(l, DPS(3), 0);
      last = l;
      p += n + (nl ? 1 : 0);
    }
    if (_cli_pending) last = label(log, "\xE2\x80\xA6", &F12, C_TXT3);
  }

  lv_obj_t* chips = row(root, 32, 5);
  lv_obj_set_style_pad_bottom(chips, DPS(4), 0);
  lv_obj_add_flag(chips, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(chips, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(chips, LV_SCROLLBAR_MODE_OFF);
  lv_obj_t* type = box(chips, LV_SIZE_CONTENT, 24, C_ACCENT, 12);
  lv_obj_set_style_pad_hor(type, DPS(10), 0);
  focusable(type, nav_cb, (void*)(intptr_t)SydScreen::CliInput, F_RING_W);
  lv_obj_center(label(type, "Type\xE2\x80\xA6", &F12B, C_ACC_INK));
  static const char* CMDS[] = { "ver", "clock", "neighbors", "get radio", "advert", "clock sync" };
  for (auto c : CMDS) {
    lv_obj_t* b = box(chips, LV_SIZE_CONTENT, 24, C_CARD2, 12);
    lv_obj_set_style_pad_hor(b, DPS(10), 0);
    focusable(b, cli_chip_cb, (void*)c);
    lv_obj_center(label(b, c, &F12, C_TXT));
  }
  lv_group_focus_obj(type);
  if (last) { lv_obj_update_layout(log); lv_obj_scroll_to_view(last, LV_ANIM_OFF); }
}

static void pe_add_cb(lv_event_t* e) { g_ui->pathEditAdd((int)(intptr_t)lv_event_get_user_data(e)); }
static void pe_rm_cb(lv_event_t* e) { g_ui->pathEditRemove((int)(intptr_t)lv_event_get_user_data(e)); }

static lv_obj_t* chip(lv_obj_t* p, const char* text, uint32_t bg, uint32_t fg) {
  lv_obj_t* c = box(p, LV_SIZE_CONTENT, 22, bg, 11);
  lv_obj_set_style_pad_hor(c, DPS(8), 0);
  lv_obj_t* l = label(c, text, &F12, fg);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_style_max_width(l, DPS(100), 0);
  lv_obj_center(l);
  return c;
}

void UITask::buildPathEdit() {
  ContactInfo* cp = _pe_trace ? nullptr : the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!cp && !_pe_trace) { show(SydScreen::Contacts); return; }
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Route to %s", cp ? cp->name : "");
  header(root, _pe_trace ? "Trace route" : t, true);

  lv_obj_t* body = row(root, 1, 8);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_bottom(body, DPS(6), 0);

  // left: current route (press a hop to remove it) + save buttons
  lv_obj_t* left = col(body, 128, lv_pct(100), 5);
  lv_obj_t* rc = box(left, lv_pct(100), 1, C_CARD, 8);
  lv_obj_set_flex_grow(rc, 1);
  lv_obj_set_flex_flow(rc, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_flex_align(rc, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_all(rc, DPS(5), 0);
  lv_obj_set_style_pad_row(rc, DPS(4), 0);
  lv_obj_set_style_pad_column(rc, DPS(3), 0);
  scroll_list(rc);
  chip(rc, "You", C_ACC_SOFT, C_ACCENT);
  for (int i = 0; i < _pe_n; i++) {
    label(rc, I_RIGHT, &icons_14, C_TXT3);
    char nm[28];
    ContactInfo* r = the_mesh.lookupContactByPubKey(_pe_path[i], _pe_hsz);
    if (r && r->name[0]) snprintf(nm, sizeof(nm), "%s " I_CLOSE, r->name);
    else { char id[9]; hex_id(_pe_path[i], _pe_hsz, id, sizeof(id)); snprintf(nm, sizeof(nm), "%s " I_CLOSE, id); }
    focusable(chip(rc, nm, C_KEY, C_TXT), pe_rm_cb, (void*)(intptr_t)i);
  }
  label(rc, I_RIGHT, &icons_14, C_TXT3);
  if (_pe_trace) focusable(chip(rc, _trace_back ? "back" : "finish", C_ACC_SOFT, C_ACCENT),   // press: and back / finish
                           [](lv_event_t* e) { g_ui->traceToggleBack(); });
  else chip(rc, cp->name, C_CARD2, C_TXT);
  if (_pe_trace && _trace_result[0]) {
    lv_obj_t* res = small(rc, _trace_result, _trace_tag ? C_TXT2 : C_ACCENT);
    lv_label_set_long_mode(res, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(res, lv_pct(100));
  }
  lv_obj_t* bar = row(left, 26, 4);
  lv_obj_t* save;
  if (_pe_trace) {
    save = btn(bar, "Trace", 80, 26, C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->traceSend(); }, nullptr, &F12B);
    btn(bar, "IDs", 40, 26, C_CARD2, C_TXT, nav_cb, (void*)(intptr_t)SydScreen::PathInput, &F12);
  } else {
    save = btn(bar, "Save", 44, 26, C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->pathEditSave(false); }, nullptr, &F12B);
    btn(bar, "Flood", 42, 26, C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->pathEditSave(true); }, nullptr, &F12);
    btn(bar, "IDs", 34, 26, C_CARD2, C_TXT, nav_cb, (void*)(intptr_t)SydScreen::PathInput, &F12);
  }

  // right: repeaters to add, most recently heard first
  lv_obj_t* list = col(body, 1, lv_pct(100), 0);
  lv_obj_set_flex_grow(list, 1);
  scroll_list(list);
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
  if (!n) small(list, "No repeaters known yet", C_TXT3);
  for (int i = 0; i < n; i++) {
    ContactInfo r; the_mesh.getContactByIdx(idx[i], r);
    lv_obj_t* rw = row(list, 28, 6);
    lv_obj_set_style_pad_hor(rw, DPS(4), 0);
    focusable(rw, pe_add_cb, (void*)(intptr_t)idx[i]);
    label(rw, I_PLUS, &icons_14, C_ACCENT);
    lv_obj_t* nm = label(rw, r.name, &F12, (r.flags & 0x01) ? C_AMBER_TXT : C_TXT);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(nm, 1);
    char ago[12]; fmt_ago(r.lastmod, ago, sizeof(ago));
    small(rw, ago, C_TXT3);
  }
  lv_group_focus_obj(save);
}

void UITask::buildChannelInfo() {
  ChannelDetails cd;
  if (_info_chan < 0 || !the_mesh.getChannel(_info_chan, cd) || !cd.name[0]) { show(SydScreen::Chats); return; }
  lv_obj_t* root = screen_root();
  header(root, cd.name, true);
  lv_obj_t* body = row(root, 1, 10);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  bool pub = channelIsPublic(cd);
  lv_obj_t* left = col(body, 168, LV_SIZE_CONTENT, 4);
  small(left, "Channel key (hex):", C_TXT2);
  lv_obj_t* card = col(left, lv_pct(100), LV_SIZE_CONTENT, 2);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(8), 0);
  lv_obj_set_style_pad_all(card, DPS(7), 0);
  for (int line = 0; line < 2; line++) {
    char hx[40]; int n = 0;
    for (int i = 0; i < 8; i++) {
      n += snprintf(hx + n, sizeof(hx) - n, "%02x", cd.channel.secret[line * 8 + i]);
      if (i == 3) hx[n++] = ' ';
    }
    hx[n] = 0;
    label(card, hx, &F14, C_TXT);
  }
  lv_obj_t* h = small(left, pub ? "Public channel: anyone can join by its name." : "Share it only in direct messages, never in a channel.", C_TXT3);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  lv_obj_t* right = col(body, 1, LV_SIZE_CONTENT, 8);
  lv_obj_set_flex_grow(right, 1);
  lv_obj_set_style_pad_top(right, DPS(14), 0);
  lv_obj_t* sh = pub ? nullptr   // private channel only: send its key to a contact
                     : btn(right, "Share via DM", lv_pct(100), 30, C_ACCENT, C_ACC_INK, nav_cb, (void*)(intptr_t)SydScreen::SharePick);
  bool muted = convMuted(infoChanConv());   // no unread count, LED or wake; messages still kept
  btn(right, muted ? "Unmute" : "Mute", lv_pct(100), 30, C_CARD2, muted ? C_ACCENT : C_TXT2,
      [](lv_event_t* e) { g_ui->toggleMute(g_ui->infoChanConv()); });
  lv_obj_t* lv;
  if (_leave_armed) lv = btn(right, "Confirm leave", lv_pct(100), 30, 0x5A1F1F, C_RED, [](lv_event_t* e) { g_ui->leaveChannel(); });
  else lv = btn(right, "Leave", lv_pct(100), 30, C_CARD2, C_RED, [](lv_event_t* e) { g_ui->leaveChannel(); });
  lv_group_focus_obj(sh ? sh : lv);
}

void UITask::buildContactType() {
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s is a\xE2\x80\xA6", _new_ct_name);
  header(root, t, true);
  lv_obj_t* r = row(root, 1, 8);
  lv_obj_set_flex_grow(r, 1);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  struct T { const char* icon; const char* name; uint8_t type; } ts[] = {
    { I_USER, "Person", ADV_TYPE_CHAT }, { I_TOWER, "Repeater", ADV_TYPE_REPEATER }, { I_CHAT, "Room", ADV_TYPE_ROOM },
    { I_THERMO, "Sensor", ADV_TYPE_SENSOR } };
  for (auto& x : ts) {
    lv_obj_t* b = col(r, 66, 70, 4);   // four across even on the 296 px e-paper
    lv_obj_set_style_bg_color(b, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    focusable(b, [](lv_event_t* e) { g_ui->contactTypeChosen((uint8_t)(intptr_t)lv_event_get_user_data(e)); },
              (void*)(intptr_t)x.type);
    label(b, x.icon, &icons_18, C_ACCENT);
    label(b, x.name, &F12B, C_TXT);
  }
}

static void share_pick_cb(lv_event_t* e) { g_ui->shareChannelTo((int)(intptr_t)lv_event_get_user_data(e)); }

void UITask::buildSharePick() {
  ChannelDetails cd;
  if (!the_mesh.getChannel(_info_chan, cd)) { show(SydScreen::Chats); return; }
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Share %s with\xE2\x80\xA6", cd.name);
  lv_obj_t* hd = header(root, t, true);
  small(hd, "encrypted DM", C_TXT3);
  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);
  int shown = 0;
  for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots() && shown < 30; i++) {
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(i, ci) || !ci.name[0] || ci.type != ADV_TYPE_CHAT) continue;
    shown++;
    lv_obj_t* r = row(list, 30, 7);
    lv_obj_set_style_pad_hor(r, DPS(5), 0);
    focusable(r, share_pick_cb, (void*)(intptr_t)i);
    avatar(r, 22, ci.name, false, false);
    lv_obj_t* nm = label(r, ci.name, &F12B, C_TXT);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(nm, 1);
    label(r, I_SEND, &icons_14, C_ACCENT);
  }
  if (!shown) small(list, "No people in contacts yet", C_TXT3);
}

// ---- modals: overlay on the top layer; the focus group holds only the modal's controls ----
static lv_obj_t* modal_card(const char* title, lv_coord_t w) {
  close_modal();
  lv_group_remove_all_objs(g_grp);
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  epd_full();
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_t* card = col(g_modal, w, LV_SIZE_CONTENT, 6);
  lv_obj_center(card);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(10), 0);
  label(card, title, &F16B, C_TXT);
  return card;
}

static void share_me_modal() {
  lv_obj_t* card = modal_card("Share my contact", 230);
  small(card, "Sends your advert so others can add you.", C_TXT2);
  lv_obj_t* r = row(card, 32, 6);
  btn(r, "Nearby", 100, 30, C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->shareMe(false); });
  btn(r, "Whole mesh", 100, 30, C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->shareMe(true); });
}

// ---- confirmations. Focus starts on Cancel; BOOT also cancels. ----
static void confirm_row(lv_obj_t* card, const char* action, lv_event_cb_t cb, void* ud, bool danger = true) {
  lv_obj_t* r = row(card, 32, 6);
  lv_obj_t* cancel = btn(r, "Cancel", 100, 30, C_CARD2, C_TXT, [](lv_event_t* e) { close_modal_ext(); });
  btn(r, action, 100, 30, danger ? 0x5A1F1F : C_ACCENT, danger ? C_RED : C_ACC_INK, cb, ud);
  lv_group_focus_obj(cancel);
}

static uint32_t g_del_ts = 0;   // timestamp of the message the modal is about (guards against slot reuse)

// Press or hold a message: Details (route, attempts, repeats heard) or Delete (this device only, no question).
static int g_menu_slot = -1;
static void msg_menu(int slot) {
  const SydMsg* m = g_ui->msgAt(slot);
  if (!m) return;
  g_menu_slot = slot; g_del_ts = m->ts;
  lv_obj_t* card = modal_card("Message", 230);
  char q[64];
  snprintf(q, sizeof(q), "\"%.36s%s\"", m->text, strlen(m->text) > 36 ? "\xE2\x80\xA6" : "");
  lv_obj_t* ql = small(card, q, C_TXT);
  lv_label_set_long_mode(ql, LV_LABEL_LONG_DOT);
  lv_obj_set_width(ql, lv_pct(100));
  lv_obj_t* r = row(card, 32, 6);
  bool reply = g_ui->canReply(slot);
  bool retry = !reply && g_ui->canRetry(slot);   // (only one of them can apply: theirs / ours)
  bool resend = !reply && g_ui->canResendNew(slot);   // ours: a new packet (Retry: only while no repeat is heard)
  bool resend_first = resend && !retry;
  lv_coord_t bw = reply || retry || resend ? 66 : 100;
  lv_obj_t* rep = reply ? btn(r, "Reply", bw, 30, C_ACCENT, C_ACC_INK, [](lv_event_t* e) { close_modal(); int k = g_ui->findMsg(g_menu_slot, g_del_ts); if (k >= 0) g_ui->replyTo(k); })
                : retry ? btn(r, "Retry", bw, 30, C_ACCENT, C_ACC_INK, [](lv_event_t* e) {
                    close_modal(); int k = g_ui->findMsg(g_menu_slot, g_del_ts);
                    if (k >= 0) g_ui->retryChannel(k);
                    g_ui->show(SydScreen::Conversation); })
                : resend_first ? btn(r, "Resend", bw, 30, C_ACCENT, C_ACC_INK, [](lv_event_t* e) {
                    close_modal(); int k = g_ui->findMsg(g_menu_slot, g_del_ts);
                    if (k >= 0) g_ui->resendNew(k); })
                : nullptr;
  lv_obj_t* det = btn(r, "Details", bw, 30, rep ? C_CARD2 : C_ACCENT, rep ? C_TXT : C_ACC_INK,
                      [](lv_event_t* e) { close_modal(); int k = g_ui->findMsg(g_menu_slot, g_del_ts); if (k >= 0) g_ui->showMsgInfo(k); });
  if (rep) det = rep;   // focus Reply / Retry first
  btn(r, "Delete", bw, 30, 0x5A1F1F, C_RED, [](lv_event_t* e) {
    close_modal();
    if (!g_ui->deleteMsg(g_menu_slot, g_del_ts)) g_ui->toast("Message already gone");
    g_ui->show(SydScreen::Conversation);
  });
  if (resend && !resend_first) {   // Retry has the first place: Resend gets a row of its own
    lv_obj_t* r2 = row(card, 32, 6);
    btn(r2, "Resend", 210, 30, C_CARD2, C_TXT, [](lv_event_t* e) {
      close_modal(); int k = g_ui->findMsg(g_menu_slot, g_del_ts);
      if (k >= 0) g_ui->resendNew(k); });
  }
  lv_group_focus_obj(det);
}

// From the conversation (Clear) or the chat list (hold a chat).
// from_list: the chat list's hold, where a contact's chat is deleted (the contact stays); else (and for
// channels) its messages are cleared
static void clear_chat_modal(int k, bool from_list) {
  if (k < 0) return;
  bool ch = g_ui->conv(k).is_channel || !from_list;   // ch: clear the messages only
  lv_obj_t* card = modal_card(ch ? "Clear chat?" : "Delete chat?", 230);
  char note[112];
  int n = g_ui->convMsgCount(k);
  snprintf(note, sizeof(note), ch ? "Deletes %d message%s in %s from this device."
                                  : "Deletes the chat and %d message%s with %s. The contact stays.", n, n == 1 ? "" : "s",
           g_ui->conv(k).name);
  lv_obj_t* nl = small(card, note, C_TXT2);
  lv_label_set_long_mode(nl, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(nl, lv_pct(100));
  confirm_row(card, ch ? "Clear" : "Delete", [](lv_event_t* e) {
    close_modal();
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    bool del = g_ui->screen() != SydScreen::Conversation && !g_ui->conv(k).is_channel;
    if (del) g_ui->deleteChat(k); else g_ui->clearConversation(k);
    g_ui->toast(del ? "Chat deleted" : "Chat cleared");
    g_ui->show(g_ui->screen() == SydScreen::Conversation && g_ui->openConvIdx() < 0 ? SydScreen::Chats : g_ui->screen());
  }, (void*)(intptr_t)k);
}

// Hold OK on the typing wheel / a quick reply, in a DM: the route for this one message.
// text: the quick reply, or nullptr = what's typed.
static const char* g_route_text = nullptr;
static void route_modal(const char* text) {
  g_route_text = text;
  lv_obj_t* card = modal_card("Send via", 250);
  lv_obj_t* nl = small(card, "Auto: known path, flood on the last retry. Direct: nearby only.", C_TXT2);
  lv_label_set_long_mode(nl, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(nl, lv_pct(100));
  lv_obj_t* r = row(card, 32, 5);
  static const char* const names[] = { "Auto", "Direct", "Flood" };
  for (int i = 0; i < 3; i++)
    btn(r, names[i], 72, 30, i ? C_CARD2 : C_ACCENT, i ? C_TXT : C_ACC_INK, [](lv_event_t* e) {
      uint8_t route = (uint8_t)(intptr_t)lv_event_get_user_data(e);
      close_modal();
      if (g_route_text) g_ui->sendCompose(g_route_text, route);
      else { g_route = route; submit_text(); }
    }, (void*)(intptr_t)i);
}

// Contact detail: "Can see me" = what this contact gets when it asks for our telemetry. Focus starts on
// the current choice; BOOT cancels.
static void perms_modal() {
  lv_obj_t* card = modal_card("Can see my telemetry", 230);
  lv_obj_t* nl = small(card, "When they ask, e.g. to see you're reachable. With nothing, they get no answer.", C_TXT2);
  lv_label_set_long_mode(nl, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(nl, lv_pct(100));
  static const char* const names[] = { "Nothing", "Battery", "Battery, location" };
  int cur = g_ui->contactPermsIdx();
  if (cur < 0) small(card, "Now: everyone (set in another app).", C_TXT3);
  lv_obj_t* focus = nullptr;
  for (int i = 0; i < 3; i++) {
    lv_obj_t* b = btn(card, names[i], 210, 28, i == cur ? C_ACCENT : C_CARD2, i == cur ? C_ACC_INK : C_TXT, [](lv_event_t* e) {
      close_modal();
      g_ui->setContactPerms((int)(intptr_t)lv_event_get_user_data(e));
      g_ui->show(SydScreen::ContactDetail);
    }, (void*)(intptr_t)i);
    if (i == (cur < 0 ? 0 : cur)) focus = b;
  }
  lv_group_focus_obj(focus);
}

static lv_obj_t* g_time_lbl = nullptr;
static lv_obj_t* g_tz_lbl = nullptr;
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

// Settings > Clock: the time (adjust, mesh time), time zone and 12/24 hour, in one card that fits 172 px.
static void time_modal(bool focus_fmt = false) {
  lv_obj_t* card = modal_card("Clock", 250);
  lv_obj_del(lv_obj_get_child(card, 0));   // the title goes in a row with the time
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* hr = row(card, 22, 6);
  lv_obj_set_flex_align(hr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  label(hr, "Clock", &F16B, C_TXT);
  g_time_lbl = label(hr, "", &inter_17b, C_ACCENT);
  g_tz_lbl = nullptr;
  time_refresh_label();
  lv_obj_t* r = row(card, 28, 5);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  const char* lbl[] = { "\xE2\x88\x92" "10m", "\xE2\x88\x92" "1m", "+1m", "+10m" };
  const int32_t d[] = { -600, -60, 60, 600 };
  for (int i = 0; i < 4; i++) btn(r, lbl[i], 52, 26, C_CARD2, C_TXT, time_adjust_cb, (void*)(intptr_t)d[i]);
  lv_obj_t* zr = row(card, 28, 5);   // time zone - UTC-6 +, and 12/24 hour
  lv_obj_set_flex_align(zr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  btn(zr, "\xE2\x88\x92", 30, 26, C_CARD2, C_TXT, tz_step_cb, (void*)(intptr_t)-1);
  g_tz_lbl = label(zr, "", &F12B, C_TXT);
  lv_obj_set_width(g_tz_lbl, 52);
  lv_obj_set_style_text_align(g_tz_lbl, LV_TEXT_ALIGN_CENTER, 0);
  btn(zr, "+", 30, 26, C_CARD2, C_TXT, tz_step_cb, (void*)(intptr_t)1);
  spacer(zr);
  lv_obj_t* fmt = btn(zr, g_ui->prefs().clock_12h ? "12 h" : "24 h", 60, 26, C_CARD2, C_TXT, [](lv_event_t* e) {   // press: switch
    g_ui->prefs().clock_12h = !g_ui->prefs().clock_12h;
    g_ui->prefsChanged();
    time_modal(true);
  });
  time_refresh_label();
  int32_t off = 0; int n = 0;
  bool have = mesh_time_offset(&off, &n);
  lv_obj_t* r2 = row(card, 28, 5);
  char mt[40];
  if (have) snprintf(mt, sizeof(mt), "Mesh time (%+lds, %d)", (long)off, n);
  else snprintf(mt, sizeof(mt), "No mesh time");
  btn(r2, mt, 150, 26, C_CARD2, have ? C_TXT : C_TXT3, [](lv_event_t* e) {
    int32_t o = 0; int k = 0;
    if (mesh_time_offset(&o, &k)) { rtc_clock.setCurrentTime(now_epoch() + o); the_mesh.clock_trusted = true; }
    time_refresh_label();
    g_ui->toast(k ? "Clock set to mesh time" : "No recent nodes");
  }, nullptr, &F12);
  lv_obj_t* done = btn(r2, "Done", 70, 26, C_ACCENT, C_ACC_INK, [](lv_event_t* e) {
    g_time_lbl = g_tz_lbl = nullptr; close_modal(); g_ui->show(SydScreen::Settings);
  });
  lv_group_focus_obj(focus_fmt ? fmt : done);
}

// ---- settings ----
static lv_obj_t* settings_row(lv_obj_t* list, const char* icon, uint32_t icon_bg, const char* text, const char* value,
                              lv_event_cb_t cb) {
  lv_obj_t* r = row(list, 28, 8);
  lv_obj_set_style_pad_hor(r, DPS(6), 0);
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(r, DPS(1), 0);
  lv_obj_set_style_border_color(r, lv_color_hex(C_DIVIDER), 0);
  if (cb) focusable(r, cb, nullptr);
  lv_obj_t* ic = box(r, 18, 18, icon_bg, 5);
  lv_obj_center(label(ic, icon, &icons_14, C_BG));
  lv_obj_t* t = label(r, text, &F12, C_TXT);
  lv_obj_set_flex_grow(t, 1);
  if (value) {
    lv_obj_t* v = label(r, value, &F12, cb ? C_TXT2 : C_TXT3);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(v, DPS(SW() - 190), 0);   // 130 on the pocket
  }
  return r;
}

// Settings > Notifications: the LED, and when it stops blinking. Press a button for the next choice.
static void notify_modal(int focus = 0) {
  lv_obj_t* card = modal_card("Notifications", 250);
  lv_obj_t* f[3] = {};
  lv_obj_t* r = row(card, 28, 5);
  label(r, "Message LED", &F12, C_TXT2);
  spacer(r);
  f[0] = btn(r, g_ui->prefs().msg_led ? "On" : "Off", 70, 26, C_CARD2, C_TXT, [](lv_event_t* e) {
    g_ui->prefs().msg_led = !g_ui->prefs().msg_led;
    g_ui->prefsChanged();
    notify_modal(0);
  });
  if (g_ui->prefs().msg_led) {
    r = row(card, 28, 5);
    label(r, "Stop blinking after", &F12, C_TXT2);
    spacer(r);
    f[1] = btn(r, LED_STOP_TXT[g_ui->prefs().led_stop_idx], 70, 26, C_CARD2, C_TXT, [](lv_event_t* e) {
      g_ui->prefs().led_stop_idx = (g_ui->prefs().led_stop_idx + 1) % LED_STOP_N;
      g_ui->prefsChanged();
      notify_modal(1);
    });
  }
  r = row(card, 28, 5);
  spacer(r);
  f[2] = btn(r, "Done", 70, 26, C_ACCENT, C_ACC_INK, [](lv_event_t* e) { close_modal(); g_ui->show(SydScreen::Settings); });
  lv_group_focus_obj(f[focus]);
}

static const uint8_t BRIGHT[] = { 30, 70, 120, 180, 255 };

void UITask::buildSettings() {
  close_modal();
  lv_obj_t* root = screen_root(true, SydScreen::Settings, totalUnread());
  header(root, "Settings", false);
  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);

  char nev[12]; snprintf(nev, sizeof(nev), "%d", eventCount());
  lv_obj_t* first = settings_row(list, I_ROUTE, C_GREEN, "Trace route", "", [](lv_event_t* e) { g_ui->traceOpen(); });
  settings_row(list, I_TOWER, C_ACCENT, "Activity", nev, [](lv_event_t* e) { g_ui->showActivity(); });
  int bi = 0;
  for (int i = 0; i < 5; i++) if (_prefs.brightness >= BRIGHT[i]) bi = i;
  char br[12]; snprintf(br, sizeof(br), "%d / 5", bi + 1);
  settings_row(list, I_SUN, 0xB392F0, "Brightness", br, [](lv_event_t* e) {
    int k = 0;
    for (int i = 0; i < 5; i++) if (g_ui->prefs().brightness >= BRIGHT[i]) k = i;
    g_ui->prefs().brightness = BRIGHT[(k + 1) % 5];
    g_ui->prefsChanged();
    g_ui->show(SydScreen::Settings);
  });
  settings_row(list, I_MOON, 0xB392F0, "Screen off", SCREEN_OFF_TXT[_prefs.screen_off_idx], [](lv_event_t* e) {
    g_ui->prefs().screen_off_idx = (g_ui->prefs().screen_off_idx + 1) % 5;
    g_ui->prefsChanged();
    g_ui->show(SydScreen::Settings);
  });
  char clk[32]; fmt_hm(clock_valid() ? now_epoch() : 0, clk, sizeof(clk));   // "15:37 · UTC-6"
  snprintf(clk + strlen(clk), sizeof(clk) - strlen(clk), _prefs.tz_hours == 0 ? " \xC2\xB7 UTC" : " \xC2\xB7 UTC%+d", _prefs.tz_hours);
  settings_row(list, I_CLOCK, C_GREEN, "Clock", clk, [](lv_event_t* e) { time_modal(); });
  char nt[24];
  snprintf(nt, sizeof(nt), _prefs.msg_led ? "LED \xC2\xB7 %s" : "Off", LED_STOP_TXT[_prefs.led_stop_idx]);
  settings_row(list, I_BELL, C_RED, "Notifications", nt, [](lv_event_t* e) { notify_modal(); });
  settings_row(list, I_USER, C_ACCENT, "Node name", _node_prefs->node_name,
               [](lv_event_t* e) { g_ui->show(SydScreen::EditName); });
  char bt[24];
  if (!isBluetoothEnabled()) snprintf(bt, sizeof(bt), "Off");
  else if (bleConnected()) snprintf(bt, sizeof(bt), "Connected");
  else snprintf(bt, sizeof(bt), "PIN %06lu", (unsigned long)the_mesh.getBLEPin());
  settings_row(list, I_BT, C_AMBER, "Bluetooth", bt, [](lv_event_t* e) { g_ui->toggleBluetooth(); });
  char rg[34]; snprintf(rg, sizeof(rg), "%s", regionName()[0] ? regionName() : "None");
  settings_row(list, I_GLOBE, C_ACCENT, "Region", rg, [](lv_event_t* e) { g_ui->show(SydScreen::RegionName); });
  char phs[12]; snprintf(phs, sizeof(phs), "%u byte%s", the_mesh.uiPathHashSize(), the_mesh.uiPathHashSize() == 1 ? "" : "s");
  settings_row(list, I_HASH, C_GREEN, "Path hash", phs, [](lv_event_t* e) { g_ui->cyclePathHashSize(); g_ui->show(SydScreen::Settings); });
  settings_row(list, I_SYNC, C_GREEN, "Repeat", repeatOn() ? "On" : "Off",
               [](lv_event_t* e) { g_ui->toggleRepeat(); g_ui->show(SydScreen::Settings); });
  char radio[40];
  snprintf(radio, sizeof(radio), "%.3f \xC2\xB7 SF%d", _node_prefs->freq, _node_prefs->sf);
  settings_row(list, I_SIGNAL, C_GREEN, "Radio", radio, nullptr);
  settings_row(list, I_BOLT, C_AMBER, "RX boost", the_mesh.uiRxBoost() ? "On" : "Off", [](lv_event_t* e) {
    if (!the_mesh.uiSetRxBoost(!the_mesh.uiRxBoost())) g_ui->toast("The radio refused it");
    g_ui->show(SydScreen::Settings);
  });
  char about[40];
  snprintf(about, sizeof(about), "MeshSyd " MESHSYD_VERSION " \xC2\xB7 %u mV", getBattMilliVolts());
  settings_row(list, I_INFO, C_TXT2, "About", about, [](lv_event_t* e) { g_ui->show(SydScreen::About); });
#ifdef MESHSYD_DEEP_SLEEP
  settings_row(list, I_POWER, C_RED, "Sleep", "BOOT wakes", [](lv_event_t* e) { g_ui->sleepNow(); });
#endif
  lv_group_focus_obj(first);
}

// A repeater's neighbours, strongest first. Press the first row (the summary) to ask again.
// Press a neighbour: what we know, then Open / Route via the repeater, or Add (name first, then its full key).
static int g_nb_sel = -1;
static void neighbor_menu(int i) {
  if (i < 0 || i >= g_ui->neighborCount()) return;
  g_nb_sel = i;
  const SydNeighbor& nb = g_ui->neighborAt(i);
  int k = g_ui->neighborContactIdx(i);
  ContactInfo ci; bool known = k >= 0 && the_mesh.getContactByIdx(k, ci);
  bool route = g_ui->neighborRouteOk();
  lv_obj_t* card = modal_card(known ? ci.name : "Neighbor", 230);
  char q[96];
  snprintf(q, sizeof(q), "%02X%02X%02X%02X%02X%02X \xC2\xB7 %.1f dB at the repeater%s", nb.pub[0], nb.pub[1], nb.pub[2],
           nb.pub[3], nb.pub[4], nb.pub[5], nb.snr4 / 4.0f, known ? "" : " \xC2\xB7 not a contact");
  lv_obj_t* ql = small(card, q, C_TXT2);
  lv_label_set_long_mode(ql, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(ql, lv_pct(100));
  lv_obj_t* r = row(card, 32, 6);
  lv_obj_t* first;
  if (known) {
    first = btn(r, "Open", route ? 100 : 206, 30, C_ACCENT, C_ACC_INK, [](lv_event_t* e) {
      close_modal(); int k = g_ui->neighborContactIdx(g_nb_sel); if (k >= 0) g_ui->openContact(k); });
    if (route) btn(r, "Route via", 100, 30, C_CARD2, C_TXT, [](lv_event_t* e) { close_modal(); g_ui->neighborRoute(g_nb_sel); });
  } else {
    first = btn(r, route ? "Add + route" : "Add", route ? 100 : 206, 30, C_ACCENT, C_ACC_INK, [](lv_event_t* e) {
      close_modal(); g_ui->neighborName(g_nb_sel, g_ui->neighborRouteOk()); });
    if (route) btn(r, "Add only", 100, 30, C_CARD2, C_TXT, [](lv_event_t* e) { close_modal(); g_ui->neighborName(g_nb_sel, false); });
  }
  lv_group_focus_obj(first);
}

void UITask::buildNeighbors() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s", ci ? ci->name : "Neighbors");
  header(root, t, true);
  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);
  bool mine = memcmp(_nb_pub, _detail_pub, 6) == 0;
  int n = mine ? _nb_n : 0;
  char h[64];
  if (_nb_pending && !n) snprintf(h, sizeof(h), "Asking for its neighbors\xE2\x80\xA6");
  else if (_nb_pending) snprintf(h, sizeof(h), "Refreshing\xE2\x80\xA6");
  else if (_nbk_pending) snprintf(h, sizeof(h), "Asking it for a neighbor's key\xE2\x80\xA6");
  else if (!n) snprintf(h, sizeof(h), mine && _nb_at ? "No neighbors heard yet \xC2\xB7 press to ask again" : "Press to ask");
  else snprintf(h, sizeof(h), "Heard directly: %u \xC2\xB7 press to refresh", _nb_total);
  lv_obj_t* hr = row(list, 24, 6);
  lv_obj_set_style_pad_hor(hr, DPS(5), 0);
  lv_obj_set_style_radius(hr, DPS(6), 0);
  focusable(hr, [](lv_event_t* e) { g_ui->requestNeighbors(); });
  small(hr, h, C_TXT2);
  for (int i = 0; i < n; i++) {
    const SydNeighbor& nb = _nb[i];
    lv_obj_t* r = row(list, 26, 6);
    lv_obj_set_style_pad_hor(r, DPS(5), 0);
    lv_obj_set_style_radius(r, DPS(6), 0);
    focusable(r, [](lv_event_t* e) { neighbor_menu((int)(intptr_t)lv_event_get_user_data(e)); }, (void*)(intptr_t)i);
    ContactInfo* c = the_mesh.lookupContactByPubKey(nb.pub, 6);
    char nm[40];
    if (c && c->name[0]) snprintf(nm, sizeof(nm), "%s", c->name);
    else snprintf(nm, sizeof(nm), "%02X%02X%02X%02X\xE2\x80\xA6", nb.pub[0], nb.pub[1], nb.pub[2], nb.pub[3]);
    lv_obj_t* nl = label(r, nm, &F12, c ? C_TXT : C_TXT2);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(nl, 1);
    char v[32], ago[12];
    uint32_t a = nb.ago;
    if (a < 60) snprintf(ago, sizeof(ago), "now");
    else if (a < 3600) snprintf(ago, sizeof(ago), "%lum", (unsigned long)(a / 60));
    else if (a < 86400) snprintf(ago, sizeof(ago), "%luh", (unsigned long)(a / 3600));
    else snprintf(ago, sizeof(ago), "%lud", (unsigned long)(a / 86400));
    snprintf(v, sizeof(v), "%.1f dB \xC2\xB7 %s", nb.snr4 / 4.0f, ago);
    small(r, v, nb.snr4 >= 0 ? C_GREEN : nb.snr4 > -40 ? C_AMBER_TXT : C_RED);
  }
  lv_group_focus_obj(hr);
}

// A message's Details (see UITask::msgInfo). Rows are focusable so the knob scrolls them.
void UITask::buildMsgInfo() {
  lv_obj_t* root = screen_root();
  header(root, "Message details", true);
  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);
  static char lines[24][96]; uint8_t kinds[24];
  int n = msgInfo(lines, kinds, 24);
  const SydMsg* m = msgAt(_info_slot);
  lv_obj_t* q = label(list, n && m ? m->text : "Message no longer here", &F12, n ? C_TXT : C_TXT2);
  lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(q, lv_pct(100));
  for (int i = 0; i < n; i++) {
    lv_obj_t* r = row(list, LV_SIZE_CONTENT, 6);
    lv_obj_set_style_pad_hor(r, DPS(5), 0);
    lv_obj_set_style_pad_ver(r, DPS(3), 0);
    lv_obj_set_style_radius(r, DPS(6), 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    focusable(r);
    static const char* IC[] = { I_INFO, I_SEND, I_TOWER, I_CHECK };
    static const uint32_t CO[] = { C_TXT2, C_ACCENT, C_AMBER, C_GREEN };
    label(r, IC[kinds[i] & 3], &icons_14, CO[kinds[i] & 3]);
    lv_obj_t* t = kinds[i] ? small(r, lines[i], C_TXT2) : label(r, lines[i], &F12, C_TXT);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(t, 1);
  }
}

// Activity log: adverts sent (and the repeats heard), paths learned, new contacts. Newest first.
// Rows are focusable so turning the knob scrolls through them.
void UITask::buildActivity() {
  lv_obj_t* root = screen_root();
  header(root, "Activity", true);
  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);
  if (!_ev_count) {
    lv_obj_t* l = small(list, "Nothing yet. Adverts you send, paths learned, new contacts, and adverts and traces heard show up here.", C_TXT2);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_pad_top(l, DPS(12), 0);
  }
  for (int i = 0; i < _ev_count; i++) {
    const SydEvent& e = eventAt(i);
    lv_obj_t* r = row(list, LV_SIZE_CONTENT, 6);
    lv_obj_set_style_pad_hor(r, DPS(5), 0);
    lv_obj_set_style_pad_ver(r, DPS(4), 0);
    lv_obj_set_style_radius(r, DPS(6), 0);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    focusable(r);
    const char* ic = e.kind == EV_ADVERT || e.kind == EV_HEARD_ADVERT ? I_TOWER : e.kind == EV_PATH || e.kind == EV_HEARD_TRACE ? I_SIGNAL : I_USER;
    label(r, ic, &icons_14, e.kind == EV_HEARD_ADVERT || e.kind == EV_HEARD_TRACE ? C_TXT3 : e.kind == EV_ADVERT ? C_ACCENT : e.kind == EV_PATH ? C_GREEN : C_AMBER);
    char t[96]; eventText(e, t, sizeof(t));
    lv_obj_t* tl = label(r, t, &F12, C_TXT);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(tl, 1);
    char hm[12]; fmt_hm(e.ts, hm, sizeof(hm));
    small(r, e.ts ? hm : "--:--", C_TXT3);
  }
}

// =====================================================================
// navigation + loop
// =====================================================================
static SydScreen back_of(SydScreen s, int open_conv) {
  switch (s) {
    case SydScreen::Chats: case SydScreen::Contacts: case SydScreen::Settings: return SydScreen::Home;
    case SydScreen::Conversation: return SydScreen::Chats;
    case SydScreen::Compose: return SydScreen::Conversation;
    case SydScreen::EditName: return SydScreen::Settings;
    case SydScreen::RegionName: return SydScreen::Settings;
    case SydScreen::ContactSearch: return SydScreen::Contacts;
    case SydScreen::About: return SydScreen::Settings;
    case SydScreen::ContactDetail: return SydScreen::Contacts;
    case SydScreen::PathEdit: return g_ui->traceMode() ? SydScreen::Settings : SydScreen::ContactDetail;
    case SydScreen::Login: case SydScreen::Status: case SydScreen::Console: case SydScreen::Telemetry:
      return SydScreen::ContactDetail;
    case SydScreen::CliInput: return SydScreen::Console;
    case SydScreen::PathInput: return SydScreen::PathEdit;
    case SydScreen::ChannelName: return SydScreen::Chats;
    case SydScreen::ChannelKey: return SydScreen::ChannelName;
    case SydScreen::ChannelInfo: return open_conv >= 0 ? SydScreen::Conversation : SydScreen::Chats;
    case SydScreen::ContactName: return g_ui->namingNeighbor() ? SydScreen::Neighbors : SydScreen::Contacts;
    case SydScreen::ContactKey: return SydScreen::ContactName;
    case SydScreen::ContactNote: return SydScreen::ContactDetail;
    case SydScreen::ContactType: return SydScreen::ContactKey;
    case SydScreen::SharePick: return SydScreen::ChannelInfo;
    case SydScreen::Activity: return SydScreen::Settings;
    case SydScreen::MsgInfo: return SydScreen::Conversation;
    case SydScreen::Neighbors: return SydScreen::ContactDetail;
    default: return SydScreen::Home;
  }
}

// BOOT click: close a dialog, leave scroll/edit mode, leave the typing wheel, stop waiting for a reply, or go
// one screen back;
// on Home, turn the screen off.
void UITask::goBack() {
  if (g_modal && wheel_active()) { close_modal(); return; }   // route menu over the typing wheel: keep the text
  if (g_modal) { g_time_lbl = g_tz_lbl = nullptr; close_modal(); show(_screen); return; }
  if (lv_group_get_editing(g_grp)) { lv_group_set_editing(g_grp, false); return; }
  g_wheel = false; g_ta = nullptr;
  if (_screen == SydScreen::Compose && g_typing) { g_typing = false; show(SydScreen::Compose); return; }
  if (_screen == SydScreen::Home) { screenOff(); return; }
  if (cancelScreenWait()) return;   // waiting for a reply: back stops waiting first, then goes back
  _delete_armed = false; _leave_armed = false;
  show(back_of(_screen, _open_conv));
}

void UITask::show(SydScreen s) {
  bool same = s == _screen;
  if (!same) epd_full();
  int keep = same ? focus_index() : -1;
  if (!same && s != SydScreen::Compose) g_typing = false;
  if (s != SydScreen::Compose) _reply_to[0] = 0;
  if (s != SydScreen::ContactName) _nbk_naming = false;
  _screen = s;
  g_ta = nullptr; g_count = nullptr; g_wheel = false;
  g_noise_lbl = nullptr; g_rx_lbl = nullptr; g_rx_shown = 1; g_spark_nf = nullptr;
  lv_obj_set_user_data(lv_scr_act(), nullptr);
  switch (s) {
    case SydScreen::Home:         buildHome(); break;
    case SydScreen::Chats:        buildChats(); break;
    case SydScreen::Conversation: convRead(_open_conv); buildConversation(); break;
    case SydScreen::Compose:      buildCompose(); break;
    case SydScreen::Contacts:     buildContacts(); break;
    case SydScreen::Settings:     buildSettings(); break;
    case SydScreen::EditName:     buildEditName(); break;
    case SydScreen::RegionName:   buildRegionName(); break;
    case SydScreen::ContactSearch: buildContactSearch(); break;
    case SydScreen::About:        buildAbout(); break;
    case SydScreen::ContactDetail: buildContactDetail(); break;
    case SydScreen::Login:        buildLogin(); break;
    case SydScreen::Status:       buildStatus(); break;
    case SydScreen::Telemetry:    buildTelemetry(); break;
    case SydScreen::Console:      buildConsole(); break;
    case SydScreen::CliInput:     buildCliInput(); break;
    case SydScreen::PathEdit:     buildPathEdit(); break;
    case SydScreen::PathInput:    buildPathInput(); break;
    case SydScreen::ChannelName:  buildChannelName(); break;
    case SydScreen::ChannelKey:   buildChannelKey(); break;
    case SydScreen::ChannelInfo:  buildChannelInfo(); break;
    case SydScreen::ContactName:
      if (namingNeighbor()) input_screen("Neighbor: name", neighborNameDraft(), 31, 8, "Then the repeater is asked for its key.");
      else input_screen("New contact: name", "", 31, 8, "How this contact will appear on your device.");
      break;
    case SydScreen::ContactKey:   input_screen("Public key (64 hex)", "", 80, 9, "From their app: Settings > public key."); break;
    case SydScreen::ContactNote: {
      static char note[SYD_NOTE_LEN];
      note[0] = 0;
      contactNote(_detail_pub, note, sizeof(note));
      input_screen("Notes", note, SYD_NOTE_LEN - 1, 18, "Empty removes it.");
      break;
    }
    case SydScreen::ContactType:  buildContactType(); break;
    case SydScreen::SharePick:    buildSharePick(); break;
    case SydScreen::Activity:     buildActivity(); break;
    case SydScreen::MsgInfo:      buildMsgInfo(); break;
    case SydScreen::Neighbors:    buildNeighbors(); break;
  }
  // A rebuild of the same screen (new data) keeps the focus where the user left it.
  if (_screen == s && keep >= 0 && !g_modal) focus_nth(keep);
  lv_obj_update_layout(lv_scr_act());
  lv_obj_t* f = lv_group_get_focused(g_grp);
  if (f) lv_obj_scroll_to_view_recursive(f, LV_ANIM_OFF);
  _dirty = false;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: screen %d built, heap free %u, largest %u, min %u\n", (int)s, ESP.getFreeHeap(),
                heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), ESP.getMinFreeHeap());
#endif
}

void UITask::buildAbout() {
  lv_obj_t* root = screen_root();
  header(root, "About", true);
  lv_obj_t* list = col(root, lv_pct(100), 1, 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_style_pad_bottom(list, DPS(4), 0);
  scroll_list(list);
  const char* keys[10]; char vals[10][48];
  int n = aboutRows(keys, vals, 10);
  lv_obj_t* first = nullptr;
  for (int i = 0; i < n; i++) {
    lv_obj_t* r = row(list, 22, 6);
    lv_obj_set_style_pad_hor(r, DPS(5), 0);
    lv_obj_set_style_radius(r, DPS(6), 0);
    focusable(r);   // the knob scrolls through the rows
    if (!first) first = r;
    lv_obj_t* k = small(r, keys[i], C_TXT2);
    lv_obj_set_width(k, DPS(92));
    lv_obj_t* v = label(r, vals[i], &F12, C_TXT);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(v, 1);
  }
  if (first) lv_group_focus_obj(first);
}

#ifdef MESHSYD_DEEP_SLEEP
// Sleep: Settings -> Sleep, or BOOT held 10 s. Contacts saved, the logo and how to wake drawn (e-paper keeps it
// without power), then the board's deep sleep: radio, BLE and screen off, a few uA. BOOT wakes it: a restart.
void meshsyd_deep_sleep();   // variant target.cpp
static void sleep_now(const char* name) {
  the_mesh.uiFlushContacts();
  close_modal();
  lv_obj_t* root = screen_root();
  lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(root, DPS(6), 0);
  lv_obj_t* logo = box(root, 44, 44, C_ACC_SOFT, 12);
  lv_obj_center(label(logo, I_TOWER, &icons_18, C_ACCENT));
  label(root, name, &F16B, C_TXT);
  small(root, "Sleeping \xC2\xB7 press BOOT to wake", C_TXT2);
  display.forceFullRefresh();
  lv_refr_now(NULL);
  while (digitalRead(PIN_USER_BTN) == LOW) delay(20);   // released first, or the held button wakes it at once
  delay(50);
  meshsyd_deep_sleep();
}
#endif

#ifdef MESHSYD_DEEP_SLEEP
void UITask::sleepNow() { sleep_now(_node_prefs->node_name); }
#endif

static void splash() {
  lv_obj_t* root = screen_root();
  lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(root, DPS(6), 0);
  lv_obj_t* logo = box(root, 52, 52, C_ACC_SOFT, 14);
  lv_obj_center(label(logo, I_TOWER, &icons_18, C_ACCENT));
  label(root, "MeshSyd", &F16B, C_TXT);
  char ver[64]; snprintf(ver, sizeof(ver), "MeshSyd " MESHSYD_VERSION " \xC2\xB7 MeshCore %s", the_mesh.uiFwVersion());
  small(root, ver, C_TXT3);
  lv_refr_now(NULL);
}

void UITask::begin(DisplayDriver* disp, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
                   BaseChatMesh* mesh, uint32_t ble_pin, const char* ver, const char* build_date) {
  _interfaceManager = serial;
  coreBegin(disp, sensors, node_prefs);
  styles_init();
  encoder_init();
  ledSet(0);

  buf1 = (lv_color_t*)heap_caps_malloc(PANEL_W * BUF_LINES * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
  lv_init();
  lv_disp_draw_buf_init(&draw_buf, buf1, nullptr, PANEL_W * BUF_LINES);
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = PANEL_W;
  disp_drv.ver_res = PANEL_H;
  disp_drv.flush_cb = flush_cb;
  disp_drv.draw_buf = &draw_buf;
  lv_disp_drv_register(&disp_drv);
  lv_indev_drv_init(&indev_drv);
  indev_drv.type = LV_INDEV_TYPE_ENCODER;
  indev_drv.read_cb = enc_read_cb;
  lv_indev_t* indev = lv_indev_drv_register(&indev_drv);
  g_grp = lv_group_create();
  lv_group_set_wrap(g_grp, true);
  lv_group_set_focus_cb(g_grp, focus_edges_cb);
  lv_indev_set_group(indev, g_grp);

  user_btn.begin();
  applyBrightness();
  splash();
  refreshChannels();
  _last_touch = millis();
  _next_tick = millis() + 1200;
  _screen = SydScreen::Home;
  _dirty = true;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd pocket: heap free %u, largest %u, min %u\n", ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), ESP.getMinFreeHeap());
#endif
}

// Screens that would lose input on a rebuild: text entry, dialogs, scroll mode.
void UITask::parkScreen() {}   // the C6 has the RAM to keep it

bool UITask::isTypingScreen() const {
  return g_ta != nullptr || g_modal != nullptr || (g_grp && lv_group_get_editing(g_grp)) ||
         (_screen == SydScreen::Compose && g_typing);
}

void UITask::loop() {
#if defined(MESHSYD_LIGHT_SLEEP)
  // Dark: long pauses, so the chip light-sleeps between passes (a packet waits in the radio; with a phone
  // connected, shorter, so its frames flow). Screen on: the chip is held awake anyway.
  // 100 ms: still catches a knob press or turn (polled) and costs ~1-2 mA less than 50.
  delay(_screen_on || _wake_pending ? 1 : bleConnected() ? 10 : 100);
#elif defined(MESHSYD_EPD)
  delay(1);   // e-paper: always (a 1 ms pause is nothing next to a refresh); the idle task halts the CPU between events
#else
  if (!_screen_on && !_wake_pending) delay(1);   // dark: let the idle task halt the CPU between events
#endif
  lv_timer_handler();
  unsigned long now = millis();
  ledLoop(now);

#ifdef MESHSYD_DEEP_SLEEP
  // BOOT held 10 s: sleep (a hint from 3 s on; the usual hold has gone Home by then)
  static uint32_t boot_down = 0;
  static bool hinted = false;
  if (digitalRead(PIN_USER_BTN) == LOW) {
    if (!boot_down) boot_down = now ? now : 1;
    else if (now - boot_down >= 10000) { boot_down = 0; hinted = false; sleepNow(); }
    else if (!hinted && now - boot_down >= 3000) { hinted = true; wake(); toast("Keep holding to sleep"); }
  } else { boot_down = 0; hinted = false; }
#endif

  // BOOT button: click = back (on Home: screen off; when dark: wake), hold = wake and go Home
  int ev = user_btn.check();
  if (ev == BUTTON_EVENT_CLICK) {
    if (_screen_on) goBack();
    else wake();
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    wake();
    close_modal(); g_time_lbl = g_tz_lbl = nullptr;
    show(SydScreen::Home);
  }

  // Redraw before lighting the backlight so the stale frame is never shown.
  if (_wake_pending) {
    _wake_pending = false;
    if (!isTypingScreen()) show(_screen);
    else if (g_time_lbl) time_refresh_label();
    _last_minute = now_epoch() / 60;
    lv_refr_now(NULL);
    display.gfx()->setBrightness(_prefs.brightness);
  }

  if (now < _next_tick) return;
  _next_tick = now + 5;
  // E-paper keeps its picture while "dark", so it keeps following changes (clock, new messages, noise and RX
  // labels); dark there only slows the CPU and lets the panel's supply switch off between refreshes.
#ifdef MESHSYD_EPD
  bool visible = true;
#else
  bool visible = _screen_on;
#endif

  if (g_toast && now > _toast_until) { lv_obj_del(g_toast); g_toast = nullptr; }
  static unsigned long tl = 0;
  if (g_time_lbl && now - tl > 1000) { tl = now; time_refresh_label(); }
  static unsigned long rl = 0;
  sampleHistory();
  if (visible && now - rl > LIVE_LABELS_MS) {
    rl = now; radio_refresh_labels(_node_prefs->bw);
    static unsigned long sp = 0;
    if (g_spark_nf && now - sp > SPARK_MS) { sp = now; lv_obj_invalidate(g_spark_nf); }
  }
  coreTick(now);

  unsigned long off = screenOffMillis();
  // (not `now`: a touch or key in this very pass is later than it, and the difference would wrap around)
  if (_screen_on && off && millis() - _last_touch > off) {
    screenOff();
  }

#ifdef MESH_DEBUG
  static unsigned long hb = 0;
  if (now - hb > 30000) {
    hb = now;
    Serial.printf("MeshSyd: alive, screen %d %s, heap %u (min %u)\n", (int)_screen, _screen_on ? "on" : "off",
                  ESP.getFreeHeap(), ESP.getMinFreeHeap());
  }
#endif

  static unsigned long last_build = 0;
  if (_dirty && visible && !isTypingScreen() && millis() - _last_touch > 600 && now - last_build > 400) {
    last_build = now;
    show(_screen);
  }
}
