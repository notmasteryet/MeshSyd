// MeshSyd core: the mesh listener (messages, adverts, ACKs, paths, echoes from the node) and the name cache.
#include "meshsyd_ui.h"
#include <SPIFFS.h>
#include <helpers/AdvertDataHelpers.h>
#include <helpers/TxtDataHelpers.h>
#include "core.h"

// ---- mesh listener ----
// The newest message (just received): how it got here, for its Details.
void UITask::noteArrival(const mesh::Packet* pkt) {
  if (!pkt || !_msg_count) return;
  SydMsg& m = _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS];
  m.route = pkt->isRouteDirect() ? 2 : 1;
  m.hops = pkt->isRouteDirect() ? 0 : pkt->getPathHashCount() + 1;
  float s = pkt->getSNR() * 4;
  m.snr4 = (int8_t)(s > 127 ? 127 : s < -128 ? -128 : s);
  m.tag = 0;
#ifndef MESHSYD_HOST
  if (!pkt->isRouteDirect()) relayAdd(m, pkt->path_len, pkt->path, 1);   // (host: from the raw rx log, onRxId)
  float fe = radio_driver.getLastFreqError();   // of whoever transmitted it last (sender or last repeater)
  if (!isnan(fe)) { m.ack = (uint32_t)(int32_t)lroundf(fe); m.tag = 1; historyChanged(); }
#endif
}

void UITask::heardAdd(uint32_t tag, uint8_t kind, uint8_t path_len, const uint8_t* hop, int8_t snr4, int8_t rssi) {
  if (!tag) return;
  SydHeard& h = _heard[_heard_head];
  _heard_head = (_heard_head + 1) % SYD_MAX_HEARD;
  memset(&h, 0, sizeof(h));
  h.tag = tag; h.ms = millis(); h.kind = kind; h.path_len = path_len; h.snr4 = snr4; h.rssi = rssi;
  h.fei = SYD_FEI_NONE;
#ifndef MESHSYD_HOST
  float fe = radio_driver.getLastFreqError();
  if (kind == HE_ECHO && !isnan(fe)) h.fei = (int16_t)(fe > 32000 ? 32000 : fe < -32000 ? -32000 : lroundf(fe));
#endif
  if (hop) memcpy(h.hop, hop, 2);
}

// A repeater re-sent one of our packets: note who (the last hop of its path), how far, how loud.
void UITask::onEchoPacket(uint32_t ui_tag, const mesh::Packet* pkt) {
  uint8_t n = pkt->getPathHashCount(), hsz = pkt->getPathHashSize();
  uint8_t hop[2] = { 0, 0 };
  if (n) memcpy(hop, &pkt->path[(n - 1) * hsz], hsz >= 2 ? 2 : 1);
#ifdef MESHSYD_HOST
  float s = pkt->getSNR() * 4, r = pkt->rssi;   // from the node's rx log
#else
  float s = pkt->getSNR() * 4, r = radio_driver.getLastRSSI();
#endif
  heardAdd(ui_tag, HE_ECHO, pkt->path_len, hop, (int8_t)(s > 127 ? 127 : s < -128 ? -128 : s),
           (int8_t)(r < -128 ? -128 : r > 0 ? 0 : r));
  if (SydMsg* m = msgByTag(ui_tag)) relayAdd(*m, pkt->path_len, pkt->path, 1);   // every repeater on its path relayed it
}

#ifndef MESHSYD_HOST
// Who put this packet on the air: the last repeater of a flood, else the originator of a
// zero-hop packet (advert key, or the 1-byte source hash when exactly one contact matches).
bool unique_contact_by_hash(const uint8_t* h, uint8_t hsz, uint8_t out[6]) {
  int found = 0;
  ContactInfo c;
  for (int i = 0, n = the_mesh.getNumContacts(); i < n && found < 2; i++)
    if (the_mesh.getContactByIdx(i, c) && memcmp(c.id.pub_key, h, hsz) == 0) { if (!found) memcpy(out, c.id.pub_key, 6); found++; }
  return found == 1;
}
#endif

void UITask::onRxPacket(const mesh::Packet* pkt) {
#ifndef MESHSYD_HOST
  uint8_t pt = pkt->getPayloadType();
  if ((pt == PAYLOAD_TYPE_GRP_TXT || pt == PAYLOAD_TYPE_TXT_MSG) && pkt->isRouteFlood() && pkt->getPathHashCount()) {
    uint8_t h[MAX_HASH_SIZE]; pkt->calculatePacketHash(h);
    for (const MsgId& x : _ids)
      if (x.key && memcmp(x.h, h, 8) == 0) {
        for (int j = 0; j < _msg_count; j++) {
          const SydMsg& m = _msgs[(_msg_head + SYD_MAX_MSGS - 1 - j) % SYD_MAX_MSGS];
          if (msgKey(m) == x.key) { relayAdd(m, pkt->path_len, pkt->path, 1); break; }
        }
        break;
      }
  }
  if (pt == PAYLOAD_TYPE_ADVERT || pt == PAYLOAD_TYPE_TRACE) {
    float s4 = pkt->getSNR() * 4;
    onOverheard(pt, pkt->path_len, pkt->path, pkt->payload, pkt->payload_len, (int8_t)(s4 > 127 ? 127 : s4 < -128 ? -128 : s4));
  }
  float fe = radio_driver.getLastFreqError();
  if (isnan(fe)) return;
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: rx type %u %s hops %u snr %.1f fei %.0f Hz\n", pkt->getPayloadType(),
                pkt->isRouteFlood() ? "flood" : "direct", pkt->getPathHashCount(), pkt->getSNR(), fe);
#endif
  uint8_t who[6];
  uint8_t n = pkt->getPathHashCount(), hsz = pkt->getPathHashSize(), t = pkt->getPayloadType();
  bool ok = false;
  if (pkt->isRouteFlood() && n) ok = unique_contact_by_hash(&pkt->path[(n - 1) * hsz], hsz, who);
  else if (pkt->isRouteFlood() || n == 0) {   // zero hops: from the originator
    if (t == PAYLOAD_TYPE_ADVERT && pkt->payload_len >= 6) { memcpy(who, pkt->payload, 6); ok = the_mesh.lookupContactByPubKey(who, 6) != nullptr; }
    else if (t == PAYLOAD_TYPE_ANON_REQ && pkt->payload_len >= 7) { memcpy(who, pkt->payload + 1, 6); ok = the_mesh.lookupContactByPubKey(who, 6) != nullptr; }
    else if ((t == PAYLOAD_TYPE_REQ || t == PAYLOAD_TYPE_RESPONSE || t == PAYLOAD_TYPE_TXT_MSG || t == PAYLOAD_TYPE_PATH) &&
             pkt->payload_len >= 2) {
      // a direct packet at its last hop came from the node itself only if we reach it directly
      ok = unique_contact_by_hash(&pkt->payload[1], 1, who);
      if (ok && pkt->isRouteDirect()) { ContactInfo* c = the_mesh.lookupContactByPubKey(who, 6); ok = c && c->out_path_len == 0; }
    }
  }
  if (!ok) return;
  feiAdd(who, fe);
#endif
}

void UITask::feiAdd(const uint8_t who[6], float fe) {
#ifndef MESHSYD_HOST
  if (isnan(fe)) return;
  if (!_fei) { _fei = (SydFei*)calloc(SYD_FEI_SLOTS, sizeof(SydFei)); if (!_fei) return; }
  SydFei* s = nullptr; SydFei* old = &_fei[0];
  for (int i = 0; i < SYD_FEI_SLOTS; i++) {
    if (_fei[i].n && memcmp(_fei[i].pub, who, 6) == 0) { s = &_fei[i]; break; }
    if (!_fei[i].n) { if (old->n) old = &_fei[i]; } else if (old->n && _fei[i].at < old->at) old = &_fei[i];
  }
  if (!s) { s = old; memset(s, 0, sizeof(*s)); memcpy(s->pub, who, 6); }
  int32_t hz = (int32_t)lroundf(fe);
  if (s->n >= 200) { s->sum -= s->sum / s->n; s->n--; }   // keep a long-ish running mean
  s->sum += hz; s->n++; s->last = hz; s->at = millis();
#endif
}

static void fmt_fei(int32_t v, char* b, size_t m) {
  if (v > -1000 && v < 1000) snprintf(b, m, "%+ld Hz", (long)v); else snprintf(b, m, "%+.1f kHz", v / 1000.0f);
}

bool UITask::freqError(const uint8_t* pub, char* buf, size_t n, bool compact) const {
  if (!_fei) return false;
  for (int i = 0; i < SYD_FEI_SLOTS; i++) {
    const SydFei& s = _fei[i];
    if (!s.n || memcmp(s.pub, pub, 6) != 0) continue;
    char l[16], a[16];
    fmt_fei(s.last, l, sizeof(l));
    fmt_fei((int32_t)lroundf(s.sum / (float)s.n), a, sizeof(a));
    if (s.n == 1) snprintf(buf, n, "%s", l);
    else if (compact) snprintf(buf, n, "avg %s", a);
    else snprintf(buf, n, "%s (avg %s)", l, a);
    return true;
  }
  return false;
}

void UITask::showMsgInfo(int slot) {
  const SydMsg* m = msgAt(slot);
  if (!m) return;
  _info_slot = slot; _info_ts = m->ts;
  show(SydScreen::MsgInfo);
}

void hop_name(const uint8_t* h, uint8_t hsz, char* buf, size_t n) {
  ContactInfo* r = the_mesh.lookupContactByPubKey(h, hsz);
  if (r && r->name[0]) snprintf(buf, n, "%s", r->name);
  else if (hsz == 1) snprintf(buf, n, "%02X", h[0]);
  else snprintf(buf, n, "%02X%02X", h[0], h[1]);
}

int UITask::msgInfo(char (*lines)[96], uint8_t* kinds, int max) const {
  const SydMsg* m = msgAt(_info_slot);
  if (!m || m->ts != _info_ts || max < 3) return 0;
  const SydConv& c = _convs[m->conv];
  int n = 0;
  char hm[12]; fmt_hm(m->ts, hm, sizeof(hm));
  if (!m->out) {
    kinds[n] = 0;
    if (m->route == 1 && m->hops) snprintf(lines[n++], 96, "Received %s \xC2\xB7 by flood, %u hop%s", hm, m->hops - 1, m->hops == 2 ? "" : "s");
    else if (m->route == 1) snprintf(lines[n++], 96, "Received %s \xC2\xB7 by flood", hm);
    else if (m->route == 2) snprintf(lines[n++], 96, "Received %s \xC2\xB7 by a direct route", hm);
    else if (m->route == 3) snprintf(lines[n++], 96, "Received %s via MQTT \xC2\xB7 our radio missed it", hm);
    else snprintf(lines[n++], 96, "Received %s", hm);
    if (m->snr4) { kinds[n] = 0; snprintf(lines[n++], 96, "SNR %.1f dB", m->snr4 / 4.0f); }
    n = idLines(m, lines, kinds, n, max);
    n = relayLines(m, lines, kinds, n, max);
    if (m->tag == 1 && n < max) {
      char f[16]; fmt_fei((int32_t)m->ack, f, sizeof(f));
      kinds[n] = 0;
      snprintf(lines[n++], 96, "Freq error %s \xC2\xB7 %s", f, m->route == 1 && m->hops > 1 ? "of the last repeater" : m->route == 1 ? "of the sender" : "of the last hop");
    }
#ifdef MESHSYD_FEED
    n = seenLines(m, lines, kinds, n, max);
#endif
    return n;
  }
  static const char* RT[] = { "", "auto route", "direct (zero hop)", "flood" };
  kinds[n] = 0;
  if (c.is_channel) snprintf(lines[n++], 96, "Sent %s to %s", hm, c.name);
  else snprintf(lines[n++], 96, "Sent %s \xC2\xB7 %s", hm, m->route <= 3 ? RT[m->route] : "");
  kinds[n] = 0;
  if (m->status == 3) snprintf(lines[n++], 96, "Failed to send");
  else if (c.is_channel) snprintf(lines[n++], 96, "Heard %u repeat%s", m->echoes, m->echoes == 1 ? "" : "s");
  else if (m->status == 2 && m->hops == 1) snprintf(lines[n++], 96, "Delivered \xE2\x9C\x93 \xC2\xB7 direct");
  else if (m->status == 2 && m->hops) snprintf(lines[n++], 96, "Delivered \xE2\x9C\x93 \xC2\xB7 %u hop%s", m->hops - 1, m->hops == 2 ? "" : "s");
#ifdef MESHSYD_FEED
  else if (m->status == 2 && seenCount(*m, 1)) snprintf(lines[n++], 96, "Delivered \xE2\x9C\x93 \xC2\xB7 an observer heard its ACK (our radio didn't)");
#endif
  else if (m->status == 2) snprintf(lines[n++], 96, "Delivered \xE2\x9C\x93");
  else if (m->status == 4) snprintf(lines[n++], 96, "Not confirmed after %u attempt%s", m->attempts, m->attempts == 1 ? "" : "s");
  else snprintf(lines[n++], 96, "Sending\xE2\x80\xA6");
  n = idLines(m, lines, kinds, n, max);
  n = relayLines(m, lines, kinds, n, max);
  // the history, oldest first
  uint32_t t0 = 0; bool any = false;
  for (int i = 0; i < SYD_MAX_HEARD && n < max; i++) {
    const SydHeard& h = _heard[(_heard_head + i) % SYD_MAX_HEARD];
    if (!m->tag || h.tag != m->tag) continue;
    if (!any) { t0 = h.ms; any = true; }
    char at[16]; unsigned long d = h.ms - t0; snprintf(at, sizeof(at), "+%lu.%lu s", d / 1000, d % 1000 / 100);
    if (h.kind == HE_SENT) {
      kinds[n] = 1;
      if (c.is_channel) snprintf(lines[n++], 96, "%s  Sent (flood)", at);
      else if (h.path_len == OUT_PATH_UNKNOWN) snprintf(lines[n++], 96, "%s  Attempt \xC2\xB7 flood", at);
      else if ((h.path_len & 63) == 0) snprintf(lines[n++], 96, "%s  Attempt \xC2\xB7 zero hop", at);
      else snprintf(lines[n++], 96, "%s  Attempt \xC2\xB7 path, %u hop%s", at, h.path_len & 63, (h.path_len & 63) == 1 ? "" : "s");
    } else if (h.kind == HE_ECHO) {
      kinds[n] = 2;
      uint8_t hops = h.path_len & 63, hsz = (h.path_len >> 6) + 1;
      char who[32] = "a repeater";
      if (hops) hop_name(h.hop, hsz > 2 ? 2 : hsz, who, sizeof(who));
      char f[24] = "";
      if (h.fei != SYD_FEI_NONE) { strcpy(f, " \xC2\xB7 "); fmt_fei(h.fei, f + strlen(f), sizeof(f) - strlen(f)); }
      snprintf(lines[n++], 96, "%s  Repeated by %s \xC2\xB7 %u hop%s \xC2\xB7 SNR %.1f \xC2\xB7 %d dBm%s",
               at, who, hops, hops == 1 ? "" : "s", h.snr4 / 4.0f, h.rssi, f);
    } else {
      kinds[n] = 3;
      if (h.path_len == OUT_PATH_UNKNOWN) snprintf(lines[n++], 96, "%s  ACK received", at);
      else snprintf(lines[n++], 96, "%s  ACK \xC2\xB7 %u hop%s", at, h.path_len, h.path_len == 1 ? "" : "s");
    }
  }
#ifdef MESHSYD_FEED
  n = seenLines(m, lines, kinds, n, max);   // observers that reported it / its ACK (MQTT)
#endif
  if (!any && n < max) { kinds[n] = 0; snprintf(lines[n++], 96, "Repeats and attempts are kept until the device restarts."); }
  return n;
}
void UITask::onDiscoveredContact(ContactInfo& contact, bool is_new, uint8_t path_len, const uint8_t* path) {
  nameHeard(contact.id.pub_key, contact.name);
  // Clock not set yet (no phone since reboot): adopt the advert timestamp of a node whose clock looks sane.
  uint32_t ts = contact.last_advert_timestamp;
  if (!clock_valid() && ts > CLOCK_SEED + 7 * 86400UL && ts < 2208988800UL /* 2040 */) {
    rtc_clock.setCurrentTime(ts);
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: clock set from %s advert: %lu\n", contact.name, (unsigned long)ts);
#endif
    toast("Clock set from the mesh");
  }
  // Boot time may be stale (RTC chip or ESP32 backup). Until the phone, the user or the mesh confirms it,
  // collect advert-clock offsets heard since boot; once two agree, adopt their time, even backward.
  static int32_t offs[8]; static int noffs = 0;
  if (!the_mesh.clock_trusted && ts > CLOCK_SEED + 7 * 86400UL && ts < 2208988800UL) {
    offs[noffs % 8] = (int32_t)(ts - now_epoch());
    Serial.printf("MeshSyd: advert clock offset %ld s (%s)\n", (long)offs[noffs % 8], contact.name);
    noffs++;
    int n = noffs < 8 ? noffs : 8;
    if (n >= 3) {
      int32_t srt[8]; memcpy(srt, offs, sizeof(srt));
      for (int i = 1; i < n; i++) { int32_t v = srt[i]; int j = i - 1; while (j >= 0 && srt[j] > v) { srt[j + 1] = srt[j]; j--; } srt[j + 1] = v; }
      int32_t med = srt[n / 2];
      int agree = 0;
      for (int i = 0; i < n; i++) if (abs(srt[i] - med) <= 120) agree++;
      if (agree >= 3) {
        if (abs(med) > 60) {
          rtc_clock.setCurrentTime(now_epoch() + med);
          Serial.printf("MeshSyd: clock corrected by %ld s from mesh (%d nodes)\n", (long)med, agree);
          toast("Clock corrected from the mesh");
        }
        the_mesh.clock_trusted = true;
      }
    }
  }
  if (is_new && contact.name[0]) {
    char t[64];
    const char* kind = contact.type == ADV_TYPE_REPEATER ? "repeater" : contact.type == ADV_TYPE_ROOM ? "room" :
                       contact.type == ADV_TYPE_SENSOR ? "sensor" : "contact";
    snprintf(t, sizeof(t), "New %s: %s", kind, contact.name);
    logEvent(EV_CONTACT, t);
  }
  _dirty = true;
}


void UITask::onMessageRecv(mesh::Packet* pkt, const ContactInfo& from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) {
  if (txt_type == TXT_TYPE_CLI_DATA) {
    if (memcmp(from.id.pub_key, _admin_pub, 6) != 0) return;
    if (_sen_pending) { sensorReply(text); return; }   // the Sensor screen's command
    _cli_pending = false; consoleAppend("", text);
    return;
  }
  if (txt_type == TXT_TYPE_PLAIN) dmReceived(pkt, from, sender_timestamp, text, nullptr);   // (room posts: onRoomPost)
}

void UITask::onRoomPost(mesh::Packet* pkt, const ContactInfo& room, const uint8_t* author, uint32_t sender_timestamp, const char* text) {
  dmReceived(pkt, room, sender_timestamp, text, author);
}

// A message to us: a DM, or a room's post (author = the writer's key prefix)
void UITask::dmReceived(mesh::Packet* pkt, const ContactInfo& from, uint32_t sender_timestamp, const char* text, const uint8_t* author) {
  if (isIgnored(from.id.pub_key)) return;   // ACKed by the core already; just not shown
  // A sender's retry (its ACK from us got lost) arrives as a new packet with the same timestamp and text.
  // The core still ACKs it; we just don't show it twice.
  {
    struct Seen { uint8_t pub[4]; uint32_t ts; uint32_t h; };
    static Seen seen[12]; static uint8_t seen_next = 0;
    uint32_t h = 2166136261u;
    for (const char* c = text; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (auto& e : seen)
      if (e.ts == sender_timestamp && e.h == h && memcmp(e.pub, from.id.pub_key, 4) == 0) {
#ifdef MESH_DEBUG
        Serial.printf("MeshSyd: duplicate DM from %s (sender retry) ignored\n", from.name);
#endif
        return;
      }
    Seen& n = seen[seen_next]; seen_next = (seen_next + 1) % 12;
    memcpy(n.pub, from.id.pub_key, 4); n.ts = sender_timestamp; n.h = h;
  }
  int k = findOrAddContactConv(from);
  if (author) {   // a room post: who wrote it, and when
    const uint8_t* a = author;
    char who[24];   // an unknown author stays a key, named when the chat is drawn once we hear their advert
    const char* nm = nameForKey(a, 4);
    if (nm) snprintf(who, sizeof(who), "%s", nm);
    else snprintf(who, sizeof(who), "%02X%02X%02X%02X", a[0], a[1], a[2], a[3]);
    // posts we missed come in a row at login: their own time (the room's clock), not when they arrived
    addMsg(k, false, who, text, sender_timestamp > CLOCK_SEED ? sender_timestamp : now_epoch(), 0, 0);
  } else
  addMsg(k, false, from.name, text, clock_valid() ? now_epoch() : sender_timestamp, 0, 0);
  noteArrival(pkt);
#ifndef MESHSYD_HOST
  if (pkt) { uint8_t h[MAX_HASH_SIZE]; pkt->calculatePacketHash(h); noteMsgId(_msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS], h); }
#else
  if (!author) rxIdFlush(k);   // our radio's log had its ID already
#endif
#ifdef MESHSYD_FEED
  if (!author) feedDmFlush(k);   // observers' copies that came before ours
#endif
  if (convMuted(k)) return;
#ifdef MESHSYD_HOST
  meshsyd_notify(from.name, text);
#endif
  wake();
}

int UITask::channelConv(const ChannelDetails& cd) {
  // Which of our channels: by its key, among the slots in use. Not by the 1-byte hash (two channels can share
  // it, and every empty slot has one too), and never a guess: a message filed under the wrong slot shows up in
  // whatever channel is added there later.
  int idx = -1;
  for (int i = 0; cd.name[0] && i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails x;
    if (the_mesh.getChannel(i, x) && x.name[0] && memcmp(x.channel.secret, cd.channel.secret, sizeof(x.channel.secret)) == 0) { idx = i; break; }
  }
  if (idx < 0) { Serial.printf("MeshSyd: channel message on an unknown channel '%s' dropped\n", cd.name); return -1; }
  return findOrAddChannelConv(idx, cd.name);
}

// channel text arrives as "Sender: message"
static const char* split_sender(const char* text, char sender[24]) {
  const char* sep = strstr(text, ": ");
  sender[0] = 0;
  if (!sep || sep - text >= 24) return text;
  memcpy(sender, text, sep - text); sender[sep - text] = 0;
  return sep + 2;
}

#if defined(MESHSYD_FEED) && !defined(MESHSYD_HOST)
void UITask::onFeedChannel(ChannelDetails& cd, const char* text, const FeedPkt* pkt) {
  int k = channelConv(cd);
  if (k < 0) return;
  char sender[24];
  const char* body = split_sender(text, sender);
  if (!ignoredSender(sender)) feedChannelMsg(k, sender, body, pkt);
}
#endif

void UITask::onChannelMessageRecv(mesh::Packet* pkt, ChannelDetails& cd, const char* text) {
  int k = channelConv(cd);
  if (k < 0) return;
  char sender[24];
  const char* body = split_sender(text, sender);
  if (ignoredSender(sender)) return;
#ifdef MESHSYD_HOST
  if (pkt && pkt->remote) { feedChannelMsg(k, sender, body, pkt); return; }
#endif
#ifdef MESHSYD_FEED
#ifdef MESHSYD_HOST
  const uint32_t sent_ts = pkt ? pkt->sent_ts : 0;
#else
  const uint32_t sent_ts = the_mesh.uiRxTimestamp();
#endif
  if (feedPromote(k, sender, body, pkt, sent_ts)) {   // the feed brought it first; now our radio has it too
    if (!convMuted(k)) {   // a radio message like any other: notify (the feed copy was quiet)
#ifdef MESHSYD_HOST
      char line[SYD_MSG_LEN + 32]; snprintf(line, sizeof(line), "%s%s%s", sender, sender[0] ? ": " : "", body);
      meshsyd_notify(cd.name, line);
#else
      msgNotify(false);
      msgSpeak(_convs[k], sender, body);
#endif
      wake();
    }
    return;
  }
#endif
  addMsg(k, false, sender, body, now_epoch(), 0, 0);
#if defined(MESHSYD_FEED) && !defined(MESHSYD_HOST)
  _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].sts = sent_ts;
#endif
#ifndef MESHSYD_HOST
  if (pkt) { uint8_t h[MAX_HASH_SIZE]; pkt->calculatePacketHash(h); noteMsgId(_msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS], h); }
#else
  if (pkt) { _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].sts = pkt->sent_ts; rxIdFlush(k); }
#endif
  if (convMuted(k)) {   // stored, nothing else
#ifdef MESHSYD_HOST
    if (pkt) _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].sts = pkt->sent_ts;
#endif
    noteArrival(pkt);
    return;
  }
#ifdef MESHSYD_HOST
  if (pkt) _msgs[(_msg_head + SYD_MAX_MSGS - 1) % SYD_MAX_MSGS].sts = pkt->sent_ts;
  {
    char title[64]; snprintf(title, sizeof(title), "%s", cd.name);
    char line[SYD_MSG_LEN + 32]; snprintf(line, sizeof(line), "%s%s%s", sender, sender[0] ? ": " : "", body);
    meshsyd_notify(title, line);
  }
#endif
  noteArrival(pkt);
  wake();
}

// ---- names heard in adverts ----
static const char* names_path() {
#ifdef MESHSYD_HOST
  return getenv("MESHSYD_NAMES");
#else
  return nullptr;
#endif
}

void UITask::loadNames() {
  if (!_names) _names = (NameEntry*)calloc(SYD_MAX_NAMES, sizeof(NameEntry));
  if (!_names) return;
  _names_n = 0;
  if (const char* p = names_path()) {
#ifdef MESHSYD_HOST
    if (FILE* g = fopen(p, "rb")) { _names_n = fread(_names, sizeof(NameEntry), SYD_MAX_NAMES, g); fclose(g); }
#endif
  } else if (File f = SPIFFS.open("/meshsyd_names", "r")) {
    _names_n = f.read((uint8_t*)_names, sizeof(NameEntry) * SYD_MAX_NAMES) / sizeof(NameEntry);
    f.close();
  }
  for (int i = 0; i < _names_n; i++) _names[i].name[sizeof(_names[i].name) - 1] = 0;
}

void UITask::saveNames() {
  _names_dirty = false;
  if (!_names) return;
  if (const char* p = names_path()) {
#ifdef MESHSYD_HOST
    if (FILE* g = fopen(p, "wb")) { fwrite(_names, sizeof(NameEntry), _names_n, g); fclose(g); }
#endif
    return;
  }
  File f = SPIFFS.open("/meshsyd_names", "w");
  if (f) { f.write((const uint8_t*)_names, sizeof(NameEntry) * _names_n); f.close(); }
}

void UITask::nameHeard(const uint8_t* pub, const char* name) {
  if (!_names || !name || !name[0]) return;
  int i = 0;
  while (i < _names_n && memcmp(_names[i].pub, pub, 6) != 0) i++;
  if (i == 0 && _names_n && strncmp(_names[0].name, name, sizeof(_names[0].name) - 1) == 0) return;   // newest already
  if (i == _names_n) { if (_names_n < SYD_MAX_NAMES) _names_n++; i = _names_n - 1; }   // new: the oldest goes
  bool changed = i == _names_n - 1 || strncmp(_names[i].name, name, sizeof(_names[i].name) - 1) != 0;
  memmove(&_names[1], &_names[0], sizeof(NameEntry) * i);   // to the front
  memcpy(_names[0].pub, pub, 6);
  strncpy(_names[0].name, name, sizeof(_names[0].name) - 1);
  _names[0].name[sizeof(_names[0].name) - 1] = 0;
  // flash wear: write new names and renames soon, re-orderings only now and then (the host: a file, cheap; and
  // Android may end the app any time)
#ifdef MESHSYD_HOST
  const uint32_t soon = 2000, later = 60000;
#else
  const uint32_t soon = 20000, later = 600000;
#endif
  if (!_names_dirty) _names_save = millis() + (changed ? soon : later);
  else if (changed && (int32_t)(_names_save - millis()) > (int32_t)soon) _names_save = millis() + soon;
  _names_dirty = true;
}

const char* UITask::nameForKey(const uint8_t* prefix, int len) const {
  if (len > 6) len = 6;
  ContactInfo* ci = the_mesh.lookupContactByPubKey(prefix, len);
  if (ci && ci->name[0]) return ci->name;
  for (int i = 0; _names && i < _names_n; i++) if (memcmp(_names[i].pub, prefix, len) == 0) return _names[i].name;
  return nullptr;
}

void UITask::savePasswords() {
#ifdef MESHSYD_HOST
  if (const char* gp = getenv("MESHSYD_PW")) {
    if (FILE* g = fopen(gp, "wb")) { fwrite(_pws, 1, sizeof(_pws), g); fclose(g); }
    return;
  }
#endif
  File f = SPIFFS.open("/meshsyd_pw", "w");
  if (f) { f.write((const uint8_t*)_pws, sizeof(_pws)); f.close(); }
}

const char* UITask::savedPassword(const uint8_t* pub) const {
  for (auto& e : _pws) if (e.pw[0] && memcmp(e.pub, pub, 6) == 0) return e.pw;
  // an empty saved password (guest) is stored as a single 0x01 marker
  for (auto& e : _pws) if (e.pw[0] == 0 && e.pw[1] == 1 && memcmp(e.pub, pub, 6) == 0) return "";
  return nullptr;
}

void UITask::rememberPassword(const uint8_t* pub, const char* pw) {
  SavedPw* slot = nullptr;
  for (auto& e : _pws) if ((e.pw[0] || e.pw[1]) && memcmp(e.pub, pub, 6) == 0) slot = &e;
  if (!slot) for (auto& e : _pws) if (!e.pw[0] && !e.pw[1]) { slot = &e; break; }
  if (!slot) { memmove(&_pws[0], &_pws[1], sizeof(SavedPw) * (SYD_MAX_PWS - 1)); slot = &_pws[SYD_MAX_PWS - 1]; }   // drop the oldest
  memset(slot, 0, sizeof(*slot));
  memcpy(slot->pub, pub, 6);
  if (pw[0]) strncpy(slot->pw, pw, sizeof(slot->pw) - 1); else slot->pw[1] = 1;
  savePasswords();
}

void UITask::forgetPassword() {
  for (auto& e : _pws) if (memcmp(e.pub, _detail_pub, 6) == 0) memset(&e, 0, sizeof(e));
  savePasswords();
  if (memcmp(_admin_pub, _detail_pub, 6) == 0) { _admin_ok = false; _status_len = 0; }
  _admin_pw[0] = 0;
  toast("Password forgotten");
  show(SydScreen::ContactDetail);
}

void UITask::adminOpen(SydScreen target) {
  if (stillWaiting(_login_pending && memcmp(_admin_pub, _detail_pub, 6) == 0, "the login")) return;
  if (isAdminFor(_detail_pub)) {
    if (target == SydScreen::Status && !_status_len) requestStatus();
    if (target == SydScreen::Neighbors && !_nb_pending &&
        (memcmp(_nb_pub, _detail_pub, 6) != 0 || !_nb_n || millis() - _nb_at > 60000)) requestNeighbors();
    show(target);
    return;
  }
  _after_login = target;
  _login_msg[0] = 0;
  const char* pw = savedPassword(_detail_pub);
  if (pw) { submitLogin(pw); return; }   // saved: log in without asking
  _admin_pw[0] = 0;
  show(SydScreen::Login);
}

void UITask::submitLogin(const char* password) {
  if (noLink()) return;
  if (stillWaiting(_login_pending && memcmp(_admin_pub, _detail_pub, 6) == 0, "the login")) return;
  if (!clock_valid()) {
    // repeaters reject logins stamped earlier than the last one they accepted
    snprintf(_login_msg, sizeof(_login_msg), "Clock not set. Connect the phone app or wait for an advert.");
    strncpy(_admin_pw, password, sizeof(_admin_pw) - 1);
    show(SydScreen::Login);
    return;
  }
  strncpy(_admin_pw, password, sizeof(_admin_pw) - 1);
  uint32_t timeout = 0;
  int r = the_mesh.uiSendLogin(_detail_pub, password, timeout);
  if (r == MSG_SEND_FAILED) { toast("Login failed to send"); show(SydScreen::ContactDetail); return; }
  _login_pending = true;
  _login_deadline = millis() + (timeout ? timeout : 10000) + 3000;
  _admin_ok = false;
  memcpy(_admin_pub, _detail_pub, 32);   // MyMesh lookups compare the full 32-byte key
  _status_len = 0;
  show(SydScreen::ContactDetail);   // it says "Logging in…" until the reply or the timeout
}

void UITask::onLoginResult(const ContactInfo& contact, bool ok, uint8_t permissions) {
  if (!_login_pending || memcmp(contact.id.pub_key, _admin_pub, 6) != 0) return;
  _login_pending = false;
  _admin_ok = ok;
  if (!ok) {
    _after_login_advert = false;
    for (auto& e : _pws) if (memcmp(e.pub, _admin_pub, 6) == 0) memset(&e, 0, sizeof(e));
    savePasswords();
    _admin_pw[0] = 0;
    snprintf(_login_msg, sizeof(_login_msg), "Wrong password, try again.");
    show(SydScreen::Login);
    return;
  }
  rememberPassword(_admin_pub, _admin_pw);
  toast((permissions & 0x03) == 0x03 || (permissions & 0x01) ? "Logged in (admin)" : "Logged in");
  if (_after_login == SydScreen::Conversation) {   // a room: its chat
    ContactInfo* rc = the_mesh.lookupContactByPubKey(_admin_pub, 32);
    if (rc) _open_conv = findOrAddContactConv(*rc);
  }
  if (_after_login == SydScreen::Status) requestStatus();
  if (_after_login == SydScreen::Neighbors) requestNeighbors();
  if (_after_login == SydScreen::Sensor) sensorRefresh();
  show(_after_login);
  if (_after_login_advert) { _after_login_advert = false; sendCli("advert"); }
}

// Neighbours: who the repeater hears directly (REQ_TYPE_GET_NEIGHBOURS, v0), strongest first.
void UITask::requestNeighbors() {
#ifdef MESHSYD_HOST
  if (rptMode()) {   // its own neighbours, from its console
    memcpy(_detail_pub, the_mesh.selfPubKey(), 32);
    memcpy(_nb_pub, _detail_pub, 6);
    _nb_n = 0;
    std::vector<meshsyd::ConsoleNeighbor> v;
    if (the_mesh.console().neighbors(&v)) {
      for (auto& n : v) {
        if (_nb_n >= SYD_MAX_NEIGHBORS) break;
        SydNeighbor& nb = _nb[_nb_n++];
        memset(nb.pub, 0, sizeof(nb.pub));
        memcpy(nb.pub, n.prefix, 4);
        nb.ago = n.secs_ago; nb.snr4 = n.snr4;
      }
    } else toast("No answer");
    _nb_total = _nb_n;
    _nb_pending = false;
    _nb_at = millis();
    _dirty = true;
    return;
  }
#endif
  if (noLink()) return;
  if (stillWaiting(_nb_pending && memcmp(_nb_pub, _detail_pub, 6) == 0, "its neighbors")) return;
  uint8_t req[11] = { 0x06, 0, SYD_MAX_NEIGHBORS, 0, 0, 2 /* strongest first */, 6 /* key prefix bytes */ };
  uint32_t r = (uint32_t)millis() * 2654435761u ^ ++_tag_ctr;   // packet uniqueness
  memcpy(&req[7], &r, 4);
  uint32_t tag = 0, timeout = 0;
  if (the_mesh.uiSendRequest(_detail_pub, req, sizeof(req), tag, timeout) == MSG_SEND_FAILED) { toast("Request failed to send"); return; }
  if (memcmp(_nb_pub, _detail_pub, 6) != 0) { _nb_n = 0; _nb_total = 0; memcpy(_nb_pub, _detail_pub, 6); }
  _nb_tag = tag;
  _nb_pending = true;
  _nb_deadline = millis() + (timeout ? timeout : 10000) + 3000;
  _dirty = true;
}
