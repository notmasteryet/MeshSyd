// MeshSyd touch view: voice typing (boards with MESHSYD_BOARD_SPEECH). The microphone key on a text input screen: hold it
// and talk, or tap to start and tap to stop. What was said goes into the field at the cursor; nothing is sent by itself.
#include "meshsyd_ui.h"
#include "touch.h"
#ifdef MESHSYD_BOARD_SPEECH

static lv_obj_t* g_pill = nullptr;      // "Listening 3 s", above everything
static lv_obj_t* g_pill_txt = nullptr;
static lv_obj_t* g_for = nullptr;       // the field it's for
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
  if (!speakable_field()) { g_ui->toast("Type this one"); return; }
  if (!p.speech_on || (!p.stt_srv[0] && !p.speech_srv[0])) { g_ui->toast("Voice typing: set up Settings > Speech"); return; }
  if (!meshsyd_wifi_up()) { g_ui->toast(meshsyd_wifi_on() ? "Voice typing: waiting for Wi-Fi" : "Voice typing: Wi-Fi is off"); return; }
  char srv[56];
  if (p.stt_srv[0]) snprintf(srv, sizeof(srv), "%s", p.stt_srv);
  else {   // the reading server's other half, on its usual port
    snprintf(srv, sizeof(srv), "%s", p.speech_srv);
    if (char* c = strrchr(srv, ':')) *c = 0;
  }
  meshsyd_say_stop();
  if (const char* e = meshsyd_mic_start(srv)) { g_ui->toast(e); return; }
  g_for = g_ta; g_began = millis();
  pill("Wait\xE2\x80\xA6", C_KEY);
}

void UITask::micKey(bool down) {
  static uint32_t at = 0; static bool mine = false;   // this press started it
  const bool recording = g_for && meshsyd_mic_busy();
  if (down) {
    mine = !recording;
    at = millis();
    if (recording) meshsyd_mic_stop();
    else if (g_ta && !g_modal) start();
  } else if (mine && recording && millis() - at > 500) meshsyd_mic_stop();   // held: talked while it was down
}
bool UITask::micKeyWanted() const { return (g_ta && !g_modal) || g_for; }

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

void dictate_loop() {
  if (!g_for) return;
  if (g_for != g_ta) { meshsyd_mic_cancel(); g_for = nullptr; pill(nullptr, 0); return; }   // left the screen
  g_ui->onTouchActivity();   // the screen stays on
  std::string text; const char* error = nullptr;
  switch (meshsyd_mic_poll(text, error)) {
    case 4: g_began = millis(); break;
    case 1: { char b[24]; snprintf(b, sizeof(b), "Listening %u s", unsigned((millis() - g_began) / 1000)); pill(b, 0xB3261E); break; }
    case 2: pill("Writing\xE2\x80\xA6", C_KEY); break;
    case 3: g_for = nullptr; pill(nullptr, 0); if (error) g_ui->toast(error); else insert(text); break;
    default: g_for = nullptr; pill(nullptr, 0);
  }
}
#endif
