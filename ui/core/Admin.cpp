// MeshSyd core: remote admin of repeaters / rooms over the mesh (login, status, CLI, neighbours) and telemetry.
#include <algorithm>
#include "meshsyd_ui.h"
#include <SPIFFS.h>
#include <helpers/AdvertDataHelpers.h>
#include "core.h"

// ---- remote admin ----
void UITask::loadIgnored() {
  memset(_ign, 0, sizeof(_ign));
  File f = SPIFFS.open("/meshsyd_ign", "r");
  if (f) { f.read((uint8_t*)_ign, sizeof(_ign)); f.close(); }
  for (auto& e : _ign) e.name[sizeof(e.name) - 1] = 0;
}

void UITask::saveIgnored() {
  File f = SPIFFS.open("/meshsyd_ign", "w");
  if (f) { f.write((const uint8_t*)_ign, sizeof(_ign)); f.close(); }
}

static bool ign_used(const uint8_t* p) { for (int i = 0; i < 6; i++) if (p[i]) return true; return false; }

bool UITask::isIgnored(const uint8_t* pub) const {
  for (auto& e : _ign) if (ign_used(e.pub) && memcmp(e.pub, pub, 6) == 0) return true;
  return false;
}

// ---- notes on contacts: records of [key prefix 6][length 2][text], read from flash when shown ----
static File notes_open(const char* mode) {
#ifdef MESHSYD_HOST
  const char* p = getenv("MESHSYD_NOTES");   // app-wide, like pictures (main_sdl.cpp)
  if (p) return File(fopen(p, mode[0] == 'w' ? "wb" : "rb"));
#endif
  return SPIFFS.open("/meshsyd_notes", mode);
}

bool UITask::contactNote(const uint8_t* pub, char* out, size_t n) const {
  File f = notes_open("r");
  if (!f) return false;
  uint8_t h[8];
  bool found = false;
  while (f.read(h, 8) == 8) {
    size_t len = h[6] | (h[7] << 8);
    if (memcmp(h, pub, 6) == 0) {
      size_t k = len < n - 1 ? len : n - 1;
      found = f.read((uint8_t*)out, k) == k && k > 0;
      out[found ? k : 0] = 0;
      break;
    }
    uint8_t skip[64];
    while (len) { size_t k = len < sizeof(skip) ? len : sizeof(skip); if (f.read(skip, k) != k) { len = 0; break; } len -= k; }
  }
  f.close();
  return found;
}

bool UITask::setContactNote(const uint8_t* pub, const char* text) {
  size_t tl = text ? strnlen(text, SYD_NOTE_LEN - 1) : 0;
  uint8_t* buf = (uint8_t*)malloc(SYD_NOTES_BYTES);   // only while saving
  if (!buf) return false;
  size_t used = 0;
  if (File f = notes_open("r")) {   // keep the others
    uint8_t h[8];
    while (f.read(h, 8) == 8) {
      size_t len = h[6] | (h[7] << 8);
      bool keep = memcmp(h, pub, 6) != 0 && used + 8 + len <= SYD_NOTES_BYTES;
      if (keep) { memcpy(buf + used, h, 8); if (f.read(buf + used + 8, len) != len) break; used += 8 + len; }
      else { uint8_t skip[64]; while (len) { size_t k = len < sizeof(skip) ? len : sizeof(skip); if (f.read(skip, k) != k) { len = 0; break; } len -= k; } }
    }
    f.close();
  }
  bool ok = true;
  if (tl) {
    if (used + 8 + tl > SYD_NOTES_BYTES) ok = false;
    else {
      memcpy(buf + used, pub, 6); buf[used + 6] = uint8_t(tl); buf[used + 7] = uint8_t(tl >> 8);
      memcpy(buf + used + 8, text, tl); used += 8 + tl;
    }
  }
  if (ok) if (File f = notes_open("w")) { f.write(buf, used); f.close(); }
  free(buf);
  return ok;
}

// Channel senders are just names (not verified): match the ignored contact's current name, or the
// name it had when ignored.
bool UITask::ignoredSender(const char* sender) const {
  if (!sender || !sender[0]) return false;
  for (auto& e : _ign) {
    if (!ign_used(e.pub)) continue;
    ContactInfo* c = the_mesh.lookupContactByPubKey(e.pub, 6);
    if ((c && strcmp(c->name, sender) == 0) || strcmp(e.name, sender) == 0) return true;
  }
  return false;
}

void UITask::toggleFavourite() {
  if (noLink()) return;
  ContactInfo* c = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!c) return;
  bool fav = !(c->flags & 0x01);
  if (!the_mesh.uiSetFavourite(_detail_pub, fav)) { toast("Couldn't change it"); return; }
  toast(fav ? "Favourite: always on top" : "No longer a favourite");
  show(SydScreen::ContactDetail);
}

void UITask::toggleIgnore() {
  ContactInfo* c = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!c) return;
  if (isIgnored(_detail_pub)) {
    for (auto& e : _ign) if (memcmp(e.pub, _detail_pub, 6) == 0) memset(&e, 0, sizeof(e));
    toast("No longer ignored");
  } else {
    Ignored* slot = nullptr;
    for (auto& e : _ign) if (!ign_used(e.pub)) { slot = &e; break; }
    if (!slot) { toast("Ignore list is full (16)"); return; }
    memcpy(slot->pub, _detail_pub, 6);
    strncpy(slot->name, c->name, sizeof(slot->name) - 1);
    toast("Ignored: their messages won't show");
  }
  saveIgnored();
  show(SydScreen::ContactDetail);
}

// Saved repeater / room server passwords. Device: /meshsyd_pw. Host: one file for the whole app ($MESHSYD_PW, set
// in main_sdl.cpp) so a repeater's password works from every node; a node's older own /meshsyd_pw is merged in
// once and removed.
void UITask::loadPasswords() {
  memset(_pws, 0, sizeof(_pws));
#ifdef MESHSYD_HOST
  const char* gp = getenv("MESHSYD_PW");
  if (gp) {
    if (FILE* g = fopen(gp, "rb")) { fread(_pws, 1, sizeof(_pws), g); fclose(g); }
    SavedPw old[8] = {};
    File f = SPIFFS.open("/meshsyd_pw", "r");
    if (!f) return;
    size_t n = f.read((uint8_t*)old, sizeof(old)) / sizeof(SavedPw);
    f.close();
    for (size_t i = 0; i < n; i++) {
      if (!old[i].pw[0] && !old[i].pw[1]) continue;
      if (savedPassword(old[i].pub)) continue;   // the app-wide one wins
      char pw[sizeof(old[i].pw)] = {};
      memcpy(pw, old[i].pw, sizeof(pw) - 1);
      rememberPassword(old[i].pub, pw);          // saves the app-wide file
    }
    savePasswords();
    SPIFFS.remove("/meshsyd_pw");
    return;
  }
#endif
  File f = SPIFFS.open("/meshsyd_pw", "r");
  if (f) { f.read((uint8_t*)_pws, sizeof(_pws)); f.close(); }
}

// ---- a neighbour: open / add (full key from the repeater) / route via the repeater ----
int UITask::neighborContactIdx(int i) const {
  if (i < 0 || i >= _nb_n) return -1;
  for (int k = 0; k < the_mesh.getTotalContactSlots(); k++) {
    ContactInfo ci;
    if (the_mesh.getContactByIdx(k, ci) && ci.name[0] && memcmp(ci.id.pub_key, _nb[i].pub, 6) == 0) return k;
  }
  return -1;
}

bool UITask::neighborRouteOk() const {
  ContactInfo* r = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  return r && r->out_path_len != OUT_PATH_UNKNOWN && (r->out_path_len & 63) < 63;
}

// pub_key's route := our route to the repeater (_detail_pub), then the repeater itself, which hears it directly.
bool UITask::routeViaRepeater(const uint8_t* pub_key) {
  ContactInfo* r = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!r || r->out_path_len == OUT_PATH_UNKNOWN) return false;
  uint8_t hops = r->out_path_len & 63;
  uint8_t hsz = hops ? (r->out_path_len >> 6) + 1 : the_mesh.uiPathHashSize();   // zero hop: our floods' size
  if (hsz < 1 || hsz > 4 || (hops + 1) * hsz > MAX_PATH_SIZE || hops >= 63) return false;
  uint8_t path[MAX_PATH_SIZE];
  memcpy(path, r->out_path, hops * hsz);
  memcpy(path + hops * hsz, r->id.pub_key, hsz);
  return the_mesh.uiSetPath(pub_key, path, hops + 1, hsz);
}

void UITask::neighborRoute(int i) {
  if (noLink()) return;
  int k = neighborContactIdx(i);
  ContactInfo ci;
  if (k < 0 || !the_mesh.getContactByIdx(k, ci)) return;
  if (!routeViaRepeater(ci.id.pub_key)) { toast("No route to the repeater yet"); return; }
  toast("Route set via the repeater");
  _dirty = true;
}

void UITask::neighborName(int i, bool route) {
  if (i < 0 || i >= _nb_n) return;
  memcpy(_nbk_pub, _nb[i].pub, 6);
  _nbk_route = route;
  _nbk_naming = true;
  snprintf(_nbk_name, sizeof(_nbk_name), "%02X%02X%02X%02X", _nb[i].pub[0], _nb[i].pub[1], _nb[i].pub[2], _nb[i].pub[3]);
  show(SydScreen::ContactName);
}

void UITask::neighborAdd(int i, bool route) {
  if (noLink()) return;
  if (i < 0 || i >= _nb_n || stillWaiting(_nbk_pending, "the repeater")) return;
  // the full key: 37 bytes a neighbour, 3 to a reply (130-byte buffer), same order as the list
  int off = i > 0 ? i - 1 : 0;
  uint8_t req[11] = { 0x06, 0, 3, (uint8_t)(off & 0xFF), (uint8_t)(off >> 8), 2 /* strongest first */, 32 };
  uint32_t rnd = (uint32_t)millis() * 2654435761u ^ ++_tag_ctr;
  memcpy(&req[7], &rnd, 4);
  uint32_t tag = 0, timeout = 0;
  if (the_mesh.uiSendRequest(_detail_pub, req, sizeof(req), tag, timeout) == MSG_SEND_FAILED) { toast("Request failed to send"); return; }
  memcpy(_nbk_pub, _nb[i].pub, 6);
  _nbk_route = route;
  _nbk_tag = tag;
  _nbk_pending = true;
  _nbk_deadline = millis() + (timeout ? timeout : 10000) + 3000;
  toast("Asking the repeater for its key\xE2\x80\xA6");
  _dirty = true;
}

bool UITask::onUnhandledResponse(const ContactInfo& from, uint32_t tag, const uint8_t* data, uint8_t len) {
  if (_tm_state == 1 && tag == _tm_tag && memcmp(from.id.pub_key, _tm_pub, 6) == 0) {   // telemetry: Cayenne LPP
    _tm_state = 2;
    _tm_rtt = millis() - _tm_sent;
#ifndef MESHSYD_HOST
    _tm_snr = (int8_t)radio_driver.getLastSNR(); _tm_has_snr = true;   // the reply's last leg
#endif
    _tm_len = len > sizeof(_tm_data) ? sizeof(_tm_data) : len;
    memcpy(_tm_data, data, _tm_len);
    if (_screen == SydScreen::Telemetry || _screen == SydScreen::Sensor) _dirty = true;
    return true;
  }
  if (_nbk_pending && tag == _nbk_tag && memcmp(from.id.pub_key, _detail_pub, 6) == 0 && len >= 4) {
    _nbk_pending = false;
    uint16_t count; memcpy(&count, data + 2, 2);
    for (int i = 0; i < count && 4 + (i + 1) * 37 <= len; i++) {
      const uint8_t* e = data + 4 + i * 37;
      if (memcmp(e, _nbk_pub, 6) != 0) continue;
      char nm[32];   // typed (or the key prefix); its advert renames it
      if (_nbk_name[0]) snprintf(nm, sizeof(nm), "%s", _nbk_name);
      else snprintf(nm, sizeof(nm), "%02X%02X%02X%02X", e[0], e[1], e[2], e[3]);
      _nbk_name[0] = 0;
      int r = the_mesh.uiAddContact(nm, e, ADV_TYPE_REPEATER);
      if (r == 0) { toast("Contacts full"); return true; }
      bool routed = _nbk_route && routeViaRepeater(e);
      toast(r == -1 ? (routed ? "Already a contact \xC2\xB7 route set" : "Already in contacts")
                    : routed ? "Added \xC2\xB7 route via the repeater" : "Added as a repeater");
      _dirty = true;
      return true;
    }
    toast("Its list changed \xE2\x80\x94 refresh and try again");
    _dirty = true;
    return true;
  }
  if (!_nb_pending || tag != _nb_tag || memcmp(from.id.pub_key, _nb_pub, 6) != 0 || len < 4) return false;
  _nb_pending = false;
  uint16_t total, count;
  memcpy(&total, data, 2); memcpy(&count, data + 2, 2);
  _nb_total = total;
  _nb_n = 0;
  for (int i = 0; i < count && _nb_n < SYD_MAX_NEIGHBORS && 4 + (i + 1) * 11 <= len; i++) {
    const uint8_t* e = data + 4 + i * 11;
    SydNeighbor& n = _nb[_nb_n++];
    memcpy(n.pub, e, 6); memcpy(&n.ago, e + 6, 4); n.snr4 = (int8_t)e[10];
  }
  _nb_at = millis();
  _dirty = true;
  return true;
}

void UITask::repeaterAdvert() {
  if (noLink()) return;
  if (isAdminFor(_detail_pub)) { sendCli("advert"); return; }
  _after_login_advert = true;
  adminOpen(SydScreen::Console);
}

void UITask::setContactSearch(const char* q) {
  while (*q == ' ') q++;
  strncpy(_ct_search, q, sizeof(_ct_search) - 1);
  _ct_search[sizeof(_ct_search) - 1] = 0;
  show(SydScreen::Contacts);
}

static char lower_c(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

bool UITask::contactShown(const ContactInfo& ci) const {
  bool person = ci.type == ADV_TYPE_CHAT;
  if (_contact_filter == 1 && !person) return false;
  if (_contact_filter == 2 && person) return false;
  if (!_ct_search[0]) return true;
  // name: case-insensitive substring
  for (const char* s = ci.name; *s; s++) {
    const char* a = s; const char* b = _ct_search;
    while (*a && *b && lower_c(*a) == lower_c(*b)) { a++; b++; }
    if (!*b) return true;
  }
  // key: hex prefix, spaces ignored ("3031", "30 31")
  char hex[24]; int n = 0;
  for (const char* b = _ct_search; *b && n < (int)sizeof(hex) - 1; b++) {
    char c = lower_c(*b);
    if (c == ' ') continue;
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    hex[n++] = c;
  }
  if (n < 2) return false;
  for (int i = 0; i < n; i++) {
    uint8_t v = ci.id.pub_key[i / 2];
    char c = "0123456789abcdef"[i % 2 ? v & 15 : v >> 4];
    if (c != hex[i]) return false;
  }
  return true;
}

std::vector<uint16_t> UITask::contactOrder(bool hops) const {
  struct Key { uint64_t k; uint16_t i; };   // favourite, then last heard
  std::vector<Key> all;
  for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots(); i++) {   // (the first slots are reserved)
    ContactInfo ci;
    if (!the_mesh.getContactByIdx(i, ci) || !ci.name[0]) continue;
    if (hops) {
      if (ci.type != ADV_TYPE_REPEATER && ci.type != ADV_TYPE_ROOM) continue;
      if (!_pe_trace && memcmp(ci.id.pub_key, _detail_pub, 32) == 0) continue;
    } else if (!contactShown(ci)) continue;
    all.push_back({ ((uint64_t)(ci.flags & 0x01) << 32) | ci.lastmod, (uint16_t)i });
  }
  std::sort(all.begin(), all.end(), [](const Key& a, const Key& b) { return a.k != b.k ? a.k > b.k : a.i < b.i; });
  std::vector<uint16_t> out;
  out.reserve(all.size());
  for (const Key& k : all) out.push_back(k.i);
  return out;
}

// About: what runs where. Host builds: MeshSyd is the app, MeshCore is the connected node's firmware.
int UITask::aboutRows(const char** keys, char (*vals)[48], int max) const {
  int n = 0;
#define ABOUT(k, ...) do { if (n < max) { keys[n] = k; snprintf(vals[n], 48, __VA_ARGS__); n++; } } while (0)
  ABOUT("MeshSyd", "%s \xC2\xB7 built %s", MESHSYD_VERSION, __DATE__);
#ifdef MESHSYD_HOST
  ABOUT("MeshCore (node)", "%s \xC2\xB7 %s", the_mesh.uiFwVersion(), the_mesh.uiFwBuildDate());
  ABOUT("Node device", "%s", the_mesh.uiDeviceName());
  const uint8_t* k = the_mesh.selfPubKey();
#else
  ABOUT("MeshCore", "%s \xC2\xB7 %s", the_mesh.uiFwVersion(), the_mesh.uiFwBuildDate());
  ABOUT("Device", "%s", the_mesh.uiDeviceName());
  const uint8_t* k = the_mesh.self_id.pub_key;
#endif
  ABOUT("LVGL", "%d.%d.%d", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);
  ABOUT("Public key", "%02X%02X%02X%02X%02X%02X\xE2\x80\xA6", k[0], k[1], k[2], k[3], k[4], k[5]);
  ABOUT("Battery", "%u mV", getBattMilliVolts());
#ifdef MESHSYD_HOST
  uint32_t mf, mm, ml;
  if (the_mesh.uiNodeMemory(mf, mm, ml))
    ABOUT("Node memory", "%u KB free \xC2\xB7 lowest %u \xC2\xB7 block %u KB", (unsigned)(mf / 1024), (unsigned)(mm / 1024), (unsigned)(ml / 1024));
#else
  ABOUT("Free memory", "%u KB free \xC2\xB7 lowest %u \xC2\xB7 block %u KB", (unsigned)(ESP.getFreeHeap() / 1024),
        (unsigned)(ESP.getMinFreeHeap() / 1024), (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024));
#endif
#undef ABOUT
  return n;
}

// Public (the well-known key) or a hashtag channel (key = sha256(name)): anyone can join by name,
// so there's no key worth sharing.
bool UITask::channelIsPublic(const ChannelDetails& cd) {
  static const uint8_t PUB[16] = { 0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a, 0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72 };
  if (memcmp(cd.channel.secret, PUB, 16) == 0 || cd.name[0] == '#') return true;
  uint8_t h[16];
  char tag[34]; snprintf(tag, sizeof(tag), "#%s", cd.name);   // a hashtag channel saved without its '#'
  mesh::Utils::sha256(h, 16, (const uint8_t*)tag, strlen(tag));
  return memcmp(cd.channel.secret, h, 16) == 0;
}

const char* UITask::regionName() const { return the_mesh.uiDefaultScope(); }

void UITask::setRegion(const char* name) {
  if (noLink()) return;
  char t[48];
  if (rptMode()) busy("Saving\xE2\x80\xA6");
  if (!the_mesh.uiSetDefaultScope(name)) { toast(nodeError("Couldn't set the region")); return; }
  if (regionName()[0]) snprintf(t, sizeof(t), "Region: %s", regionName());
  else snprintf(t, sizeof(t), "No region");
  toast(t);
}

bool UITask::repeatOn() const { return the_mesh.uiRepeatEnabled(); }
uint32_t UITask::repeatCount() const { return the_mesh.ui_fwd_count; }

void UITask::toggleRepeat() {
  if (noLink()) return;
  bool on = !the_mesh.uiRepeatEnabled();
  char t[48];
  // MeshSyd firmware allows repeat at any frequency (MESHSYD_ANY_REPEAT_FREQ); a stock node
  // connected from the desktop/Android app only on 433 / 869.495 / 918 MHz
  if (rptMode()) busy("Saving\xE2\x80\xA6");
  if ((on && !the_mesh.uiRepeatAllowed()) || !the_mesh.uiSetRepeat(on)) {
    if (rptMode()) snprintf(t, sizeof(t), "%s", nodeError(on ? "It refused to turn repeat on" : "Couldn't turn repeat off"));
    else if (on) snprintf(t, sizeof(t), "Not allowed on %.3f MHz", _node_prefs->freq);
    else snprintf(t, sizeof(t), "Couldn't turn repeat off");
    toast(t);
    return;
  }
  toast(on ? "Repeating other nodes' packets" : "Repeat off");
  _dirty = true;
}

void UITask::requestStatus() {
  if (noLink()) return;
  if (stillWaiting(_status_pending, "its status")) return;
  uint32_t timeout = 0;
  if (the_mesh.uiSendStatusReq(_detail_pub, timeout) == MSG_SEND_FAILED) { toast("Status request failed"); return; }
  _status_pending = true;
  _status_deadline = millis() + (timeout ? timeout : 10000) + 3000;
  _dirty = true;
}

void UITask::onStatusResult(const ContactInfo& contact, const uint8_t* data, uint8_t len) {
  if (memcmp(contact.id.pub_key, _detail_pub, 6) != 0) return;
  _status_pending = false;
  _status_len = len > sizeof(_status) ? sizeof(_status) : len;
  memcpy(_status, data, _status_len);
  _status_at = millis();
  _dirty = true;
}

void UITask::consoleAppend(const char* prefix, const char* text) {
  if (!_console) { _console = (char*)calloc(SYD_CONSOLE_LEN, 1); if (!_console) return; }
  char line[200];
  snprintf(line, sizeof(line), "%s%s\n", prefix, text);
  size_t cur = strlen(_console), add = strlen(line);
  if (add >= SYD_CONSOLE_LEN) return;
  if (cur + add >= SYD_CONSOLE_LEN) {   // drop oldest lines
    size_t drop = cur + add - SYD_CONSOLE_LEN + 1;
    char* nl = strchr(_console + drop, '\n');
    size_t cut = nl ? (nl - _console) + 1 : cur;
    memmove(_console, _console + cut, cur - cut + 1);
    cur -= cut;
  }
  memcpy(_console + cur, line, add + 1);
  _dirty = true;
}

// Ping = trace round trip along a repeater's / room server's stored route (SNR at every hop). People have
// Telemetry instead: companions don't forward traces.
// Cayenne LPP value -> "Battery" "3.92 V" etc.; returns the value's size (0: unknown type, stop).
int meshsyd_lpp_item(uint8_t type, const uint8_t* v, char* k, size_t kn, char* out, size_t on) {
  auto be = [&](int n, bool sgn) { int32_t x = 0; for (int i = 0; i < n; i++) x = (x << 8) | v[i];
                                   if (sgn && (v[0] & 0x80)) x -= (int32_t)1 << (8 * n); return x; };
  switch (type) {
    case 0: case 1:  snprintf(k, kn, type ? "Output" : "Input"); snprintf(out, on, "%s", v[0] ? "On" : "Off"); return 1;
    case 142:        snprintf(k, kn, "Switch"); snprintf(out, on, "%s", v[0] ? "On" : "Off"); return 1;
    case 102:        snprintf(k, kn, "Presence"); snprintf(out, on, "%s", v[0] ? "Yes" : "No"); return 1;
    case 104:        snprintf(k, kn, "Humidity"); snprintf(out, on, "%d.%d %%", v[0] / 2, v[0] % 2 * 5); return 1;
    case 120:        snprintf(k, kn, "Percent"); snprintf(out, on, "%d %%", v[0]); return 1;
    case 2: case 3:  { int32_t x = be(2, true); snprintf(k, kn, type == 2 ? "Analog in" : "Analog out");
                       snprintf(out, on, "%s%ld.%02ld", x < 0 ? "-" : "", labs(x) / 100, labs(x) % 100); return 2; }
    case 101:        snprintf(k, kn, "Light"); snprintf(out, on, "%ld lux", (long)be(2, false)); return 2;
    case 103:        { int32_t x = be(2, true); snprintf(k, kn, "Temperature");
                       snprintf(out, on, "%s%ld.%ld \xC2\xB0" "C", x < 0 ? "-" : "", (long)(labs(x) / 10), (long)(labs(x) % 10)); return 2; }
    case 115:        { int32_t x = be(2, false); snprintf(k, kn, "Pressure"); snprintf(out, on, "%ld.%ld hPa", (long)(x / 10), (long)(x % 10)); return 2; }
    case 116:        { int32_t x = be(2, false); snprintf(k, kn, "Voltage"); snprintf(out, on, "%ld.%02ld V", (long)(x / 100), (long)(x % 100)); return 2; }
    case 117:        { int32_t x = be(2, true); snprintf(k, kn, "Current"); snprintf(out, on, "%ld mA", (long)x); return 2; }
    case 121:        snprintf(k, kn, "Altitude"); snprintf(out, on, "%ld m", (long)be(2, true)); return 2;
    case 125:        snprintf(k, kn, "Concentration"); snprintf(out, on, "%ld ppm", (long)be(2, false)); return 2;
    case 128:        snprintf(k, kn, "Power"); snprintf(out, on, "%ld W", (long)be(2, false)); return 2;
    case 132:        snprintf(k, kn, "Direction"); snprintf(out, on, "%ld\xC2\xB0", (long)be(2, false)); return 2;
    case 135:        snprintf(k, kn, "Colour"); snprintf(out, on, "#%02X%02X%02X", v[0], v[1], v[2]); return 3;
    case 100:        snprintf(k, kn, "Value"); snprintf(out, on, "%lu", (unsigned long)be(4, false)); return 4;
    case 118:        snprintf(k, kn, "Frequency"); snprintf(out, on, "%lu Hz", (unsigned long)be(4, false)); return 4;
    case 130:        { int32_t x = be(4, false); snprintf(k, kn, "Distance"); snprintf(out, on, "%ld.%03ld m", (long)(x / 1000), (long)(x % 1000)); return 4; }
    case 131:        { int32_t x = be(4, false); snprintf(k, kn, "Energy"); snprintf(out, on, "%ld.%03ld kWh", (long)(x / 1000), (long)(x % 1000)); return 4; }
    case 133:        { snprintf(k, kn, "Time"); uint32_t t = (uint32_t)be(4, false); fmt_hm(t, out, on); return 4; }
    case 113: case 134: snprintf(k, kn, type == 113 ? "Acceleration" : "Gyro");
                     snprintf(out, on, "%ld, %ld, %ld", (long)be(2, true), (long)((int16_t)((v[2] << 8) | v[3])), (long)((int16_t)((v[4] << 8) | v[5]))); return 6;
    case 136: {      // GPS: lat, lon 0.0001 deg, alt 0.01 m (3 bytes each, signed)
      auto s3 = [&](const uint8_t* p) { int32_t x = (p[0] << 16) | (p[1] << 8) | p[2]; if (x & 0x800000) x -= 0x1000000; return x; };
      int32_t la = s3(v), lo = s3(v + 3);
      snprintf(k, kn, "Location");
      snprintf(out, on, "%s%ld.%04ld, %s%ld.%04ld", la < 0 ? "-" : "", labs(la) / 10000, labs(la) % 10000,
               lo < 0 ? "-" : "", labs(lo) / 10000, labs(lo) % 10000);
      return 9;
    }
  }
  return 0;
}

// ---- telemetry: a contact's battery, location, sensors (if they share them with us) ----
void UITask::telemetryOpen() {
  if (memcmp(_tm_pub, _detail_pub, 6) != 0) { memcpy(_tm_pub, _detail_pub, 6); _tm_state = 0; _tm_len = 0; }
  if (_tm_state != 1) requestTelemetry();
  show(SydScreen::Telemetry);
}

void UITask::requestTelemetry() {
  if (noLink()) return;
  if (stillWaiting(_tm_state == 1 && memcmp(_tm_pub, _detail_pub, 6) == 0, "its telemetry")) return;
  // [type][inverse permission mask: 0 = everything they allow][3 reserved][4 random: packet uniqueness]
  uint8_t req[9] = { 0x03 /* REQ_TYPE_GET_TELEMETRY_DATA */, 0 };
  uint32_t r = (uint32_t)millis() * 2654435761u ^ ++_tag_ctr;
  memcpy(&req[5], &r, 4);
  uint32_t tag = 0, timeout = 0;
  memcpy(_tm_pub, _detail_pub, 6);
  _tm_has_snr = false;
  if (the_mesh.uiSendRequest(_detail_pub, req, sizeof(req), tag, timeout) == MSG_SEND_FAILED) { _tm_state = 4; _dirty = true; return; }
  _tm_tag = tag;
  _tm_state = 1;
  _tm_sent = millis();
  _tm_deadline = _tm_sent + (timeout ? timeout : 10000) + 3000;
  _dirty = true;
}

// Telemetry permissions are per contact only (MeshCore "contact flags" mode, as other apps' per-contact
// options): what a contact gets when it asks: nothing, battery, battery + location. Battery comes first: a node
// doesn't answer at all without it. Sensors (environment) are left as another app set them.
static const char* const PERM_TXT[] = { "Nothing", "Battery", "Battery, location" };
int UITask::contactPermsIdx() const {
  if ((the_mesh.uiTelemetryModes() & 3) == 2) return -1;   // "allow all" from another app
  ContactInfo* c = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  uint8_t p = c ? (c->flags >> 1) & 3 : 0;
  return p == 3 ? 2 : p == 1 ? 1 : 0;   // location alone: nothing (no answer without battery)
}
const char* UITask::contactPermsText(char* buf, size_t n) const {
  (void)buf; (void)n;
  int i = contactPermsIdx();
  return i < 0 ? "Everyone (set in another app)" : PERM_TXT[i];
}
void UITask::setContactPerms(int idx) {
  if (noLink() || idx < 0 || idx > 2) return;
  ContactInfo* c = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!c) return;
  uint8_t perms = (uint8_t)(((c->flags >> 1) & 4) | (idx == 2 ? 3 : idx));   // sensors bit kept
  uint8_t m = the_mesh.uiTelemetryModes(), want = (m & 0x30) | 0x05;          // battery, location: contact flags
  if (m != want && !the_mesh.uiSetTelemetryModes(want)) { toast("Couldn't change it"); return; }
  if (!the_mesh.uiSetContactPerms(_detail_pub, perms)) { toast("Couldn't change it"); return; }
  _dirty = true;
}
// Once per node connected: a node that denies battery / location ignores per-contact permissions, so it is moved
// to "contact flags" for them (contacts without permissions still get nothing). "Allow all" is left alone.
void UITask::telemetryModeCheck() {
  if (offline()) return;
  const uint8_t* me = the_mesh.selfPubKey();
  static const uint8_t zero[6] = {};
  if (memcmp(me, zero, 6) == 0 || memcmp(me, _tm_mode_node, 6) == 0) return;   // not started yet / done
  memcpy(_tm_mode_node, me, 6);
  uint8_t m = the_mesh.uiTelemetryModes(), want = m;
  if ((m & 3) == 0) want |= 0x01;
  if (((m >> 2) & 3) == 0) want |= 0x04;
  if (want != m) the_mesh.uiSetTelemetryModes(want);
}

void UITask::contactPing() {
  if (noLink()) return;
  if (stillWaiting(_ping_tag != 0, "the ping")) return;
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!ci) return;
  bool fwd = ci->type == ADV_TYPE_REPEATER || ci->type == ADV_TYPE_ROOM;
  uint8_t hops = ci->out_path_len == OUT_PATH_UNKNOWN ? 0 : (ci->out_path_len & 63);
  uint8_t hsz = ci->out_path_len == OUT_PATH_UNKNOWN ? 1 : (ci->out_path_len >> 6) + 1;
  if (!fwd) return;   // people: Telemetry instead (companions don't forward traces)
  // out along the route + the node itself, back the same way
  uint8_t th = trace_hsz(hsz);
  int entries = fwd ? 2 * hops + 1 : 2 * hops - 1;
  if (entries * th > MAX_PATH_SIZE) {
    snprintf(_ping_result, sizeof(_ping_result), "Route too long to ping");
    show(SydScreen::ContactDetail); return;
  }
  uint8_t path[MAX_PATH_SIZE];
  int n = 0;
  for (int i = 0; i < hops; i++) { memcpy(&path[n], &ci->out_path[i * hsz], th); n += th; }
  if (fwd) { memcpy(&path[n], ci->id.pub_key, th); n += th; }
  for (int i = (fwd ? hops : hops - 1) - 1; i >= 0; i--) { memcpy(&path[n], &ci->out_path[i * hsz], th); n += th; }
  uint8_t flags = trace_flags(th);
  uint32_t timeout = 0;
  // The reply's last leg comes from the first hop of the route (or the node itself when it's direct):
  // its frequency error is that node's crystal offset.
#ifndef MESHSYD_HOST
  if (hops == 0) { memcpy(_ping_from, ci->id.pub_key, 6); _ping_from_ok = true; }
  else _ping_from_ok = unique_contact_by_hash(&ci->out_path[0], hsz, _ping_from);
#endif
  _ping_tag = esp_random() | 1;
  obsStart(_ping_tag, true);
  if (!the_mesh.uiSendTrace(path, n, flags, _ping_tag, timeout)) {
    _ping_tag = 0;   // (else the timeout check replaces this with "No reply")
    snprintf(_ping_result, sizeof(_ping_result), "Ping failed to send");
  } else {
    _ping_sent = millis();
    _ping_deadline = _ping_sent + (timeout ? timeout : 8000) + 2000;
    snprintf(_ping_result, sizeof(_ping_result), "Pinging\xE2\x80\xA6");
  }
  show(SydScreen::ContactDetail);
}
