// MeshSyd touch view: Chats and the open conversation.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "touch.h"
#ifndef MESHSYD_HOST
#include <esp_heap_caps.h>
#endif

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

// Shared styles for the message bubbles: local styles cost an allocation per property per object, which on the
// CYD (classic ESP32, ~45 KB heap) ran out with a long channel open. Set up again on each build (sizes follow
// the text-size setting); every object using them was deleted with the old screen.
enum { BS_BUB, BS_IN, BS_OUT, BS_MISSED, BS_PR_IN, BS_PR_OUT, BS_TXT, BS_TXT_MISSED, BS_WHO, BS_WHO_MISSED,
       BS_META, BS_META_OUT, BS_META_FAIL, BS_META_WARN, BS_WRAP, BS_N };
static lv_style_t g_bs[BS_N];
static bool g_bs_init = false;
static void bubble_styles() {
  for (int i = 0; i < BS_N; i++) { if (g_bs_init) lv_style_reset(&g_bs[i]); lv_style_init(&g_bs[i]); }
  g_bs_init = true;
  lv_style_t* b = &g_bs[BS_BUB];
  lv_style_set_width(b, LV_SIZE_CONTENT);
  lv_style_set_height(b, LV_SIZE_CONTENT);
  lv_style_set_layout(b, LV_LAYOUT_FLEX);
  lv_style_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
  lv_style_set_pad_row(b, DP(2));
  lv_style_set_radius(b, DPS(12));
  lv_style_set_pad_left(b, DPS(9)); lv_style_set_pad_right(b, DPS(9));
  lv_style_set_pad_top(b, DPS(6)); lv_style_set_pad_bottom(b, DPS(6));
  lv_style_set_bg_opa(b, LV_OPA_COVER);
  lv_style_set_bg_color(&g_bs[BS_IN], lv_color_hex(C_CARD2));
  lv_style_set_bg_color(&g_bs[BS_OUT], lv_color_hex(C_OUT));
  lv_style_set_bg_color(&g_bs[BS_MISSED], lv_color_hex(C_BG));   // only via the MQTT feed: an outline, no fill
  lv_style_set_border_width(&g_bs[BS_MISSED], DPS(1));
  lv_style_set_border_color(&g_bs[BS_MISSED], lv_color_hex(C_BORDER));
  lv_style_set_bg_color(&g_bs[BS_PR_IN], lv_color_hex(C_KEY));
  lv_style_set_bg_color(&g_bs[BS_PR_OUT], lv_color_hex(0x16507A));
  struct { int i; const lv_font_t* f; uint32_t c; } txt[] = {
    { BS_TXT, &F12, C_TXT }, { BS_TXT_MISSED, &F12, C_TXT3 }, { BS_WHO, &inter_10, C_ACCENT }, { BS_WHO_MISSED, &inter_10, 0x2F7EA8 },
    { BS_META, &inter_10, C_TXT3 }, { BS_META_OUT, &inter_10, C_OUT_META }, { BS_META_FAIL, &inter_10, C_RED },
    { BS_META_WARN, &inter_10, C_AMBER_TXT } };
  for (auto& t : txt) { lv_style_set_text_font(&g_bs[t.i], t.f); lv_style_set_text_color(&g_bs[t.i], lv_color_hex(t.c)); }
  for (int i : { BS_META_OUT, BS_META_FAIL, BS_META_WARN }) lv_style_set_text_align(&g_bs[i], LV_TEXT_ALIGN_RIGHT);
  lv_style_t* w = &g_bs[BS_WRAP];   // our own bubbles: a full-width row that puts them on the right
  lv_style_set_width(w, lv_pct(100));
  lv_style_set_height(w, LV_SIZE_CONTENT);
  lv_style_set_layout(w, LV_LAYOUT_FLEX);
  lv_style_set_flex_flow(w, LV_FLEX_FLOW_ROW);
  lv_style_set_flex_main_place(w, LV_FLEX_ALIGN_END);
}
static lv_obj_t* bubble_obj(lv_obj_t* p, int s1, int s2 = -1, int s3 = -1, lv_style_selector_t sel3 = 0) {
  lv_obj_t* o = lv_obj_create(p);
  lv_obj_remove_style_all(o);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_style(o, &g_bs[s1], 0);
  if (s2 >= 0) lv_obj_add_style(o, &g_bs[s2], 0);
  if (s3 >= 0) lv_obj_add_style(o, &g_bs[s3], sel3);
  return o;
}
static lv_obj_t* bubble_label(lv_obj_t* p, const char* txt, int st) {
  lv_obj_t* l = lv_label_create(p);
  lv_obj_remove_style_all(l);
  lv_obj_add_style(l, &g_bs[st], 0);
  lv_label_set_text(l, txt);
  return l;
}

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
  int skip = 0;   // the oldest of them left out: not enough memory for their bubbles
#ifndef MESHSYD_HOST
  {
    // a bubble takes ~0.6 KB of heap; keep a reserve for Bluetooth, the radio and the menus. The newest stay.
    const int PER_MSG = 800, RESERVE = 22 * 1024;
    int fit = ((int)heap_caps_get_free_size(MALLOC_CAP_8BIT) - RESERVE) / PER_MSG;
    if (fit < 5) fit = 5;
    if (nh > fit) skip = nh - fit;
  }
#endif
  if (skip) {   // "Show older" would only hit the same limit
    lv_obj_t* l = label(list, "Older messages hidden: low memory", &F10, C_TXT3);
    lv_obj_set_style_text_font(l, &inter_10, 0);
    lv_obj_set_width(l, lv_pct(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  } else if (more) {
    lv_obj_t* ob = row(list, 26, 0);
    lv_obj_set_width(ob, lv_pct(100));
    lv_obj_set_flex_align(ob, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* l = label(ob, "Show older messages", &F12, C_ACCENT);
    (void)l;
    pressable(ob, C_CARD2);
    lv_obj_add_event_cb(ob, [](lv_event_t* e) { g_ui->_view_max += (int)(intptr_t)lv_event_get_user_data(e); g_keep_top = true;
                                                g_ui->show(CydScreen::Conversation); }, LV_EVENT_CLICKED, (void*)(intptr_t)PAGE);
  }
  bubble_styles();
  for (int i = skip; i < nh; i++) {
    int slot = hs[i];
    const CydMsg* mp = msgAt(slot);
    if (!mp) continue;
    const CydMsg m = *mp;   // an archived message is a copy that the next msgAt() replaces
    shown++;
    const bool missed = !m.out && m.route == 3;   // only via the MQTT feed: dimmed, an outline instead of a fill
    // our own bubbles go right: inside a full-width row
    lv_obj_t* wrap = m.out ? bubble_obj(list, BS_WRAP) : nullptr;
    lv_obj_t* b = bubble_obj(wrap ? wrap : list, BS_BUB, m.out ? BS_OUT : missed ? BS_MISSED : BS_IN,
                             m.out ? BS_PR_OUT : BS_PR_IN, LV_STATE_PRESSED);
    // hold a bubble to delete it (a drag still scrolls the list)
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    hold_mark(b);
    lv_obj_add_event_cb(b, [](lv_event_t* e) { msg_menu((int)(intptr_t)lv_event_get_user_data(e)); },
                        LV_EVENT_LONG_PRESSED, (void*)(intptr_t)slot);
    if ((c.is_channel || c.type == ADV_TYPE_ROOM) && !m.out && m.sender[0]) {   // channel / room post: who said it
      const char* who = m.sender;
      if (!c.is_channel && room_key_sender(who)) {   // an author we had no name for then: maybe we do now
        uint8_t k[4];
        for (int i = 0; i < 4; i++) { unsigned v; sscanf(who + 2 * i, "%2X", &v); k[i] = v; }
        if (const char* nm = nameForKey(k, 4)) who = nm;
      }
      bubble_label(b, who, missed ? BS_WHO_MISSED : BS_WHO);
    }
    if (c.is_channel && !m.out && mentionsMe(m.text)) {   // mentions us: amber outline
      lv_obj_set_style_border_width(b, DPS(2), 0);
      lv_obj_set_style_border_color(b, lv_color_hex(C_AMBER), 0);
    }
    char fm[2 * CYD_MSG_LEN];
    bool rc = c.is_channel && fmtMentions(m.text, fm, sizeof(fm));
    const char* shown_txt = rc ? fm : m.text;
    lv_obj_t* t = bubble_label(b, shown_txt, missed ? BS_TXT_MISSED : BS_TXT);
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
#ifdef MESHSYD_HOST
      if (!c.is_channel && m.status != 3) {   // observers (MQTT): who heard it, who heard its ACK
        if (m.status == 2 && m.hops == 0 && seenCount(m, 1)) snprintf(st, sizeof(st), "delivered \xE2\x9C\x93 \xC2\xB7 ACK on MQTT");
        else if (int sc = seenCount(m, 0)) { size_t l = strlen(st); snprintf(st + l, sizeof(st) - l, " \xC2\xB7 seen by %d on MQTT", sc); }
      }
#endif
      snprintf(meta, sizeof(meta), "%s \xC2\xB7 %s", hm, st);
    } else if (missed && m.attempts > 1) snprintf(meta, sizeof(meta), "%s \xC2\xB7 missed \xC2\xB7 seen by %u on MQTT", hm, m.attempts);
    else if (missed) snprintf(meta, sizeof(meta), "%s \xC2\xB7 missed \xC2\xB7 via MQTT", hm);
#ifdef MESHSYD_HOST
    else if (c.is_channel && m.attempts > 1) snprintf(meta, sizeof(meta), "%s \xC2\xB7 seen by %u on MQTT", hm, m.attempts);
    else if (c.is_channel && m.attempts) snprintf(meta, sizeof(meta), "%s \xC2\xB7 seen on MQTT", hm);
    else if (!c.is_channel && seenCount(m, 0)) snprintf(meta, sizeof(meta), "%s \xC2\xB7 seen by %d on MQTT", hm, seenCount(m, 0));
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
    bubble_label(b, meta, m.out ? (m.status == 3 ? BS_META_FAIL : m.status == 4 ? BS_META_WARN : BS_META_OUT) : BS_META);
    last = wrap ? wrap : b;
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
