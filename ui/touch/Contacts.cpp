// MeshSyd touch view: Contacts, a contact's page, Activity and message info.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "touch.h"

static void contact_click_cb(lv_event_t* e) { g_ui->openContact((int)(intptr_t)lv_event_get_user_data(e)); }
static void filter_cb(lv_event_t* e) { g_ui->setContactFilter((int)(intptr_t)lv_event_get_user_data(e)); }

void UITask::buildContacts() {
  lv_obj_t* root = screen_root();
  int total = the_mesh.getNumContacts();
  lv_obj_t* tb = title_bar(root, "Contacts");
  icon_btn(tb, I_TOWER, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { share_me_modal(); }, nullptr);
#ifdef MESHSYD_HOST
  icon_btn(tb, I_PLUS, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) {   // scan their QR code, paste, or type the key
    static const char* const qr[] = { "Scan QR code", "Paste from clipboard", "Enter the key" };
    bool cam = meshsyd_can_scan_qr();
    choice_modal("Add contact", cam ? "Scan the QR code their MeshCore app shows (Share contact), paste their contact "
                                      "link or key, or type the key."
                                    : "Paste their contact link (Share contact) or public key, or type the key.",
                 cam ? qr : qr + 1, cam ? 3 : 2, [](lv_event_t* e) {
      close_modal();
      int k = (int)(intptr_t)lv_event_get_user_data(e) + (meshsyd_can_scan_qr() ? 0 : 1);
      if (k == 0) meshsyd_scan_qr();
      else if (k == 1) meshsyd_paste_contact();
      else g_ui->show(SydScreen::ContactName);
    });
  }, nullptr);
  if (false)
#endif
  icon_btn(tb, I_PLUS, 30, 26, C_CARD2, C_ACCENT, nav_cb, (void*)(intptr_t)SydScreen::ContactName);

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
      lv_obj_add_event_cb(s, [](lv_event_t* e) { g_ui->setContactFilter(0); g_ui->show(SydScreen::ContactSearch); }, LV_EVENT_LONG_PRESSED, nullptr);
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
  tab_bar(root, SydScreen::Contacts, totalUnread());
}

lv_obj_t* action_btn(lv_obj_t* p, const char* icon, const char* text, uint32_t bg, uint32_t fg, lv_event_cb_t cb) {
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


void UITask::buildContactDetail() {
  ContactInfo* cp = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!cp) { show(SydScreen::Contacts); return; }
  ContactInfo ci = *cp;
  lv_obj_t* root = screen_root();

  lv_obj_t* hd = row(root, 34, 4);
  lv_obj_set_style_pad_left(hd, DPS(2), 0);
  icon_btn(hd, I_LEFT, 30, 30, 0, C_TXT, nav_cb, (void*)(intptr_t)SydScreen::Contacts);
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

  if (ci.type != ADV_TYPE_REPEATER && ci.type != ADV_TYPE_ROOM && ci.type != ADV_TYPE_SENSOR) {   // what this contact
    // may ask us for (telemetry permissions, per contact); repeaters, rooms and sensors never ask
    char pt[40];
    lv_obj_t* gp = group_box(body);
    settings_row(gp, I_BOLT, C_GREEN, "Can see my telemetry", contactPermsText(pt, sizeof(pt)), true,
                 [](lv_event_t* e) { perms_modal(); }, true);
  }

  {   // notes: anything worth remembering about this node (where it is, who runs it, ...)
    static char note[SYD_NOTE_LEN];   // (off the stack)
    bool has = contactNote(ci.id.pub_key, note, sizeof(note));
    lv_obj_t* gn = group_box(body);
    settings_row(gn, I_INFO, C_ACCENT, "Notes", has ? "Edit" : "Add", !has, [](lv_event_t* e) { g_ui->show(SydScreen::ContactNote); }, true);
    if (has) {
      lv_obj_t* l = label(gn, note, &F12, C_TXT);
      lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
      lv_obj_set_width(l, lv_pct(100));
      lv_obj_set_style_pad_hor(l, DPS(10), 0); lv_obj_set_style_pad_ver(l, DPS(7), 0);
    }
  }
#ifdef MESHSYD_FEED
  if (meshsyd_feed_on()) {   // MQTT observers: which hear this node directly
    lv_obj_t* go = group_box(body);
    char hl[6][96]; int hn = hearLines(ci.id.pub_key, hl, 6);
    lv_obj_t* hc = col(go, lv_pct(100), LV_SIZE_CONTENT, 3);
    lv_obj_set_style_pad_hor(hc, DPS(10), 0);
    lv_obj_set_style_pad_ver(hc, DPS(7), 0);
    label(hc, hn ? "Heard directly by observers" : "No observer reports hearing it directly yet", &F12, hn ? C_TXT : C_TXT3);
    for (int i = 0; i < hn; i++) {
      lv_obj_t* l = label(hc, hl[i], &F10, C_TXT2);
      lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
      lv_obj_set_width(l, lv_pct(100));
    }
  }
#endif
  // waits on this page, until the reply or the timeout
  if (_login_pending && memcmp(_admin_pub, ci.id.pub_key, 6) == 0)
    wait_line(body, ci.type == ADV_TYPE_ROOM ? "Joining the room\xE2\x80\xA6" : "Logging in\xE2\x80\xA6", Wait::Login);
  if (_ping_tag) wait_line(body, "Ping sent, waiting for the reply\xE2\x80\xA6", Wait::Ping);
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
    action_btn(r1, I_HEART, "Status", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Status); });
    action_btn(r1, I_TERMINAL, "Console", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Console); });
  } else if (node) {
    lv_obj_t* a0 = pair();
    action_btn(a0, I_HEART, "Status", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Status); });
    action_btn(a0, I_TERMINAL, "Console", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Console); });
    if (ci.type == ADV_TYPE_REPEATER) {
      lv_obj_t* a3 = pair();
      action_btn(a3, I_USERS, "Neighbors", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Neighbors); });
      action_btn(a3, I_BULLHORN, "Advert", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->repeaterAdvert(); });
    }
  }
  if (ci.type == ADV_TYPE_SENSOR) {   // its readings and settings, or any command (an admin login first)
    lv_obj_t* s0 = pair();
    action_btn(s0, I_THERMO, "Sensor", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->sensorOpen(); });
    action_btn(s0, I_TERMINAL, "Console", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->adminOpen(SydScreen::Console); });
  }
  if (!room) {
    lv_obj_t* a1 = pair();
    if (person)
      action_btn(a1, I_CHAT, "Message", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->contactMessage(); });
    if (node) action_btn(a1, I_TOWER, "Ping", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->contactPing(); });
    else action_btn(a1, I_CHART, "Telemetry", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->telemetryOpen(); });
#if defined(MESHSYD_HOST) && !defined(MESHSYD_HANDHELD)
    if (!person && (ci.gps_lat || ci.gps_lon) && meshsyd_can_open_map())   // beside Ping / Telemetry: the community map, centered on it
      action_btn(a1, I_MAP, "Map", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->openMap(g_ui->detailPub()); });
#endif
  }
#if defined(MESHSYD_HOST) && !defined(MESHSYD_HANDHELD)
  if ((room || person) && (ci.gps_lat || ci.gps_lon) && meshsyd_can_open_map()) {   // it advertises a position: the community map, centered on it
    lv_obj_t* m = pair();
    action_btn(m, I_MAP, "Map", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->openMap(g_ui->detailPub()); });
  }
#endif
#ifdef MESHSYD_OFFLINE_MAP
  if (ci.gps_lat || ci.gps_lon) {
    lv_obj_t* t = pair();
    action_btn(t, I_CHART, "Terrain", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->openTerrain(g_ui->detailPub(), SydScreen::ContactDetail); });
  }
#endif
  lv_obj_t* a2 = pair();
  action_btn(a2, I_SYNC, "Reset path", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->contactResetPath(); });
  action_btn(a2, I_ROUTE, "Edit path", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->pathEditOpen(); });
  a2 = pair();
  if (_delete_armed)
    action_btn(a2, I_TRASH, "Confirm", 0x5A1F1F, C_RED, [](lv_event_t* e) { g_ui->contactDelete(); });
  else
    action_btn(a2, I_TRASH, "Delete", C_CARD2, C_RED, [](lv_event_t* e) { g_ui->contactDelete(); });
  if (isIgnored(ci.id.pub_key))
    action_btn(a2, I_BELL, "Unignore", 0x3A2E12, C_AMBER_TXT, [](lv_event_t* e) { g_ui->toggleIgnore(); });
  else
    action_btn(a2, I_BELL_OFF, "Ignore", C_CARD2, C_TXT2, [](lv_event_t* e) { g_ui->toggleIgnore(); });
  {
    lv_obj_t* a4 = pair();
    if (ci.flags & 0x01)
      action_btn(a4, I_STAR, "Favourite", 0x3A2E12, C_AMBER_TXT, [](lv_event_t* e) { g_ui->toggleFavourite(); });
    else
      action_btn(a4, I_STAR, "Favourite", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->toggleFavourite(); });
  }
  if ((node || ci.type == ADV_TYPE_SENSOR) && (hasSavedPassword(ci.id.pub_key) || isAdminFor(ci.id.pub_key))) {   // (sensors log in too)
    lv_obj_t* fr = row(body, 34, 6);
    lv_obj_set_flex_align(fr, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_radius(fr, DPS(10), 0);
    pressable(fr, C_CARD);
    lv_obj_add_event_cb(fr, [](lv_event_t* e) { g_ui->forgetPassword(); }, LV_EVENT_CLICKED, nullptr);
    label(fr, I_LOCK, &icons_14, C_TXT2);
    label(fr, hasSavedPassword(ci.id.pub_key) ? (room ? "Forget room password" : "Forget saved password") : "Log out", &F12, C_TXT2);
  }

  tab_bar(root, SydScreen::Contacts, totalUnread());
}

lv_obj_t* sub_header(lv_obj_t* root, const char* title, SydScreen back) {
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
  sub_header(root, "Activity", SydScreen::Settings);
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
    const SydEvent& e = eventAt(i);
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
  tab_bar(root, SydScreen::Settings, totalUnread());
}

// A message's Details: how it went out (attempts, route), the repeats heard, the ACK; or how it arrived.
void UITask::buildMsgInfo() {
  lv_obj_t* root = screen_root();
  sub_header(root, "Message details", SydScreen::Conversation);
  lv_obj_t* body = col(root, lv_pct(100), 1, 4);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
  static char lines[24][96]; uint8_t kinds[24];
  int n = msgInfo(lines, kinds, 24);
  const SydMsg* m = msgAt(_info_slot);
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
  tab_bar(root, SydScreen::Chats, totalUnread());
}

// A repeater's neighbours: name (or key prefix), SNR, last heard. Strongest first.
// Tap a neighbour: what we know, then Open contact / Route via the repeater, or Add (full key from the repeater).
static int g_nb_sel = -1;
static uint8_t g_nb_act[3];   // the menu's buttons: 1 open, 2 route via, 3 add + route, 4 add
void neighbor_menu(int i) {
  if (i < 0 || i >= g_ui->neighborCount()) return;
  g_nb_sel = i;
  const SydNeighbor& nb = g_ui->neighborAt(i);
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
