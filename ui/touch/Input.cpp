// MeshSyd touch view: the on-screen keyboard and every text-entry screen (compose, names, passwords, keys).
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "touch.h"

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

// a note is free text: Enter starts a new line (the check button saves)
bool enter_newline() { return g_ta && (int)(intptr_t)lv_obj_get_user_data(lv_scr_act()) == 18; }

void update_count() {
  if (!g_count || !g_ta) return;
  char b[20]; snprintf(b, sizeof(b), "%d / %d", (int)strlen(lv_textarea_get_text(g_ta)), (int)lv_textarea_get_max_length(g_ta));
  lv_label_set_text(g_count, b);
}

// screen user_data = input mode: 1 message, 2 node name, 3 admin password, 4 console command
void submit_text() {
  if (!g_ta) return;
  static char buf[SYD_NOTE_LEN > 256 ? SYD_NOTE_LEN : 256];   // (a message: SYD_MSG_LEN, its field's limit; a URL, a note: longer)
  strncpy(buf, lv_textarea_get_text(g_ta), sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;
  int mode = (int)(intptr_t)lv_obj_get_user_data(lv_scr_act());
  int n = strlen(buf);
  while (n && buf[n - 1] == ' ') buf[--n] = 0;
  // empty allowed: password (guest), route (direct), channel key (generate one), region (none), search (all),
  // MQTT field (clears a user / password; the feed checks the others)
  if (!n && mode != 3 && mode != 5 && mode != 7 && mode != 10 && mode != 11 && mode != 12 && mode != 16 && mode != 17 && mode != 18 && mode != 20 && mode != 21 && mode != 22) return;
  g_ta = nullptr; g_count = nullptr;
  switch (mode) {
    case 1: { uint8_t r = g_route; g_route = SYD_ROUTE_AUTO; g_ui->sendCompose(buf, r); break; }
    case 2: g_ui->setNodeName(buf); g_ui->show(g_ui->rptMode() ? SydScreen::Settings : SydScreen::NodeInfo); break;
    case 16: g_ui->rptSetPassword(buf); memset(buf, 0, sizeof(buf)); g_ui->show(SydScreen::Settings); break;
#ifdef MESHSYD_HOST
    case 17: map_url_submit(buf); break;   // a map URL (Map.cpp)
#endif
#ifdef MESHSYD_WIFI
    case 19: case 20: case 21: case 22: wifi_submit(mode, buf); memset(buf, 0, sizeof(buf)); break;
#endif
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
    case 13: {   // radio: frequency, MHz
      float f = strtof(buf, nullptr);
      if (f < 150.0f || f > 2500.0f) { g_ui->toast("Frequency: 150 to 2500 MHz"); break; }
      g_ui->_rf_freq = f; g_ui->show(SydScreen::RadioSettings); break;
    }
    case 14: {   // radio: TX power, dBm
      char* end; long p = strtol(buf, &end, 10);
      if (end == buf || p < -9 || p > g_ui->maxTxPower()) {
        char t[40]; snprintf(t, sizeof(t), "TX power: -9 to %d dBm", g_ui->maxTxPower()); g_ui->toast(t); break;
      }
      g_ui->_rf_tx = (int8_t)p; g_ui->show(SydScreen::RadioSettings); break;
    }
    case 15: g_ui->nodeKeyImport(buf); memset(buf, 0, sizeof(buf)); g_ui->show(SydScreen::NodeInfo); break;   // (a private key)
#ifdef MESHSYD_FEED
    case 12: meshsyd_feed_set(g_ui->feedField(), buf); g_ui->show(SydScreen::FeedSettings); break;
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
  if (!strcmp(t, I_ENTER)) { if (enter_newline()) { lv_textarea_add_char(g_ta, '\n'); update_count(); } else submit_text(); return; }
  if (!strcmp(t, "space")) lv_textarea_add_char(g_ta, ' ');
  else lv_textarea_add_text(g_ta, t);
  if (g_shift && !g_nums && !g_syms) { g_shift = false; kb_set_map(kb); }
  update_count();
}

bool g_dev_kb = false;       // typing through the device keyboard: no on-screen keyboard
bool g_hw_kb = false;        // a physical keyboard exists or was used
bool g_kb_request = false;   // text field tapped (host re-shows the system keyboard)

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

// ---- quick replies: under the message field when there's no on-screen keyboard ----
// Tap: sends it (after the mention, when replying). With a message already begun, adds it to that instead.
static bool quick_add(int i) {   // true: the field holds only the quick reply
  char pre[36]; g_ui->replyPrefix(pre, sizeof(pre));
  const char* t = lv_textarea_get_text(g_ta);
  size_t n = strlen(t), pn = strlen(pre);
  while (n && t[n - 1] == ' ') n--;
  while (pn && pre[pn - 1] == ' ') pn--;
  bool blank = !n || (n == pn && !strncmp(t, pre, n));
  lv_textarea_set_cursor_pos(g_ta, LV_TEXTAREA_CURSOR_LAST);
  if (n && t[strlen(t) - 1] != ' ') lv_textarea_add_char(g_ta, ' ');
  lv_textarea_add_text(g_ta, QUICK_REPLIES[i]);
  update_count();
  return blank;
}
static void quick_tap(int i) { if (g_ta && quick_add(i)) submit_text(); }

static int g_quick_shown = 0;   // the rest are under "More..."
static void quick_more(lv_event_t* e) {
  if (!g_ta) return;
  choice_modal("Quick replies", "Tap to send. With a message begun, it's added to it.", QUICK_REPLIES + g_quick_shown, QUICK_REPLIES_N - g_quick_shown,
               [](lv_event_t* e) {
    int i = g_quick_shown + (int)(intptr_t)lv_event_get_user_data(e);
    close_modal();
    quick_tap(i);
  }, -1);
}

static const char QUICK_MORE[] = "More\xE2\x80\xA6";
static lv_coord_t quick_w(const char* t) {
  return LV_MAX(DPS(44), lv_txt_get_width(t, strlen(t), &F12, 0, LV_TEXT_FLAG_NONE) + DPS(22));
}
// Do the first n replies (and "More...", unless that's all of them) fit?
static bool quick_fits(int n, lv_coord_t w, int rows, lv_coord_t gap) {
  lv_coord_t x = 0; int r = 1;
  bool more = n < QUICK_REPLIES_N;
  for (int i = 0; i < n + more; i++) {
    lv_coord_t b = quick_w(i < n ? QUICK_REPLIES[i] : QUICK_MORE);
    if (x && x + b > w) { r++; x = 0; }
    x += b + gap;
  }
  return r <= rows;
}

static void quick_replies(lv_obj_t* root, lv_coord_t h) {   // h: the free height, design px
  const lv_coord_t BH = 28, GAP = 6;
  int rows = (h + GAP - 6) / (BH + GAP);
  if (rows < 1) return;
  lv_coord_t w = DPS(SW() - 12);
  int n = QUICK_REPLIES_N;
  while (n && !quick_fits(n, w, rows, DPS(GAP))) n--;
  g_quick_shown = n;
  lv_obj_t* area = box(root, SW(), LV_SIZE_CONTENT, 0, 0, false);
  lv_obj_set_flex_flow(area, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_hor(area, DPS(6), 0);
  lv_obj_set_style_pad_row(area, DPS(GAP), 0);
  lv_obj_set_style_pad_column(area, DPS(GAP), 0);
  bool dm = g_ui->openConvIsDm();
  for (int i = 0; i < n + (n < QUICK_REPLIES_N); i++) {
    const char* t = i < n ? QUICK_REPLIES[i] : QUICK_MORE;
    lv_obj_t* b = box(area, 10, BH, C_CARD2, BH / 2);
    lv_obj_set_width(b, quick_w(t));
    pressable(b, C_KEY);
    lv_obj_center(label(b, t, &F12, i < n ? C_TXT : C_ACCENT));
    if (i == n) { lv_obj_add_event_cb(b, quick_more, LV_EVENT_CLICKED, nullptr); continue; }
    lv_obj_add_event_cb(b, [](lv_event_t* e) { quick_tap((int)(intptr_t)lv_event_get_user_data(e)); },
                        LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)i);
    if (!dm) continue;
    hold_mark(b);   // as on Send: choose the route
    lv_obj_add_event_cb(b, [](lv_event_t* e) {
      if (g_ta && quick_add((int)(intptr_t)lv_event_get_user_data(e))) route_modal();
    }, LV_EVENT_LONG_PRESSED, (void*)(intptr_t)i);
  }
}

void UITask::buildCompose() {
  if (_open_conv < 0) { show(SydScreen::Chats); return; }
  const SydConv& c = _convs[_open_conv];
  lv_obj_t* root = screen_root();
  lv_obj_set_user_data(lv_scr_act(), (void*)1);

  lv_obj_t* hd = row(root, 26, 6);
  lv_obj_set_style_pad_left(hd, DPS(2), 0);
  lv_obj_set_style_pad_right(hd, DPS(8), 0);
  icon_btn(hd, I_CLOSE, 28, 24, 0, C_TXT2, nav_cb, (void*)(intptr_t)SydScreen::Conversation);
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
  lv_coord_t in_h = LV_MIN(132, SH() / 2);
  lv_obj_t* in = row(root, g_dev_kb ? in_h : 1, 6);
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
  if (g_dev_kb) quick_replies(root, SH() - 26 - in_h);
  make_keyboard(root);
}

// Notes on a contact: like writing a message (several lines, a counter), saved with the check button.
void UITask::buildContactNote() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!ci) { show(SydScreen::Contacts); return; }
  lv_obj_t* root = screen_root();
  lv_obj_set_user_data(lv_scr_act(), (void*)18);
  lv_obj_t* hd = row(root, 26, 6);
  lv_obj_set_style_pad_left(hd, DPS(2), 0);
  lv_obj_set_style_pad_right(hd, DPS(8), 0);
  icon_btn(hd, I_CLOSE, 28, 24, 0, C_TXT2, nav_cb, (void*)(intptr_t)SydScreen::ContactDetail);
  char t[48]; snprintf(t, sizeof(t), "Notes  %s", ci->name);
  lv_obj_t* tl = label(hd, t, &F12B, C_TXT);
  one_line(tl);
  lv_obj_set_flex_grow(tl, 1);
  g_count = label(hd, "", &F10, C_TXT3);
  lv_obj_set_style_text_font(g_count, &inter_10, 0);
  lv_obj_t* in = row(root, g_dev_kb ? LV_MIN(132, SH() / 2) : 1, 6);
  if (!g_dev_kb) lv_obj_set_flex_grow(in, 1);
  lv_obj_set_style_pad_hor(in, DPS(6), 0);
  lv_obj_set_style_pad_bottom(in, DPS(6), 0);
  lv_obj_set_flex_align(in, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  static char note[SYD_NOTE_LEN];
  note[0] = 0;
  contactNote(_detail_pub, note, sizeof(note));
  g_ta = make_textarea(in, lv_pct(100), note, SYD_NOTE_LEN - 1);
  lv_textarea_set_placeholder_text(g_ta, "Where it is, who runs it, antenna, how to reach it...");
  update_count();
  icon_btn(in, I_CHECK, 42, lv_pct(100), C_ACCENT, C_ACC_INK, [](lv_event_t* e) { submit_text(); }, nullptr, 10);
  make_keyboard(root);
}

void input_screen(const char* title, const char* initial, int max_len, bool password, int mode,
                         SydScreen back, const char* hint) {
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
  input_screen("Route IDs", cur, 60, false, 5, SydScreen::PathEdit,
               "Hex IDs in order, separated by spaces: e.g. a3 5f 1c. Empty = direct.");
}

void UITask::buildContactSearch() {
  input_screen("Find contact", _ct_search, 20, false, 11, SydScreen::Contacts, "Part of a name, or the start of the key in hex (e.g. 3a7f). Empty = show all.");
}

void UITask::buildRegionName() {
  input_screen("Region", regionName(), 29, false, 10, SydScreen::Settings, rptMode()
               ? "Its default scope: its own floods (adverts, replies, a room's posts) carry this region. Repeaters set up with regions pass only floods of regions they allow. Empty = none."
               : "Floods (adverts, flooded DMs, channels) carry this region. Repeaters set up with regions pass only floods of regions they allow. Empty = none.");
}

void UITask::buildFeedInput() {
#ifdef MESHSYD_FEED
  static const char* T[] = { "Feed server", "Feed user", "Feed password", "Feed IATA (region code)",
                             "Observer server", "Observer user", "Observer password", "Observer IATA (region code)" };
  static const char* SRV = "host[:port] (plain MQTT, 1883), mqtts://host[:port] (TLS, 8883) or wss://host[:port][/path] "
                           "(WebSocket over TLS, 443, /mqtt).";
  static const char* IATA = "Observers publish under meshcore/<IATA>/..., e.g. OKC.";
  static const char* HINT[] = { SRV, "", "", IATA, SRV, "", "", IATA };
  int f = feedField();
  char cur[128]; meshsyd_feed_get(f, cur, sizeof(cur));
  input_screen(T[f], cur, f % 4 == 3 ? 8 : 120, f % 4 == 2, 12, SydScreen::FeedSettings, HINT[f]);
#endif
}

void UITask::buildEditName() {
  input_screen(rptMode() ? "Name" : "Node name", _node_prefs->node_name, 31, false, 2,
               rptMode() ? SydScreen::Settings : SydScreen::NodeInfo, rptMode() ? "Other nodes see it in its next advert." : "");
}

void UITask::buildRptPassword() {
  bool admin = _rpt_pw_kind == 1;
  input_screen(admin ? "Admin password" : "Guest password", admin ? "" : _rpt.guest, 15, true, 16, SydScreen::Settings,
               admin ? "Logging in with it gives full control (settings, console). Must differ from the guest password."
               : rptRoom() ? "Members join the room with it. Empty = anyone can join and post."
                           : "Guests log in with it (status, read only). Empty = no guest password.");
}

void UITask::buildLogin() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  bool room = ci && ci->type == ADV_TYPE_ROOM;
  char t[48]; snprintf(t, sizeof(t), room ? "Join %s" : "Log in to %s", ci ? ci->name : "node");
  input_screen(t, "", sizeof(_admin_pw) - 1, true, 3, SydScreen::ContactDetail,
               _login_msg[0] ? _login_msg : room ? "Room password. Leave empty for an open room."
                                                 : "Admin password. Leave empty for guest access.");
}

void UITask::buildCliInput() {
  input_screen("Command", "", 120, false, 4, SydScreen::Console, "e.g. ver, clock, neighbors, get radio, set tx 22");
}
