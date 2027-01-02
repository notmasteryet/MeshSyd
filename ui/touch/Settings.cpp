// MeshSyd touch view: Settings (clock, node, radio, feed) and its rows.
#include "meshsyd_ui.h"
#include "touch.h"

// ---- settings ----

lv_obj_t* settings_row(lv_obj_t* group, const char* icon, uint32_t icon_bg, const char* text, const char* value,
                              bool last, lv_event_cb_t cb, bool chevron) {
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

lv_obj_t* group_box(lv_obj_t* p) {
  lv_obj_t* g = col(p, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_set_style_bg_color(g, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(g, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(g, DPS(10), 0);
  lv_obj_set_style_clip_corner(g, true, 0);
  return g;
}


// A contact's "Can see my telemetry": what it gets when it asks (MeshCore per-contact telemetry permissions).
void perms_modal() {
  static const char* const names[] = { "Nothing", "Battery", "Battery, location" };
  int cur = g_ui->contactPermsIdx();
  choice_modal("Can see my telemetry", "When they ask, e.g. to see you're reachable. With nothing, they get no answer.",
               names, 3, [](lv_event_t* e) {
    close_modal();
    g_ui->setContactPerms((int)(intptr_t)lv_event_get_user_data(e));
    g_ui->show(SydScreen::ContactDetail);
  }, cur);
}

lv_obj_t* g_time_lbl = nullptr;
lv_obj_t* g_tz_lbl = nullptr;
uint32_t rpt_now(const SydRpt& t) {   // its clock now (read every 5 s; counted on in between)
  return t.clock_epoch ? t.clock_epoch + uint32_t((millis() - t.at) / 1000) : 0;
}

// "Its clock is 5 min behind" (nothing within 2 min); returns d = its clock - ours, s
long rpt_clock_off(uint32_t rn, char* out, size_t n) {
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

lv_obj_t* g_rpt_clk_lbl = nullptr;   // Settings > Clock, repeater mode: its clock

void time_refresh_label() {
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
#ifndef MESHSYD_BOARD_SPEECH   // (a voice command opens it)
static
#endif
void time_modal() {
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
  lv_obj_add_event_cb(ok, [](lv_event_t* e) { g_time_lbl = g_tz_lbl = g_rpt_clk_lbl = nullptr; close_modal(); g_ui->show(SydScreen::Settings); }, LV_EVENT_CLICKED, nullptr);
}

#ifndef MESHSYD_HOST
#ifdef MESHSYD_BOARD_LED
  #define MSG_LIGHT "Light"   // (not an LED of its own: the keyboard's backlight)
#else
  #define MSG_LIGHT "LED"
#endif
// Settings > Notifications: what a new message does.
static lv_obj_t* settings_card(const char* title) {
  close_modal();
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* card = col(g_modal, 230, LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_max_height(card, lv_pct(94), 0);
  lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  label(card, title, &F16B, C_TXT);
  return card;
}
static void settings_card_done(lv_obj_t* card) {
  lv_obj_t* ok = row(card, 36, 0);
  lv_obj_set_style_bg_color(ok, lv_color_hex(C_ACCENT), 0);
  lv_obj_set_style_bg_opa(ok, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(ok, DPS(10), 0);
  lv_obj_set_flex_align(ok, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  pressable(ok, 0x8AD8FF);
  label(ok, "Done", &F12B, C_ACC_INK);
  lv_obj_add_event_cb(ok, [](lv_event_t* e) { close_modal(); g_ui->show(SydScreen::Settings); }, LV_EVENT_CLICKED, nullptr);
}

#ifndef MESHSYD_BOARD_SPEECH
static
#endif
void notify_modal() {
  lv_obj_t* card = settings_card("Notifications");
  const SydPrefs& p = g_ui->prefs();
#ifdef MESHSYD_BOARD_SOUND
  lv_obj_t* sr = clock_row(card, "Sound");
  for (int i = 0; i < 2; i++)
    clock_btn(sr, i ? "On" : "Off", 52, p.msg_sound == i, [](lv_event_t* e) {
      g_ui->prefs().msg_sound = (uint8_t)(intptr_t)lv_event_get_user_data(e);
      g_ui->prefsChanged();
      if (g_ui->prefs().msg_sound) meshsyd_board_sound(true);   // what it sounds like
      notify_modal();   // (the buttons show the new choice)
    }, (void*)(intptr_t)i);
#endif
#ifdef MESHSYD_BOARD_SPEECH
  lv_obj_t* ar = clock_row(card, "Announce");
  for (int i = 0; i < 2; i++)
    clock_btn(ar, i ? "On" : "Off", 52, p.msg_speak == i, [](lv_event_t* e) {
      SydPrefs& p = g_ui->prefs();
      p.msg_speak = (uint8_t)(intptr_t)lv_event_get_user_data(e);
      g_ui->prefsChanged();
      if (!p.msg_speak) meshsyd_say_stop();
      else if (p.speechReady()) speech_test("New messages will be read aloud.");
      notify_modal();
    }, (void*)(intptr_t)i);
  if (p.msg_speak && (!p.speechReady() || !meshsyd_wifi_on()))
    one_line(label(card, !p.speechReady() ? "Needs Settings > Speech" : "Not now: Wi-Fi is off", &F10, C_AMBER));
#endif
#ifdef MESHSYD_BOARD_LED
  lv_obj_t* lr = clock_row(card, "Keyboard light");
#else
  lv_obj_t* lr = clock_row(card, "LED");
#endif
  for (int i = 0; i < 2; i++)
    clock_btn(lr, i ? "On" : "Off", 52, p.msg_led == i, [](lv_event_t* e) {
      g_ui->prefs().msg_led = (uint8_t)(intptr_t)lv_event_get_user_data(e);
      g_ui->prefsChanged();
      notify_modal();
    }, (void*)(intptr_t)i);
  if (p.msg_led) {
    lv_obj_t* t = label(card, "Stop blinking after, minutes", &F12, C_TXT2);
    one_line(t);
    lv_obj_t* br = row(card, 30, 6);
    static const char* TXT[LED_STOP_N] = { "5", "10", "30", "Never" };   // as LED_STOP_TXT, short
    for (int i = 0; i < LED_STOP_N; i++) {
      lv_obj_t* b = clock_btn(br, TXT[i], 1, p.led_stop_idx == i, [](lv_event_t* e) {
        g_ui->prefs().led_stop_idx = (uint8_t)(intptr_t)lv_event_get_user_data(e);
        g_ui->prefsChanged();
        notify_modal();
      }, (void*)(intptr_t)i);
      lv_obj_set_flex_grow(b, 1);
    }
  }
  settings_card_done(card);
}

#ifdef MESHSYD_BOARD_SPEECH
// Settings > Speech: the servers that announce messages (Notifications) and take dictation (the microphone key).
void speech_modal() {
  lv_obj_t* card = settings_card("Speech");
  const SydPrefs& p = g_ui->prefs();
  lv_obj_t* sr = clock_row(card, "Service");
  for (int i = 0; i < 2; i++)
    clock_btn(sr, i ? "On" : "Off", 52, p.speech_on == i, [](lv_event_t* e) {
      SydPrefs& p = g_ui->prefs();
      p.speech_on = (uint8_t)(intptr_t)lv_event_get_user_data(e);
      g_ui->prefsChanged();
      if (!p.speech_on) meshsyd_say_stop();
      else if (!p.speech_srv[0]) { speech_server_input(false); return; }
      speech_modal();
    }, (void*)(intptr_t)i);
  auto server = [&](const char* name, const char* value, const char* none, lv_coord_t w, lv_event_cb_t cb) {
    lv_obj_t* vr = clock_row(card, name);
    lv_obj_t* vb = box(vr, w, 30, C_CARD2, 8);
    pressable(vb, C_KEY);
    lv_obj_t* vl = label(vb, value[0] ? value : none, &F12B, value[0] ? C_TXT : C_TXT3);
    one_line(vl);
    lv_obj_set_width(vl, DPS(w - 12));
    lv_obj_center(vl);
    lv_obj_add_event_cb(vb, cb, LV_EVENT_CLICKED, nullptr);
    return vr;
  };
  const bool test = p.speechReady() && meshsyd_wifi_up();
  lv_obj_t* rr = server("Reading", p.speech_srv, "Not set", test ? 104 : 150, [](lv_event_t* e) { speech_server_input(false); });
  if (test) clock_btn(rr, "Test", 40, false, [](lv_event_t* e) { speech_test("This is how messages will sound."); }, nullptr);
  server("Typing", p.stt_srv, p.speech_srv[0] ? "Same server" : "Not set", 150, [](lv_event_t* e) { speech_server_input(true); });
  if (p.speechReady() && !meshsyd_wifi_up()) one_line(label(card, meshsyd_wifi_on() ? "Waiting for Wi-Fi" : "Needs Wi-Fi, which is off", &F10, C_AMBER));
  settings_card_done(card);
}
#endif
#endif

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

  // The node's group. A companion: its identity is a screen of its own (Node). A repeater / room server on
  // USB: name and passwords here, the same radio rows, and Restart (a new radio applies then).
  const bool rpt = rptMode();
  if (rpt) {
    lv_obj_t* g0 = group_box(body);   // who it is, who may log in
    settings_row(g0, I_USER, C_ACCENT, "Name", _node_prefs->node_name, false, [](lv_event_t* e) { g_ui->show(SydScreen::EditName); });
    settings_row(g0, I_LOCK, C_AMBER, "Admin password", "Change", false,
                 [](lv_event_t* e) { g_ui->_rpt_pw_kind = 1; g_ui->show(SydScreen::RptPassword); });
    settings_row(g0, I_LOCK, 0xB392F0, "Guest password", _rpt.guest[0] ? _rpt.guest : rptRoom() ? "Open" : "None", true,
                 [](lv_event_t* e) { g_ui->_rpt_pw_kind = 2; g_ui->show(SydScreen::RptPassword); });
  }
  // Tools
  if (!rpt) {
  lv_obj_t* g5 = group_box(body);
  char nev[12]; snprintf(nev, sizeof(nev), "%d", eventCount());
#if defined(MESHSYD_HOST) && !defined(MESHSYD_HANDHELD)   // the map needs a browser (the handheld has none)
  bool map = meshsyd_can_open_map();
  settings_row(g5, I_ROUTE, C_GREEN, "Trace route", "", false, [](lv_event_t* e) { g_ui->traceOpen(); });
  if (map) settings_row(g5, I_MAP, C_GREEN, "Map", "CoreScope", false, [](lv_event_t* e) { g_ui->show(SydScreen::MapSettings); });
#else
  settings_row(g5, I_ROUTE, C_GREEN, "Trace route", "", false, [](lv_event_t* e) { g_ui->traceOpen(); });
#endif
#if defined(MESHSYD_OFFLINE_MAP) && !defined(MESHSYD_HOST)   // a card put in later: this looks again; with maps found there's a tab
  if (!meshsyd_map_known()) settings_row(g5, I_MAP, C_GREEN, "Offline map", "Look on the card", false, [](lv_event_t* e) { g_ui->show(SydScreen::OfflineMap); });
#endif
  settings_row(g5, I_TOWER, C_ACCENT, "Activity", nev, true, [](lv_event_t* e) { g_ui->showActivity(); });
  }

  lv_obj_t* g3 = group_box(body);   // this device: screen, clock, notifications
#ifndef MESHSYD_HOST   // desktop/Android: the system's brightness and screen timeout
  // the screen
  lv_obj_t* br = row(g3, 36, 9);
  lv_obj_set_style_border_side(br, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(br, DPS(1), 0);
  lv_obj_set_style_border_color(br, lv_color_hex(C_BORDER), 0);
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
  settings_row(g3, I_MOON, 0xB392F0, "Screen off", SCREEN_OFF_TXT[_prefs.screen_off_idx], false, [](lv_event_t* e) {
    g_ui->prefs().screen_off_idx = (g_ui->prefs().screen_off_idx + 1) % 5;
    g_ui->prefsChanged();
    g_ui->show(SydScreen::Settings);
  }, false);
#endif

  char clk[32]; fmt_hm(clock_valid() ? now_epoch() : 0, clk, sizeof(clk));   // "15:37 · UTC-6"
  snprintf(clk + strlen(clk), sizeof(clk) - strlen(clk), _prefs.tz_hours == 0 ? " \xC2\xB7 UTC" : " \xC2\xB7 UTC%+d", _prefs.tz_hours);
  if (rptMode()) {   // its clock, and whether it's off
    uint32_t rn = rpt_now(_rpt);
    fmt_hm(rn, clk, sizeof(clk));
    char off[64];
    rpt_clock_off(rn, off, sizeof(off));
    if (off[0]) snprintf(clk, sizeof(clk), "%s", off + strlen("Its clock is "));   // "3 h behind"
  }
  settings_row(g3, I_CLOCK, C_GREEN, rptMode() ? (rptRoom() ? "Room clock" : "Repeater clock") : "Clock", clk, false,
               [](lv_event_t* e) { time_modal(); });
#ifndef MESHSYD_HOST   // notifications for new messages; the apps use the system's
  char nt[40];
#ifdef MESHSYD_BOARD_SOUND
  const bool snd = _prefs.msg_sound;
#else
  const bool snd = false;
#endif
  snprintf(nt, sizeof(nt), "%s", snd && _prefs.msg_led ? "Sound \xC2\xB7 " MSG_LIGHT : snd ? "Sound" : _prefs.msg_led ? MSG_LIGHT : "Off");
#ifdef MESHSYD_BOARD_SPEECH
  if (_prefs.msg_speak && _prefs.speechReady()) snprintf(nt, sizeof(nt), "%s%s%s", snd ? "Sound \xC2\xB7 " : "", "Voice", _prefs.msg_led ? " \xC2\xB7 " MSG_LIGHT : "");
#endif
  settings_row(g3, I_BELL, C_RED, "Notifications", nt, true, [](lv_event_t* e) { notify_modal(); });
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
      g_ui->show(SydScreen::Settings);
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
        g_ui->show(SydScreen::Settings);   // the app loop sees the new size and rebuilds at it
      }, g_ui->prefs().text_size);   // the current size highlighted
    });
  }
#endif


  // Connections: Bluetooth, GPS, Wi-Fi, MQTT (what there is; "last" = no line under it)
#ifdef MESHSYD_FEED
  const bool mqtt_none = false;
#else
  const bool mqtt_none = true;
#endif
#ifndef MESHSYD_HOST
#ifdef MESHSYD_WIFI
  const bool gps_last = false;
#else
  const bool gps_last = mqtt_none;
#endif
#ifdef MESHSYD_BOARD_GPS
  const bool bt_last = false;
#else
  const bool bt_last = gps_last;
#endif
  (void)gps_last;
#endif
#ifdef MESHSYD_WIFI   // MQTT and Speech go over this device's Wi-Fi
  const bool needs_wifi = !meshsyd_wifi_on();
#else
  const bool needs_wifi = false;
#endif
  (void)needs_wifi;
  lv_obj_t* gc = rpt ? nullptr : group_box(body);
#ifndef MESHSYD_HOST   // the node's own Bluetooth; the apps can't change it (and may be using it)
  {
    char bt[24];
    if (!isBluetoothEnabled()) snprintf(bt, sizeof(bt), "Off");
    else if (bleConnected()) snprintf(bt, sizeof(bt), "Connected");
    else snprintf(bt, sizeof(bt), "PIN %06lu", (unsigned long)the_mesh.getBLEPin());
    settings_row(gc, I_BT, C_AMBER, "Bluetooth", bt, bt_last, [](lv_event_t* e) { g_ui->toggleBluetooth(); }, false);
  }
#ifdef MESHSYD_BOARD_GPS
  if (!rpt) {
    char gv[40]; meshsyd_gps_status(gv, sizeof(gv));
    settings_row(gc, I_PIN, C_ACCENT, "GPS", gv, gps_last, [](lv_event_t* e) { meshsyd_gps_toggle(); g_ui->show(SydScreen::Settings); }, false);
  }
#endif
#ifdef MESHSYD_WIFI
  {
    char ws[40]; meshsyd_wifi_status(ws, sizeof(ws), true);
    settings_row(gc, I_SIGNAL, C_ACCENT, "Wi-Fi", ws, mqtt_none, [](lv_event_t* e) { g_ui->show(SydScreen::WifiSettings); });
  }
#endif
#else
  if (!rpt) {   // the node's GPS, when it has one (custom var "gps"): tap toggles; the position is on Home
    double la, lo, al; uint32_t age;
    int gs = the_mesh.uiGps(&la, &lo, &al, &age);
    char gv[40];
    if (gs == 1) snprintf(gv, sizeof(gv), "Off");
    else if (gs == 2) snprintf(gv, sizeof(gv), "On \xC2\xB7 no fix yet");
    else if (gs == 3) snprintf(gv, sizeof(gv), "On \xC2\xB7 %.4f, %.4f", la, lo);
    if (gs) settings_row(gc, I_PIN, C_ACCENT, "GPS", gv, mqtt_none,
                         [](lv_event_t* e) { g_ui->toggleGps(); g_ui->show(SydScreen::Settings); }, false);
  }
#endif
#ifdef MESHSYD_FEED
  if (!rpt) {   // MQTT feed: its own screen
    char st[64]; meshsyd_feed_short(st, sizeof(st));
    if (needs_wifi && meshsyd_feed_any()) snprintf(st, sizeof(st), "Wi-Fi is off");
#ifdef MESHSYD_BOARD_SPEECH
    const bool mqtt_last = false;
#else
    const bool mqtt_last = true;
#endif
    settings_row(gc, I_DISH, C_ACCENT, "MQTT", st, mqtt_last, [](lv_event_t* e) { g_ui->show(SydScreen::FeedSettings); });
  }
#endif
#ifdef MESHSYD_BOARD_SPEECH
  if (!rpt)
    settings_row(gc, I_BULLHORN, 0xB392F0, "Speech", !_prefs.speech_on ? "Off" : !_prefs.speech_srv[0] ? "Not set" : needs_wifi ? "Wi-Fi is off" : _prefs.speech_srv, true,
                 [](lv_event_t* e) { speech_modal(); });
#endif
  if (gc && lv_obj_get_child_cnt(gc) == 0) lv_obj_del(gc);   // an app without MQTT, a node without GPS

  // The node and its radio
  lv_obj_t* g1 = group_box(body);
  if (!rpt)
    settings_row(g1, I_USER, C_ACCENT, "Node", _node_prefs->node_name, false, [](lv_event_t* e) { g_ui->show(SydScreen::NodeInfo); });
  char radio[40];
  snprintf(radio, sizeof(radio), "%.3f \xC2\xB7 SF%d", _node_prefs->freq, _node_prefs->sf);
  settings_row(g1, I_SIGNAL, C_GREEN, "Radio", radio, false,
               [](lv_event_t* e) { g_ui->radioEditStart(); g_ui->show(SydScreen::RadioSettings); });
  char rg[34]; snprintf(rg, sizeof(rg), "%s", regionName()[0] ? regionName() : "None");   // floods carry it
  settings_row(g1, I_GLOBE, C_ACCENT, "Region", rg, false, [](lv_event_t* e) { g_ui->show(SydScreen::RegionName); });
  char phs[12]; snprintf(phs, sizeof(phs), "%u byte%s", the_mesh.uiPathHashSize(), the_mesh.uiPathHashSize() == 1 ? "" : "s");
  settings_row(g1, I_HASH, C_GREEN, "Path hash size", phs, false,
               [](lv_event_t* e) { g_ui->cyclePathHashSize(); g_ui->show(SydScreen::Settings); }, false);
#ifdef MESHSYD_NEAR_SAVE
  const bool rep_last = false;   // "Near repeater" follows
#else
  const bool rep_last = !rpt;    // a repeater: Restart follows
#endif
  // MeshCore's room server can't turn repeat on ("repeat now deprecated"): only offer turning it off
  if (!rptRoom() || repeatOn())
    settings_row(g1, I_SYNC, C_GREEN, "Repeat packets", repeatOn() ? "On" : "Off", rep_last,
                 [](lv_event_t* e) { g_ui->toggleRepeat(); g_ui->show(SydScreen::Settings); }, false);
#ifdef MESHSYD_NEAR_SAVE
  {   // power save near a repeater: RX boost off, TX power cut (tap: Off -> Auto -> Always)
    static const char* NS_TXT[] = { "Off", "Auto", "Always" };
    char nv[48], rn[20];
    int m = 0;
    bool near = the_mesh.uiNearRepeater(rn, sizeof(rn), &m);
    if (_prefs.near_save == 1 && near)
      snprintf(nv, sizeof(nv), "Auto \xC2\xB7 %s \xC2\xB7 %s %d dB", the_mesh.uiNearSaveActive() ? "saving" : "full", rn, m);
    else if (_prefs.near_save == 1)
      snprintf(nv, sizeof(nv), "Auto \xC2\xB7 no repeater heard");
    else
      snprintf(nv, sizeof(nv), "%s", NS_TXT[_prefs.near_save]);
    settings_row(g1, I_SIGNAL, C_GREEN, "Near repeater", nv, !rpt, [](lv_event_t* e) {
      g_ui->prefs().near_save = (g_ui->prefs().near_save + 1) % 3;
      the_mesh.uiSetNearSave(g_ui->prefs().near_save);
      g_ui->prefsChanged();
      g_ui->show(SydScreen::Settings);
    }, false);
  }
#endif
  if (rpt)
    settings_row(g1, I_POWER, C_RED, "Restart", "", true, [](lv_event_t* e) {
      confirm_modal(g_ui->rptRoom() ? "Restart the room server?" : "Restart the repeater?",
                    "It reboots; USB drops for a moment and the app goes back to the connection screen.", "Restart",
                    [](lv_event_t* e) { close_modal(); g_ui->rptAction(3); }, nullptr, true);
    }, false);

  lv_obj_t* g4 = group_box(body);
  char about[48];
  if (rpt) snprintf(about, sizeof(about), "MeshSyd " MESHSYD_VERSION);
  else snprintf(about, sizeof(about), "MeshSyd " MESHSYD_VERSION " \xC2\xB7 %u mV", getBattMilliVolts());
  settings_row(g4, I_INFO, C_TXT2, "About", about, true, [](lv_event_t* e) { g_ui->show(SydScreen::About); });

  tab_bar(root, SydScreen::Settings, totalUnread());
}

// Settings > MQTT feed: on/off, broker, login, region; what it does; live status.
#ifdef MESHSYD_FEED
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
    g_ui->show(SydScreen::FeedSettings);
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
#ifdef MESHSYD_FEED
  lv_obj_t* root = screen_root();
  sub_header(root, "MQTT", SydScreen::Settings);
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
  settings_row(g1, I_DISH, C_ACCENT, "Read the feed", !v[0][0] ? "Set a server" : meshsyd_feed_on() ? "On" : "Off", false, [](lv_event_t* e) {
    char s[128]; meshsyd_feed_get(0, s, sizeof(s));
    if (!s[0]) { feed_server_modal(false); return; }
    meshsyd_feed_enable(!meshsyd_feed_on()); g_ui->show(SydScreen::FeedSettings);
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
  settings_row(g2, I_DISH, C_AMBER, "Act as observer", !v[4][0] ? "Set a server" : meshsyd_feed_observing() ? "On" : "Off", false, [](lv_event_t* e) {
    char s[128]; meshsyd_feed_get(4, s, sizeof(s));
    if (!s[0]) { feed_server_modal(true); return; }
    meshsyd_feed_set_observe(!meshsyd_feed_observing()); g_ui->show(SydScreen::FeedSettings);
  }, false);
  settings_row(g2, I_TOWER, C_GREEN, "Server", v[4][0] ? feed_server_name(v[4]) : "not set", false, [](lv_event_t* e) { feed_server_modal(true); });
  bool nk = meshsyd_feed_obs_node_key();
  settings_row(g2, I_LOCK, C_AMBER, "Login", nk ? "Node key" : "User and password", false, [](lv_event_t* e) {
    meshsyd_feed_set_obs_node_key(!meshsyd_feed_obs_node_key()); g_ui->show(SydScreen::FeedSettings);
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
    meshsyd_feed_set_awake(!meshsyd_feed_awake()); g_ui->show(SydScreen::FeedSettings);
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
  sub_header(root, "Radio", SydScreen::Settings);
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
      g_ui->show(SydScreen::RadioSettings);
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
    input_screen("Frequency, MHz", b, 10, false, 13, SydScreen::RadioSettings, "e.g. 910.525");
  });
  settings_row(g2, I_SIGNAL, C_GREEN, "Bandwidth", v[1], false, [](lv_event_t* e) { g_ui->radioStep(0); g_ui->show(SydScreen::RadioSettings); }, false);
  settings_row(g2, I_SIGNAL, C_GREEN, "Spreading factor", v[2], false, [](lv_event_t* e) { g_ui->radioStep(1); g_ui->show(SydScreen::RadioSettings); }, false);
  settings_row(g2, I_SIGNAL, C_GREEN, "Coding rate", v[3], false, [](lv_event_t* e) { g_ui->radioStep(2); g_ui->show(SydScreen::RadioSettings); }, false);
#ifdef MESHSYD_HOST
  const bool tx_last = true;
#else
  const bool tx_last = false;   // RX boost follows
#endif
  settings_row(g2, I_BOLT, C_AMBER, "TX power", v[4], tx_last, [](lv_event_t* e) {
    char b[8], h[48]; snprintf(b, sizeof(b), "%d", g_ui->_rf_tx);
    snprintf(h, sizeof(h), "-9 to %d dBm", g_ui->maxTxPower());
    input_screen("TX power, dBm", b, 4, false, 14, SydScreen::RadioSettings, h);
  });
#ifndef MESHSYD_HOST   // this device's own radio (the app protocol has no command for it). At once, not staged: the mesh doesn't notice
  settings_row(g2, I_BOLT, C_AMBER, "RX boost",
               !the_mesh.uiRxBoost() ? "Off" : the_mesh.uiNearSaveActive() ? "On \xC2\xB7 paused, saving" : "On", true, [](lv_event_t* e) {
    if (!the_mesh.uiSetRxBoost(!the_mesh.uiRxBoost())) g_ui->toast("The radio refused it");
    g_ui->show(SydScreen::RadioSettings);
  }, false);
#endif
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
    lv_obj_t* rv = wide_btn(br, "Revert", false, [](lv_event_t* e) { g_ui->radioEditStart(); g_ui->show(SydScreen::RadioSettings); });
    lv_obj_t* ap = wide_btn(br, "Apply", true, [](lv_event_t* e) {
      const NodePrefs* p = g_ui->nodePrefs();
      bool mesh_change = g_ui->_rf_freq != p->freq || g_ui->_rf_bw != p->bw || g_ui->_rf_sf != p->sf || g_ui->_rf_cr != p->cr;
      if (!mesh_change) { g_ui->radioApply(); g_ui->show(SydScreen::RadioSettings); return; }
      confirm_modal("Change radio settings?", "Nodes on other settings can't hear this one: it leaves the current "
                    "mesh unless the others change too.", "Apply", [](lv_event_t* e) {
        close_modal(); g_ui->radioApply(); g_ui->show(SydScreen::RadioSettings);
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
  sub_header(root, "Node", SydScreen::Settings);
  lv_obj_t* body = scroll_body(root);
  lv_obj_t* g1 = group_box(body);
#ifdef MESHSYD_HOST
  bool pick = meshsyd_can_pick_picture();
#else
  bool pick = false;
#endif
  settings_row(g1, I_USER, C_ACCENT, "Name", _node_prefs->node_name, !pick, [](lv_event_t* e) { g_ui->show(SydScreen::EditName); });
#ifdef MESHSYD_HOST
  if (pick)
    settings_row(g1, I_IMAGE, C_GREEN, "Picture", meshsyd_has_picture(the_mesh.selfPubKey()) ? "Set" : "None", true,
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
  settings_row(g2, I_QR, C_ACCENT, "Share my contact", "", false, [](lv_event_t* e) { share_me_modal(); });
#ifdef MESHSYD_HOST
  settings_row(g2, I_COPY, C_GREEN, "Copy public key", "", true, [](lv_event_t* e) {
    char h[72]; const uint8_t* k = the_mesh.selfPubKey();
    for (int i = 0; i < 32; i++) snprintf(h + i * 2, 3, "%02X", k[i]);
    meshsyd_copy(h); g_ui->toast("Public key copied");
  }, false);
#endif

  lv_obj_t* g3 = group_box(body);
  settings_row(g3, I_KEY, C_AMBER, "Show private key", "", false, [](lv_event_t* e) {
    confirm_modal("Show the private key?", "Anyone who sees it can read this node's messages and pose as it. "
                  "Use it to back up the node or move its identity to another one.", "Show", [](lv_event_t* e) {
      close_modal();
      if (g_ui->nodeKeyHex(g_key_hex, sizeof(g_key_hex))) key_modal();
    }, nullptr);
  });
  settings_row(g3, I_KEY, C_RED, "Import private key", "", true, [](lv_event_t* e) {
    confirm_modal("Replace this node's identity?", "The node takes the identity of the imported key. Contacts "
                  "know it by that key; back up the current one first if you may want it back.", "Continue", [](lv_event_t* e) {
      close_modal();
      input_screen("Private key", "", 140, false, 15, SydScreen::NodeInfo, "128 hex digits (64 bytes), as Show private key gives it.");
    }, nullptr);
  });
}
