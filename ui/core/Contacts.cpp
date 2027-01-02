// MeshSyd core: actions on contacts and channels — send, rooms, routes, add / share, channel invites, channels.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "core.h"

// ---- actions ----
// Sends our advert and logs it; repeaters re-sending a flood advert are counted (onEchoHeard).
bool UITask::advertSend(bool flood) {
  uint32_t tag = ++_tag_ctr;
  the_mesh.uiTrackNextTx(tag, PAYLOAD_TYPE_ADVERT);
  if (!the_mesh.uiAdvert(flood)) { the_mesh.uiTrackNextTx(0, 0); return false; }
  logEvent(EV_ADVERT, flood ? "Advert sent (flood)" : "Advert sent (nearby)", tag, flood);
  return true;
}

void UITask::sendAdvert(bool flood) {
  if (rptMode()) { rptAction(flood ? 0 : 1); return; }   // the repeater's own advert, from its console
  if (noLink()) return;
  toast(advertSend(flood) ? (flood ? "Advert sent to the whole mesh" : "Advert sent to nearby nodes") : "Advert failed");
}

void UITask::showActivity() { show(SydScreen::Activity); }

void UITask::openConversation(int k) {
  if (k < 0) return;
#ifdef MESHSYD_BOARD_SPEECH
  meshsyd_say_stop();   // being read on the screen now
#endif
  _open_conv = k;
  show(SydScreen::Conversation);   // (marks it read)
}

// ---- rooms ----
void UITask::roomOpen() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!ci) return;
  int k = findOrAddContactConv(*ci);
  if (k < 0) return;
  _open_conv = k;
  if (isAdminFor(_detail_pub) || offline()) { show(SydScreen::Conversation); return; }   // logged in this session
  adminOpen(SydScreen::Conversation);   // saved password: at once; else the Join screen
}

void UITask::openContact(int idx) {
  ContactInfo ci;
  if (!the_mesh.getContactByIdx(idx, ci)) return;
  if (memcmp(_detail_pub, ci.id.pub_key, 6) != 0) _status_pending = false;   // its reply would be ignored now
  memcpy(_detail_pub, ci.id.pub_key, 32);
  _delete_armed = false;
  _ping_result[0] = 0; _ping_tag = 0;
  show(SydScreen::ContactDetail);
}

void UITask::contactMessage() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (ci && ci->type == ADV_TYPE_ROOM) { roomOpen(); return; }
  if (ci) openConversation(findOrAddContactConv(*ci));
}

void UITask::contactResetPath() {
  if (noLink()) return;
  toast(the_mesh.uiResetPath(_detail_pub) ? "Path reset \xE2\x80\x94 next message floods" : "Contact not found");
  _dirty = true;
}

void UITask::contactDelete() {
  if (noLink()) return;
  if (!_delete_armed) { _delete_armed = true; show(SydScreen::ContactDetail); return; }
  // drop any conversation with them too
  for (int i = 0; i < SYD_MAX_CONVS; i++)
    if (_convs[i].used && !_convs[i].is_channel && memcmp(_convs[i].pub_prefix, _detail_pub, 6) == 0) {
      clearConversation(i);   // else a later chat reusing this slot would show their messages
      _convs[i].used = 0;
      if (_open_conv == i) _open_conv = -1;
    }
  bool ok = the_mesh.uiRemoveContact(_detail_pub);
  toast(ok ? "Contact deleted" : "Delete failed");
  show(SydScreen::Contacts);
}

// Trace hash sizes are 1, 2, 4 or 8 bytes (flags & 3 = log2). A 3-byte route sends the first 2 bytes of each
// hash: still a prefix of that node's key.
uint8_t trace_hsz(uint8_t hsz) { return hsz >= 8 ? 8 : hsz >= 4 ? 4 : hsz >= 2 ? 2 : 1; }
uint8_t trace_flags(uint8_t thsz) { return thsz == 1 ? 0 : thsz == 2 ? 1 : thsz == 4 ? 2 : 3; }

// A hop ID as typed, whole: "A35F"
void hex_id(const uint8_t* h, uint8_t hsz, char* out, size_t n) {
  out[0] = 0;
  for (int i = 0; i < hsz && size_t(i * 2 + 2) < n; i++) snprintf(out + i * 2, 3, "%02X", h[i]);
}

// ---- route editor ----
void UITask::traceOpen() {
  if (!_pe_trace) { _pe_n = 0; _pe_hsz = trace_hsz(the_mesh.uiPathHashSize()); _trace_result[0] = 0; }   // trace IDs: 1, 2, 4 or 8 bytes   // reopening keeps the last route
  _pe_trace = true;
  show(SydScreen::PathEdit);
}

// Out along the hops, turn around at the last one, back the same way: a b c b a. Or "finish": a b c, the trace
// ends at the last hop; we get it only if we hear that hop (else the MQTT feed may show how far it got).
void UITask::traceSend() {
  if (noLink()) return;
  if (stillWaiting(_trace_tag != 0, "the trace")) return;
  if (!_pe_n) { toast("Add at least one repeater"); return; }
  uint8_t th = trace_hsz(_pe_hsz);
  if ((_trace_back ? 2 * _pe_n - 1 : _pe_n) * th > MAX_PATH_SIZE) { toast("Route too long to trace"); return; }
  uint8_t path[MAX_PATH_SIZE]; int n = 0;
  for (int i = 0; i < _pe_n; i++) { memcpy(&path[n], _pe_path[i], th); n += th; }
  if (_trace_back) for (int i = _pe_n - 2; i >= 0; i--) { memcpy(&path[n], _pe_path[i], th); n += th; }
  uint8_t flags = trace_flags(th);
  uint32_t timeout = 0;
  _trace_tag = esp_random() | 1;
  obsStart(_trace_tag, false);
  if (!the_mesh.uiSendTrace(path, n, flags, _trace_tag, timeout)) {
    _trace_tag = 0;
    snprintf(_trace_result, sizeof(_trace_result), "Trace failed to send");
  } else {
    _trace_sent = millis();
    _trace_deadline = _trace_sent + (timeout ? timeout : 8000) + 3000;
    snprintf(_trace_result, sizeof(_trace_result), "Tracing\xE2\x80\xA6");
  }
  show(SydScreen::PathEdit);
}

void UITask::pathEditOpen() {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(_detail_pub, 32);
  if (!ci) return;
  _pe_trace = false;
  _pe_n = 0; _pe_hsz = the_mesh.uiPathHashSize();   // a new route: the node's hop ID size
  if (ci->out_path_len != OUT_PATH_UNKNOWN) {
    _pe_hsz = (ci->out_path_len >> 6) + 1;
    uint8_t hops = ci->out_path_len & 63;
    for (int i = 0; i < hops && i < 8; i++) { memcpy(_pe_path[i], &ci->out_path[i * _pe_hsz], _pe_hsz); _pe_n++; }
  }
  show(SydScreen::PathEdit);
}

void UITask::pathEditAdd(int idx) {
  ContactInfo r;
  if (_pe_n >= 8) { toast("Max 8 hops"); return; }
  if (!the_mesh.getContactByIdx(idx, r)) return;
  memcpy(_pe_path[_pe_n++], r.id.pub_key, _pe_hsz);
  show(SydScreen::PathEdit);
}

void UITask::pathEditRemove(int hop) {
  if (hop < 0 || hop >= _pe_n) return;
  memmove(_pe_path[hop], _pe_path[hop + 1], (size_t)(_pe_n - hop - 1) * sizeof(_pe_path[0]));
  _pe_n--;
  show(SydScreen::PathEdit);
}

// Typed route: hex hop IDs separated by spaces, commas or ">", e.g. "a3 5f 1c" or "a35f,1c2d".
void UITask::pathEditTyped(const char* text) {
  uint8_t hops[8][4]; int n = 0, hsz = 0;
  const char* p = text;
  while (*p) {
    while (*p && !isxdigit((uint8_t)*p)) p++;
    if (!*p) break;
    const char* st = p;
    while (isxdigit((uint8_t)*p)) p++;
    int len = p - st;
    if (len % 2 || len < 2 || len > 8) { toast("Each ID needs 2, 4, 6 or 8 hex digits"); show(SydScreen::PathInput); return; }
    if (hsz && len / 2 != hsz) { toast("All IDs must be the same length"); show(SydScreen::PathInput); return; }
    if (n >= 8) { toast("Max 8 hops"); show(SydScreen::PathInput); return; }
    hsz = len / 2;
    for (int i = 0; i < hsz; i++) { char b[3] = { st[i * 2], st[i * 2 + 1], 0 }; hops[n][i] = (uint8_t)strtoul(b, nullptr, 16); }
    n++;
  }
  if (hsz == 3) { toast("Use 1, 2 or 4-byte IDs"); show(SydScreen::PathInput); return; }
  _pe_n = n;
  uint8_t dflt = the_mesh.uiPathHashSize();   // none typed: the size hops picked from the list get
  _pe_hsz = hsz ? hsz : _pe_trace ? trace_hsz(dflt) : dflt;
  for (int i = 0; i < n; i++) memcpy(_pe_path[i], hops[i], _pe_hsz);
  show(SydScreen::PathEdit);
}


void UITask::pathEditSave(bool flood) {
  if (noLink()) return;
  bool ok;
  if (flood) ok = the_mesh.uiResetPath(_detail_pub);
  else {
    uint8_t flat[32];
    for (int i = 0; i < _pe_n; i++) memcpy(&flat[i * _pe_hsz], _pe_path[i], _pe_hsz);
    ok = the_mesh.uiSetPath(_detail_pub, flat, _pe_n, _pe_hsz);
  }
  toast(!ok ? "Could not save route" : flood ? "Route cleared \xE2\x80\x94 flood" : _pe_n ? "Route saved" : "Route saved: direct");
  show(SydScreen::ContactDetail);
}

// hex string (spaces / - / : ignored) -> exactly n bytes
static bool parse_hex(const char* text, uint8_t* out, int n) {
  int k = 0, nib = -1;
  for (const char* p = text; *p; p++) {
    if (*p == ' ' || *p == '-' || *p == ':') continue;
    if (!isxdigit((uint8_t)*p)) return false;
    int v = isdigit((uint8_t)*p) ? *p - '0' : (tolower(*p) - 'a' + 10);
    if (nib < 0) nib = v; else { if (k >= n) return false; out[k++] = (nib << 4) | v; nib = -1; }
  }
  return k == n && nib < 0;
}

// ---- contacts: add by key, share me ----
void UITask::contactNameEntered(const char* name) {
  if (_nbk_naming) {   // a repeater's neighbour: now fetch its key and add it under this name
    _nbk_naming = false;
    strncpy(_nbk_name, name, sizeof(_nbk_name) - 1);
    _nbk_name[sizeof(_nbk_name) - 1] = 0;
    show(SydScreen::Neighbors);
    for (int i = 0; i < _nb_n; i++)
      if (memcmp(_nb[i].pub, _nbk_pub, 6) == 0) { neighborAdd(i, _nbk_route); return; }
    toast("Not in its list any more");
    return;
  }
  strncpy(_new_ct_name, name, sizeof(_new_ct_name) - 1);
  _new_ct_name[sizeof(_new_ct_name) - 1] = 0;
  if (_new_ct_has_key) { _new_ct_has_key = false; show(SydScreen::ContactType); return; }   // pasted key
  show(SydScreen::ContactKey);
}

// Pasted text: a contact (or channel) link as their app shares it, else a public key (64 hex digits, spaces
// and line breaks allowed in between): its name is asked, then its type.
void UITask::addContactFromText(const char* text) {
  if (!text || !*text) { toast("The clipboard is empty"); return; }
  const char* l = strstr(text, "meshcore://");
  if (l) {
    char url[400];
    int n = 0;
    while (l[n] && !isspace((unsigned char)l[n]) && n < (int)sizeof(url) - 1) { url[n] = l[n]; n++; }
    url[n] = 0;
    openLink(url);
    return;
  }
  char hex[65]; int n = 0;   // the first run of 64 hex digits (whitespace between them skipped)
  for (const char* p = text; *p && n < 64; p++) {
    if (isxdigit((unsigned char)*p)) hex[n++] = *p;
    else if (!isspace((unsigned char)*p)) n = 0;
  }
  hex[n] = 0;
  if (n < 64 || !parse_hex(hex, _new_ct_key, 32)) {   // say what it was: a format to learn
    char t[96];
    snprintf(t, sizeof(t), "Not a contact link or key: %.60s", text);
    for (char* p = t; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
    toast(t);
    return;
  }
  if (the_mesh.lookupContactByPubKey(_new_ct_key, 32)) { toast("Already in contacts"); return; }
  _new_ct_has_key = true;
  show(SydScreen::ContactName);
}

void UITask::contactNoteEntered(const char* text) {
  if (!setContactNote(_detail_pub, text)) toast("No room for more notes: shorten or clear one");
  else toast(text[0] ? "Note saved" : "Note removed");
  show(SydScreen::ContactDetail);
}

void UITask::contactKeyEntered(const char* key) {
  if (!parse_hex(key, _new_ct_key, 32)) { toast("Public key must be 64 hex digits"); show(SydScreen::ContactKey); return; }
  show(SydScreen::ContactType);
}

void UITask::contactTypeChosen(uint8_t type) {
  if (noLink()) return;
  int r = the_mesh.uiAddContact(_new_ct_name, _new_ct_key, type);
  toast(r == 1 ? "Contact added" : r == -1 ? "Already in contacts" : "Contacts full");
  show(SydScreen::Contacts);
}

void UITask::messageContact(int idx) {
  ContactInfo ci;
  if (!the_mesh.getContactByIdx(idx, ci)) return;
  if (ci.type == ADV_TYPE_REPEATER) { toast("Repeaters don't take messages"); return; }
  openConversation(findOrAddContactConv(ci));
}

void UITask::addContactFromLink(const char* name, const char* hex_key, uint8_t type) {
  if (noLink()) return;
  uint8_t key[32];
  if (!parse_hex(hex_key, key, 32)) { toast("The link's key isn't 64 hex digits"); return; }
  int r = the_mesh.uiAddContact(name, key, type);
  toast(r == 1 ? "Contact added" : r == -1 ? "Already in contacts" : "Contacts full");
  if (r == 1) show(SydScreen::Contacts);
}

void UITask::shareMe(bool flood) {
  close_modal_ext();
  toast(advertSend(flood) ? (flood ? "Advert sent to the whole mesh" : "Advert sent to nearby nodes") : "Advert failed");
}

// ---- channel invites over (encrypted) DMs ----
void UITask::shareChannelTo(int contact_idx) {
  if (noLink()) return;
  ChannelDetails cd; ContactInfo ci;
  if (!the_mesh.getChannel(_info_chan, cd) || !the_mesh.getContactByIdx(contact_idx, ci)) return;
  char text[96]; int n = snprintf(text, sizeof(text), INVITE_PREFIX "%s\" key ", cd.name);
  for (int i = 0; i < 16; i++) n += snprintf(text + n, sizeof(text) - n, "%02x", cd.channel.secret[i]);
  int k = findOrAddContactConv(ci);
  int prev = _open_conv;
  _open_conv = k;
  sendCompose(text);   // DM: end-to-end encrypted to this contact; shows in that chat
  (void)prev;
  toast("Invite sent");
}

void UITask::joinChannelFromText(const char* text) {
  if (noLink()) return;
  const char* q = text + strlen(INVITE_PREFIX);
  const char* e = strchr(q, '"');
  const char* kp = e ? strstr(e, "key ") : nullptr;
  uint8_t secret[16];
  if (!e || !kp || e - q > 31 || !parse_hex(kp + 4, secret, 16)) { toast("Invite not readable"); return; }
  char name[32]; memcpy(name, q, e - q); name[e - q] = 0;
  int idx = the_mesh.uiAddChannel(name, secret);
  if (idx == -2) { toast("Already joined"); return; }
  if (idx < 0) { toast("No free channel slots (16)"); return; }
  newChannelConv(idx, name);
  historyChanged();
  char t[48]; snprintf(t, sizeof(t), "Joined %s", name);
  toast(t);
  _dirty = true;
}

// ---- channels ----
// A name starting with '#' is a public hashtag channel: key = first 16 bytes of sha256(name), no key to enter.
void UITask::channelNameEntered(const char* name) {
  strncpy(_new_ch_name, name, sizeof(_new_ch_name) - 1);
  _new_ch_name[sizeof(_new_ch_name) - 1] = 0;
  if (_new_ch_name[0] == '#') {
    if (!_new_ch_name[1]) { toast("Type a name after #"); show(SydScreen::ChannelName); return; }
    uint8_t secret[16];
    mesh::Utils::sha256(secret, 16, (const uint8_t*)_new_ch_name, strlen(_new_ch_name));
    addChannel(secret, false);
    return;
  }
  show(SydScreen::ChannelKey);
}

// key: 32 hex digits (spaces allowed) or base64 of 16 bytes; empty = new random key
void UITask::channelKeyEntered(const char* key) {
  uint8_t secret[16];
  char clean[64]; int n = 0;
  for (const char* p = key; *p && n < (int)sizeof(clean) - 1; p++) if (*p != ' ' && *p != '-' && *p != ':') clean[n++] = *p;
  clean[n] = 0;
  bool generated = false;
  if (n == 0) { esp_fill_random(secret, 16); generated = true; }
  else {
    bool hex = n == 32;
    for (int i = 0; hex && i < n; i++) hex = isxdigit((uint8_t)clean[i]);
    if (hex) {
      for (int i = 0; i < 16; i++) { char b[3] = { clean[i * 2], clean[i * 2 + 1], 0 }; secret[i] = strtoul(b, nullptr, 16); }
    } else {
      uint8_t tmp[48];
      if (decode_base64_length((unsigned char*)clean) != 16) {
        toast("Key must be 32 hex digits");
        show(SydScreen::ChannelKey);
        return;
      }
      decode_base64((unsigned char*)clean, tmp);
      memcpy(secret, tmp, 16);
    }
  }
  addChannel(secret, generated);
}

void UITask::addChannel(const uint8_t* secret, bool generated) {
  if (noLink()) return;
  int idx = the_mesh.uiAddChannel(_new_ch_name, secret);
  if (idx == -2) { toast("You already have a channel with this key"); show(SydScreen::Chats); return; }
  if (idx < 0) { toast("No free channel slots (16)"); show(SydScreen::Chats); return; }
  newChannelConv(idx, _new_ch_name);
  historyChanged();
  toast(generated ? "Channel created \xE2\x80\x94 share its key" : _new_ch_name[0] == '#' ? "Joined hashtag channel" : "Channel added");
  _info_chan = idx;
  _leave_armed = false;
  show(generated ? SydScreen::ChannelInfo : SydScreen::Chats);
}

void UITask::openChannelInfo() {
  if (_open_conv < 0 || !_convs[_open_conv].is_channel) return;
  _info_chan = _convs[_open_conv].chan_idx;
  _leave_armed = false;
  show(SydScreen::ChannelInfo);
}

// Bytes per hop in the paths of our floods (MeshCore's path hash mode): 1 -> 2 -> 3 -> 1. Bigger IDs tell
// repeaters apart in busy meshes; every repeater on the way must support them (MeshCore 1.14+).
void UITask::cyclePathHashSize() {
  if (noLink()) return;
  uint8_t next = uint8_t(the_mesh.uiPathHashSize() % 3 + 1);
  if (rptMode()) busy("Saving\xE2\x80\xA6");
  if (!the_mesh.uiSetPathHashSize(next)) { toast(nodeError("Could not change the path hash size")); return; }
  char t[40]; snprintf(t, sizeof(t), "Path hash size: %u byte%s", next, next == 1 ? "" : "s");
  toast(t);
  _dirty = true;
}

void UITask::toggleGps() {
#ifdef MESHSYD_HOST
  if (noLink()) return;
  int st = the_mesh.uiGps(nullptr, nullptr, nullptr, nullptr);
  if (!st) return;
  bool on = st == 1;
  if (!the_mesh.uiSetGps(on)) { toast("Could not change the GPS setting"); return; }
  toast(on ? "GPS on \xC2\xB7 waiting for a fix" : "GPS off");
  _dirty = true;
#endif
}

void UITask::toggleMute(int conv) {
  if (conv < 0 || conv >= SYD_MAX_CONVS || !_convs[conv].used) return;
  SydConv& c = _convs[conv];
  c.muted = !c.muted;
  if (c.muted) c.unread = 0;   // nothing waiting from it any more
  toast(c.muted ? "Muted: no alerts from this chat" : "Unmuted");
  _dirty = true;
  historyChanged();
}

// Chat list > hold > Delete chat: its messages (RAM and archive) and the entry; the contact stays, and a new
// message from them starts a fresh chat. Channels keep their entry while we are in them (cleared only).
void UITask::deleteChat(int conv) {
  if (conv < 0 || conv >= SYD_MAX_CONVS || !_convs[conv].used) return;
  clearConversation(conv);
  if (!_convs[conv].is_channel) {
    memset(&_convs[conv], 0, sizeof(SydConv));
    if (_open_conv == conv) _open_conv = -1;
  }
  _dirty = true;
  historyChanged();
}

void UITask::leaveChannel() {
  if (noLink()) return;
  if (!_leave_armed) { _leave_armed = true; show(SydScreen::ChannelInfo); return; }
  if (!the_mesh.uiRemoveChannel(_info_chan)) { toast("Could not remove channel"); return; }
  for (int i = 0; i < SYD_MAX_CONVS; i++)
    if (_convs[i].used && _convs[i].is_channel && _convs[i].chan_idx == _info_chan) {
      clearConversation(i);
      _convs[i].used = 0;
      if (_open_conv == i) _open_conv = -1;
    }
  historyChanged();
  toast("Left channel");
  show(SydScreen::Chats);
}
