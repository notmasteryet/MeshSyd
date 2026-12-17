// MeshSyd core: repeater mode — the link is a repeater's or room server's USB console (host only).
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "core.h"

// ---- repeater mode: the link is a repeater's USB console (host only; MyMesh::console(), host/companion/Console.h) ----
void UITask::busy(const char* text) {
  toast(text);
#ifdef MESHSYD_HOST
  meshsyd_present_now();
#endif
}

bool UITask::rptMode() const {
#ifdef MESHSYD_HOST
  return the_mesh.uiRepeater();
#else
  return false;
#endif
}

// Why a change failed: in the node's words when it said (a repeater's console: "ERR - repeat now deprecated")
const char* UITask::nodeError(const char* dflt) const {
#ifdef MESHSYD_HOST
  if (rptMode() && !the_mesh.uiLastError().empty()) return the_mesh.uiLastError().c_str();
#endif
  return dflt;
}

bool UITask::rptRoom() const {
#ifdef MESHSYD_HOST
  return rptMode() && the_mesh.rptRole() == "room_server";
#else
  return false;
#endif
}

// "posts <since>" (MeshSyd's room/ firmware): "<time> <author key, 8 hex> <text>" per line, oldest first
void UITask::rptPollPosts() {
#ifdef MESHSYD_HOST
  if (!rptRoom()) return;
  if (_room_conv < 0 || !_convs[_room_conv].used || !_convs[_room_conv].is_channel || _convs[_room_conv].chan_idx != 0xFE) {
    _room_conv = findOrAddChannelConv(0xFE, _node_prefs->node_name);
    if (_room_conv < 0) return;
    _room_since = 0;   // saved history (this room's folder): go on after its newest post
    for (int i = 0; i < SYD_MAX_MSGS; i++)
      if (_msgs[i].conv == _room_conv && _msgs[i].ts > _room_since) _room_since = _msgs[i].ts;
  }
  const bool history = _room_since == 0;   // what it kept before we connected: not "unread"
  std::vector<meshsyd::ConsolePost> posts;
  if (!the_mesh.console().posts(_room_since, &posts)) return;   // (a stock room firmware has no "posts")
  const uint8_t* me = the_mesh.selfPubKey();
  for (auto& p : posts) {
    bool out = memcmp(p.author, me, 4) == 0;   // the room's own (room.post from here): ours
    char who[9]; snprintf(who, sizeof(who), "%02X%02X%02X%02X", p.author[0], p.author[1], p.author[2], p.author[3]);
    const char* nm = out ? nullptr : nameForKey(p.author, 4);
    addMsg(_room_conv, out, out ? nullptr : nm ? nm : who, p.text.c_str(), p.ts, 0, out ? 2 : 0, history);
    _room_since = p.ts;
  }
#endif
}

void UITask::rptRefresh() {
#ifdef MESHSYD_HOST
  if (!rptMode()) return;
  meshsyd::Console& con = the_mesh.console();
  std::string r;
  SydRpt& t = _rpt;
  if (!t.board[0]) {   // once: what doesn't change behind our back
    if (con.run("board", &r)) snprintf(t.board, sizeof(t.board), "%s", r.c_str());
    meshsyd::ConsoleRadio rd;
    if (con.radio(&rd)) snprintf(t.radio, sizeof(t.radio), "%.3f \xC2\xB7 BW%g \xC2\xB7 SF%d/%d", rd.freq, rd.bw, rd.sf, rd.cr);
    if (con.get("tx", &r)) snprintf(t.tx, sizeof(t.tx), "%s", r.c_str());
    t.guest[0] = 0;
    if (con.get("guest.password", &r)) snprintf(t.guest, sizeof(t.guest), "%s", r.c_str());
  }
  meshsyd::ConsoleStats st;
  if (con.stats(&st)) {
    t.batt_mv = st.batt_mv; t.uptime = st.uptime; t.errors = st.errors; t.queue = st.queue;
    t.noise = st.noise; t.rssi = st.rssi; t.snr = st.snr; t.tx_air = st.tx_air; t.rx_air = st.rx_air;
    t.recv = st.recv; t.sent = st.sent; t.flood_tx = st.flood_tx; t.direct_tx = st.direct_tx;
    t.flood_rx = st.flood_rx; t.direct_rx = st.direct_rx; t.recv_err = st.recv_err;
  }
  // its clock counted on from the last reading (exact to the second after we set it)
  uint32_t counted = t.clock_epoch ? t.clock_epoch + uint32_t((millis() - t.at) / 1000) : 0;
  t.at = millis();
  uint32_t ce = 0;
  t.clock_epoch = 0;
  if (con.clock(&ce)) {   // to the minute: within that minute, keep the count (its seconds)
    t.clock_epoch = counted >= ce && counted < ce + 60 ? counted : ce;
  }
  requestNeighbors();   // its count on Home
  t.have = true;
  _dirty = true;
#endif
}

bool UITask::rptSetName(const char* name) {
#ifdef MESHSYD_HOST
  std::string err;
  busy("Saving\xE2\x80\xA6");
  if (!the_mesh.console().setName(name, &err)) { toast(err.c_str()); return false; }   // e.g. "Error, bad chars"
  snprintf(_node_prefs->node_name, sizeof(_node_prefs->node_name), "%s", name);
  toast("Name saved (its next advert carries it)");
  _dirty = true;
  return true;
#else
  return false;
#endif
}

void UITask::rptSetPassword(const char* pw) {
#ifdef MESHSYD_HOST
  bool admin = _rpt_pw_kind == 1;
  if (admin && !pw[0]) { toast("The admin password can't be empty"); return; }
  std::string err;
  meshsyd::Console& con = the_mesh.console();
  busy("Saving\xE2\x80\xA6");
  if (!(admin ? con.setAdminPassword(pw, &err) : con.setGuestPassword(pw, &err))) { toast(err.c_str()); return; }
  if (!admin) snprintf(_rpt.guest, sizeof(_rpt.guest), "%s", pw);
  toast(admin ? "Admin password changed" : pw[0] ? "Guest password changed"
        : rptRoom() ? "No guest password: anyone can join" : "Guest password removed");
#endif
}

void UITask::rptAction(int a) {
#ifdef MESHSYD_HOST
  meshsyd::Console& con = the_mesh.console();
  std::string err;
  bool ok = false;
  uint32_t set_to = 0;
  if (a != 3) busy(a == 2 ? "Setting its clock\xE2\x80\xA6" : "Sending advert\xE2\x80\xA6");
  switch (a) {
    case 0: case 1: ok = con.advert(a == 0, &err); break;
    case 2:
      if (!clock_valid()) { toast("This device's clock isn't set"); return; }
      set_to = now_epoch();
      ok = con.setTime(set_to, &err);
      break;
    default: con.reboot(); break;
  }
  consoleAppend("> ", con.lastCmd().c_str());   // (the Console screen's log)
  consoleAppend("", con.lastReply().empty() ? "(no answer)" : con.lastReply().c_str());
  if (a == 3) { toast("Rebooting\xE2\x80\xA6"); return; }   // (USB drops: back to the connection screen)
  if (!ok) toast(err.c_str());
  else toast(a == 0 ? "Advert sent to the whole mesh" : a == 1 ? "Advert sent to nearby nodes" : "Clock set");
  if (a == 2) {   // show its new clock
    if (ok) { _rpt.clock_epoch = set_to; _rpt.at = millis(); }
    _rpt_next = 0;
  }
#endif
}

void UITask::sendCli(const char* cmd) {
#ifdef MESHSYD_HOST
  if (rptMode()) {   // the console itself: the reply comes back at once
    consoleAppend("> ", cmd);
    show(SydScreen::Console);   // the command in the log while it runs
    busy("Running\xE2\x80\xA6");
    std::string r;
    bool ok = the_mesh.console().run(cmd, &r, 3000);
    consoleAppend("", !ok ? "(no answer)" : r.empty() ? "(done)" : r.c_str());
    if (strncmp(cmd, "set ", 4) == 0) { _rpt.board[0] = 0; _rpt_next = 0; }   // e.g. set radio: read it again
    show(SydScreen::Console);
    return;
  }
#endif
  if (noLink()) return;
  if (stillWaiting(_cli_pending || _sen_pending, "the last reply")) return;   // replies carry no tag: one at a time
  uint32_t timeout = 0;
  consoleAppend("> ", cmd);
  if (the_mesh.uiSendCli(_admin_pub, cmd, timeout) == MSG_SEND_FAILED) consoleAppend("", "(send failed)");
  else { _cli_pending = true; _cli_deadline = millis() + (timeout ? timeout : 10000) + 4000; }
  show(SydScreen::Console);
}
