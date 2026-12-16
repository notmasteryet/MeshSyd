// MeshSyd touch view: repeater mode — Home, Status and the Repeater / Posts tabs for a node on USB.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "touch.h"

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
  label(adv, I_BULLHORN, &icons_14, C_ACC_INK);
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
  action_btn(a0, I_HEART, "Status", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->show(CydScreen::Status); });
  action_btn(a0, I_TERMINAL, "Console", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->show(CydScreen::Console); });
  lv_obj_t* a1 = pair();
  action_btn(a1, I_USERS, "Neighbors", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->requestNeighbors(); g_ui->show(CydScreen::Neighbors); });
  action_btn(a1, I_BULLHORN, "Advert", C_CARD2, C_TXT, [](lv_event_t* e) { advert_modal(); });
  lv_obj_t* a2 = pair();
  action_btn(a2, I_CLOCK, "Set clock", C_CARD2, C_TXT, [](lv_event_t* e) {
    confirm_modal("Set its clock?", "To this device's time. (MeshCore can't move a clock back: a clock that's ahead stays.)", "Set",
                  [](lv_event_t* e) { close_modal(); g_ui->rptAction(2); }, nullptr, false);
  });
  action_btn(a2, I_POWER, "Reboot", C_CARD2, C_RED, [](lv_event_t* e) {
    confirm_modal("Reboot the repeater?", "It restarts; USB drops for a moment and the app goes back to the connection screen.", "Reboot",
                  [](lv_event_t* e) { close_modal(); g_ui->rptAction(3); }, nullptr, true);
  });
  lv_obj_t* hint = label(body, "Its settings: Console, e.g. get name, set name, get radio, set tx 22, set advert.interval 120.", &F10, C_TXT3);
  lv_obj_set_style_text_font(hint, &inter_10, 0);
  lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(hint, lv_pct(100));
  tab_bar(root, CydScreen::Repeater, totalUnread());
}
