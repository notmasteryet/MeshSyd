// MeshSyd touch view: remote admin screens — neighbours, telemetry, status, the console.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "touch.h"

void UITask::buildNeighbors() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s", rptMode() ? "Neighbors" : ci ? ci->name : "Neighbors");
  lv_obj_t* hd = sub_header(root, t, rptMode() ? SydScreen::Repeater : SydScreen::ContactDetail);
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
  else if (_nb_pending) snprintf(h, sizeof(h), "Refreshing\xE2\x80\xA6");
  else if (_nbk_pending) snprintf(h, sizeof(h), "Asking it for a neighbor's key\xE2\x80\xA6");
  else if (!n) snprintf(h, sizeof(h), mine && _nb_at ? "It hasn't heard any neighbors yet" : "No list yet \xE2\x80\x94 tap refresh");
  else if (_nb_total > n) snprintf(h, sizeof(h), "Heard directly: %u \xC2\xB7 strongest %d", _nb_total, n);
  else snprintf(h, sizeof(h), "Heard directly: %u", _nb_total);
  if (_nb_pending || _nbk_pending) wait_line(body, h, _nb_pending ? Wait::Neighbors : Wait::NeighborKey);
  else {
    lv_obj_t* hl = label(body, h, &F12, C_TXT2);
    lv_obj_set_style_pad_ver(hl, DPS(6), 0);
  }
  for (int i = 0; i < n; i++) {
    const SydNeighbor& nb = _nb[i];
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
  tab_bar(root, rptMode() ? SydScreen::Repeater : SydScreen::Contacts, totalUnread());
}

void fmt_dur(uint32_t s, char* b, size_t n) {
  if (s >= 86400) snprintf(b, n, "%lud %luh", (unsigned long)(s / 86400), (unsigned long)(s % 86400 / 3600));
  else if (s >= 3600) snprintf(b, n, "%luh %lum", (unsigned long)(s / 3600), (unsigned long)(s % 3600 / 60));
  else snprintf(b, n, "%lum %lus", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

// Telemetry (Cayenne LPP) as a card of rows, one a reading ([channel][type][value...]; channel 1 = the node
// itself, more channels: its sensors, e.g. an ADC as "Analog in 2" or "Voltage 3"). first_k/first_v: an extra
// first row (e.g. the round trip). The number of readings.
int telemetry_card(lv_obj_t* body, const uint8_t* data, int len, const char* first_k, const char* first_v) {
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
  if (first_k) add(first_k, first_v);
  int items = 0;
  char v[48];
  for (int i = 0; i + 2 <= len; ) {
    if (data[i] == 0) break;   // channel 0: the encryption's zero padding after the data (MeshCore uses 1 and up)
    char k[24], kk[32];
    int sz = meshsyd_lpp_item(data[i + 1], &data[i + 2], k, sizeof(k), v, sizeof(v));
    if (sz == 0 || i + 2 + sz > len) break;
    uint8_t ch = data[i];
    if (ch == 1 && data[i + 1] == 116) snprintf(k, sizeof(k), "Battery");
    if (ch == 1 && data[i + 1] == 103) snprintf(k, sizeof(k), "Temperature");
    if (ch > 1) snprintf(kk, sizeof(kk), "%s %u", k, ch); else snprintf(kk, sizeof(kk), "%s", k);
    add(kk, v);
    items++;
    i += 2 + sz;
  }
  if (!items && !first_k) add("Readings", "none");
  return items;
}

void UITask::buildTelemetry() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s", ci ? ci->name : "Telemetry");
  lv_obj_t* hd = sub_header(root, t, SydScreen::ContactDetail);
  icon_btn(hd, I_SYNC, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { g_ui->requestTelemetry(); }, nullptr);

  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

  if (_tm_state == 1) wait_line(body, "Asking for telemetry\xE2\x80\xA6", Wait::Telemetry);
  else if (_tm_state != 2) {
    const char* m = _tm_state == 1 ? "Asking for telemetry\xE2\x80\xA6"
                  : _tm_state == 3 ? "No reply. They may be out of reach, or not share telemetry: MeshCore nodes don't, until their owner allows it."
                  : _tm_state == 4 ? "The request couldn't be sent." : "Tap refresh to ask for their telemetry.";
    lv_obj_t* l = label(body, m, &F12, C_TXT2);
    lv_obj_set_style_pad_top(l, DPS(20), 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    tab_bar(root, SydScreen::Contacts, totalUnread());
    return;
  }
  char v[48];
  int n = snprintf(v, sizeof(v), "%lu.%lu s", _tm_rtt / 1000, (_tm_rtt % 1000) / 100);
  if (_tm_has_snr) snprintf(v + n, sizeof(v) - n, " \xC2\xB7 SNR %d dB", _tm_snr);
  int items = telemetry_card(body, _tm_data, _tm_len, "Round trip", v);
  if (items <= 1) {   // battery only (or nothing): what they allow us
    lv_obj_t* l = label(body, "They share only what's above.", &F10, C_TXT2);
    lv_obj_set_style_text_font(l, &inter_10, 0);
  }
  tab_bar(root, SydScreen::Contacts, totalUnread());
}

void UITask::buildStatus() {
  if (rptMode()) { buildRptStatus(); return; }
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s", ci ? ci->name : "Status");
  lv_obj_t* hd = sub_header(root, t, SydScreen::ContactDetail);
  icon_btn(hd, I_SYNC, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { g_ui->requestStatus(); }, nullptr);

  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

  if (_status_len < 48 && _status_pending) wait_line(body, "Requesting status\xE2\x80\xA6", Wait::Status);
  else if (_status_len < 48) {
    lv_obj_t* l = label(body, _status_pending ? "Requesting status\xE2\x80\xA6" : "No status yet \xE2\x80\x94 tap refresh", &F12, C_TXT2);
    lv_obj_set_style_pad_top(l, DPS(20), 0);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    tab_bar(root, SydScreen::Contacts, totalUnread());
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
  if (_status_len >= 48 && _status_pending) wait_line(body, "Refreshing\xE2\x80\xA6", Wait::Status);
  else if (_status_len >= 48) {
    char upd[40]; unsigned long ago = (millis() - _status_at) / 1000;
    snprintf(upd, sizeof(upd), "Updated %lus ago", ago);
    lv_obj_t* ul = label(body, upd, &F10, C_TXT3);
    lv_obj_set_style_text_font(ul, &inter_10, 0);
  }
  tab_bar(root, SydScreen::Contacts, totalUnread());
}

static void cli_chip_cb(lv_event_t* e) { g_ui->sendCli((const char*)lv_event_get_user_data(e)); }

void UITask::buildConsole() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Console \xC2\xB7 %s", rptMode() ? _node_prefs->node_name : ci ? ci->name : "");
  sub_header(root, t, rptMode() ? SydScreen::Repeater : SydScreen::ContactDetail);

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
    if (_cli_pending) last = wait_line(log, "Waiting for the reply\xE2\x80\xA6", Wait::Cli);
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
  lv_obj_add_event_cb(fake, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)SydScreen::CliInput);
  label(fake, "Type a command\xE2\x80\xA6", &F12, C_TXT3);

  if (last) { lv_obj_update_layout(log); lv_obj_scroll_to_view(last, LV_ANIM_OFF); }
}
