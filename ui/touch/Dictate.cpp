// MeshSyd touch view: the microphone key (boards with MESHSYD_BOARD_SPEECH). Hold it and talk, or tap to start and tap to
// stop. On a text input screen what was said goes into the field at the cursor; nothing is sent by itself. Anywhere else
// it's a command (companion/VoiceCommand.h): "read new", "chat with Alice", "Wi-Fi settings", "contact Alice", "reply Alice", "advert".
#include "meshsyd_ui.h"
#include "touch.h"
#ifdef MESHSYD_BOARD_SPEECH
#include "VoiceCommand.h"

static lv_obj_t* g_pill = nullptr;      // "Listening 3 s", above everything
static lv_obj_t* g_pill_txt = nullptr;
static lv_obj_t* g_for = nullptr;       // the field it's for
static bool g_cmd = false;              // ... or it is a command
static uint32_t g_began = 0;

static void pill(const char* t, uint32_t bg) {
  if (!t) { if (g_pill) lv_obj_del(g_pill); g_pill = nullptr; return; }
  if (!g_pill) {
    g_pill = box(lv_layer_top(), LV_SIZE_CONTENT, 30, bg, 15);
    lv_obj_set_style_pad_hor(g_pill, DPS(14), 0);
    g_pill_txt = label(g_pill, t, &F12B, C_TXT);
    lv_obj_center(g_pill_txt);
  }
  if (strcmp(lv_label_get_text(g_pill_txt), t) != 0) lv_label_set_text(g_pill_txt, t);
  lv_obj_set_style_bg_color(g_pill, lv_color_hex(bg), 0);
  lv_obj_align(g_pill, LV_ALIGN_BOTTOM_MID, 0, DPS(-16));
}

static int input_mode() { return (int)(intptr_t)lv_obj_get_user_data(lv_scr_act()); }
static bool prose() { int m = input_mode(); return m == 1 || m == 18; }   // a message, a note: punctuation stays

// Not passwords, keys, hop IDs or numbers: whisper would only get them wrong, and a password shouldn't leave the device.
static bool speakable_field() {
  int m = input_mode();
  return !lv_textarea_get_password_mode(g_ta) && m != 3 && m != 5 && m != 7 && m != 9 && m != 13 && m != 14 && m != 15 && m != 16 && m != 20;
}

static void start() {
  const SydPrefs& p = g_ui->prefs();
  if (g_ta && !speakable_field()) { g_ui->toast("Type this one"); return; }
  if (!p.speech_on || (!p.stt_srv[0] && !p.speech_srv[0])) { g_ui->toast("Voice: set up Settings > Speech"); return; }
  if (!meshsyd_wifi_up()) { g_ui->toast(meshsyd_wifi_on() ? "Voice: waiting for Wi-Fi" : "Voice: Wi-Fi is off"); return; }
  char srv[56];
  if (p.stt_srv[0]) snprintf(srv, sizeof(srv), "%s", p.stt_srv);
  else {   // the reading server's other half, on its usual port
    snprintf(srv, sizeof(srv), "%s", p.speech_srv);
    if (char* c = strrchr(srv, ':')) *c = 0;
  }
  meshsyd_say_stop();
  if (const char* e = meshsyd_mic_start(srv)) { g_ui->toast(e); return; }
  g_for = g_ta; g_cmd = !g_ta; g_began = millis();
  pill("Wait\xE2\x80\xA6", C_KEY);
}

void UITask::micKey(bool down) {
  static uint32_t at = 0; static bool mine = false;   // this press started it
  const bool recording = (g_for || g_cmd) && meshsyd_mic_busy();
  if (down) {
    mine = !recording;
    at = millis();
    if (recording) meshsyd_mic_stop();
    else if (!g_ta || !g_modal) start();
  } else if (mine && recording && millis() - at > 500) meshsyd_mic_stop();   // held: talked while it was down
}
bool UITask::micKeyWanted() const { return _screen_on; }   // (dark: no recording by a key pressed in a pocket)

static void insert(std::string t) {
  if (!prose()) {
    while (!t.empty() && strchr(".,!?", t.back())) t.pop_back();
    if (input_mode() == 4 && !t.empty()) t[0] = (char)tolower(t[0]);   // a console command
  }
  const char* now = lv_textarea_get_text(g_ta);
  uint32_t cur = _lv_txt_encoded_get_byte_id(now, lv_textarea_get_cursor_pos(g_ta));
  if (cur && now[cur - 1] != ' ') t = " " + t;
  lv_textarea_add_text(g_ta, t.c_str());   // (max length applies)
  update_count();
}

// "read new": the unread messages, oldest first. They stay unread: heard isn't seen, and the server may have failed.
#define VOICE_READ_MAX 8
void UITask::readNew() {
  int left[SYD_MAX_CONVS], total = 0, slots[VOICE_READ_MAX], n = 0;
  for (int i = 0; i < SYD_MAX_CONVS; i++) { left[i] = _convs[i].used ? _convs[i].unread : 0; total += left[i]; }
  for (int i = 0; i < _msg_count && n < VOICE_READ_MAX; i++) {   // newest first
    const int s = (_msg_head + 2 * SYD_MAX_MSGS - 1 - i) % SYD_MAX_MSGS;
    const SydMsg& m = _msgs[s];
    if (m.conv >= SYD_MAX_CONVS || m.out || m.route == 3 || !left[m.conv]) continue;   // (3: from the MQTT feed, never unread)
    left[m.conv]--; slots[n++] = s;
  }
  char b[64];
  if (!total) snprintf(b, sizeof(b), "No new messages");
  else if (n < total) snprintf(b, sizeof(b), "%d new messages. The last %d", total, n);
  else snprintf(b, sizeof(b), "%d new message%s", total, total == 1 ? "" : "s");
  toast(b);
  if (!_prefs.speechReady()) return;
  meshsyd_say(_prefs.speech_srv, b);
  while (n--) { const SydMsg& m = _msgs[slots[n]]; sayMsg(_convs[m.conv], m.sender, m.text); }
  _led_quiet = true;   // no more blinking for these
}

// The contact or chat whose name is most like what was said. Writes what it found; false: none is.
bool UITask::voiceFind(const char* name, bool chats, int& conv, int& contact) const {
  float best = VOICE_NAME_MIN;
  conv = contact = -1;
  if (chats)
    for (int i = 0; i < SYD_MAX_CONVS; i++) {
      if (!_convs[i].used) continue;
      float a = voice::name_match(name, _convs[i].name);
      if (a > best) { best = a; conv = i; }
    }
  for (uint16_t i : contactOrder(false)) {   // (favourites, then the last heard: they win a tie)
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(i, ci) || (chats && ci.type == ADV_TYPE_REPEATER)) continue;
    float a = voice::name_match(name, ci.name);
    if (a > best) { best = a; conv = -1; contact = i; }
  }
  return conv >= 0 || contact >= 0;
}

// "view Public", "chat with Alice"
void UITask::voiceView(const char* name) {
  int conv, contact;
  if (voiceFind(name, true, conv, contact)) {
    if (conv >= 0) openConversation(conv); else messageContact(contact);
    return;
  }
  char t[64]; snprintf(t, sizeof(t), "No chat like \"%.30s\"", name); toast(t);
}

void UITask::voiceReply(const char* name) {
  if (!name[0]) {   // the last message received: its chat; in a channel, its sender
    for (int i = 0; i < _msg_count; i++) {
      const int s = (_msg_head + 2 * SYD_MAX_MSGS - 1 - i) % SYD_MAX_MSGS;
      const SydMsg& m = _msgs[s];
      if (m.out || m.route == 3 || m.conv >= SYD_MAX_CONVS || !_convs[m.conv].used) continue;
      if (_screen == SydScreen::Conversation && m.conv != _open_conv) continue;   // the open chat's
      if (canReply(s)) { replyTo(s); return; }
      _open_conv = m.conv; show(SydScreen::Compose); return;
    }
    toast("No message to reply to");
    return;
  }
  int conv, contact;
  if (voiceFind(name, true, conv, contact)) {
    if (contact >= 0) { ContactInfo ci; the_mesh.getContactByIdx(contact, ci); conv = findOrAddContactConv(ci); }
    if (conv < 0) return;
    _open_conv = conv; show(SydScreen::Compose);
    return;
  }
  int slot = -1; float best = VOICE_NAME_MIN;   // someone who wrote in a channel
  for (int i = 0; i < _msg_count; i++) {
    const int s = (_msg_head + 2 * SYD_MAX_MSGS - 1 - i) % SYD_MAX_MSGS;
    if (!canReply(s)) continue;
    float a = voice::name_match(name, _msgs[s].sender);
    if (a > best) { best = a; slot = s; }
  }
  if (slot >= 0) { replyTo(slot); return; }
  char t[64]; snprintf(t, sizeof(t), "No chat like \"%.30s\"", name); toast(t);
}

void UITask::voiceCommand(const char* text) {
  using namespace voice;
  const Command c = parse(text);
  if (c.kind != NONE) close_modal();
  switch (c.kind) {
    case READ_NEW: readNew(); return;
    case ADVERT: sendAdvert(false); return;       // as the button on Home: nearby nodes
    case FLOOD_ADVERT: advert_modal(); return;    // the whole mesh: asks first
    case VIEW: voiceView(c.name.c_str()); return;
    case REPLY: voiceReply(c.name.c_str()); return;
    case CONTACT: {
      int conv, contact;
      if (voiceFind(c.name.c_str(), false, conv, contact)) { openContact(contact); return; }
      char t[64]; snprintf(t, sizeof(t), "No contact like \"%.30s\"", c.name.c_str()); toast(t);
      return;
    }
    case SETTINGS:
      switch (c.topic) {
        case T_WIFI: show(SydScreen::WifiSettings); return;
#ifdef MESHSYD_FEED
        case T_MQTT: show(SydScreen::FeedSettings); return;
#endif
        case T_RADIO: radioEditStart(); show(SydScreen::RadioSettings); return;
        case T_NODE: show(SydScreen::NodeInfo); return;
        case T_REGION: show(SydScreen::RegionName); return;
        case T_ABOUT: show(SydScreen::About); return;
        default: break;
      }
      show(SydScreen::Settings);
      if (c.topic == T_TIME) time_modal(); else if (c.topic == T_SPEECH) speech_modal(); else if (c.topic == T_NOTIFY) notify_modal();
      return;
    case OPEN:
      switch (c.topic) {
        case T_CHATS: show(SydScreen::Chats); return;
        case T_CONTACTS: show(SydScreen::Contacts); return;
        case T_TRACE: traceOpen(); return;
        case T_ACTIVITY: showActivity(); return;
#ifdef MESHSYD_OFFLINE_MAP
        case T_MAP: show(SydScreen::OfflineMap); return;
#endif
        default: show(SydScreen::Home); return;
      }
    default: break;
  }
  char t[72]; snprintf(t, sizeof(t), "Not a command: \"%.40s\"", text); toast(t);
}

void dictate_loop() {
  if (!g_for && !g_cmd) return;
  if (!g_cmd && g_for != g_ta) { meshsyd_mic_cancel(); g_for = nullptr; pill(nullptr, 0); return; }   // left the screen
  g_ui->onTouchActivity();   // the screen stays on
  std::string text; const char* error = nullptr;
  switch (meshsyd_mic_poll(text, error)) {
    case 4: g_began = millis(); break;
    case 1: { char b[24]; snprintf(b, sizeof(b), "Listening %u s", unsigned((millis() - g_began) / 1000)); pill(b, 0xB3261E); break; }
    case 2: pill(g_cmd ? "Thinking\xE2\x80\xA6" : "Writing\xE2\x80\xA6", C_KEY); break;
    case 3: {
      const bool cmd = g_cmd;
      g_for = nullptr; g_cmd = false; pill(nullptr, 0);
      if (error) g_ui->toast(error);
      else if (!cmd) insert(text);
      else if (g_ta) g_ui->toast("Not now: a text field is open");   // opened while it listened
      else g_ui->voiceCommand(text.c_str());
      break;
    }
    default: g_for = nullptr; g_cmd = false; pill(nullptr, 0);
  }
}
#endif
