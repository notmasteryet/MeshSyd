// MeshSyd touch view (host builds): Map — the community map (CoreScope) (Android: a web view; desktop / browser:
// the system browser). Settings > Map: the URLs (editable), with {lat} {lon} {zoom} {key} filled in: the
// node's position (GPS fix, else the advertised one) or a contact's (its page's Map button), and its key.
#include "meshsyd_ui.h"
#include "touch.h"

#ifdef MESHSYD_HOST
#include <fstream>
#include <string>

#define MAP_N 1
static const char* MAP_NAMES[MAP_N] = { "CoreScope" };
static const char* MAP_DEFAULTS[MAP_N] = {
  "https://corescope.oklahomamesh.org/#/map?lat={lat}&lon={lon}&zoom={zoom}",
};
static const double MAP_HOME_LAT = 35.60950, MAP_HOME_LON = -97.45178;   // no position known: OKC
static std::string g_map_url[MAP_N];
static bool g_map_loaded = false;
static int g_map_edit = 0;   // the URL being edited (input mode 17)

static std::string map_conf() {   // app-wide, next to mqtt.conf
  const char* h = getenv("MESHSYD_HOME");
  return std::string(h && *h ? h : ".") + "/map.conf";
}

static void map_load() {
  if (g_map_loaded) return;
  g_map_loaded = true;
  for (int i = 0; i < MAP_N; i++) g_map_url[i] = MAP_DEFAULTS[i];
  std::ifstream in(map_conf());
  std::string line;
  while (std::getline(in, line)) {
    if (line.size() > 5 && line.compare(0, 3, "url") == 0 && line[4] == '=') {
      int i = line[3] - '1';
      if (i >= 0 && i < MAP_N && line.size() > 5) g_map_url[i] = line.substr(5);
    }
  }
}

static void map_save() {
  std::ofstream out(map_conf(), std::ios::trunc);
  for (int i = 0; i < MAP_N; i++)
    if (g_map_url[i] != MAP_DEFAULTS[i]) out << "url" << (i + 1) << "=" << g_map_url[i] << "\n";
}

static void replace_all(std::string& s, const char* key, const std::string& v) {
  for (size_t p = s.find(key); p != std::string::npos; p = s.find(key, p + v.size())) s.replace(p, strlen(key), v);
}

// center: a contact's position (pub given) or the node's; none known: the default area, zoomed out a little
static std::string map_expand(const std::string& url, double lat, double lon, double zoom, const char* key_hex) {
  std::string s = url;
  char b[32];
  snprintf(b, sizeof(b), "%.5f", lat); replace_all(s, "{lat}", b);
  snprintf(b, sizeof(b), "%.5f", lon); replace_all(s, "{lon}", b);
  snprintf(b, sizeof(b), "%.2f", zoom); replace_all(s, "{zoom}", b);
  replace_all(s, "{key}", key_hex ? key_hex : "");
  return s;
}

void UITask::openMap(const uint8_t* pub) {
  map_load();
  double lat = 0, lon = 0, zoom = 15.67;
  char key[65] = "";
  bool have = false;
  if (pub) {
    ContactInfo* ci = the_mesh.lookupContactByPubKey(pub, 32);
    if (ci && (ci->gps_lat || ci->gps_lon)) { lat = ci->gps_lat / 1e6; lon = ci->gps_lon / 1e6; zoom = 16; have = true; }
    for (int i = 0; i < 32; i++) snprintf(key + i * 2, 3, "%02x", pub[i]);
  }
  if (!have) have = the_mesh.uiSelfPos(lat, lon);
  if (!have) { lat = MAP_HOME_LAT; lon = MAP_HOME_LON; zoom = 13; }
  // first tab: a contact's position goes to the first map that can center on one; else the last used (-1)
  int first = -1;
  if (pub)
    for (int i = 0; i < MAP_N && first < 0; i++) if (g_map_url[i].find("{lat}") != std::string::npos) first = i;
  std::string maps = std::to_string(first) + "\n";
  for (int i = 0; i < MAP_N; i++) maps += std::string(MAP_NAMES[i]) + "\t" + map_expand(g_map_url[i], lat, lon, zoom, key) + "\n";
  // the contacts a map page may show (by key in its address): "key hex\tname" lines
  std::string contacts;
  for (int i = MAX_ANON_CONTACTS, n = the_mesh.getTotalContactSlots(); i < n; i++) {
    ContactInfo c;
    if (!the_mesh.getContactByIdx(i, c)) continue;
    char h[65];
    for (int k = 0; k < 32; k++) snprintf(h + k * 2, 3, "%02x", c.id.pub_key[k]);
    contacts += std::string(h) + "\t" + c.name + "\n";
  }
  meshsyd_open_map(maps.c_str(), contacts.c_str());
}

// meshsyd://contact/<key hex, 8+ digits>: a map page's node, opened as our contact
bool UITask::openContactLink(const char* url) {
  const char* h = url + strlen("meshsyd://contact/");
  uint8_t pre[32]; int n = 0;
  while (n < 32 && isxdigit((unsigned char)h[n * 2]) && isxdigit((unsigned char)h[n * 2 + 1])) {
    char b[3] = { h[n * 2], h[n * 2 + 1], 0 };
    pre[n++] = (uint8_t)strtoul(b, nullptr, 16);
  }
  if (n < 4) return false;
  ContactInfo* ci = the_mesh.lookupContactByPubKey(pre, n);
  if (!ci) { toast("Not one of your contacts"); return true; }
  memcpy(_detail_pub, ci->id.pub_key, 32);
  _delete_armed = false; _status_pending = false;
  _ping_result[0] = 0; _ping_tag = 0;
  show(SydScreen::ContactDetail);
  return true;
}

void UITask::buildMapSettings() {
  map_load();
  lv_obj_t* root = screen_root();
  sub_header(root, "Map", SydScreen::Settings);
  lv_obj_t* body = col(root, lv_pct(100), 1, DPS(8));
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_all(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);
  lv_obj_t* r = row(body, 40, 0);
  action_btn(r, I_MAP, "Open map", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->openMap(nullptr); });
  lv_obj_t* g = group_box(body);
  for (int i = 0; i < MAP_N; i++) {
    lv_obj_t* o = settings_row(g, I_SLIDERS, C_ACCENT, MAP_NAMES[i], g_map_url[i].c_str(), i == MAP_N - 1, [](lv_event_t* e) {
      g_map_edit = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
      g_ui->show(SydScreen::MapUrl);
    });
    lv_obj_set_user_data(o, (void*)(intptr_t)i);
  }
  lv_obj_t* h = label(body, "In a URL, {lat} {lon} {zoom} are the center: your node's position (GPS, else its advert), or "
                            "a contact's from its page; {key} is that contact's public key. On a map page, a node that is "
                            "your contact gets a button to open it here.", &F10, C_TXT2);
  lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(h, lv_pct(100));
  lv_obj_t* r2 = row(body, 40, 0);
  action_btn(r2, I_SYNC, "Reset", C_CARD2, C_TXT, [](lv_event_t* e) {
    for (int i = 0; i < MAP_N; i++) g_map_url[i] = MAP_DEFAULTS[i];
    map_save();
    g_ui->toast("Map URL reset");
    g_ui->show(SydScreen::MapSettings);
  });
  tab_bar(root, SydScreen::Settings, totalUnread());
}

void UITask::buildMapUrl() {
  map_load();
  input_screen(MAP_NAMES[g_map_edit], g_map_url[g_map_edit].c_str(), 255, false, 17, SydScreen::MapSettings,
               "Empty: the default. {lat} {lon} {zoom} {key} are filled in.");
}

void map_url_submit(const char* text) {   // input mode 17
  map_load();
  g_map_url[g_map_edit] = *text ? text : MAP_DEFAULTS[g_map_edit];
  map_save();
  g_ui->show(SydScreen::MapSettings);
}
#endif
