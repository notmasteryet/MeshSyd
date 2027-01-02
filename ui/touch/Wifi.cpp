// MeshSyd touch view: Settings > Wi-Fi (firmware with MESHSYD_WIFI): on/off, the network, its password, status.
#include "meshsyd_ui.h"
#include "touch.h"
#ifdef MESHSYD_WIFI

static char g_pick[33] = "";    // the network whose password is being typed
static uint8_t g_input = 0;     // 0 its name, 1 its password, 2 the reading server, 3 the typing server
static WifiNet g_nets[12];

static void ask_password(const char* ssid) {
  snprintf(g_pick, sizeof(g_pick), "%s", ssid);
  g_input = 1;
  g_ui->show(SydScreen::WifiInput);
}

void wifi_submit(int mode, const char* text) {   // Input.cpp: 19 the name, 20 the password
#ifdef MESHSYD_BOARD_SPEECH
  if (mode == 22) {
    snprintf(g_ui->prefs().stt_srv, sizeof(g_ui->prefs().stt_srv), "%s", text);
    g_ui->prefsChanged();
    g_ui->show(SydScreen::Settings);
    speech_modal();
    return;
  }
  if (mode == 21) {
    SydPrefs& p = g_ui->prefs();
    snprintf(p.speech_srv, sizeof(p.speech_srv), "%s", text);
    p.speech_on = p.speech_srv[0] ? 1 : 0;
    g_ui->prefsChanged();
    g_ui->show(SydScreen::Settings);
    speech_modal();
    if (p.speechReady()) speech_test("The speech service works.");
    return;
  }
#endif
  if (mode == 19) { ask_password(text); return; }
  size_t n = strlen(text);
  if (n && n < 8) { g_ui->toast("A Wi-Fi password has 8 or more characters"); ask_password(g_pick); return; }
  meshsyd_wifi_set(g_pick, text);
  meshsyd_wifi_enable(true);
  g_ui->show(SydScreen::WifiSettings);
}

#ifdef MESHSYD_BOARD_SPEECH
void speech_server_input(bool typing) { close_modal(); g_input = typing ? 3 : 2; g_ui->show(SydScreen::WifiInput); }
static uint32_t g_test_ms = 0;   // when the last test began
void speech_test(const char* text) { g_test_ms = millis(); meshsyd_say_error(); meshsyd_say(g_ui->prefs().speech_srv, text); }
void speech_loop() {   // why the test failed; for a message, its sound and light are enough
  const char* e = meshsyd_say_error();
  if (e && g_test_ms && millis() - g_test_ms < 30000) g_ui->toast(e);
  if (e) g_test_ms = 0;
}
#endif

void UITask::buildWifiInput() {
#ifdef MESHSYD_BOARD_SPEECH
  if (g_input == 2) {
    input_screen("Reading aloud: server", _prefs.speech_srv, sizeof(_prefs.speech_srv) - 1, false, 21, SydScreen::Settings,
                 "Wyoming text to speech (Piper) on your network: name or address, and the port if not 10200.");
    return;
  }
  if (g_input == 3) {
    input_screen("Voice typing: server", _prefs.stt_srv, sizeof(_prefs.stt_srv) - 1, false, 22, SydScreen::Settings,
                 "Wyoming speech to text, port 10300 if not given; or whisper.cpp: http://name:8080. Empty: on the reading server.");
    return;
  }
#endif
  char t[48]; snprintf(t, sizeof(t), "Password for %s", g_pick);
  if (g_input == 0) input_screen("Wi-Fi network name", "", 32, false, 19, SydScreen::WifiSettings, "Exactly as the router shows it (2.4 GHz networks only).");
  else input_screen(t, "", 64, true, 20, SydScreen::WifiSettings, "Empty = an open network.");
}

// Called while the screen is up: what changes by itself (status, a finished scan)
bool wifi_screen_changed() {
  static uint32_t last = 0;
  char st[80]; meshsyd_wifi_status(st, sizeof(st), true);
  WifiNet w[1];
  uint32_t h = uint32_t(meshsyd_wifi_nets(w, 1) + 2) * 7919u;
  for (const char* c = st; *c; c++) h = h * 31 + uint8_t(*c);
  bool ch = h != last;
  last = h;
  return ch;
}

void UITask::buildWifiSettings() {
  lv_obj_t* root = screen_root();
  sub_header(root, "Wi-Fi", SydScreen::Settings);
  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(10), 0);
  lv_obj_set_style_pad_top(body, DPS(4), 0);
  lv_obj_set_style_pad_bottom(body, DPS(10), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

  const bool on = meshsyd_wifi_on(), have = meshsyd_wifi_ssid()[0];
  lv_obj_t* g = group_box(body);
  settings_row(g, I_SIGNAL, C_ACCENT, "Wi-Fi", on ? "On" : "Off", !have, [](lv_event_t* e) {
    meshsyd_wifi_enable(!meshsyd_wifi_on());
    if (meshsyd_wifi_on() && !meshsyd_wifi_ssid()[0]) meshsyd_wifi_scan();
    g_ui->show(SydScreen::WifiSettings);
  }, false);
  if (have) {
    settings_row(g, I_GLOBE, C_GREEN, "Network", meshsyd_wifi_ssid(), false, [](lv_event_t* e) {
      meshsyd_wifi_scan(); g_ui->show(SydScreen::WifiSettings);
    }, false);
    settings_row(g, I_LOCK, C_GREEN, "Password", meshsyd_wifi_has_password() ? "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2" : "none", true,
                 [](lv_event_t* e) { ask_password(meshsyd_wifi_ssid()); });
  }
  auto note = [&](const char* t, uint32_t color) {
    lv_obj_t* l = label(body, t, &F10, color);
    lv_obj_set_style_text_font(l, &inter_10, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, lv_pct(100));
  };
  char st[80]; meshsyd_wifi_status(st, sizeof(st), false);
  if (on) note(st, C_TXT2);

  int n = meshsyd_wifi_nets(g_nets, 12);
  if (n < 0) note("Looking for networks\xE2\x80\xA6", C_TXT2);
  lv_obj_t* gn = group_box(body);
  for (int i = 0; i < n; i++) {
    char v[24]; snprintf(v, sizeof(v), "%d dBm%s", g_nets[i].rssi, g_nets[i].open ? " \xC2\xB7 open" : "");
    settings_row(gn, I_SIGNAL, g_nets[i].rssi > -70 ? C_GREEN : C_AMBER, g_nets[i].ssid, v, false, [](lv_event_t* e) {
      const char* name = lv_label_get_text((lv_obj_t*)lv_obj_get_child(lv_event_get_target(e), 1));   // the row's text
      for (const WifiNet& w : g_nets) {
        if (strcmp(w.ssid, name) != 0) continue;
        if (!w.open) { ask_password(w.ssid); return; }
        meshsyd_wifi_set(w.ssid, ""); meshsyd_wifi_enable(true); g_ui->show(SydScreen::WifiSettings);
        return;
      }
    });
  }
  settings_row(gn, I_SYNC, C_ACCENT, "Scan for networks", "", false, [](lv_event_t* e) { meshsyd_wifi_scan(); g_ui->show(SydScreen::WifiSettings); }, false);
  settings_row(gn, I_SLIDERS, 0x6E7681, "Other network", "", true, [](lv_event_t* e) { g_input = 0; g_ui->show(SydScreen::WifiInput); });
  note("MQTT and Speech need it; it also sets the clock. Uses more battery while on.", C_TXT3);
}
#endif
