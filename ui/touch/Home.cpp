// MeshSyd touch view: Home (clock, radio, feed, GPS) and the chat list helpers it shares with Chats.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "touch.h"

// =====================================================================
// screens
// =====================================================================
// Live radio values on Home (updated in loop() without rebuilding the screen).
lv_obj_t* g_noise_lbl = nullptr;
lv_obj_t* g_rx_lbl = nullptr;
static int g_noise_shown = 1;
int g_rx_shown = 1;
lv_obj_t* g_feed_lbl = nullptr;   // Home: MQTT feed summary (host)
lv_obj_t* g_feed_sec[2] = { nullptr, nullptr };   // MQTT settings: the feed's / observer's status (host)
lv_obj_t* g_feed_chip = nullptr;  // Home status bar: MQTT feed state (host)
#ifdef MESHSYD_FEED
static void feed_chip_style(lv_obj_t* chip) {
  int st = meshsyd_feed_state();
  static const uint32_t FG[] = { C_TXT3, C_AMBER_TXT, C_GREEN, C_RED }, BG[] = { C_CARD2, 0x3A2E10, 0x123A24, 0x3A1414 };
  lv_obj_set_style_bg_color(chip, lv_color_hex(BG[st]), 0);
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(chip); i++)
    lv_obj_set_style_text_color(lv_obj_get_child(chip, i), lv_color_hex(FG[st]), 0);
}
#endif
lv_obj_t* g_gps_lbl = nullptr;   // Home: the node's GPS position (host; nodes that have a GPS)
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
lv_obj_t* g_gps_icon = nullptr;  // Home's status bar: this board's GPS (MESHSYD_BOARD_GPS); host: the node's
#if defined(MESHSYD_BOARD_GPS) || defined(MESHSYD_HOST)
#define GPS_ICON
#ifdef MESHSYD_HOST
static int meshsyd_gps_state() { int st = the_mesh.uiGps(nullptr, nullptr, nullptr, nullptr); return st > 1 ? st - 1 : 0; }
#endif
static void gps_icon_style() {   // hidden: off; grey: searching; green: has a fix
  int st = meshsyd_gps_state();
  if (st) lv_obj_clear_flag(g_gps_icon, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(g_gps_icon, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_style_text_color(g_gps_icon, lv_color_hex(st == 2 ? C_GREEN : C_TXT3), 0);
}
#endif
lv_obj_t* g_spark[2] = { nullptr, nullptr };   // Home: noise, battery
static SparkCtx g_spark_ctx[2];
void radio_refresh_labels(float bw) {
  static uint32_t next_spark = 0;
  if (millis() >= next_spark) {   // new samples come every 15 s / 60 s
    next_spark = millis() + 5000;
    for (auto o : g_spark) if (o) lv_obj_invalidate(o);
    if (g_feed_lbl) { char fs[160]; g_ui->feedSummary(fs, sizeof(fs)); lv_label_set_text(g_feed_lbl, fs); }
#ifdef MESHSYD_FEED
    for (int k = 0; k < 2; k++) if (g_feed_sec[k]) {
      char st[96]; meshsyd_feed_status(st, sizeof(st), k == 1);
      lv_label_set_text(g_feed_sec[k], st);
      lv_obj_set_style_text_color(g_feed_sec[k], lv_color_hex(strncmp(st, "Error", 5) == 0 ? C_RED : C_TXT2), 0);
    }
#endif
#ifdef GPS_ICON
    if (g_gps_icon) gps_icon_style();
#endif
    if (g_gps_lbl) {
      char gt[64];
      if (gps_text(gt, sizeof(gt))) { lv_label_set_text(g_gps_lbl, gt); lv_obj_clear_flag(g_gps_lbl, LV_OBJ_FLAG_HIDDEN); }
      else lv_obj_add_flag(g_gps_lbl, LV_OBJ_FLAG_HIDDEN);
    }
#ifdef MESHSYD_FEED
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
#ifdef MESHSYD_NEAR_SAVE
  const bool eco = the_mesh.uiNearSaveActive();   // saving power near a repeater
#else
  const bool eco = false;
#endif
  lv_obj_set_style_max_width(nml, DPS(SW() - (repeatOn() ? 150 : 90) - (regionName()[0] ? 60 : 0) - (offline() ? 60 : 0) - (eco ? 26 : 0)), 0);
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
#ifdef MESHSYD_FEED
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
    lv_obj_add_event_cb(fc, [](lv_event_t* e) { g_ui->show(SydScreen::Settings); }, LV_EVENT_CLICKED, nullptr);
    feed_chip_style(fc);
    g_feed_chip = fc;
  }
#endif
  if (eco) {   // power save near a repeater engaged (RX boost off, TX cut): a tiny green tag
    lv_obj_t* el = label(sb, "eco", &F10, C_GREEN);
    lv_obj_set_style_text_font(el, &inter_10, 0);
  }
  bool conn = bleConnected();
#ifdef GPS_ICON
  g_gps_icon = label(sb, I_PIN, &icons_14, C_TXT3);
  gps_icon_style();
#endif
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
    if (two_col) {   // wider than the clock column
      lv_label_set_long_mode(uc, LV_LABEL_LONG_WRAP);
      lv_obj_set_width(uc, lv_pct(100));
      lv_obj_set_style_text_align(uc, LV_TEXT_ALIGN_CENTER, 0);
    }
  }
  // radio parameters: freq · bandwidth · SF · CR · TX power
  {
    char bw[12];
    float b = _node_prefs->bw;
    if (b == (int)b) snprintf(bw, sizeof(bw), "%d", (int)b); else snprintf(bw, sizeof(bw), "%.1f", b);
    char rp[64];
#ifdef MESHSYD_NEAR_SAVE   // saving power near a repeater: the cut TX power
    int txp = the_mesh.uiTxPowerNow();
#else
    int txp = _node_prefs->tx_power_dbm;
#endif
    snprintf(rp, sizeof(rp), I_SIGNAL " %.3f MHz \xC2\xB7 BW%s \xC2\xB7 SF%u \xC2\xB7 CR%u \xC2\xB7 %ddBm",
             _node_prefs->freq, bw, _node_prefs->sf, _node_prefs->cr, txp);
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
    lv_obj_add_event_cb(card, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)SydScreen::Chats);
    lv_obj_t* n = box(card, 22, 22, C_AMBER, 11);
    char nb[8]; snprintf(nb, sizeof(nb), "%d", unread > 99 ? 99 : unread);
    lv_obj_center(label(n, nb, &F12B, C_AMBER_INK));
    lv_obj_t* tc = col(card, 1, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(tc, 1);
    label(tc, unread == 1 ? "New message" : "New messages", &F12B, C_AMBER_TXT);
    char who[64] = "";
    for (int i = 0; i < SYD_MAX_CONVS; i++) {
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
  // A narrow right column (a short landscape screen under ~480 wide): the cards in two rows of two,
  // caption and value only, so the text keeps its room.
  const bool grid = two_col && SW() < 480 && ncards == 4;
  const lv_coord_t card_h = grid ? 36 : 66;   // caption, value (, sparkline)
  lv_obj_t* stats = row(body, grid ? LV_SIZE_CONTENT : card_h, 6);
  if (grid) {
    lv_obj_set_flex_flow(stats, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(stats, DPS(5), 0);
    lv_obj_set_style_pad_column(stats, DPS(5), 0);
    lv_obj_set_style_pad_row(body, DPS(5), 0);
  }
  struct S { const char* k; char v[12]; uint32_t col; } st[4] = {
    { "Heard 24h", "", C_TXT }, { "Last RX dBm", "", C_TXT }, { "Noise dBm", "", C_TXT }, { "Node battery", "", C_TXT } };
  if (!grid && ((two_col && SW() < 480) || SW() < 300 + 80 * (ncards - 3))) {   // narrow cards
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
    lv_obj_t* c = col(stats, grid ? lv_pct(47) : 1, card_h, 1);
    if (!grid) lv_obj_set_flex_grow(c, 1);   // grid: two to a row at 47% (LVGL sizes growing items from 0: no wrap)
    if (grid) lv_obj_set_style_pad_ver(c, DPS(2), 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, DPS(10), 0);
    lv_obj_set_style_pad_hor(c, DPS(two_col && SW() < 360 ? 4 : 8), 0);   // (three in half of 320: "-108" just fits)
    if (!grid) lv_obj_set_style_pad_ver(c, DPS(7), 0);
    lv_obj_t* kl = label(c, st[i].k, &F10, C_TXT2);
    lv_obj_set_style_text_font(kl, &inter_10, 0);
    lv_obj_t* vl = label(c, st[i].v, &inter_17b, st[i].col);
    if (i == 1) g_rx_lbl = vl;
    if (i == 2) { g_noise_lbl = vl; g_noise_shown = nf; }
    if (i >= 2 && !grid) {   // history: now at the right, older to the left on a log scale
      SparkCtx& sc = g_spark_ctx[i - 2];
      sc.s = i == 2 ? &_noise_hist : &_batt_hist; sc.kind = i == 2 ? SPARK_NOISE : SPARK_BATT; sc.bw = _node_prefs->bw;
      lv_obj_t* sp = sparkline(c, &sc, 14);   // the line runs 2 px inside the faint box
      lv_obj_set_style_pad_all(sp, DPS(2), 0);
      g_spark[i - 2] = sp;
    }
  }

  spacer(body);

  // advert button
  lv_obj_t* adv = row(body, grid ? 30 : 38, 7);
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
    label(top, I_BULLHORN, &icons_14, C_ACC_INK);
    label(top, "Send advert", &F12B, C_ACC_INK);
    lv_obj_t* al = label(adv, as + strlen("Last advert "), &F10, C_ACC_INK);   // "19:42 · flood · heard 3 repeats"
    lv_obj_set_style_text_font(al, &inter_10, 0);
    lv_obj_set_style_text_opa(al, LV_OPA_80, 0);
    one_line(al);
    lv_obj_set_style_max_width(al, lv_pct(100), 0);
  } else {
    label(adv, I_BULLHORN, &icons_14, C_ACC_INK);
    label(adv, "Send advert", &F12B, C_ACC_INK);
  }

  tab_bar(root, SydScreen::Home, unread);
}

void conv_click_cb(lv_event_t* e) { g_ui->openConversation((int)(intptr_t)lv_event_get_user_data(e)); }

// Hold a chat in the list: Mute / Unmute, Delete chat (contacts) or Clear messages (channels).
static int g_chat_sel = -1;
void chat_menu(int k) {
  if (k < 0 || k >= SYD_MAX_CONVS || !g_ui->conv(k).used) return;
  g_chat_sel = k;
  const SydConv& c = g_ui->conv(k);
  static const char* names[2];
  names[0] = c.muted ? "Unmute" : "Mute";
  names[1] = c.is_channel ? "Clear messages" : "Delete chat";
  choice_modal(c.name, c.is_channel ? "Channel chat" : "Chat (the contact stays)", names, 2, [](lv_event_t* e) {
    close_modal();
    int k = g_chat_sel;
    if ((int)(intptr_t)lv_event_get_user_data(e) == 0) { g_ui->toggleMute(k); g_ui->show(g_ui->screen()); return; }
    const SydConv& c = g_ui->conv(k);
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
      g_ui->show(g_ui->screen() == SydScreen::Conversation && g_ui->openConvIdx() < 0 ? SydScreen::Chats : g_ui->screen());
    }, nullptr, true);
  });
}

// Split view: [chat list | pane] above the tab bar. Returns the right pane; *left gets the left one.
lv_obj_t* split_panes(lv_obj_t* root, lv_obj_t** left) {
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
