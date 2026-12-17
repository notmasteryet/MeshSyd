// MeshSyd core: how far a message got. The repeaters that relayed it come from every copy we know of: echoes
// of our own messages and later repeats our radio heard (their paths), and the paths in observers' copies
// (MQTT, host). The bubble gets one short status; Details the whole picture and a verdict.
// Host: the observers too: who publishes, what each one hears directly, and which repeater it is.
#include "meshsyd_ui.h"
#include <SPIFFS.h>
#include "core.h"
#include <cstdarg>
#ifdef MESHSYD_HOST
#include <fstream>
#include <algorithm>
#endif

#define NOT_HEARD_AFTER 30   // s: a channel message no repeater has echoed by then is "not heard"

static uint8_t clamp_hsz(uint8_t path_len) { uint8_t s = (path_len >> 6) + 1; return s > 3 ? 3 : s; }

void UITask::relayAdd(uint32_t key, uint32_t ts, uint8_t path_len, const uint8_t* path, uint8_t src) {
  uint8_t hops = path_len & 63, hsz = clamp_hsz(path_len);
  if (path_len == 0xFF) return;   // (no path: unknown)
  if (!_relays) {
    _relays = (CydRelays*)calloc(CYD_MAX_RELAYS, sizeof(CydRelays));
    if (!_relays) return;
  }
  CydRelays* r = nullptr;
  for (int i = 0; i < CYD_MAX_RELAYS; i++) if (_relays[i].key == key && _relays[i].ts == ts) { r = &_relays[i]; break; }
  if (!r) {
    r = &_relays[_relays_head];
    _relays_head = uint8_t((_relays_head + 1) % CYD_MAX_RELAYS);
    memset(r, 0, sizeof(*r));
    r->key = key; r->ts = ts; r->hsz = hsz;
  }
  if (hsz < r->hsz) r->hsz = hsz;   // (copies with different hash sizes: compare the common bytes)
  if (hops > r->far) r->far = hops;
  for (int i = 0; i < hops; i++) {
    const uint8_t* h = &path[i * ((path_len >> 6) + 1)];
    int k = 0;
    for (; k < r->n; k++) if (memcmp(r->h[k], h, r->hsz) == 0) break;
    if (k == r->n) {
      if (r->n >= CYD_RELAY_HOPS) continue;
      memcpy(r->h[k], h, hsz); r->n++;
    }
    r->src[k] |= src;
  }
  _relays_dirty = true;
#ifdef MESHSYD_HOST
  historyChanged();   // saved with the history (relaysSave)
#endif
  if (_screen == CydScreen::MsgInfo || _screen == CydScreen::Conversation) _dirty = true;
}

const CydRelays* UITask::relaysOf(const CydMsg& m) const {
  if (!_relays) return nullptr;
  uint32_t k = msgKey(m);
  for (int i = 0; i < CYD_MAX_RELAYS; i++) if (_relays[i].key == k && _relays[i].ts == m.ts) return &_relays[i];
  return nullptr;
}

void UITask::relayCounts(const CydMsg& m, int& total, int& radio, int& far) const {
  total = radio = far = 0;
  const CydRelays* r = relaysOf(m);
  if (!r) return;
  total = r->n; far = r->far;
  for (int i = 0; i < r->n; i++) if (r->src[i] & 1) radio++;
}

static void add(char* buf, size_t n, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
static void add(char* buf, size_t n, const char* fmt, ...) {
  size_t l = strlen(buf);
  if (l + 1 >= n) return;
  va_list ap; va_start(ap, fmt); vsnprintf(buf + l, n - l, fmt, ap); va_end(ap);
}

// The status after the time. Radio first (works everywhere); MQTT adds what observers saw.
void UITask::msgMeta(const CydMsg& m, char* st, size_t n, uint8_t& tone) const {
  tone = 0; st[0] = 0;
  const CydConv& c = _convs[m.conv];
  int R, Rr, far; relayCounts(m, R, Rr, far);
#ifdef MESHSYD_HOST
  int obs = c.is_channel ? m.attempts : seenCount(m, 0);
#else
  int obs = 0;
#endif
  if (m.out) {
    if (m.status == 3) { tone = 2; snprintf(st, n, "failed"); return; }
    if (c.is_channel) {
      uint32_t now = now_epoch();
      if (m.echoes) snprintf(st, n, "heard %u repeat%s", m.echoes, m.echoes == 1 ? "" : "s");
      else if (!obs && now > m.ts && now - m.ts >= NOT_HEARD_AFTER) { tone = 1; snprintf(st, n, "not heard"); }
      else snprintf(st, n, "sent");
      if (R > Rr) add(st, n, " \xC2\xB7 %d relays", R);   // observers saw it go further than we heard
    } else if (m.status == 2) {
      if (m.hops == 1) snprintf(st, n, "delivered \xE2\x9C\x93 \xC2\xB7 direct");
      else if (m.hops > 1 && m.hops <= 65) snprintf(st, n, "delivered \xE2\x9C\x93 \xC2\xB7 %u hop%s", m.hops - 1, m.hops == 2 ? "" : "s");
      else snprintf(st, n, "delivered \xE2\x9C\x93");
#ifdef MESHSYD_HOST
      if (m.hops == 0 && seenCount(m, 1)) snprintf(st, n, "delivered \xE2\x9C\x93 \xC2\xB7 ACK on MQTT");
#endif
    }
    else if (m.status == 0) snprintf(st, n, "sent");
    else if (m.status == 4) { tone = 1; snprintf(st, n, "not confirmed"); }
    else if (retryAttempt(m.tag) > 1) snprintf(st, n, "retry %d/%d\xE2\x80\xA6", retryAttempt(m.tag), retryTotal(m.tag));
    else if (m.echoes) snprintf(st, n, "heard %u repeat%s", m.echoes, m.echoes == 1 ? "" : "s");
    else snprintf(st, n, "sending\xE2\x80\xA6");
    if (obs && !(m.status == 2 && m.hops == 0 && !c.is_channel)) {
      if (obs == 1) add(st, n, " \xC2\xB7 seen on MQTT");
      else add(st, n, " \xC2\xB7 seen by %d on MQTT", obs);
    }
    return;
  }
  // received: how it came (our radio), then how far it went (observers)
  int ours = 0;   // relays on the copy we received
  if (m.route == 3) snprintf(st, n, "missed");
  else if (m.route == 1 && m.hops) {
    ours = m.hops - 1;
    if (!ours) snprintf(st, n, "no repeater");
    else snprintf(st, n, "%d hop%s", ours, ours == 1 ? "" : "s");
  } else if (m.route == 2) snprintf(st, n, "routed");
  if (R > ours && (R > 1 || m.route == 3)) add(st, n, "%s%d relays", st[0] ? " \xC2\xB7 " : "", R);
  if (obs > 1) add(st, n, "%sseen by %d on MQTT", st[0] ? " \xC2\xB7 " : "", obs);
  else if (obs == 1) add(st, n, "%s%s MQTT", st[0] ? " \xC2\xB7 " : "", m.route == 3 ? "via" : "seen on");
}

// Details: the relays and what they mean.
int UITask::relayLines(const CydMsg* m, char (*lines)[96], uint8_t* kinds, int n, int max) const {
  if (n >= max) return n;
  const CydConv& c = _convs[m->conv];
  const CydRelays* r = relaysOf(*m);
  int R, Rr, far; relayCounts(*m, R, Rr, far);
#ifdef MESHSYD_HOST
  int obs = c.is_channel ? m->attempts : seenCount(*m, 0);
#else
  int obs = 0;
#endif
  uint32_t now = now_epoch();
  bool settled = now > m->ts && now - m->ts >= NOT_HEARD_AFTER;
  if (m->out && !c.is_channel) {   // a DM: the ACK says it all; relays only as extra
    if (!R) return n;
  }
  // summary
  kinds[n] = 0;
  if (R) {
    snprintf(lines[n], 96, "Relayed by %d repeater%s", R, R == 1 ? "" : "s");
    if (Rr && Rr < R) add(lines[n], 96, " \xC2\xB7 your radio heard %d, observers %d more", Rr, R - Rr);
    else if (Rr) add(lines[n], 96, " \xC2\xB7 all heard by your radio");
    else add(lines[n], 96, " \xC2\xB7 seen by observers");
    if (far > 1) add(lines[n], 96, " \xC2\xB7 up to %d hops", far);
    n++;
  } else if (m->out && c.is_channel && m->status != 3) {
    snprintf(lines[n++], 96, settled ? "No repeater relayed it (that we know of)" : "Waiting for repeaters\xE2\x80\xA6");
  } else if (!m->out && m->route == 1 && m->hops == 1) {
    snprintf(lines[n++], 96, "Came straight from the sender (no repeater)");
  }
  // verdict: your rule of thumb, spelled out
  if (n < max) {
    const char* v = nullptr;
    if (m->out && c.is_channel && m->status != 3 && settled) {
      if (!R && !obs) v = "\xE2\x86\x92 Not heard by any repeater: Retry, or move";
      else if (R >= 2 || far >= 2) v = "\xE2\x86\x92 It spread through the mesh";
#ifdef MESHSYD_HOST
      else if (R == 1 && !obs && meshsyd_feed_on()) v = "\xE2\x86\x92 One repeater took it; no observer saw it: it may not have got far";
#endif
      else if (R == 1) v = "\xE2\x86\x92 One repeater took it; further is unknown without observers";
    } else if (!m->out && m->route == 3) {
      if (R >= 2) v = "\xE2\x86\x92 It spread: your radio missed it (reception on your side)";
      else v = "\xE2\x86\x92 It barely left the sender: not your reception";
    }
    if (v) { kinds[n] = 0; snprintf(lines[n++], 96, "%s", v); }
  }
  // the relays by name, ours first (heard = our radio heard it via them)
  if (r && r->n && n < max) {
    kinds[n] = 2;
    snprintf(lines[n], 96, "Relays: ");
    int shown = 0;
    for (int pass = 0; pass < 2; pass++)
      for (int i = 0; i < r->n; i++) {
        bool radio = r->src[i] & 1;
        if (radio != (pass == 0)) continue;
        char who[32]; hop_name(r->h[i], r->hsz > 2 ? 2 : r->hsz, who, sizeof(who));
        char item[48]; snprintf(item, sizeof(item), "%s%s%s", shown ? ", " : "", who, radio ? " (heard)" : "");
        if (strlen(lines[n]) + strlen(item) >= 92) {   // next line
          if (n + 1 >= max) break;
          n++; kinds[n] = 2; snprintf(lines[n], 96, "  %s", item + (shown ? 2 : 0));
        } else add(lines[n], 96, "%s", item);
        shown++;
      }
    n++;
  }
#ifdef MESHSYD_HOST
  // observers that are repeaters themselves: heard it, but did they pass it on?
  uint32_t k = msgKey(*m);
  for (int i = 0; i < 64 && n < max; i++) {
    const FeedSeen& s = _seen[(_seen_head + i) % 64];
    if (!s.ms || s.key != k || s.kind) continue;
    int oi = -1;
    for (int j = 0; j < (int)_obs.size(); j++) if (strcmp(_obs[j].name, s.origin) == 0) { oi = j; break; }
    uint8_t pub[6];
    if (oi < 0 || !observerIsRelay(oi, r, pub)) continue;
    char who[32]; hop_name(pub, 2, who, sizeof(who));
    kinds[n] = 0;
    snprintf(lines[n++], 96, "%s (observer) heard it but didn't relay it", who);
  }
#endif
  return n;
}

#ifdef MESHSYD_HOST
// ---- observers (host) ----
int UITask::obsIndex(const char* name, const uint8_t* key, bool add) {
  for (int i = 0; i < (int)_obs.size(); i++) {
    ObsSeen& o = _obs[i];
    if ((key && o.has_key && memcmp(o.key, key, 6) == 0) || (!(key && o.has_key) && strcmp(o.name, name) == 0)) {
      if (name[0] && strcmp(o.name, name) != 0) snprintf(o.name, sizeof(o.name), "%s", name);   // renamed
      if (key && !o.has_key) { memcpy(o.key, key, 6); o.has_key = true; }
      return i;
    }
  }
  if (!add || !name[0]) return -1;
  if (_obs.size() >= 64) {   // forget the quietest
    size_t q = 0;
    for (size_t i = 1; i < _obs.size(); i++) if (_obs[i].last_ms < _obs[q].last_ms) q = i;
    for (auto it = _obs_hear.begin(); it != _obs_hear.end();) {
      if (it->obs == q) it = _obs_hear.erase(it);
      else { if (it->obs > q) it->obs--; ++it; }
    }
    _obs.erase(_obs.begin() + q);
  }
  ObsSeen o = {};
  snprintf(o.name, sizeof(o.name), "%s", name);
  if (key) { memcpy(o.key, key, 6); o.has_key = true; }
  o.first_ms = millis();
  _obs.push_back(o);
  return (int)_obs.size() - 1;
}

void UITask::onFeedHeard(const char* origin, const uint8_t* okey, uint8_t path_len, const uint8_t* path,
                         const uint8_t* advert_key, int8_t snr4, int8_t rssi, bool sig) {
  int oi = obsIndex(origin, okey, true);
  if (oi < 0) return;
  uint32_t now = millis();
  _obs[oi].pkts++; _obs[oi].last_ms = now;
  // the last hop: who this observer heard it from directly
  uint8_t hops = path_len & 63, hsz = clamp_hsz(path_len);
  const uint8_t* h;
  if (hops) h = &path[(hops - 1) * ((path_len >> 6) + 1)];
  else if (advert_key) { h = advert_key; hsz = 3; }   // a zero-hop advert: its sender, by key
  else return;
  if (okey && memcmp(h, okey, hsz) == 0) return;   // (itself)
  for (ObsHear& e : _obs_hear)
    if (e.obs == oi && e.hsz == hsz && memcmp(e.h, h, hsz) == 0) {
      e.n++; e.last_ms = now;
      if (sig) { e.snr4 = snr4; e.rssi = rssi; e.sig = true; }
      return;
    }
  if (_obs_hear.size() >= 800) {   // forget the stalest
    size_t q = 0;
    for (size_t i = 1; i < _obs_hear.size(); i++) if (_obs_hear[i].last_ms < _obs_hear[q].last_ms) q = i;
    _obs_hear.erase(_obs_hear.begin() + q);
  }
  ObsHear e = {};
  e.obs = uint16_t(oi); e.hsz = hsz; memcpy(e.h, h, hsz); e.n = 1; e.last_ms = now;
  e.snr4 = snr4; e.rssi = rssi; e.sig = sig;
  _obs_hear.push_back(e);
  if (_screen == CydScreen::ContactDetail) _dirty = true;
}

static std::string obs_conf() {   // app-wide, next to mqtt.conf
  const char* h = getenv("MESHSYD_HOME");
  return std::string(h && *h ? h : ".") + "/observers.conf";
}

void UITask::obsLinksLoad() {
  if (_obs_links_loaded) return;
  _obs_links_loaded = true;
  std::ifstream in(obs_conf());
  std::string line;
  while (std::getline(in, line)) {   // "<key, 12 hex> <observer name>"
    if (line.size() < 14 || line[12] != ' ') continue;
    ObsLink l = {};
    bool ok = true;
    for (int i = 0; i < 6 && ok; i++) { unsigned v; ok = sscanf(line.c_str() + 2 * i, "%2x", &v) == 1; l.pub[i] = uint8_t(v); }
    if (!ok) continue;
    snprintf(l.name, sizeof(l.name), "%s", line.c_str() + 13);
    _obs_links.push_back(l);
  }
}

void UITask::obsLinksSave() const {
  std::ofstream out(obs_conf(), std::ios::trunc);
  for (const ObsLink& l : _obs_links) {
    char k[13]; for (int i = 0; i < 6; i++) snprintf(k + 2 * i, 3, "%02X", l.pub[i]);
    out << k << " " << l.name << "\n";
  }
}

bool UITask::observerLinkedByHand(const uint8_t* pub) const {
  const_cast<UITask*>(this)->obsLinksLoad();
  for (const ObsLink& l : _obs_links) if (memcmp(l.pub, pub, 6) == 0) return true;
  return false;
}

int UITask::observerFor(const uint8_t* pub) const {
  const_cast<UITask*>(this)->obsLinksLoad();
  for (const ObsLink& l : _obs_links)
    if (memcmp(l.pub, pub, 6) == 0) {
      for (int i = 0; i < (int)_obs.size(); i++) if (strcmp(_obs[i].name, l.name) == 0) return i;
      return -1;   // linked, not heard from since start
    }
  for (int i = 0; i < (int)_obs.size(); i++) if (_obs[i].has_key && memcmp(_obs[i].key, pub, 6) == 0) return i;
  return -1;
}

void UITask::linkObserver(const uint8_t* pub, int obs) {
  obsLinksLoad();
  for (auto it = _obs_links.begin(); it != _obs_links.end();) it = memcmp(it->pub, pub, 6) == 0 ? _obs_links.erase(it) : it + 1;
  if (obs >= 0 && obs < (int)_obs.size()) {
    ObsLink l = {}; memcpy(l.pub, pub, 6); snprintf(l.name, sizeof(l.name), "%s", _obs[obs].name);
    _obs_links.push_back(l);
  }
  obsLinksSave();
  _dirty = true;
}

// This observer is a repeater (by key or by hand): which, and did it relay the message?
bool UITask::observerIsRelay(int obs, const CydRelays* r, uint8_t* pub6) const {
  bool found = false;
  for (const ObsLink& l : _obs_links) if (strcmp(l.name, _obs[obs].name) == 0) { memcpy(pub6, l.pub, 6); found = true; break; }
  if (!found && _obs[obs].has_key) {
    ContactInfo* ci = the_mesh.lookupContactByPubKey(_obs[obs].key, 6);
    if (ci && (ci->type == ADV_TYPE_REPEATER || ci->type == ADV_TYPE_ROOM)) { memcpy(pub6, _obs[obs].key, 6); found = true; }
  }
  if (!found) return false;
  if (r) for (int i = 0; i < r->n; i++) if (memcmp(r->h[i], pub6, r->hsz) == 0) return false;   // it did
  return true;
}

static void fmt_since(uint32_t ms, char* b, size_t n) {
  uint32_t s = (millis() - ms) / 1000;
  if (s < 60) snprintf(b, n, "%lus ago", (unsigned long)s);
  else if (s < 3600) snprintf(b, n, "%lum ago", (unsigned long)(s / 60));
  else snprintf(b, n, "%luh ago", (unsigned long)(s / 3600));
}

// Contact screen: which observers hear this node directly (it is the last hop of what they report).
int UITask::hearLines(const uint8_t* pub, char (*lines)[96], int max) const {
  std::vector<const ObsHear*> v;
  for (const ObsHear& e : _obs_hear) if (memcmp(e.h, pub, e.hsz) == 0) v.push_back(&e);
  std::sort(v.begin(), v.end(), [](const ObsHear* a, const ObsHear* b) { return a->n > b->n; });
  int n = 0;
  for (const ObsHear* e : v) {
    if (n >= max) break;
    char ago[16]; fmt_since(e->last_ms, ago, sizeof(ago));
    snprintf(lines[n], 96, "%s \xC2\xB7 %lu packet%s", _obs[e->obs].name, (unsigned long)e->n, e->n == 1 ? "" : "s");
    if (e->sig) add(lines[n], 96, " \xC2\xB7 SNR %.1f", e->snr4 / 4.0f);
    add(lines[n], 96, " \xC2\xB7 %s%s", ago, e->hsz == 1 ? " \xC2\xB7 1-byte hash" : "");
    n++;
  }
  return n;
}

// ---- relays kept across restarts (host): next to the history ----
struct RelHdr { uint32_t magic; uint16_t size, count, head; };
#define REL_MAGIC 0x4D535231   // "MSR1"

void UITask::relaysLoad() {
  File f = SPIFFS.open("/meshsyd_relays", "r");
  if (!f) return;
  RelHdr h;
  if (f.read((uint8_t*)&h, sizeof(h)) == sizeof(h) && h.magic == REL_MAGIC && h.size == sizeof(CydRelays) &&
      h.count == CYD_MAX_RELAYS) {
    if (!_relays) _relays = (CydRelays*)calloc(CYD_MAX_RELAYS, sizeof(CydRelays));
    if (_relays && f.read((uint8_t*)_relays, sizeof(CydRelays) * CYD_MAX_RELAYS) == sizeof(CydRelays) * CYD_MAX_RELAYS)
      _relays_head = uint8_t(h.head % CYD_MAX_RELAYS);
    else if (_relays) memset(_relays, 0, sizeof(CydRelays) * CYD_MAX_RELAYS);
  }
  f.close();
}

void UITask::relaysSave() const {
  if (!_relays) return;
  File f = SPIFFS.open("/meshsyd_relays", "w");
  if (!f) return;
  RelHdr h = { REL_MAGIC, sizeof(CydRelays), CYD_MAX_RELAYS, _relays_head };
  f.write((const uint8_t*)&h, sizeof(h));
  f.write((const uint8_t*)_relays, sizeof(CydRelays) * CYD_MAX_RELAYS);
  f.close();
}
#endif
