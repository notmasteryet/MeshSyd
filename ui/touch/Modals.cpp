// MeshSyd touch view: shared dialogs — choices, pictures, route, advert, share me, confirm, message menu.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "touch.h"

// Dimmed overlay + card: title, note, one full-width button per choice (the first one accented, or
// accent: e.g. the current value). The choice's index goes to cb as user data. Tapping outside cancels.
void choice_modal(const char* title, const char* note, const char* const* names, int n, lv_event_cb_t cb,
                         int accent) {
  close_modal();
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(g_modal, [](lv_event_t* e) { if (lv_event_get_target(e) == g_modal) close_modal(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* card = col(g_modal, 210, LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_max_height(card, lv_pct(94), 0);   // many choices on a short screen: the card scrolls
  lv_obj_add_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  label(card, title, &F16B, C_TXT);
  lv_obj_t* h = label(card, note, &F10, C_TXT2);
  lv_obj_set_style_text_font(h, &inter_10, 0);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  for (int i = 0; i < n; i++) {
    lv_obj_t* b = row(card, 38, 6);
    bool acc = i == accent;
    lv_obj_set_style_bg_color(b, lv_color_hex(acc ? C_ACCENT : C_CARD2), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    pressable(b, acc ? 0x8AD8FF : C_KEY);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    label(b, names[i], &F12B, acc ? C_ACC_INK : C_TXT);
  }
}

#ifdef MESHSYD_HOST
// A node's picture: choose one (the platform's picker), or remove it.
static uint8_t g_pic_key[4];
void picture_modal(const uint8_t* key4) {
  memcpy(g_pic_key, key4, 4);
  bool has = meshsyd_has_picture(key4);
  static const char* const names[] = { "Choose a picture", "Remove the picture" };
  choice_modal("Picture", "Shown instead of the initial, in this app only. Nobody else sees it.", names, has ? 2 : 1,
               [](lv_event_t* e) {
    close_modal();
    if ((intptr_t)lv_event_get_user_data(e) == 0) meshsyd_pick_picture(g_pic_key); else meshsyd_remove_picture(g_pic_key);
  });
}
#endif

// Hold Send in a DM: the route for this one message.
void route_modal() {
  static const char* const names[] = { "Auto (path, else flood)", "Direct (nearby only)", "Flood (whole mesh)" };
  choice_modal("Send via", "Auto uses the known path and floods on the last retry.", names, 3, [](lv_event_t* e) {
    close_modal();
    g_route = (uint8_t)(intptr_t)lv_event_get_user_data(e);
    submit_text();
  });
}

// Hold Send advert.
void advert_modal() {
  static const char* const names[] = { "Zero hop (nearby)", "Flood (whole mesh)" };
  choice_modal("Send advert", "Zero hop reaches nodes in radio range; flood goes through every repeater.", names, 2,
               [](lv_event_t* e) { close_modal(); g_ui->sendAdvert((bool)(intptr_t)lv_event_get_user_data(e)); });
}

void share_me_modal() {
  close_modal();
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(g_modal, [](lv_event_t* e) { if (lv_event_get_target(e) == g_modal) close_modal(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* card = col(g_modal, 210, LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  label(card, "Share my contact", &F16B, C_TXT);
#ifdef MESHSYD_QR
  {   // big screens: a QR code to scan with the MeshCore app (or another MeshSyd: camera app)
    lv_obj_set_width(card, DPS(LV_MIN(260, SW() - 20)));
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    char link[200];
    contact_link(link, sizeof(link), g_ui->nodeName(), the_mesh.selfPubKey(), ADV_TYPE_CHAT);
    qr_code(card, link, LV_MIN(200, LV_MIN(SW() - 60, SH() - 200)));
    lv_obj_t* qh = label(card, "Scan with the MeshCore app, or:", &F10, C_TXT2);
    lv_obj_set_style_text_font(qh, &inter_10, 0);
  }
#endif
  lv_obj_t* h = label(card, "Sends your advert so others can add you.", &F10, C_TXT2);
  lv_obj_set_style_text_font(h, &inter_10, 0);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  const char* names[] = { "Nearby (zero hop)", "Whole mesh (flood)" };
  for (int i = 0; i < 2; i++) {
    lv_obj_t* b = row(card, 38, 6);
    lv_obj_set_style_bg_color(b, lv_color_hex(i ? C_CARD2 : C_ACCENT), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    pressable(b, i ? C_KEY : 0x8AD8FF);
    lv_obj_add_event_cb(b, [](lv_event_t* e) { g_ui->shareMe((bool)(intptr_t)lv_event_get_user_data(e)); }, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    label(b, names[i], &F12B, i ? C_TXT : C_ACC_INK);
  }
}
void close_modal_ext() { close_modal(); }

// ---- delete messages (local only) ----
// Dimmed overlay + card with a title, a note, and [Cancel] [<red action>]. Tapping outside cancels.
lv_obj_t* confirm_modal(const char* title, const char* note, const char* action, lv_event_cb_t cb, void* ud, bool danger) {
  close_modal();
  g_modal = box(lv_layer_top(), lv_pct(100), lv_pct(100), 0x000000, 0);
  lv_obj_set_style_bg_opa(g_modal, LV_OPA_70, 0);
  lv_obj_add_flag(g_modal, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(g_modal, [](lv_event_t* e) { if (lv_event_get_target(e) == g_modal) close_modal(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* card = col(g_modal, 210, LV_SIZE_CONTENT, 8);
  lv_obj_center(card);
  lv_obj_set_style_bg_color(card, lv_color_hex(C_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, DPS(12), 0);
  lv_obj_set_style_pad_all(card, DPS(12), 0);
  label(card, title, &F16B, C_TXT);
  lv_obj_t* h = label(card, note, &F10, C_TXT2);
  lv_obj_set_style_text_font(h, &inter_10, 0);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  lv_obj_t* r = row(card, 36, 8);
  lv_obj_set_width(r, lv_pct(100));
  for (int i = 0; i < 2; i++) {
    lv_obj_t* b = row(r, 36, 0);
    lv_obj_set_flex_grow(b, 1);
    uint32_t bg = !i ? C_CARD2 : danger ? 0x5A1F1F : C_ACCENT;
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, DPS(10), 0);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    pressable(b, !i ? C_KEY : danger ? 0x7A2A2A : 0x8AD8FF);
    if (i) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    else lv_obj_add_event_cb(b, [](lv_event_t* e) { close_modal(); }, LV_EVENT_CLICKED, nullptr);
    label(b, i ? action : "Cancel", &F12B, !i ? C_TXT : danger ? C_RED : C_ACC_INK);
  }
  return card;
}

static uint32_t g_del_ts = 0;   // timestamp of the message the modal is about (guards against slot reuse)

// Hold a message: Details (its route, attempts, repeats heard) or Delete (this device only, no question).
static int g_menu_slot = -1;
void msg_menu(int slot) {
  const CydMsg* m = g_ui->msgAt(slot);
  if (!m) return;
  g_menu_slot = slot; g_del_ts = m->ts;
  char note[64];
  snprintf(note, sizeof(note), "\"%.36s%s\"", m->text, strlen(m->text) > 36 ? "\xE2\x80\xA6" : "");
  // channel messages from others: Reply first
  // actions: 0 Reply, 1 Copy text (host), 2 Details, 3 Delete, 4 Retry (our channel message: send it again)
  static const char* const all[] = { "Reply", "Copy text", "Details", "Delete", "Retry" };
  static const char* names[5];
  static int acts[5];
  int n = 0;
  if (g_ui->canReply(slot)) acts[n++] = 0;
  if (g_ui->canRetry(slot)) acts[n++] = 4;
#ifdef MESHSYD_HOST
  acts[n++] = 1;
#endif
  acts[n++] = 2; acts[n++] = 3;
  for (int i = 0; i < n; i++) names[i] = all[acts[i]];
  choice_modal("Message", note, names, n, [](lv_event_t* e) {
    close_modal();
    int k = acts[(int)(intptr_t)lv_event_get_user_data(e)];
    int slot = g_ui->findMsg(g_menu_slot, g_del_ts);   // a new message may have moved it (or pushed it out)
    if (slot < 0) { g_ui->toast("Message already gone"); return; }
    g_menu_slot = slot;
    if (k == 0) { g_ui->replyTo(g_menu_slot); return; }
#ifdef MESHSYD_HOST
    if (k == 1) { meshsyd_copy(g_ui->msgAt(g_menu_slot)->text); g_ui->toast("Copied"); return; }
#endif
    if (k == 2) { g_ui->showMsgInfo(g_menu_slot); return; }
    if (k == 4) { g_ui->retryChannel(g_menu_slot); g_ui->show(CydScreen::Conversation); return; }
    if (!g_ui->deleteMsg(g_menu_slot, g_del_ts)) g_ui->toast("Message already gone");
    g_ui->show(CydScreen::Conversation);
  });
}

void clear_chat_modal() {
  int k = g_ui->openConvIdx();
  if (k < 0) return;
  int n = g_ui->convMsgCount(k);
  char note[96];
  snprintf(note, sizeof(note), "Deletes %d message%s %s %s from this device. Tip: hold a message to delete just that one.",
           n, n == 1 ? "" : "s", g_ui->conv(k).is_channel ? "on" : "with", g_ui->conv(k).name);
  confirm_modal("Clear chat?", note, "Clear", [](lv_event_t* e) {
    close_modal();
    g_ui->clearConversation(g_ui->openConvIdx());
    g_ui->toast("Chat cleared");
    g_ui->show(CydScreen::Conversation);
  }, nullptr);
}

#ifdef MESHSYD_HOST
// A repeater that is also an MQTT observer under another key (or name): link them by hand, so Details can
// tell "it heard the message but didn't relay it". Observers whose key is the repeater's are linked already.
void observer_link_modal() {
  static const char* names[8];
  static int idx[8];
  int n = 0;
  names[n] = "Not an observer"; idx[n++] = -1;
  for (int i = g_ui->observerCount() - 1; i >= 0 && n < 8; i--) { names[n] = g_ui->observerName(i); idx[n++] = i; }
  choice_modal("Observer", n > 1 ? "Which MQTT observer is this repeater? (observers heard since the app started)"
                                 : "No observer heard yet: wait for the feed, then try again.",
               names, n, [](lv_event_t* e) {
    close_modal();
    g_ui->linkObserver(g_ui->detailKey(), idx[(int)(intptr_t)lv_event_get_user_data(e)]);
    g_ui->show(CydScreen::ContactDetail);
  });
}
#endif
