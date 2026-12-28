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
#include "Coop.h"
#ifdef ESP_PLATFORM   // on the device itself (companion/MyMeshFeed.cpp)
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_pthread.h>
#include <esp_task_wdt.h>
#include <mbedtls/platform.h>
bool meshsyd_wifi_clock();   // companion/MeshSydWifi.cpp: the clock is set (NTP, or the app)
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace meshsyd {

// Sleep in a connection's thread (native) or task (web: yields to the main loop, see Coop.h).
static void napMs(int ms) {
#ifdef __EMSCRIPTEN__
  coopSleep(ms);
#else
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

static std::string confPath() {   // app-wide (not per node): set by main_sdl
#ifdef ESP_PLATFORM
  return "/spiffs/mqtt.conf";
#endif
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
  bool obs_own = false;   // the observer's own broker settings (before 0.8 it shared the feed's)
  auto clean_iata = [](const std::string& v) {
    std::string t; for (char ch : v) if (isalnum((unsigned char)ch) || ch == '-' || ch == '_') t += ch;
    return t.empty() ? std::string("OKC") : t;
  };
  while (std::getline(in, line)) {
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    if (k == "on") c.on = v == "1";
    else if (k == "server") c.server = v;
    else if (k == "user") c.user = v;
    else if (k == "pass") c.pass = v;
    else if (k == "iata") c.iata = clean_iata(v);
    else if (k == "obs") c.observe = v == "1";
    else if (k == "obskey") c.obs_node_key = v != "0";
    else if (k == "obsserver") { c.obs_server = v; obs_own = true; }
    else if (k == "obsuser") c.obs_user = v;
    else if (k == "obspass") c.obs_pass = v;
    else if (k == "obsiata") c.obs_iata = clean_iata(v);
    else if (k == "awake") c.awake = v != "0";
  }
  if (!obs_own) {   // older file: the observer used the feed's broker, and only while the feed was on
    c.observe = c.observe && c.on;
    c.obs_server = c.server; c.obs_iata = c.iata;
    if (!c.obs_node_key) { c.obs_user = c.user; c.obs_pass = c.pass; }
  }
  { std::lock_guard<std::mutex> lk(_m); _cfg = c; }
  restart();
}

void MqttFeed::save() {
  FeedConfig c = config();
  std::string body = "on=" + std::string(c.on ? "1" : "0") + "\nserver=" + c.server + "\nuser=" + c.user +
                     "\npass=" + c.pass + "\niata=" + c.iata + "\nobs=" + (c.observe ? "1" : "0") + "\nobskey=" + (c.obs_node_key ? "1" : "0") +
                     "\nobsserver=" + c.obs_server + "\nobsuser=" + c.obs_user + "\nobspass=" + c.obs_pass +
                     "\nobsiata=" + c.obs_iata + "\nawake=" + (c.awake ? "1" : "0") + "\n";
  // holds the broker password: created 0600 (not chmod'ed after writing), and tightened if it already existed
  int fd = ::open(confPath().c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return;
#ifndef ESP_PLATFORM
  fchmod(fd, 0600);
#endif
  for (size_t o = 0; o < body.size(); ) { ssize_t w = ::write(fd, body.data() + o, body.size() - o); if (w <= 0) break; o += size_t(w); }
  ::close(fd);
}

FeedConfig MqttFeed::config() { std::lock_guard<std::mutex> lk(_m); return _cfg; }

void MqttFeed::setConfig(const FeedConfig& c) {
  bool same;   // only "stay awake" changed: no reconnect
  {
    std::lock_guard<std::mutex> lk(_m);
    same = _cfg.on == c.on && _cfg.server == c.server && _cfg.user == c.user && _cfg.pass == c.pass &&
           _cfg.iata == c.iata && _cfg.observe == c.observe && _cfg.obs_node_key == c.obs_node_key &&
           _cfg.obs_server == c.obs_server && _cfg.obs_user == c.obs_user && _cfg.obs_pass == c.obs_pass &&
           _cfg.obs_iata == c.obs_iata;
    _cfg = c;
  }
  save();
  if (!same) restart();
}

std::string MqttFeed::status(bool obs) {
  std::lock_guard<std::mutex> lk(_m);
  return obs ? _obs_status : _status;
}
void MqttFeed::setStatus(const std::string& s, uint32_t gen, bool obs) {
  std::lock_guard<std::mutex> lk(_m);
  if (_gen != gen) return;
  std::string& st = obs ? _obs_status : _status;
#ifndef ESP_PLATFORM
  if (s != st) fprintf(stderr, "MeshSyd: MQTT %s%s\n", obs ? "observer " : "", s.c_str());   // state changes
#elif defined(MESH_DEBUG)
  if (s != st) Serial.printf("MeshSyd: MQTT %s%s (internal heap %u, min %u, stack left %u)\n", obs ? "observer " : "", s.c_str(),
                             heap_caps_get_free_size(MALLOC_CAP_INTERNAL), heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                             uxTaskGetStackHighWaterMark(nullptr));
#endif
  st = s;
}

// ---- node-key login (JWT signed by the node, MeshCore observer style) ----
static std::string hostOf(const std::string& url) {   // the token's audience
  std::string u = url;
  size_t p = u.find("://"); if (p != std::string::npos) u = u.substr(p + 3);
  p = u.find('/'); if (p != std::string::npos) u = u.substr(0, p);
  p = u.rfind(':'); if (p != std::string::npos) u = u.substr(0, p);
  return u;
}

bool MqttFeed::nodeToken(const std::string& key, std::string* token) {
  std::lock_guard<std::mutex> lk(_m);
  if (!_tok.empty() && _tok_key == key && _tok_aud == hostOf(_cfg.obs_server) && uint32_t(time(nullptr)) + 300 < _tok_exp) {
    *token = _tok;
    return true;
  }
  _tok_want = true;
  return false;
}

bool MqttFeed::tokenWanted(std::string* key, std::string* aud) {
  std::lock_guard<std::mutex> lk(_m);
  if (!_tok_want || _id.id.empty()) return false;
  _tok_want = false;
  *key = _id.id;
  *aud = hostOf(_cfg.obs_server);
  return true;
}

void MqttFeed::setToken(const std::string& key, const std::string& token, uint32_t exp) {
  std::lock_guard<std::mutex> lk(_m);
  _tok = token; _tok_key = key; _tok_exp = exp; _tok_aud = hostOf(_cfg.obs_server); _tok_err.clear();
}

void MqttFeed::tokenFailed(const std::string& why) {
  std::lock_guard<std::mutex> lk(_m);
  _tok_err = why;
}

bool MqttFeed::take(FeedPacket& p) {
#ifdef ESP_PLATFORM
  if (_pending && _running == 0) start();   // (called from the main loop)
#endif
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
  { std::lock_guard<std::mutex> lk(_m); if (!_cfg.observe || _cfg.obs_server.empty() || _id.id.empty()) return; }   // (cheap: every RX)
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
  if (!_cfg.observe || _cfg.obs_server.empty() || _id.id.empty()) return;
  std::string js = "{\"timestamp\":\"" + iso + "\",\"hash\":\"" + hash + "\",\"origin\":\"" + jsonEsc(_id.name) +
                   "\",\"type\":\"PACKET\",\"direction\":\"rx\",\"time\":\"" + hms + "\",\"date\":\"" + dmy +
                   "\",\"len\":\"" + std::to_string(len) + "\",\"packet_type\":\"" + std::to_string(type) +
                   "\",\"route\":\"" + (route == 2 || route == 3 ? "D" : "F") + "\",\"payload_len\":\"" + std::to_string(n) +
                   "\",\"raw\":\"" + hex + "\",\"origin_id\":\"" + _id.id + "\",\"SNR\":\"" + s + "\",\"RSSI\":\"" +
                   std::to_string(rssi) + "\",\"score\":\"1000\"}";
  if (_out.size() >= 100) _out.pop_front();   // broker away: keep the newest
  _out.emplace_back(_id.id, std::move(js));
}

std::string MqttFeed::liveStatus(const FeedConfig& c, bool obs) {
  uint32_t n = _count, m = _sent;
  if (obs) return c.obs_iata + " \xC2\xB7 " + (m ? std::to_string(m) + " sent" : std::string("observing"));   // QoS 0: written, not confirmed
  return c.iata + " \xC2\xB7 " + std::to_string(n) + " packet" + (n == 1 ? "" : "s");
}

// Both on, same broker, region and user / password login: one connection reads and publishes (a node-key login
// can't share: brokers ignore its SUBSCRIBE).
bool shared(const FeedConfig& c) {
  return c.on && c.observe && !c.server.empty() && !c.obs_node_key && c.obs_server == c.server &&
         c.obs_iata == c.iata && c.obs_user == c.user && c.obs_pass == c.pass;
}

void MqttFeed::restart() {
  uint32_t g = ++_gen;
  // Don't wait for the old threads (they may sit in DNS or an 8 s connect: the UI would freeze); they stop on
  // their own when they see the new generation, and nothing they report counts any more.
  if (_t.joinable()) _t.detach();
  if (_t2.joinable()) _t2.detach();
#ifndef ESP_PLATFORM
  FeedConfig c = config();
  bool feed = c.on && !c.server.empty(), obs = c.observe && !c.obs_server.empty() && !shared(c);
#endif
  setStatus("Off", g, false); setStatus("Off", g, true);
  _count = 0; _sent = 0;
  { std::lock_guard<std::mutex> lk(_m); _out.clear(); }
#ifdef ESP_PLATFORM   // no memory for the old threads' stacks and the new ones: take() starts these when those are gone
  _pending = true;
}

void MqttFeed::start() {
  _pending = false;
  uint32_t g = _gen;
  FeedConfig c = config();
  bool feed = c.on && !c.server.empty(), obs = c.observe && !c.obs_server.empty() && !shared(c);
#endif
#ifdef __EMSCRIPTEN__
  // web: JSPI tasks instead of threads (Coop.h); the same run() / session() code
  if (feed) coopSpawn([this, c, g]() { run(c, g, false); });
  if (obs) coopSpawn([this, c, g]() { run(c, g, true); });
#else
#ifdef ESP_PLATFORM
  static bool once = false;
  if (!once) {   // TLS: the 16 KB buffers (2 a connection) in PSRAM; small blocks (key arithmetic) in the faster internal
                 // RAM while there is enough of it
    once = true;
    mbedtls_platform_set_calloc_free([](size_t n, size_t s) -> void* {
      const uint32_t in = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
      if (n * s <= 1024 && heap_caps_get_free_size(in) > 32768) if (void* p = heap_caps_calloc(n, s, in)) return p;
      return heap_caps_calloc(n, s, MALLOC_CAP_SPIRAM);
    }, heap_caps_free);
    esp_task_wdt_init(20, true);   // checking a certificate can hold core 0 for longer than the default 5 s
  }
  esp_pthread_cfg_t pc = esp_pthread_get_default_config();
  pc.stack_size = 16384; pc.prio = 1; pc.pin_to_core = 0; pc.thread_name = "mqtt";   // the mesh loop runs on core 1
  esp_pthread_set_cfg(&pc);
  try { if (feed) _t = std::thread([this, c, g]() { run(c, g, false); }); }
  catch (const std::exception&) { setStatus("Error: not enough memory", g, false); }
  try { if (obs) _t2 = std::thread([this, c, g]() { run(c, g, true); }); }
  catch (const std::exception&) { setStatus("Error: not enough memory", g, true); }
#else
  if (feed) _t = std::thread([this, c, g]() { run(c, g, false); });
  if (obs) _t2 = std::thread([this, c, g]() { run(c, g, true); });
#endif
#endif
}

void MqttFeed::run(FeedConfig c, uint32_t gen, bool obs) {
  ++_running;
  int backoff = 5;
  while (_gen == gen) {
#ifdef ESP_PLATFORM   // the network, and the time (the login token carries it)
    if (!meshsyd_wifi_up() || !meshsyd_wifi_clock()) {
      setStatus(!meshsyd_wifi_on() ? "Wi-Fi is off" : !meshsyd_wifi_up() ? "waiting for Wi-Fi" : "waiting for the time", gen, obs);
      napMs(500);
      continue;
    }
#endif
    setStatus("Connecting", gen, obs);
    int r = session(c, gen, obs);
    if (r == 2) continue;          // node key changed / token renewal: reconnect now
#ifdef ESP_PLATFORM   // nobody may be watching, and brokers also refuse for a while (too many connections): now and then
    if (r == 3) { for (int i = 0; i < 6000 && _gen == gen; i++) napMs(100); continue; }   // 10 min
#else
    if (r == 3) break;             // refused: retrying won't help (the status says why) until settings change
#endif
    if (r == 1) backoff = 5;       // it was up a while: retry soon
    for (int i = 0; i < backoff * 10 && _gen == gen; i++) napMs(100);
    if (backoff < 60) backoff *= 2;
  }
  --_running;
}

void MqttFeed::shutdown() {
  bool announced;
  { std::lock_guard<std::mutex> lk(_m); _closing = true; announced = !_announced.empty(); }
  ++_gen;   // the sessions see it within their read timeout (200 ms when observing), say goodbye and return
  if (_t.joinable()) _t.detach();
  if (_t2.joinable()) _t2.detach();
  if (!announced) return;   // nothing to say goodbye for: don't hold up the exit
#ifdef __EMSCRIPTEN__
  for (int i = 0; i < 30 && _running > 0; i++) emscripten_sleep(50);   // the tasks say goodbye
#else
  for (int i = 0; i < 30 && _running > 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
#endif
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

int MqttFeed::session(const FeedConfig& c, uint32_t gen, bool obs) {
  // the observer's connection only publishes, the feed's only subscribes (and publishes too when shared)
  const bool both = !obs && shared(c);
  const bool pubr = obs || both;
  const std::string& server = obs ? c.obs_server : c.server;
  const std::string& iata = obs ? c.obs_iata : c.iata;
  const bool node_key = obs && c.obs_node_key;
  bool up = false, accepted = false, again = false;
  auto st = [&](const std::string& t) { setStatus(t, gen, obs); if (both) setStatus(t.rfind("Error", 0) == 0 || !up ? t : liveStatus(c, true), gen, true); };
  std::string user = obs ? c.obs_user : c.user, pass = obs ? c.obs_pass : c.pass;
  uint32_t tok_exp = 0;
  if (node_key) {   // node-key login: wait for the node and a token it signed
    for (;;) {
      if (_gen != gen) return 0;
      ObsIdentity id; std::string terr; { std::lock_guard<std::mutex> lk(_m); id = _id; terr = _tok_err; }
      if (id.id.empty()) st("waiting for the node");
      else if (nodeToken(id.id, &pass)) { user = "v1_" + id.id; std::lock_guard<std::mutex> lk(_m); tok_exp = _tok_exp; break; }
      else st(terr.empty() ? "signing in with the node key" : "Error: " + terr);
      napMs(300);
    }
  }
  while (obs && !node_key) {   // user / password login: still wait for the node (its key names our topics)
    if (_gen != gen) return 0;
    { std::lock_guard<std::mutex> lk(_m); if (!_id.id.empty()) break; }
    st("waiting for the node");
    napMs(300);
  }
  std::string err;   // plain MQTT, TLS (mqtts://) or WebSocket (ws://, wss://): see openFeedTransport
  std::unique_ptr<Transport> sp(openFeedTransport(server, &err, 8000));
  if (!sp) { st("Error: " + (err.empty() ? "can't connect" : err)); return 0; }
  Transport& s = *sp;
  auto started = std::chrono::steady_clock::now();

  std::mt19937 rng((uint32_t)std::chrono::steady_clock::now().time_since_epoch().count());
  char cid[24]; snprintf(cid, sizeof(cid), "meshsyd-%06x", (unsigned)(rng() & 0xFFFFFF));
  std::vector<uint8_t> v;
  putStr(v, "MQTT"); v.push_back(4);
  ObsIdentity me; { std::lock_guard<std::mutex> lk(_m); me = _id; }
  if (node_key && user != "v1_" + me.id) return 2;   // the node changed while connecting
  bool will = pubr && !me.id.empty();   // observer: the broker marks us offline if we vanish
  std::string stopic = "meshcore/" + iata + "/" + me.id + "/status";
  uint8_t flags = 0x02 | (user.empty() ? 0 : 0x80) | (pass.empty() ? 0 : 0x40) | (will ? 0x24 : 0);   // will, retained
  v.push_back(flags); v.push_back(0); v.push_back(60);   // keep alive 60 s
  putStr(v, cid);
  if (will) { putStr(v, stopic); putStr(v, statusJson(me, false)); }
  if (!user.empty()) putStr(v, user);
  if (!pass.empty()) putStr(v, pass);
  auto f = frame(0x10, v);
  if (!s.write(f.data(), f.size())) { st("Error: write failed"); return 0; }

  std::vector<uint8_t> in;
  // Observer: we publish only as 'me', the key in our will (a new key = a new connection). Messages on topics
  // with our key are our own, back through the subscription: dropped below (MqttFeed.h, LOOPS rule 3).
  // (the feed's connection checks the current key per message: the node may connect after it did)
  ObsIdentity pub;   // what our last "online" status said (empty: none yet)
  auto publish = [&](const std::string& t, const std::string& body, bool retain) {
    std::vector<uint8_t> pv; putStr(pv, t); pv.insert(pv.end(), body.begin(), body.end());
    auto pf = frame(retain ? 0x31 : 0x30, pv);
    return s.write(pf.data(), pf.size());
  };
  // healthy = it stayed up a while (a broker that drops us right after CONNACK still backs off)
  auto result = [&]() { return up && std::chrono::steady_clock::now() - started > std::chrono::seconds(30) ? 1 : 0; };
  auto last_ping = std::chrono::steady_clock::now(), last_rx = last_ping;
  std::string topic = "meshcore/" + iata + "/+/packets";
  while (_gen == gen) {
    uint8_t buf[2048];
    int n = s.read(buf, sizeof(buf), pubr ? 200 : 1000);
    if (n < 0) { st(up ? "Error: connection lost" : "Error: closed by the server"); return result(); }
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
          bool login = len >= 2 && (b[1] == 4 || b[1] == 5);
          if (node_key) {   // a fresh token next time; the node key may be refused for a while (retry)
            { std::lock_guard<std::mutex> lk(_m); _tok.clear(); }
            st(login ? "Error: login refused (node key)" : "Error: refused (" + std::to_string(len >= 2 ? b[1] : 0) + ")");
            return 0;
          }
          st(login ? "Error: login refused" : "Error: refused (" + std::to_string(len >= 2 ? b[1] : 0) + ")");
          return login ? 3 : 0;   // a wrong user or password stays wrong: no retry
        }
        if (!obs) {   // the observer's own connection only publishes
          std::vector<uint8_t> sv{0, 1};   // packet id 1
          putStr(sv, topic); sv.push_back(0);
          auto sf = frame(0x82, sv);
          s.write(sf.data(), sf.size());
        }
        accepted = true;
        if (pubr) up = true;   // our status and packets go out below
        st(obs ? liveStatus(c, true) : iata + " \xC2\xB7 subscribing");
      } else if (type == 0x90) {   // SUBACK
        bool denied = len >= 3 && b[2] == 0x80;
        if (denied && !both) { st("Error: no read access (this login can't subscribe)"); return 3; }
        up = true;
        if (denied) setStatus("Error: no read access (this login can't subscribe)", gen, false);   // shared: still publishes
        else st(iata + " \xC2\xB7 connected");
      } else if (type == 0x30 && len >= 2) {   // PUBLISH (QoS 0)
        size_t tl = (size_t(b[0]) << 8) | b[1];
        size_t off = 2 + tl + (((in[0] >> 1) & 3) ? 2 : 0);
        std::string tp((const char*)b + 2, std::min(tl, len - 2));
        // retained (RETAIN bit): a stored packet the broker replays on every subscribe, not one heard now.
        // Some observers publish packets retained; taken as live, each showed as a "missed" message at start.
        if (in[0] & 0x01) off = len + 1;
        // our own publication, back through the subscription: drop it (MqttFeed.h, LOOPS rule 3)
        if (c.observe) {
          std::lock_guard<std::mutex> lk(_m);
          if (!_id.id.empty() && tp.find(_id.id) != std::string::npos) off = len + 1;
        }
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
          // the observer's key: the topic (meshcore/<IATA>/<KEY>/packets), else the JSON's origin_id
          for (size_t a = 0, z; a < tp.size(); a = z + 1) {
            z = tp.find('/', a); if (z == std::string::npos) z = tp.size();
            if (z - a == 64 && hexv(tp[a]) >= 0) { p.origin_id = tp.substr(a, 64); break; }
          }
          if (p.origin_id.empty()) p.origin_id = jsonString(js, "origin_id");
          std::string snr = jsonString(js, "SNR"), rssi = jsonString(js, "RSSI");
          if (!snr.empty() && !rssi.empty()) { p.snr = float(atof(snr.c_str())); p.rssi = atoi(rssi.c_str()); p.has_sig = true; }
          if (!p.raw.empty() && p.raw.size() <= 255) {   // (no MeshCore packet is longer)
            std::lock_guard<std::mutex> lk(_m);
            if (_gen != gen) return 0;   // stale: a newer connection owns the queue and status
            uint32_t cnt = ++_count;
            if (_q.size() < 200) _q.push_back(std::move(p));
            (void)cnt;
            _status = liveStatus(c, false);
          }
        }
      }
      in.erase(in.begin(), in.begin() + i + len);
    }
    if (node_key && uint32_t(time(nullptr)) + 120 > tok_exp) { again = true; break; }   // token renewal: reconnect
    if (accepted && pubr && _gen == gen) {   // observer (a stale session publishes nothing)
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
        if (!(ok = publish("meshcore/" + iata + "/" + me.id + "/packets", out[k].second, false))) break;
        _sent++;
      }
      if (!ok) {   // keep what wasn't sent for the next connection
        std::lock_guard<std::mutex> lk(_m);
        for (size_t j = out.size(); j-- > k; ) _out.push_front(std::move(out[j]));
        st("Error: connection lost");
        return result();
      }
      if (!out.empty()) { if (both) setStatus(liveStatus(c, true), gen, true); else st(liveStatus(c, true)); }
    }
    auto now = std::chrono::steady_clock::now();
    if (now - last_rx > std::chrono::seconds(75)) {   // no PINGRESP (or anything) for 2.5 pings: half-open
      // (a broker that doesn't let this login publish may go quiet like this instead of refusing)
      st(pubr && _sent ? "Error: no answer (is this login allowed to publish?)" : "Error: connection lost (no answer)");
      return result();
    }
    if (now - last_ping > std::chrono::seconds(30)) {   // PINGREQ (whether or not we published)
      uint8_t ping[2] = { 0xC0, 0 };
      if (!s.write(ping, 2)) { st("Error: connection lost"); return result(); }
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
// obs: the observer's section, else the feed's
void meshsyd_feed_status(char* buf, size_t n, bool obs) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  bool on = obs ? c.observe : c.on;
  const std::string& srv = obs ? c.obs_server : c.server;
  std::string s = srv.empty() ? "Not set up" : on ? MqttFeed::get().status(obs) : "Off";
  snprintf(buf, n, "%s", s.c_str());
}
// fields: 0 server, 1 user, 2 password, 3 IATA; + 4: the observer's
void meshsyd_feed_get(int field, char* buf, size_t n) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  const std::string* f[] = { &c.server, &c.user, &c.pass, &c.iata, &c.obs_server, &c.obs_user, &c.obs_pass, &c.obs_iata };
  snprintf(buf, n, "%s", field >= 0 && field < 8 ? f[field]->c_str() : "");
}
void meshsyd_feed_set(int field, const char* v) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  std::string s(v ? v : "");
  while (!s.empty() && s.back() == ' ') s.pop_back();
  std::string* f[] = { &c.server, &c.user, &c.pass, &c.iata, &c.obs_server, &c.obs_user, &c.obs_pass, &c.obs_iata };
  if (field < 0 || field >= 8) return;
  if (field % 4 == 3) {   // goes into topics: letters, digits, '-' and '_' only (no '/', '+', '#')
    std::string t;
    for (char ch : s) if (isalnum((unsigned char)ch) || ch == '-' || ch == '_') t += char(toupper((unsigned char)ch));
    s = t.empty() ? "OKC" : t;
  }
  *f[field] = s;
  if (field == 0 && !s.empty()) c.on = true;        // setting a server turns its section on
  if (field == 4 && !s.empty()) c.observe = true;
  MqttFeed::get().setConfig(c);
}
bool meshsyd_feed_on() { return MqttFeed::get().config().on; }
bool meshsyd_feed_any() { meshsyd::FeedConfig c = MqttFeed::get().config(); return (c.on && !c.server.empty()) || (c.observe && !c.obs_server.empty()); }
bool meshsyd_feed_obs_node_key() { return MqttFeed::get().config().obs_node_key; }
void meshsyd_feed_set_obs_node_key(bool on) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  c.obs_node_key = on;
  MqttFeed::get().setConfig(c);
}
bool meshsyd_feed_shared() { return meshsyd::shared(MqttFeed::get().config()); }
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
// One connection: 0 off, 1 connecting, 2 up, 3 error. All: the best of the two that are on, so a refused
// feed login doesn't turn the chip red while the observer works (and the other way round).
static int one_state(bool obs) {
  meshsyd::FeedConfig c = MqttFeed::get().config();
  if (obs ? !c.observe || c.obs_server.empty() : !c.on || c.server.empty()) return 0;
  std::string s = MqttFeed::get().status(obs);
  if (s.rfind("Error", 0) == 0) return 3;
  if (s == "Wi-Fi is off") return 0;
  if (s == "Off" || s.rfind("Connecting", 0) == 0 || s.find("subscribing") != std::string::npos ||
      s.find("waiting") != std::string::npos || s.find("signing") != std::string::npos) return 1;
  return 2;
}
// Short, for the Settings row: an error first ("Feed error"), else "Connecting", else what's on ("Reading",
// "Observing", "Reading, observing"), or "Off"
void meshsyd_feed_short(char* buf, size_t n) {
  int a = one_state(false), b = one_state(true);
  if (a == 3 || b == 3) snprintf(buf, n, "%s", a == 3 && b == 3 ? "Errors" : a == 3 ? "Feed error" : "Observer error");
  else if (a == 1 || b == 1) snprintf(buf, n, "Connecting");
  else if (a || b) snprintf(buf, n, "%s", a && b ? "Reading, observing" : a ? "Reading" : "Observing");
  else snprintf(buf, n, "Off");
}
int meshsyd_feed_state() {
  int a = one_state(false), b = one_state(true);
  if (a == 2 || b == 2) return 2;
  if (a == 1 || b == 1) return 1;
  return a == 3 || b == 3 ? 3 : 0;
}
