// MeshSyd touch view: the route editor, channels (name, key, info, share) and opening MeshCore links.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "touch.h"

static void pe_add_cb(lv_event_t* e) { g_ui->pathEditAdd((int)(intptr_t)lv_event_get_user_data(e)); }
static void pe_rm_cb(lv_event_t* e) { g_ui->pathEditRemove((int)(intptr_t)lv_event_get_user_data(e)); }

lv_obj_t* wait_line(lv_obj_t* p, const char* text, UITask::Wait w) {
  lv_obj_t* r = row(p, 30, 6);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_ver(r, DPS(4), 0);
  lv_obj_t* l = label(r, text, &F12, C_ACCENT);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_flex_grow(l, 1);
  lv_obj_t* b = chip(r, "Cancel", C_CARD2, C_TXT);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  pressable(b, C_CARD);
  lv_obj_add_event_cb(b, [](lv_event_t* e) { g_ui->cancelWait((UITask::Wait)(intptr_t)lv_event_get_user_data(e)); },
                      LV_EVENT_CLICKED, (void*)(intptr_t)w);
  return r;
}

lv_obj_t* chip(lv_obj_t* p, const char* text, uint32_t bg, uint32_t fg) {
  lv_obj_t* c = box(p, LV_SIZE_CONTENT, 24, bg, 12);
  lv_obj_set_style_pad_hor(c, DPS(9), 0);
  lv_obj_t* l = label(c, text, &F12, fg);
  lv_obj_center(l);
  return c;
}

void UITask::buildPathEdit() {
  ContactInfo* cp = _pe_trace ? nullptr : the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!cp && !_pe_trace) { show(SydScreen::Contacts); return; }
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Route to %s", cp ? cp->name : "");
  sub_header(root, _pe_trace ? "Trace route" : t, _pe_trace ? SydScreen::Settings : SydScreen::ContactDetail);

  // one scrolling page: the route, a trace's result and the hint grow with the hops; on a short screen
  // (landscape) a fixed top part left the list no room
  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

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
    else { char id[9]; hex_id(_pe_path[i], _pe_hsz, id, sizeof(id)); snprintf(nm, sizeof(nm), "%s " I_CLOSE, id); }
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

  if (_pe_trace && _trace_tag) wait_line(body, _trace_result, Wait::Trace);
  else if (_pe_trace && _trace_result[0]) {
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
  lv_obj_t* list = col(body, lv_pct(100), LV_SIZE_CONTENT, 0);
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
    lv_obj_add_event_cb(b2, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)SydScreen::PathInput);
    lv_obj_t* b3 = action_btn(bar, I_ROUTE, "Send trace", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->traceSend(); });
    lv_obj_set_width(b2, DPS(70)); lv_obj_set_width(b3, DPS(140));
    return;
  }
  lv_obj_t* b1 = action_btn(bar, I_SYNC, "Flood", C_CARD2, C_TXT, [](lv_event_t* e) { g_ui->pathEditSave(true); });
  lv_obj_t* b2 = action_btn(bar, I_HASH, "IDs", C_CARD2, C_TXT, nav_cb);
  lv_obj_remove_event_cb(b2, nav_cb);
  lv_obj_add_event_cb(b2, nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)SydScreen::PathInput);
  lv_obj_t* b3 = action_btn(bar, I_CHECK, "Save", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->pathEditSave(false); });
  lv_obj_set_width(b1, DPS(70)); lv_obj_set_width(b2, DPS(64)); lv_obj_set_width(b3, DPS(80));
}

void UITask::buildChannelName() {
  input_screen("New channel: name", "", 31, false, 6, SydScreen::Chats, "Start with # (e.g. #test) to join a public hashtag channel. Any other name: a private channel, key next.");
}

void UITask::buildChannelKey() {
  char t[48]; snprintf(t, sizeof(t), "Key for %s", _new_ch_name);
  input_screen(t, "", 60, false, 7, SydScreen::ChannelName,
               "Shared key: 32 hex digits (spaces OK). Leave empty to create a new private channel with a random key.");
}

void UITask::buildChannelInfo() {
  ChannelDetails cd;
  if (_info_chan < 0 || !the_mesh.getChannel(_info_chan, cd) || !cd.name[0]) { show(SydScreen::Chats); return; }
  lv_obj_t* root = screen_root();
  sub_header(root, cd.name, _open_conv >= 0 ? SydScreen::Conversation : SydScreen::Chats);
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
    lv_obj_add_event_cb(lv_obj_get_child(r0, 0), nav_cb, LV_EVENT_CLICKED, (void*)(intptr_t)SydScreen::SharePick);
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
  if (_leave_armed) action_btn(r, I_LEAVE, "Confirm leave", 0x5A1F1F, C_RED, [](lv_event_t* e) { g_ui->leaveChannel(); });
  else action_btn(r, I_LEAVE, "Leave channel", C_CARD2, C_RED, [](lv_event_t* e) { g_ui->leaveChannel(); });
  lv_obj_set_width(lv_obj_get_child(r, 0), DPS(160));
  tab_bar(root, SydScreen::Chats, totalUnread());
}

void UITask::buildContactType() {
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "%s is a\xE2\x80\xA6", _new_ct_name);
  sub_header(root, t, SydScreen::ContactKey);
  lv_obj_t* body = col(root, lv_pct(100), 1, 10);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_all(body, DPS(14), 0);
  struct T { const char* icon; const char* name; uint8_t type; } ts[] = {
    { I_USER, "Person", ADV_TYPE_CHAT }, { I_TOWER, "Repeater", ADV_TYPE_REPEATER }, { I_CHAT, "Room server", ADV_TYPE_ROOM },
    { I_THERMO, "Sensor", ADV_TYPE_SENSOR } };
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
  if (!the_mesh.getChannel(_info_chan, cd)) { show(SydScreen::Chats); return; }
  lv_obj_t* root = screen_root();
  char t[48]; snprintf(t, sizeof(t), "Share %s with\xE2\x80\xA6", cd.name);
  sub_header(root, t, SydScreen::ChannelInfo);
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
#ifdef MESHSYD_HOST
  if (!strncmp(url, "meshsyd://contact/", 18)) { openContactLink(url); return; }   // from a map page
#endif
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
