// MeshSyd core: the MQTT feed (host) — packets heard elsewhere, merged with the radio's; how far a ping / trace got.
#include "meshsyd_ui.h"
#include <helpers/AdvertDataHelpers.h>
#include "core.h"

#ifdef MESHSYD_HOST
// ---- MQTT feed (host) ----
// Same message: same sender and text, and the same sender timestamp (radio and MQTT copies of one packet
// carry the same one, however wrong the sender's clock is); the same words said again get a new one. Without
// it (older history): arrival within 2 min (both copies are stamped on arrival; the feed is live).
static bool same_msg(const SydMsg& m, int conv, const char* sender, const char* body, uint32_t ts, uint32_t sts) {
  if (m.conv != conv || m.out || strcmp(m.sender, sender) != 0 || strcmp(m.text, body) != 0) return false;
  if (m.sts && sts) return m.sts == sts;
  uint32_t d = m.ts > ts ? m.ts - ts : ts - m.ts;
  return d < 120;
}

// MQTT sightings are keyed by the message itself (received messages have no tag), kept in RAM for Details.
static uint32_t seen_key(const SydMsg& m) { return UITask::msgKey(m); }

void UITask::noteSeen(SydMsg& m, const mesh::Packet* pkt, uint8_t kind) {
  if (kind == 0 && pkt->has_hash) noteMsgId(m, pkt->hash);   // (kind 1: the ACK's own packet, not the message's)
  // channel messages keep their count in the history; DMs only in RAM (attempts is the DM's send count)
  if (kind == 0 && _convs[m.conv].is_channel && m.attempts < 255) m.attempts++;
  FeedSeen& s = _seen[_seen_head];
  _seen_head = uint8_t((_seen_head + 1) % 64);
  memset(&s, 0, sizeof(s));
  s.key = seen_key(m); s.ms = millis(); s.kind = kind; s.path_len = pkt->path_len;
  size_t pb = size_t(pkt->getPathHashCount()) * pkt->getPathHashSize();
  memcpy(s.path, pkt->path, pb < sizeof(s.path) ? pb : sizeof(s.path));
  s.sig = pkt->has_sig; s.snr4 = int8_t(pkt->snr * 4); s.rssi = pkt->rssi;
  snprintf(s.origin, sizeof(s.origin), "%s", pkt->origin);
  if (kind == 0 && pkt->getPathHashCount()) relayAdd(m, pkt->path_len, pkt->path, 2);   // its path: who relayed it
  _dirty = true;
  if (_convs[m.conv].is_channel) historyChanged();
}

int UITask::seenCount(const SydMsg& m, uint8_t kind) const {
  if (kind == 0 && _convs[m.conv].is_channel) return m.attempts;
  uint32_t k = seen_key(m); int c = 0;
  for (const FeedSeen& s : _seen) if (s.ms && s.key == k && s.kind == kind) c++;
  return c;
}

// Details: each observer's report, oldest first: who, the route it heard (repeater names), its signal, when.
int UITask::seenLines(const SydMsg* m, char (*lines)[96], uint8_t* kinds, int n, int max) const {
  int heard = seenCount(*m, 0), acks = m->out ? seenCount(*m, 1) : 0;
  if ((!heard && !acks) || n >= max) return n;
  kinds[n] = 0;
  if (acks) snprintf(lines[n++], 96, "On MQTT: heard by %d observer%s \xC2\xB7 its ACK by %d", heard, heard == 1 ? "" : "s", acks);
  else snprintf(lines[n++], 96, "Seen on MQTT by %d observer%s", heard, heard == 1 ? "" : "s");
  uint32_t k = seen_key(*m), t0 = 0; bool any = false;
  for (int i = 0; i < 64 && n < max; i++) {
    const FeedSeen& s = _seen[(_seen_head + i) % 64];
    if (!s.ms || s.key != k) continue;
    if (!any) { t0 = s.ms; any = true; }
    uint8_t hops = s.path_len & 63, hsz = (s.path_len >> 6) + 1;
    char route[48];
    if (!hops) snprintf(route, sizeof(route), "no repeater");
    else {   // the repeaters it came through, first to last (names where we know them)
      size_t l = 0; route[0] = 0;
      for (int h = 0; h < hops && (h + 1) * hsz <= (int)sizeof(s.path) && l + 4 < sizeof(route); h++) {
        char who[32]; hop_name(&s.path[h * hsz], hsz > 2 ? 2 : hsz, who, sizeof(who));
        l += snprintf(route + l, sizeof(route) - l, "%s%s", h ? " > " : "", who);
      }
      if (l >= sizeof(route) - 1) strcpy(route + sizeof(route) - 4, "\xE2\x80\xA6");
    }
    char sig[32] = "";
    if (s.sig) snprintf(sig, sizeof(sig), " \xC2\xB7 SNR %.1f \xC2\xB7 %d dBm", s.snr4 / 4.0f, s.rssi);
    unsigned long d = s.ms - t0;
    kinds[n] = s.kind ? 3 : 2;
    snprintf(lines[n++], 96, "+%lu.%lu s  %s%s \xC2\xB7 %s%s", d / 1000, d % 1000 / 100, s.origin[0] ? s.origin : "an observer",
             s.kind ? " heard the ACK" : "", route, sig);
  }
  return n;
}

// Our DM, heard by an observer (matched by its hashes, then its bytes: we can't decrypt it).
void UITask::onFeedEcho(uint32_t tag, const mesh::Packet* pkt) {
  SydMsg* m = msgByTag(tag);
  if (m && !_convs[m->conv].is_channel) noteSeen(*m, pkt, 0);
}

// The ACK of one of our DMs, heard by an observer: the recipient has it, even if the ACK never reaches us.
void UITask::onFeedAck(uint32_t crc, const mesh::Packet* pkt) {
  SydMsg* m = nullptr;
  for (auto& r : _retry) {
    if (!r.tag) continue;
    for (int a = 0; a < r.attempt && a < 4; a++)
      if (r.acks[a] == crc) { m = msgByTag(r.tag); r.tag = 0; break; }   // delivered: no more attempts
    if (m) break;
  }
  if (!m)
    for (int i = 0; i < _msg_count && !m; i++)
      if (_msgs[i].out && _msgs[i].ack == crc && !_convs[_msgs[i].conv].is_channel) m = &_msgs[i];
  if (!m) return;
  noteSeen(*m, pkt, 1);
  if (m->status != 2) { m->status = 2; m->hops = 0; historyChanged(); }   // route unknown (our radio didn't hear it)
}

// Our message's packet ID, once known: a channel message's at once (the app builds the same packet), a DM
// attempt's when its packet is first heard (our radio or an observer: it can't be built here).
void UITask::onSentId(uint32_t tag, const uint8_t* h) {
  if (SydMsg* m = msgByTag(tag)) noteMsgId(*m, h);
}

// Our radio heard a message packet (its raw log comes before the message itself): channel (a = channel
// index, sts = the sender's timestamp) or a DM to us (a = the sender's key hash).
bool UITask::rxIdMatch(const RxId& r) {
  uint32_t now = now_epoch();
  for (int j = 0; j < _msg_count; j++) {   // newest first
    SydMsg& m = _msgs[(_msg_head + SYD_MAX_MSGS - 1 - j) % SYD_MAX_MSGS];
    const SydConv& c = _convs[m.conv];
    if (m.out) continue;
    if (r.type == PAYLOAD_TYPE_GRP_TXT) {
      if (!c.is_channel || c.chan_idx != r.a || m.sts != r.sts) continue;
    } else {
      if (c.is_channel || c.pub_prefix[0] != r.a) continue;
      if ((m.ts > now ? m.ts - now : now - m.ts) > 10) return false;
    }
    noteMsgId(m, r.h);
    if (r.path_len & 63) relayAdd(m, r.path_len, r.path, 1);   // this copy's relays (first or a repeat)
    return true;
  }
  return false;
}

void UITask::onRxId(uint8_t type, uint8_t a, uint32_t sts, const uint8_t* h, uint8_t path_len, const uint8_t* path) {
  RxId r; r.ms = millis(); r.sts = sts; r.type = type; r.a = a; memcpy(r.h, h, 8);
  size_t pb = size_t(path_len & 63) * size_t((path_len >> 6) + 1);
  if (pb > sizeof(r.path)) { pb = 0; path_len = 0; }
  r.path_len = path_len; memcpy(r.path, path, pb);
  if (type == PAYLOAD_TYPE_GRP_TXT && rxIdMatch(r)) return;   // a repeat of one we have
  _rxid[_rxid_next] = r;
  _rxid_next = uint8_t((_rxid_next + 1) % 8);
}

void UITask::rxIdFlush(int conv) {
  for (auto& r : _rxid) {
    if (!r.ms || millis() - r.ms > 30000) continue;
    const SydConv& c = _convs[conv];
    if (r.type == PAYLOAD_TYPE_GRP_TXT ? (c.is_channel && c.chan_idx == r.a) : (!c.is_channel && c.pub_prefix[0] == r.a))
      if (rxIdMatch(r)) r.ms = 0;
  }
}

bool UITask::feedDmMatch(uint8_t src, const mesh::Packet* pkt) {
  uint32_t now = now_epoch();
  for (int j = 0; j < _msg_count; j++) {   // newest first
    SydMsg& m = _msgs[(_msg_head + SYD_MAX_MSGS - 1 - j) % SYD_MAX_MSGS];
    const SydConv& c = _convs[m.conv];
    if (m.out || c.is_channel || c.pub_prefix[0] != src) continue;
    // observers report within seconds of our radio; an older one is an earlier message (wait for the new one)
    if ((m.ts > now ? m.ts - now : now - m.ts) > 10) return false;
    noteSeen(m, pkt, 0);
    return true;
  }
  return false;
}

// A DM to us, heard by an observer. The radio's copy usually comes first; if not, it waits here up to 30 s.
void UITask::onFeedDm(uint8_t src, const mesh::Packet* pkt) {
  if (feedDmMatch(src, pkt)) return;
  FeedDmWait& w = _dm_wait[_dm_wait_next];
  _dm_wait_next = uint8_t((_dm_wait_next + 1) % 8);
  w.ms = millis(); w.src = src; w.pkt = *pkt;
}

void UITask::feedDmFlush(int conv) {
  if (conv < 0 || _convs[conv].is_channel) return;
  for (auto& w : _dm_wait)
    if (w.ms && millis() - w.ms < 30000 && w.src == _convs[conv].pub_prefix[0] && feedDmMatch(w.src, &w.pkt)) w.ms = 0;
}

void UITask::feedOwnSeen(int conv, const char* body, const mesh::Packet* pkt) {
  for (int i = _msg_count - 1; i >= 0; i--) {   // newest first
    SydMsg& m = _msgs[(_msg_head + SYD_MAX_MSGS - _msg_count + i) % SYD_MAX_MSGS];
    if (m.conv != conv || !m.out || strcmp(m.text, body) != 0) continue;
    // the timestamp we sent it with (sts); older history: arrival within 2 min (the feed is live)
    if (m.sts) { if (m.sts != pkt->sent_ts) continue; }
    else { uint32_t now = now_epoch(), da = m.ts > now ? m.ts - now : now - m.ts; if (da >= 120) continue; }
    noteSeen(m, pkt);
    return;
  }
}

// Someone else's channel message from the feed: each observer's copy is noted on the message; the first copy
// also decides whether our radio missed it (then it's added dimmed).
void UITask::feedChannelMsg(int conv, const char* sender, const char* body, const mesh::Packet* pkt) {
  if (strcmp(sender, the_mesh.getNodeName()) == 0) { feedOwnSeen(conv, body, pkt); return; }   // ours
  uint32_t ts = now_epoch();   // arrival, like a radio copy (not the sender's clock: it may be wrong)
  for (int j = 0; j < _msg_count; j++) {   // newest first: the same words may have been said before
    SydMsg& m = _msgs[(_msg_head + SYD_MAX_MSGS - 1 - j) % SYD_MAX_MSGS];
    if (!same_msg(m, conv, sender, body, ts, pkt->sent_ts)) continue;
    if (pkt->first && m.route != 3) { _feed_n++; _feed_caught++; }   // our radio had it
    noteSeen(m, pkt);
    return;
  }
  if (!pkt->first) return;   // (the first copy was dropped: not ours to show)
  _feed_n++;
  addMsg(conv, false, sender, body, ts, 0, 0, true);   // quiet: no unread, no LED, no notification
  SydMsg& m = _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS];
  m.route = 3;
  m.sts = pkt->sent_ts;
  noteSeen(m, pkt);
}

bool UITask::feedPromote(int conv, const char* sender, const char* body, const mesh::Packet* pkt) {
  for (int i = 0; i < _msg_count; i++) {
    SydMsg& m = _msgs[i];
    if (m.route != 3 || !same_msg(m, conv, sender, body, now_epoch(), pkt ? pkt->sent_ts : 0)) continue;
    _feed_caught++;   // late, but our radio got it
    m.route = pkt && pkt->isRouteDirect() ? 2 : 1;
    m.hops = pkt && !pkt->isRouteDirect() ? pkt->getPathHashCount() + 1 : 0;
    if (pkt) { float s = pkt->getSNR() * 4; m.snr4 = (int8_t)(s > 127 ? 127 : s < -128 ? -128 : s); }
    SydConv& c = _convs[conv];
    bool viewing = _screen_on && (_screen == SydScreen::Conversation || _screen == SydScreen::Compose) && _open_conv == conv;
    if (!viewing && !c.muted) c.unread++;
    _dirty = true;
    historyChanged();
    return true;
  }
  return false;
}
#endif

int UITask::convMissed(int conv) const {
  int n = 0;
  for (int i = 0; i < _msg_count; i++) if (_msgs[i].conv == conv && !_msgs[i].out && _msgs[i].route == 3) n++;
  return n;
}

static int g_feed_field = 0;
int UITask::feedField() const { return g_feed_field; }
void UITask::feedEdit(int field) { g_feed_field = field; show(SydScreen::FeedInput); }

// Both MQTT sections in one line: "OKC · 9 packets · observer: 12 sent", "Observer: OKC · 12 sent", "Off".
void meshsyd_feed_line(char* buf, size_t n) {
  buf[0] = 0;
#ifdef MESHSYD_HOST
  char f[96] = "", o[96] = "";
  if (meshsyd_feed_on()) meshsyd_feed_status(f, sizeof(f), false);
  if (meshsyd_feed_observing()) meshsyd_feed_status(o, sizeof(o), true);
  if (!strcmp(f, "Not set up")) f[0] = 0;
  if (!strcmp(o, "Not set up")) o[0] = 0;
  const char* os = o;
  char fi[12] = ""; meshsyd_feed_get(3, fi, sizeof(fi));
  size_t fl = strlen(fi);
  if (f[0] && fl && !strncmp(o, fi, fl) && !strncmp(o + fl, " \xC2\xB7 ", 4)) os = o + fl + 4;   // same region: once
  if (f[0] && o[0]) snprintf(buf, n, "%s \xC2\xB7 observer: %s", f, os);
  else if (o[0]) snprintf(buf, n, "Observer: %s", o);
  else snprintf(buf, n, "%s", f[0] ? f : "Off");
#endif
}

void UITask::feedSummary(char* buf, size_t n) const {
  buf[0] = 0;
#ifdef MESHSYD_HOST
  if (!meshsyd_feed_any()) return;
  char st[128]; meshsyd_feed_line(st, sizeof(st));
  if (_feed_n) snprintf(buf, n, "MQTT %s \xC2\xB7 radio caught %u of %u (%u%%)", st, _feed_caught, _feed_n,
                        (unsigned)(_feed_caught * 100 / _feed_n));
  else snprintf(buf, n, "MQTT %s", st);
#endif
}

void UITask::onEchoHeard(uint32_t ui_tag, uint8_t count) {
  for (int i = 0; i < _ev_count; i++)
    if (_events[i].kind == EV_ADVERT && _events[i].tag == ui_tag) { _events[i].count = count; _dirty = true; return; }
  for (int i = 0; i < _msg_count; i++)
    if (_msgs[i].out && _msgs[i].tag == ui_tag) { _msgs[i].echoes = count; _dirty = true; historyChanged(); break; }
}

// A contact's route changed (learned from a returned path, e.g. the ACK of a flooded message).
// Toast it when it differs from the last one we told the user about.
void UITask::onPathUpdated(const ContactInfo& c) {
  struct Seen { uint8_t pub[4]; uint8_t len; uint8_t path[8]; };
  static Seen seen[8]; static uint8_t next = 0;
  uint8_t plen = c.out_path_len == OUT_PATH_UNKNOWN ? 0 : (c.out_path_len & 63) * ((c.out_path_len >> 6) + 1);
  if (plen > 8) plen = 8;
  for (auto& s : seen)
    if (memcmp(s.pub, c.id.pub_key, 4) == 0) {
      if (s.len == c.out_path_len && memcmp(s.path, c.out_path, plen) == 0) return;
      s.len = c.out_path_len; memcpy(s.path, c.out_path, plen);
      goto changed;
    }
  { Seen& s = seen[next]; next = (next + 1) % 8;
    memcpy(s.pub, c.id.pub_key, 4); s.len = c.out_path_len; memcpy(s.path, c.out_path, plen); }
changed:
  if (c.out_path_len == OUT_PATH_UNKNOWN) return;   // a reset, not something learned
  char route[64], t[80];
  route_text(c, route, sizeof(route));
  snprintf(t, sizeof(t), "Path to %s: %s", c.name, route);
  toast(t);
  snprintf(t, sizeof(t), "%s: %s", c.name, route);
  logEvent(EV_PATH, t);
}

// Heard on the air, not ours: adverts (name, role, hops) and traces (the route, how far it got). Copies of the
// same advert (key + time) or trace (tag) update one row.
void UITask::onOverheard(uint8_t type, uint8_t path_len, const uint8_t* path, const uint8_t* pl, size_t n, int8_t snr4) {
  char t[96];
  uint32_t tag; uint8_t kind, reached = 0;
  char snr[16]; snprintf(snr, sizeof(snr), "SNR %d", snr4 / 4);
  if (type == PAYLOAD_TYPE_ADVERT) {
    if (n < PUB_KEY_SIZE + 4 + 64 + 1 || memcmp(pl, the_mesh.selfPubKey(), PUB_KEY_SIZE) == 0) return;
    kind = EV_HEARD_ADVERT;
    uint32_t at; memcpy(&at, pl + PUB_KEY_SIZE, 4); memcpy(&tag, pl, 4); tag ^= at;
    const uint8_t* ad = pl + PUB_KEY_SIZE + 4 + 64; size_t an = n - (PUB_KEY_SIZE + 4 + 64);
    uint8_t fl = ad[0]; size_t k = 1;
    if (fl & 0x10) k += 8; if (fl & 0x20) k += 2; if (fl & 0x40) k += 2;
    char name[33] = "";
    ContactInfo* c = the_mesh.lookupContactByPubKey(pl, PUB_KEY_SIZE);
    if (c && c->name[0]) snprintf(name, sizeof(name), "%s", c->name);
    else if ((fl & 0x80) && k < an) { size_t m = an - k < 32 ? an - k : 32; memcpy(name, ad + k, m); name[m] = 0; }
    if (!name[0]) snprintf(name, sizeof(name), "%02X%02X%02X%02X", pl[0], pl[1], pl[2], pl[3]);
    static const char* roles[] = { "", "", "Repeater ", "Room ", "Sensor " };
    uint8_t hops = path_len & 63;
    char hp[16]; if (hops) snprintf(hp, sizeof(hp), "%u hop%s", hops, hops == 1 ? "" : "s"); else snprintf(hp, sizeof(hp), "zero hop");
    snprintf(t, sizeof(t), "Advert: %s%s%s \xC2\xB7 %s \xC2\xB7 %s", (fl & 15) < 5 ? roles[fl & 15] : "", name,
             c ? "" : " (new)", hp, snr);
  } else if (type == PAYLOAD_TYPE_TRACE) {
    if (n < 9) return;
    memcpy(&tag, pl, 4);
    if (tag == _ping_tag || tag == _trace_tag) return;   // ours: on the contact / trace screen
    kind = EV_HEARD_TRACE;
    uint8_t hsz = uint8_t(1 << (pl[8] & 3));
    int total = int(n - 9) / hsz;
    reached = path_len & 63;
    int len = snprintf(t, sizeof(t), "Trace ");
    for (int i = 0; i < total && len < (int)sizeof(t) - 12; i++) {
      char h[24]; hop_name(pl + 9 + i * hsz, hsz >= 2 ? 2 : 1, h, sizeof(h));
      len += snprintf(t + len, sizeof(t) - len, "%s%s", i ? " > " : "", h);
    }
    if (len < (int)sizeof(t)) snprintf(t + len, sizeof(t) - len, " \xC2\xB7 %u/%d \xC2\xB7 %s", reached, total, snr);
  } else return;
  for (int i = 0; i < _ev_count; i++) {   // another copy: count it; a trace that got further updates the row
    SydEvent& e = _events[i];
    if (e.kind != kind || e.tag != tag) continue;
    if (e.count < 255) e.count++;
    if (kind == EV_HEARD_TRACE && reached > e.flood) { e.flood = reached; strncpy(e.text, t, sizeof(e.text) - 1); }
    _dirty = true;
    return;
  }
  logEvent(kind, t, tag, reached);
  _events[(_ev_head + SYD_MAX_EVENTS - 1) % SYD_MAX_EVENTS].count = 1;
}

void UITask::logEvent(uint8_t kind, const char* text, uint32_t tag, uint8_t flood) {
  SydEvent& e = _events[_ev_head];
  memset(&e, 0, sizeof(e));
  e.ts = clock_valid() ? now_epoch() : 0;
  e.kind = kind; e.tag = tag; e.flood = flood;
  strncpy(e.text, text, sizeof(e.text) - 1);
  if (kind == EV_ADVERT) _last_advert = _ev_head;
  else if (_last_advert == _ev_head) _last_advert = -1;   // overwritten
  _ev_head = (_ev_head + 1) % SYD_MAX_EVENTS;
  if (_ev_count < SYD_MAX_EVENTS) _ev_count++;
  _dirty = true;
}

void UITask::eventText(const SydEvent& e, char* buf, size_t n) const {
  if (e.kind == EV_ADVERT && e.count)
    snprintf(buf, n, "%s \xC2\xB7 heard %u repeat%s", e.text, e.count, e.count == 1 ? "" : "s");
  else if ((e.kind == EV_HEARD_ADVERT || e.kind == EV_HEARD_TRACE) && e.count > 1)
    snprintf(buf, n, "%s \xC2\xB7 %u copies", e.text, e.count);
  else snprintf(buf, n, "%s", e.text);
}

bool UITask::advertStatus(char* buf, size_t n) const {
  if (_last_advert < 0) return false;
  const SydEvent& e = _events[_last_advert];
  char hm[12]; fmt_hm(e.ts, hm, sizeof(hm));
  int len = snprintf(buf, n, "Last advert %s \xC2\xB7 %s", e.ts ? hm : "--:--", e.flood ? "flood" : "nearby");
  if (e.count && len < (int)n) snprintf(buf + len, n - len, " \xC2\xB7 heard %u repeat%s", e.count, e.count == 1 ? "" : "s");
  return true;
}

void UITask::onACKRecv(uint32_t ack_crc) {
  for (auto& r : _retry) {
    if (!r.tag) continue;
    for (int a = 0; a < r.attempt && a < 4; a++) {
      if (r.acks[a] != ack_crc) continue;
      SydMsg* m = msgByTag(r.tag);
      if (m && m->status != 2) {
        m->status = 2;
        // The route it took: a one-off Direct went zero hop; otherwise the contact's path, which a flood
        // delivery has just set (the ACK came back with the path).
        ContactInfo* ci = the_mesh.lookupContactByPubKey(r.pub, 6);
        if (r.route == SYD_ROUTE_DIRECT) m->hops = 1;
        else if (r.route == SYD_ROUTE_AUTO || r.route == SYD_ROUTE_FLOOD)
          m->hops = ci && ci->out_path_len != OUT_PATH_UNKNOWN ? (ci->out_path_len & 63) + 1 : 0;
        heardAdd(r.tag, HE_ACK, m->hops ? m->hops - 1 : OUT_PATH_UNKNOWN);
        _dirty = true; historyChanged();
      }
#ifdef MESH_DEBUG
      Serial.printf("MeshSyd: DM tag %lu delivered (ACK for attempt %d of %d)\n", (unsigned long)r.tag, a + 1, r.total);
#endif
      r.tag = 0;
      return;
    }
  }
  for (int i = 0; i < _msg_count; i++) {
    SydMsg& m = _msgs[i];
    if (m.out && (m.status == 1 || m.status == 4) && m.ack == ack_crc) { m.status = 2; _dirty = true; historyChanged(); }
  }
}

SydMsg* UITask::msgByTag(uint32_t tag) {
  if (!tag) return nullptr;
  for (int i = 0; i < _msg_count; i++) if (_msgs[i].out && _msgs[i].tag == tag) return &_msgs[i];
  return nullptr;
}

int UITask::retryAttempt(uint32_t tag) const {
  for (auto& r : _retry) if (r.tag == tag && tag && !r.done) return r.attempt;
  return 0;
}
int UITask::retryTotal(uint32_t tag) const {
  for (auto& r : _retry) if (r.tag == tag && tag) return r.total;
  return 0;
}

// Sends the next attempt. The last attempt of a routed DM resets the route and floods,
// which also lets the recipient's flood ACK teach us a fresh route.
bool UITask::retrySend(SydRetry& r) {
  SydMsg* m = msgByTag(r.tag);
  ContactInfo* ci = the_mesh.lookupContactByPubKey(r.pub, 6);
  if (!m || !ci || r.attempt >= 4) return false;
  bool last = r.attempt + 1 == r.total;
  if (r.route == SYD_ROUTE_AUTO && last && r.total > RETRY_FLOOD_TRIES && ci->out_path_len != OUT_PATH_UNKNOWN)
    the_mesh.uiResetPath(ci->id.pub_key);
  ContactInfo to = *ci;   // a one-message route goes in a copy; the stored path stays
  if (r.route == SYD_ROUTE_DIRECT) to.out_path_len = 0;
  else if (r.route == SYD_ROUTE_FLOOD) to.out_path_len = OUT_PATH_UNKNOWN;
  uint32_t ack = 0, timeout = 0;
  int rc = the_mesh.sendMessage(to, r.send_ts, r.attempt, m->text, ack, timeout);
  if (rc == MSG_SEND_FAILED) return false;
  r.acks[r.attempt] = ack;
  r.attempt++;
  m->ack = ack;
  m->attempts = r.attempt;
  heardAdd(r.tag, HE_SENT, rc == MSG_SEND_SENT_FLOOD ? OUT_PATH_UNKNOWN : to.out_path_len);
  r.deadline = millis() + timeout + 1500;
  _dirty = true;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: DM tag %lu attempt %d/%d %s, timeout %lu ms\n", (unsigned long)r.tag, r.attempt, r.total,
                rc == MSG_SEND_SENT_FLOOD ? "flood" : "direct", (unsigned long)timeout);
#endif
  return true;
}

void UITask::retryTick(unsigned long now) {
  for (auto& r : _retry) {
    if (!r.tag || (long)(now - r.deadline) < 0) continue;
    if (r.done) { r.tag = 0; continue; }                // linger over, no late ACK
    SydMsg* m = msgByTag(r.tag);
    if (!m || m->status == 2) { r.tag = 0; continue; }
    if (r.attempt < r.total && retrySend(r)) continue;
    m->status = 4;                                      // reached the mesh (probably) but no ACK came back
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: DM tag %lu not confirmed after %d attempts\n", (unsigned long)r.tag, r.attempt);
#endif
    r.done = true;
    r.deadline = now + RETRY_LINGER_MS;
    _dirty = true; historyChanged();
  }
}

// ---- MQTT: how far a ping / trace got ----
// Each repeater on a trace's path adds the SNR it heard and passes it on, so an observer's copy with k SNRs
// shows the first k hops received it. Kept: the furthest copy. Shown while waiting and after "No reply"
// (an observer only hears the legs near it, so a missing hop may just be out of every observer's range).
void UITask::onTraceObserved(uint32_t tag, uint8_t flags, const uint8_t* hashes, uint8_t hashes_len,
                             const int8_t* snrs, uint8_t reached, const char* origin) {
  if (!_obs_tag || tag != _obs_tag) return;
  uint8_t hsz = 1 << (flags & 3);
  if (hashes_len > sizeof(_obs_hashes) || (size_t)reached * hsz > hashes_len) return;   // malformed (feed data)
  if (_obs_reached != 0xFF && reached <= _obs_reached) return;
  _obs_reached = reached; _obs_flags = flags;
  _obs_hlen = hashes_len > sizeof(_obs_hashes) ? sizeof(_obs_hashes) : hashes_len;
  memcpy(_obs_hashes, hashes, _obs_hlen);
  obsRefresh();
}

int UITask::obsSuffix(char* buf, size_t n) const {
  buf[0] = 0;
  if (!_obs_tag || _obs_reached == 0xFF) return 0;
  uint8_t hsz = 1 << (_obs_flags & 3), total = _obs_hlen / hsz;
  if (_obs_reached > total) return 0;   // (onTraceObserved drops these)
  if (_obs_reached == 0) return snprintf(buf, n, " \xC2\xB7 MQTT: seen leaving, no hop yet");
  int len = snprintf(buf, n, " \xC2\xB7 MQTT: reached");
  int k = _obs_reached, from = k > 3 ? k - 3 : 0;   // the last three hops reached
  if (from) len += snprintf(buf + len, n - len, " \xE2\x80\xA6");
  for (int i = from; i < k && len < (int)n - 16; i++) {
    char nm[12];
    ContactInfo* r = the_mesh.lookupContactByPubKey(&_obs_hashes[i * hsz], hsz);
    if (r && r->name[0]) snprintf(nm, sizeof(nm), "%.10s", r->name); else snprintf(nm, sizeof(nm), "%02X", _obs_hashes[i * hsz]);
    len += snprintf(buf + len, n - len, "%s %s", i > from ? " >" : "", nm);
  }
  if (len < (int)n - 16) len += snprintf(buf + len, n - len, " (%d of %d hops)", k, total);
  return len;
}

void UITask::obsRefresh() {
  char suf[80]; obsSuffix(suf, sizeof(suf));
  if (_obs_ping) {
    if (_ping_tag == _obs_tag) snprintf(_ping_result, sizeof(_ping_result), "Pinging\xE2\x80\xA6%s", suf);
    else if (_obs_failed) snprintf(_ping_result, sizeof(_ping_result), "No reply%s", suf);
    else return;
    if (_screen == SydScreen::ContactDetail) _dirty = true;
  } else {
    if (_trace_tag == _obs_tag) snprintf(_trace_result, sizeof(_trace_result), "Tracing\xE2\x80\xA6%s", suf);
    else if (_obs_failed) snprintf(_trace_result, sizeof(_trace_result), "No reply%s", suf[0] ? suf : traceNoReply());
    else return;
    if (_screen == SydScreen::PathEdit) _dirty = true;
  }
}

void UITask::onTraceRecv(mesh::Packet* pkt, uint32_t tag, uint32_t auth_code, uint8_t flags,
                         const uint8_t* path_snrs, const uint8_t* path_hashes, uint8_t path_len) {
  if (_trace_tag && tag == _trace_tag) {   // built trace: round trip + SNR heard at each hop, then ours
    _trace_tag = 0;
    uint8_t hops = path_len >> (flags & 0x03), hsz = 1 << (flags & 0x03);
    unsigned long rtt = millis() - _trace_sent;
    int len = snprintf(_trace_result, sizeof(_trace_result), "%lu.%lu s \xC2\xB7 SNR", rtt / 1000, (rtt % 1000) / 100);
    for (int i = 0; i < hops && len < (int)sizeof(_trace_result) - 24; i++) {
      char nm[12];
      ContactInfo* r = the_mesh.lookupContactByPubKey(&path_hashes[i * hsz], hsz);
      if (r && r->name[0]) snprintf(nm, sizeof(nm), "%.8s", r->name); else snprintf(nm, sizeof(nm), "%02X", path_hashes[i * hsz]);
      len += snprintf(_trace_result + len, sizeof(_trace_result) - len, "%s %s %d", i ? "," : "", nm, (int8_t)path_snrs[i] / 4);
    }
    if (len < (int)sizeof(_trace_result) - 12)
      snprintf(_trace_result + len, sizeof(_trace_result) - len, ", you %d dB", (int)pkt->getSNR());
    _dirty = true;
    return;
  }
  if (!_ping_tag || tag != _ping_tag) return;
  _ping_tag = 0;
  uint8_t hops = path_len >> (flags & 0x03);
  unsigned long rtt = millis() - _ping_sent;
  int len = snprintf(_ping_result, sizeof(_ping_result), "%lu.%lu s", rtt / 1000, (rtt % 1000) / 100);
  // SNR at each hop (dB), plus ours for the final leg
  for (int i = 0; i < hops && len < (int)sizeof(_ping_result) - 8; i++)
    len += snprintf(_ping_result + len, sizeof(_ping_result) - len, "%s%d", i ? " / " : " \xC2\xB7 SNR ", (int8_t)path_snrs[i] / 4);
  if (len < (int)sizeof(_ping_result) - 8)
    len += snprintf(_ping_result + len, sizeof(_ping_result) - len, "%s%d dB", hops ? " / " : " \xC2\xB7 SNR ", (int)pkt->getSNR());
#ifndef MESHSYD_HOST
  // The reply's frequency error goes to its sender's stats (shown on "Last heard"), not into the ping line.
  if (_ping_from_ok) feiAdd(_ping_from, radio_driver.getLastFreqError());   // of the node that sent the last leg
#endif
  _dirty = true;
}
