#include "MqttFeed.h"
#include "TcpSocket.h"
#include "SecureStream.h"
#include <memory>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <cctype>
#include <sys/stat.h>
#include <fcntl.h>
#include <ctime>
#include <mbedtls/sha256.h>
#include "meshsyd_ui.h"   // MESHSYD_VERSION
#include <unistd.h>

namespace meshsyd {

static std::string confPath() {   // app-wide (not per node): set by main_sdl
  const char* f = getenv("MESHSYD_FEED_CONF");
  if (f && *f) return f;
  const char* h = getenv("MESHSYD_HOME");
  return std::string(h && *h ? h : ".") + "/mqtt.conf";
}

// Never destroyed: a connection thread that was told to stop may still be finishing a connect/DNS call.
MqttFeed& MqttFeed::get() { static MqttFeed* f = new MqttFeed(); return *f; }

MqttFeed::~MqttFeed() { _gen++; if (_t.joinable()) _t.detach(); }

void MqttFeed::load() {
  std::ifstream in(confPath());
  FeedConfig c;
  std::string line;
  while (std::getline(in, line)) {
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    if (k == "on") c.on = v == "1";
    else if (k == "server") c.server = v;
    else if (k == "user") c.user = v;
    else if (k == "pass") c.pass = v;
    else if (k == "iata") { c.iata.clear(); for (char ch : v) if (isalnum((unsigned char)ch) || ch == '-' || ch == '_') c.iata += ch; if (c.iata.empty()) c.iata = "OKC"; }
    else if (k == "obs") c.observe = v == "1";
    else if (k == "awake") c.awake = v != "0";
  }
  { std::lock_guard<std::mutex> lk(_m); _cfg = c; }
  restart();
}

void MqttFeed::save() {
  FeedConfig c = config();
  std::string body = "on=" + std::string(c.on ? "1" : "0") + "\nserver=" + c.server + "\nuser=" + c.user +
                     "\npass=" + c.pass + "\niata=" + c.iata + "\nobs=" + (c.observe ? "1" : "0") + "\nawake=" + (c.awake ? "1" : "0") + "\n";
  // holds the broker password: created 0600 (not chmod'ed after writing), and tightened if it already existed
  int fd = ::open(confPath().c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return;
  fchmod(fd, 0600);
  for (size_t o = 0; o < body.size(); ) { ssize_t w = ::write(fd, body.data() + o, body.size() - o); if (w <= 0) break; o += size_t(w); }
  ::close(fd);
}

FeedConfig MqttFeed::config() { std::lock_guard<std::mutex> lk(_m); return _cfg; }

void MqttFeed::setConfig(const FeedConfig& c) {
  bool same;   // only "stay awake" changed: no reconnect
  {
    std::lock_guard<std::mutex> lk(_m);
    same = _cfg.on == c.on && _cfg.server == c.server && _cfg.user == c.user && _cfg.pass == c.pass &&
           _cfg.iata == c.iata && _cfg.observe == c.observe;
    _cfg = c;
  }
  save();
  if (!same) restart();
}

std::string MqttFeed::status() { std::lock_guard<std::mutex> lk(_m); return _status; }
void MqttFeed::setStatus(const std::string& s, uint32_t gen) {
  std::lock_guard<std::mutex> lk(_m);
  if (_gen != gen) return;
  if (s != _status) fprintf(stderr, "MeshSyd: MQTT %s\n", s.c_str());   // state changes (packet counts don't come here)
  _status = s;
}

bool MqttFeed::take(FeedPacket& p) {
  std::lock_guard<std::mutex> lk(_m);
  if (_q.empty()) return false;
  p = std::move(_q.front());
  _q.pop_front();
  return true;
}

// ---- observer ----
static std::string jsonEsc(const std::string& s) {
  std::string o;
  for (unsigned char ch : s) {
    if (ch == '"' || ch == '\\') { o += '\\'; o += char(ch); }
    else if (ch < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", ch); o += b; }
    else o += char(ch);
  }
  return o;
}

static void utcNow(std::string& iso, std::string& hms, std::string& dmy) {
  auto now = std::chrono::system_clock::now();
  time_t t = std::chrono::system_clock::to_time_t(now);
  long us = long(std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count() % 1000000);
  struct tm g; gmtime_r(&t, &g);
  char b[64];
  snprintf(b, sizeof(b), "%04d-%02d-%02dT%02d:%02d:%02d.%06ld+00:00", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday, g.tm_hour, g.tm_min, g.tm_sec, us);
  iso = b;
  snprintf(b, sizeof(b), "%02d:%02d:%02d", g.tm_hour, g.tm_min, g.tm_sec); hms = b;
  snprintf(b, sizeof(b), "%02d/%02d/%04d", g.tm_mday, g.tm_mon + 1, g.tm_year + 1900); dmy = b;
}

static std::string statusJson(const ObsIdentity& id, bool online) {
  std::string iso, hms, dmy; utcNow(iso, hms, dmy);
  std::string s = "{\"status\":\"" + std::string(online ? "online" : "offline") + "\",\"timestamp\":\"" + iso +
                  "\",\"origin\":\"" + jsonEsc(id.name) + "\",\"origin_id\":\"" + id.id + "\"";
  if (online) s += ",\"model\":\"" + jsonEsc(id.model) + "\",\"firmware_version\":\"" + jsonEsc(id.fw) + "\",\"radio\":\"" +
                   id.radio + "\",\"client_version\":\"meshsyd/" MESHSYD_VERSION "\"";
  return s + "}";
}

void MqttFeed::setIdentity(const ObsIdentity& id) {
  std::lock_guard<std::mutex> lk(_m);
  _id = id;   // the session notices: same key -> new "online" status; other key -> reconnects (its will names the key)
}

// Only ever called with packets our own radio heard (MyMesh::onRawRx). Never call it with feed packets:
// that would re-publish other observers' packets, and with two such apps on a broker, loop (see MqttFeed.h).
void MqttFeed::observe(const uint8_t* raw, size_t len, int8_t snr4, int8_t rssi) {
  if (len < 2) return;
  { std::lock_guard<std::mutex> lk(_m); if (!_cfg.on || !_cfg.observe || _id.id.empty()) return; }   // (cheap: every RX)
  uint8_t hdr = raw[0], route = hdr & 3, type = (hdr >> 2) & 15;
  size_t i = 1;
  if (route == 0 || route == 3) i += 4;   // transport codes
  if (i >= len) return;
  uint8_t path_len = raw[i++];
  size_t pb = size_t(path_len & 63) * size_t((path_len >> 6) + 1);
  if (i + pb > len) return;
  const uint8_t* pl = raw + i + pb; size_t n = len - i - pb;
  // packet hash as MeshCore makes it: SHA-256 of type (+ path_len for TRACE) + payload, first 8 bytes
  uint8_t h[32];
  mbedtls_sha256_context sc; mbedtls_sha256_init(&sc); mbedtls_sha256_starts(&sc, 0);
  mbedtls_sha256_update(&sc, &type, 1);
  if (type == 9) mbedtls_sha256_update(&sc, &path_len, 1);   // PAYLOAD_TYPE_TRACE
  mbedtls_sha256_update(&sc, pl, n);
  mbedtls_sha256_finish(&sc, h); mbedtls_sha256_free(&sc);
  static const char* HX = "0123456789ABCDEF";
  std::string hash, hex;
  for (int k = 0; k < 8; k++) { hash += HX[h[k] >> 4]; hash += HX[h[k] & 15]; }
  for (size_t k = 0; k < len; k++) { hex += HX[raw[k] >> 4]; hex += HX[raw[k] & 15]; }
  std::string iso, hms, dmy; utcNow(iso, hms, dmy);
  char snr[16]; snprintf(snr, sizeof(snr), "%.2f", snr4 / 4.0);
  std::string s = std::string(snr); while (s.back() == '0') s.pop_back(); if (s.back() == '.') s += '0';
  std::lock_guard<std::mutex> lk(_m);
  if (!_cfg.on || !_cfg.observe || _id.id.empty()) return;
  std::string js = "{\"timestamp\":\"" + iso + "\",\"hash\":\"" + hash + "\",\"origin\":\"" + jsonEsc(_id.name) +
                   "\",\"type\":\"PACKET\",\"direction\":\"rx\",\"time\":\"" + hms + "\",\"date\":\"" + dmy +
                   "\",\"len\":\"" + std::to_string(len) + "\",\"packet_type\":\"" + std::to_string(type) +
                   "\",\"route\":\"" + (route == 2 || route == 3 ? "D" : "F") + "\",\"payload_len\":\"" + std::to_string(n) +
                   "\",\"raw\":\"" + hex + "\",\"origin_id\":\"" + _id.id + "\",\"SNR\":\"" + s + "\",\"RSSI\":\"" +
                   std::to_string(rssi) + "\",\"score\":\"1000\"}";
  if (_out.size() >= 100) _out.pop_front();   // broker away: keep the newest
  _out.emplace_back(_id.id, std::move(js));
}

std::string MqttFeed::liveStatus(const FeedConfig& c, bool read_denied) {
  uint32_t n = _count, m = _sent;
  std::string s = c.iata + " \xC2\xB7 ";
  if (!read_denied && (n || !c.observe)) s += std::to_string(n) + " packet" + (n == 1 ? "" : "s");
  if (c.observe) {
    if (!read_denied && (n || !c.observe)) s += " \xC2\xB7 ";
    s += m ? std::to_string(m) + " sent" : "observing";   // QoS 0: written, not confirmed
    if (read_denied) s += " (no read access)";
  }
  return s;
}

void MqttFeed::restart() {
  uint32_t g = ++_gen;
  // Don't wait for the old thread (it may sit in DNS or an 8 s connect: the UI would freeze); it stops on its
  // own when it sees the new generation, and nothing it reports counts any more.
  if (_t.joinable()) _t.detach();
  FeedConfig c = config();
  if (!c.on || c.server.empty()) { setStatus("Off", g); return; }
  _count = 0; _sent = 0;
  { std::lock_guard<std::mutex> lk(_m); _out.clear(); }
  _t = std::thread([this, c, g]() { run(c, g); });
}

void MqttFeed::run(FeedConfig c, uint32_t gen) {
  int backoff = 5;
  while (_gen == gen) {
    setStatus("Connecting", gen);
    int r = session(c, gen);
    if (r == 2) continue;          // node key changed: reconnect with the new will now
    if (r == 1) backoff = 5;       // it was up a while: retry soon
    for (int i = 0; i < backoff * 10 && _gen == gen; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (backoff < 60) backoff *= 2;
  }
  uint32_t e = _ended;
  while (e < gen && !_ended.compare_exchange_weak(e, gen)) {}   // (a stale thread never moves it back)
}

void MqttFeed::shutdown() {
  uint32_t g;
  bool announced;
  { std::lock_guard<std::mutex> lk(_m); _closing = true; announced = !_announced.empty(); g = _gen; }
  bool running = _t.joinable();
  ++_gen;   // the session sees it within its read timeout (200 ms when observing), says goodbye and returns
  if (_t.joinable()) _t.detach();
  if (!running || !announced) return;   // nothing to say goodbye for: don't hold up the exit
  for (int i = 0; i < 30 && _ended < g; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

// ---- MQTT 3.1.1, QoS 0, just enough to subscribe ----
static void putLen(std::vector<uint8_t>& b, size_t n) {
  do { uint8_t d = n % 128; n /= 128; if (n) d |= 0x80; b.push_back(d); } while (n);
}
static void putStr(std::vector<uint8_t>& b, const std::string& s) {
  b.push_back(uint8_t(s.size() >> 8)); b.push_back(uint8_t(s.size())); b.insert(b.end(), s.begin(), s.end());
}
static std::vector<uint8_t> frame(uint8_t type, const std::vector<uint8_t>& body) {
  std::vector<uint8_t> f{type};
  putLen(f, body.size());
  f.insert(f.end(), body.begin(), body.end());
  return f;
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

std::string jsonString(const std::string& js, const char* key) {
  std::string k = std::string("\"") + key + "\"";
  size_t p = js.find(k);
  if (p == std::string::npos) return "";
  p = js.find(':', p + k.size());
  if (p == std::string::npos) return "";
  p = js.find('"', p);
  if (p == std::string::npos) return "";
  size_t e = js.find('"', p + 1);
  return e == std::string::npos ? "" : js.substr(p + 1, e - p - 1);
}

int MqttFeed::session(const FeedConfig& c, uint32_t gen) {
  std::string err;   // plain MQTT, TLS (mqtts://) or WebSocket (ws://, wss://): see openFeedTransport
  std::unique_ptr<Transport> sp(openFeedTransport(c.server, &err, 8000));
  if (!sp) { setStatus("Error: " + (err.empty() ? "can't connect" : err), gen); return 0; }
  Transport& s = *sp;
  auto started = std::chrono::steady_clock::now();

  std::mt19937 rng((uint32_t)std::chrono::steady_clock::now().time_since_epoch().count());
  char cid[24]; snprintf(cid, sizeof(cid), "meshsyd-%06x", (unsigned)(rng() & 0xFFFFFF));
  std::vector<uint8_t> v;
  putStr(v, "MQTT"); v.push_back(4);
  ObsIdentity me; { std::lock_guard<std::mutex> lk(_m); me = _id; }
  bool will = c.observe && !me.id.empty();   // observer: the broker marks us offline if we vanish
  std::string stopic = "meshcore/" + c.iata + "/" + me.id + "/status";
  uint8_t flags = 0x02 | (c.user.empty() ? 0 : 0x80) | (c.pass.empty() ? 0 : 0x40) | (will ? 0x24 : 0);   // will, retained
  v.push_back(flags); v.push_back(0); v.push_back(60);   // keep alive 60 s
  putStr(v, cid);
  if (will) { putStr(v, stopic); putStr(v, statusJson(me, false)); }
  if (!c.user.empty()) putStr(v, c.user);
  if (!c.pass.empty()) putStr(v, c.pass);
  auto f = frame(0x10, v);
  if (!s.write(f.data(), f.size())) { setStatus("Error: write failed", gen); return 0; }

  std::vector<uint8_t> in;
  bool up = false, accepted = false, read_denied = false, again = false;
  // Observer: we publish only as 'me', the key in our will (a new key = a new connection). Messages on topics
  // with our key are our own, back through the subscription: dropped below (MqttFeed.h, LOOPS rule 3).
  const std::string echo_id = c.observe ? me.id : std::string();
  ObsIdentity pub;   // what our last "online" status said (empty: none yet)
  auto publish = [&](const std::string& t, const std::string& body, bool retain) {
    std::vector<uint8_t> pv; putStr(pv, t); pv.insert(pv.end(), body.begin(), body.end());
    auto pf = frame(retain ? 0x31 : 0x30, pv);
    return s.write(pf.data(), pf.size());
  };
  // healthy = it stayed up a while (a broker that drops us right after CONNACK still backs off)
  auto result = [&]() { return up && std::chrono::steady_clock::now() - started > std::chrono::seconds(30) ? 1 : 0; };
  auto last_ping = std::chrono::steady_clock::now(), last_rx = last_ping;
  std::string topic = "meshcore/" + c.iata + "/+/packets";
  while (_gen == gen) {
    uint8_t buf[2048];
    int n = s.read(buf, sizeof(buf), c.observe ? 200 : 1000);
    if (n < 0) { setStatus(up ? "Error: connection lost" : "Error: closed by the server", gen); return result(); }
    if (n > 0) last_rx = std::chrono::steady_clock::now();
    in.insert(in.end(), buf, buf + n);
    // whole packets
    for (;;) {
      if (in.size() < 2) break;
      size_t len = 0, mul = 1, i = 1;
      bool ok = false;
      for (; i < in.size() && i < 5; i++) { len += (in[i] & 0x7F) * mul; mul *= 128; if (!(in[i] & 0x80)) { ok = true; i++; break; } }
      if (!ok || in.size() < i + len) break;
      uint8_t type = in[0] & 0xF0;
      const uint8_t* b = in.data() + i;
      if (type == 0x20) {   // CONNACK
        if (len < 2 || b[1] != 0) {
          setStatus(b[1] == 4 || b[1] == 5 ? "Error: login refused" : "Error: refused (" + std::to_string(len >= 2 ? b[1] : 0) + ")", gen);
          return 0;
        }
        std::vector<uint8_t> sv{0, 1};   // packet id 1
        putStr(sv, topic); sv.push_back(0);
        auto sf = frame(0x82, sv);
        s.write(sf.data(), sf.size());
        accepted = true;
        if (c.observe) up = true;   // our status and packets go out below
        setStatus(c.observe ? liveStatus(c, false) : c.iata + " \xC2\xB7 subscribing", gen);
      } else if (type == 0x90) {   // SUBACK
        if (len >= 3 && b[2] == 0x80) {
          if (!c.observe) { setStatus("Error: subscribe refused", gen); return 0; }
          read_denied = true;   // observers may publish without read access
        }
        up = true;
        setStatus(c.observe ? liveStatus(c, read_denied) : c.iata + " \xC2\xB7 connected", gen);
      } else if (type == 0x30 && len >= 2) {   // PUBLISH (QoS 0)
        size_t tl = (size_t(b[0]) << 8) | b[1];
        size_t off = 2 + tl + (((in[0] >> 1) & 3) ? 2 : 0);
        std::string tp((const char*)b + 2, std::min(tl, len - 2));
        // our own publication, back through the subscription: drop it (MqttFeed.h, LOOPS rule 3)
        if (!echo_id.empty() && tp.find(echo_id) != std::string::npos) off = len + 1;
        if (off <= len) {
          std::string js((const char*)b + off, len - off);
          std::string hex = jsonString(js, "raw");
          FeedPacket p;
          for (size_t k = 0; k + 1 < hex.size(); k += 2) {
            int hi = hexv(hex[k]), lo = hexv(hex[k + 1]);
            if (hi < 0 || lo < 0) { p.raw.clear(); break; }
            p.raw.push_back(uint8_t(hi << 4 | lo));
          }
          p.origin = jsonString(js, "origin");
          if (!p.raw.empty() && p.raw.size() <= 255) {   // (no MeshCore packet is longer)
            std::lock_guard<std::mutex> lk(_m);
            if (_gen != gen) return 0;   // stale: a newer connection owns the queue and status
            uint32_t cnt = ++_count;
            if (_q.size() < 200) _q.push_back(std::move(p));
            (void)cnt;
            _status = liveStatus(c, read_denied);
          }
        }
      }
      in.erase(in.begin(), in.begin() + i + len);
    }
    if (accepted && c.observe && _gen == gen) {   // observer (a stale session publishes nothing)
      ObsIdentity cur; std::deque<std::pair<std::string, std::string>> out;
      { std::lock_guard<std::mutex> lk(_m); cur = _id; out.swap(_out); }
      if (cur.id != me.id && !cur.id.empty()) {   // another node (or the first one known): new will, reconnect
        std::lock_guard<std::mutex> lk(_m);
        for (auto it = out.rbegin(); it != out.rend(); ++it) _out.push_front(std::move(*it));
        again = true;
        break;
      }
      bool ok = true;
      if (!me.id.empty() && !(cur == pub)) {   // first time, or the name/radio changed: "online" (retained)
        ok = publish(stopic, statusJson(cur, true), true);
        if (ok) { pub = cur; std::lock_guard<std::mutex> lk(_m); _announced = stopic; _announced_gen = gen; }
      }
      size_t k = 0;
      for (; ok && k < out.size(); k++) {
        if (out[k].first != me.id) continue;   // heard while another node was connected
        if (!(ok = publish("meshcore/" + c.iata + "/" + me.id + "/packets", out[k].second, false))) break;
        _sent++;
      }
      if (!ok) {   // keep what wasn't sent for the next connection
        std::lock_guard<std::mutex> lk(_m);
        for (size_t j = out.size(); j-- > k; ) _out.push_front(std::move(out[j]));
        setStatus("Error: connection lost", gen);
        return result();
      }
      if (!out.empty()) setStatus(liveStatus(c, read_denied), gen);
    }
    auto now = std::chrono::steady_clock::now();
    if (now - last_rx > std::chrono::seconds(75)) {   // no PINGRESP (or anything) for 2.5 pings: half-open
      setStatus("Error: connection lost (no answer)", gen);
      return result();
    }
    if (now - last_ping > std::chrono::seconds(30)) {   // PINGREQ (whether or not we published)
      uint8_t ping[2] = { 0xC0, 0 };
      if (!s.write(ping, 2)) { setStatus("Error: connection lost", gen); return result(); }
      last_ping = now;
    }
  }
  if (!pub.id.empty()) {   // a clean DISCONNECT doesn't send the will: say "offline" ourselves
    bool bye;
    {
      std::lock_guard<std::mutex> lk(_m);
      // ...unless a newer session already said "online" on the same topic (a settings change, same node)
      bye = _closing || again || !(_announced == stopic && _announced_gen != gen);
      if (_announced == stopic && _announced_gen == gen) _announced.clear();
    }
    if (bye) publish(stopic, statusJson(pub, false), true);   // (not under the lock: the UI thread uses it)
  }
  uint8_t disc[2] = { 0xE0, 0 };
  s.write(disc, 2);
  return again ? 2 : result();
}

}  // namespace meshsyd

// ---- for the UI (UITask.h, host builds) ----
using meshsyd::MqttFeed;
void meshsyd_feed_status(char* buf, size_t n) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  std::string s = c.server.empty() ? "Not set up" : c.on ? MqttFeed::get().status() : "Off";
  snprintf(buf, n, "%s", s.c_str());
}
void meshsyd_feed_get(int field, char* buf, size_t n) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  const std::string& v = field == 0 ? c.server : field == 1 ? c.user : field == 2 ? c.pass : c.iata;
  snprintf(buf, n, "%s", v.c_str());
}
void meshsyd_feed_set(int field, const char* v) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  std::string s(v ? v : "");
  while (!s.empty() && s.back() == ' ') s.pop_back();
  if (field == 0) c.server = s;
  else if (field == 1) c.user = s;
  else if (field == 2) c.pass = s;
  else {   // goes into topics: letters, digits, '-' and '_' only (no '/', '+', '#')
    std::string t;
    for (char ch : s) if (isalnum((unsigned char)ch) || ch == '-' || ch == '_') t += char(toupper((unsigned char)ch));
    c.iata = t.empty() ? "OKC" : t;
  }
  if (field == 0 && !s.empty()) c.on = true;   // setting a server turns it on
  MqttFeed::get().setConfig(c);
}
bool meshsyd_feed_on() { return MqttFeed::get().config().on; }
bool meshsyd_feed_awake() { return MqttFeed::get().config().awake; }
void meshsyd_feed_set_awake(bool on) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  c.awake = on;
  MqttFeed::get().setConfig(c);
}
bool meshsyd_feed_observing() { return MqttFeed::get().config().observe; }
void meshsyd_feed_set_observe(bool on) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  c.observe = on;
  MqttFeed::get().setConfig(c);
}
void meshsyd_feed_enable(bool on) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  c.on = on;
  MqttFeed::get().setConfig(c);
}
// 0 off / not set up, 1 connecting, 2 up (subscribed), 3 error (retrying)
int meshsyd_feed_state() {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  if (!c.on || c.server.empty()) return 0;
  std::string s = MqttFeed::get().status();
  if (s.rfind("Error", 0) == 0) return 3;
  if (s.rfind("Connecting", 0) == 0 || s.find("subscribing") != std::string::npos) return 1;   // (observing counts as up)
  return 2;
}
