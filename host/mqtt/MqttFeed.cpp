#include "MqttFeed.h"
#include "TcpSocket.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <cctype>
#include <sys/stat.h>
#include <fcntl.h>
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
    else if (k == "iata") c.iata = v;
  }
  { std::lock_guard<std::mutex> lk(_m); _cfg = c; }
  restart();
}

void MqttFeed::save() {
  FeedConfig c = config();
  std::string body = "on=" + std::string(c.on ? "1" : "0") + "\nserver=" + c.server + "\nuser=" + c.user +
                     "\npass=" + c.pass + "\niata=" + c.iata + "\n";
  // holds the broker password: created 0600 (not chmod'ed after writing), and tightened if it already existed
  int fd = ::open(confPath().c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return;
  fchmod(fd, 0600);
  for (size_t o = 0; o < body.size(); ) { ssize_t w = ::write(fd, body.data() + o, body.size() - o); if (w <= 0) break; o += size_t(w); }
  ::close(fd);
}

FeedConfig MqttFeed::config() { std::lock_guard<std::mutex> lk(_m); return _cfg; }

void MqttFeed::setConfig(const FeedConfig& c) {
  { std::lock_guard<std::mutex> lk(_m); _cfg = c; }
  save();
  restart();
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

void MqttFeed::restart() {
  uint32_t g = ++_gen;
  // Don't wait for the old thread (it may sit in DNS or an 8 s connect: the UI would freeze); it stops on its
  // own when it sees the new generation, and nothing it reports counts any more.
  if (_t.joinable()) _t.detach();
  FeedConfig c = config();
  if (!c.on || c.server.empty()) { setStatus("Off", g); return; }
  _count = 0;
  _t = std::thread([this, c, g]() { run(c, g); });
}

void MqttFeed::run(FeedConfig c, uint32_t gen) {
  int backoff = 5;
  while (_gen == gen) {
    setStatus("Connecting", gen);
    if (session(c, gen)) backoff = 5;   // it was up: retry soon
    for (int i = 0; i < backoff * 10 && _gen == gen; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (backoff < 60) backoff *= 2;
  }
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

bool MqttFeed::session(const FeedConfig& c, uint32_t gen) {
  std::string host = c.server; int port = 1883;
  size_t colon = host.rfind(':');
  if (host.rfind("mqtt://", 0) == 0) host = host.substr(7), colon = host.rfind(':');
  if (colon != std::string::npos) { port = atoi(host.c_str() + colon + 1); host = host.substr(0, colon); }
  TcpSocket s;
  std::string err;
  if (!s.open(host, port, &err, 8000)) { setStatus("Error: " + (err.empty() ? "can't connect" : err), gen); return false; }

  std::mt19937 rng((uint32_t)std::chrono::steady_clock::now().time_since_epoch().count());
  char cid[24]; snprintf(cid, sizeof(cid), "meshsyd-%06x", (unsigned)(rng() & 0xFFFFFF));
  std::vector<uint8_t> v;
  putStr(v, "MQTT"); v.push_back(4);
  uint8_t flags = 0x02 | (c.user.empty() ? 0 : 0x80) | (c.pass.empty() ? 0 : 0x40);
  v.push_back(flags); v.push_back(0); v.push_back(60);   // keep alive 60 s
  putStr(v, cid);
  if (!c.user.empty()) putStr(v, c.user);
  if (!c.pass.empty()) putStr(v, c.pass);
  auto f = frame(0x10, v);
  if (!s.write(f.data(), f.size())) { setStatus("Error: write failed", gen); return false; }

  std::vector<uint8_t> in;
  bool up = false;
  auto last_tx = std::chrono::steady_clock::now();
  std::string topic = "meshcore/" + c.iata + "/+/packets";
  while (_gen == gen) {
    uint8_t buf[2048];
    int n = s.read(buf, sizeof(buf), 1000);
    if (n < 0) { setStatus(up ? "Error: connection lost" : "Error: closed by the server", gen); return up; }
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
          return false;
        }
        std::vector<uint8_t> sv{0, 1};   // packet id 1
        putStr(sv, topic); sv.push_back(0);
        auto sf = frame(0x82, sv);
        s.write(sf.data(), sf.size());
        setStatus(c.iata + " \xC2\xB7 subscribing", gen);
      } else if (type == 0x90) {   // SUBACK
        if (len >= 3 && b[2] == 0x80) { setStatus("Error: subscribe refused", gen); return false; }
        up = true;
        setStatus(c.iata + " \xC2\xB7 connected", gen);
      } else if (type == 0x30 && len >= 2) {   // PUBLISH (QoS 0)
        size_t tl = (size_t(b[0]) << 8) | b[1];
        size_t off = 2 + tl + (((in[0] >> 1) & 3) ? 2 : 0);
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
            if (_gen != gen) return false;   // stale: a newer connection owns the queue and status
            uint32_t cnt = ++_count;
            if (_q.size() < 200) _q.push_back(std::move(p));
            _status = c.iata + " \xC2\xB7 " + std::to_string(cnt) + " packet" + (cnt == 1 ? "" : "s");
          }
        }
      }
      in.erase(in.begin(), in.begin() + i + len);
    }
    auto now = std::chrono::steady_clock::now();
    if (now - last_tx > std::chrono::seconds(30)) {   // PINGREQ
      uint8_t ping[2] = { 0xC0, 0 };
      if (!s.write(ping, 2)) { setStatus("Error: connection lost", gen); return up; }
      last_tx = now;
    }
  }
  uint8_t disc[2] = { 0xE0, 0 };
  s.write(disc, 2);
  return up;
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
  else { for (auto& ch : s) ch = char(toupper((unsigned char)ch)); c.iata = s.empty() ? "OKC" : s; }
  if (field == 0 && !s.empty()) c.on = true;   // setting a server turns it on
  MqttFeed::get().setConfig(c);
}
bool meshsyd_feed_on() { return MqttFeed::get().config().on; }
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
  if (s.rfind("Connecting", 0) == 0 || s.find("subscribing") != std::string::npos) return 1;
  return 2;
}
