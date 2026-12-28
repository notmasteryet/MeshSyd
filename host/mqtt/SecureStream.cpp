#include "SecureStream.h"
#ifdef __EMSCRIPTEN__
// Web build: the browser's own WebSocket (it does TLS). Only ws:// and wss:// exist there, and an https page may
// only open wss:// (or ws://localhost). Reads and the connect wait yield to the main loop (Coop.h).
#include "Coop.h"
#include <emscripten.h>
#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

namespace meshsyd {
namespace {
struct WsState { std::vector<uint8_t> in; int state = 0; std::string err; };   // state: 0 opening, 1 open, -1 closed
std::map<int, WsState> g_ws;
}

EM_JS(int, ws_open_js, (const char* url), {
  const M = Module;
  M.meshsydWs = M.meshsydWs || { next: 1, all: {} };
  const id = M.meshsydWs.next++;
  const ev = (state, bytes, text) => {
    let p = 0, n = 0;
    if (bytes && bytes.length) { n = bytes.length; p = _malloc(n); HEAPU8.set(bytes, p); }
    let t = 0;
    if (text) { const e = new TextEncoder().encode(text + '\0'); t = _malloc(e.length); HEAPU8.set(e, t); }
    M._meshsyd_ws_event(id, state, p, n, t);
    if (p) _free(p);
    if (t) _free(t);
  };
  let ws;
  try { ws = new WebSocket(UTF8ToString(url), ['mqtt']); }
  catch (e) { setTimeout(() => ev(-1, null, String(e && e.message || e)), 0); return id; }
  ws.binaryType = 'arraybuffer';
  ws.onopen = () => ev(1, null, null);
  ws.onmessage = (m) => ev(0, new Uint8Array(m.data), null);
  ws.onerror = () => ev(-1, null, 'connection failed');
  ws.onclose = (c) => { ev(-1, null, c.reason || ('closed (' + c.code + ')')); delete M.meshsydWs.all[id]; };
  M.meshsydWs.all[id] = ws;
  return id;
});
EM_JS(int, ws_send_js, (int id, const uint8_t* d, int n), {
  const ws = Module.meshsydWs && Module.meshsydWs.all[id];
  if (!ws || ws.readyState !== 1) return 0;
  ws.send(HEAPU8.slice(d, d + n));
  return 1;
});
EM_JS(void, ws_close_js, (int id), {
  const ws = Module.meshsydWs && Module.meshsydWs.all[id];
  if (ws) { try { ws.close(); } catch (e) {} delete Module.meshsydWs.all[id]; }
});

extern "C" EMSCRIPTEN_KEEPALIVE void meshsyd_ws_event(int id, int state, const uint8_t* d, int n, const char* text) {
  auto it = g_ws.find(id);
  if (it == g_ws.end()) return;   // closed on our side already
  WsState& w = it->second;
  if (n > 0) w.in.insert(w.in.end(), d, d + n);
  if (state == 1 && w.state == 0) w.state = 1;
  if (state < 0) { w.state = -1; if (w.err.empty() && text) w.err = text; }
}

class BrowserWs : public Transport {
public:
  explicit BrowserWs(int id) : _id(id) {}
  ~BrowserWs() override { ws_close_js(_id); g_ws.erase(_id); }
  bool write(const uint8_t* d, size_t n) override { return ws_send_js(_id, d, int(n)) != 0; }
  int read(uint8_t* b, size_t cap, int ms) override {
    double end = emscripten_get_now() + ms;
    for (;;) {
      WsState& w = g_ws[_id];
      if (!w.in.empty()) {
        size_t n = std::min(cap, w.in.size());
        memcpy(b, w.in.data(), n);
        w.in.erase(w.in.begin(), w.in.begin() + long(n));
        return int(n);
      }
      if (w.state < 0) return -1;
      if (ms <= 0 || emscripten_get_now() >= end) return 0;
      coopYield();
    }
  }
private:
  int _id;
};

Transport* openFeedTransport(const std::string& url, std::string* err, int timeout_ms) {
  std::string u = url;
  if (u.rfind("wss://", 0) != 0 && u.rfind("ws://", 0) != 0) {
    if (err) *err = "the browser needs wss:// (MQTT over WebSocket)";
    return nullptr;
  }
  size_t host = u.find("://") + 3;
  if (u.find('/', host) == std::string::npos) u += "/mqtt";   // the usual path, as on desktop
  int id = ws_open_js(u.c_str());
  g_ws[id];   // registers it: events for unknown ids are ignored
  BrowserWs* t = new BrowserWs(id);
  double end = emscripten_get_now() + timeout_ms;
  while (g_ws[id].state == 0 && emscripten_get_now() < end) coopYield();
  if (g_ws[id].state != 1) {
    if (err) *err = g_ws[id].state == 0 ? "timed out" : (g_ws[id].err.empty() ? "can't connect" : g_ws[id].err);
    delete t;
    return nullptr;
  }
  return t;
}
}  // namespace meshsyd
#else
#include <chrono>
#include <cstring>
#include <random>
#include <sys/stat.h>
#include <mbedtls/ssl.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/sha1.h>
#include <mbedtls/base64.h>
#ifdef ESP_PLATFORM
#include <esp_crt_bundle.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mutex>
#else
#include <psa/crypto.h>
#endif

namespace meshsyd {

#ifndef ESP_PLATFORM   // (the firmware has ESP-IDF's bundle of all public roots)
// Let's Encrypt roots (ISRG Root X1, X2), in case the system has no CA bundle we can read.
// SHA-256: X1 96:BC:EC:06:...:BD:DF:08:C6, X2 69:72:9B:8E:...:3C:CB:14:70 (letsencrypt.org/certs).
static const char kBuiltinRoots[] =
  "-----BEGIN CERTIFICATE-----\n"
  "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\n"
  "-----END CERTIFICATE-----\n"
  "-----BEGIN CERTIFICATE-----\n"
  "MIICGzCCAaGgAwIBAgIQQdKd0XLq7qeAwSxs6S+HUjAKBggqhkjOPQQDAzBPMQsw\n"
  "CQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJuZXQgU2VjdXJpdHkgUmVzZWFyY2gg\n"
  "R3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBYMjAeFw0yMDA5MDQwMDAwMDBaFw00\n"
  "MDA5MTcxNjAwMDBaME8xCzAJBgNVBAYTAlVTMSkwJwYDVQQKEyBJbnRlcm5ldCBT\n"
  "ZWN1cml0eSBSZXNlYXJjaCBHcm91cDEVMBMGA1UEAxMMSVNSRyBSb290IFgyMHYw\n"
  "EAYHKoZIzj0CAQYFK4EEACIDYgAEzZvVn4CDCuwJSvMWSj5cz3es3mcFDR0HttwW\n"
  "+1qLFNvicWDEukWVEYmO6gbf9yoWHKS5xcUy4APgHoIYOIvXRdgKam7mAHf7AlF9\n"
  "ItgKbppbd9/w+kHsOdx1ymgHDB/qo0IwQDAOBgNVHQ8BAf8EBAMCAQYwDwYDVR0T\n"
  "AQH/BAUwAwEB/zAdBgNVHQ4EFgQUfEKWrt5LSDv6kviejM9ti6lyN5UwCgYIKoZI\n"
  "zj0EAwMDaAAwZQIwe3lORlCEwkSHRhtFcP9Ymd70/aTSVaYgLXTWNLxBo1BfASdW\n"
  "tL4ndQavEi51mI38AjEAi/V3bNTIZargCyzuFJ0nN6T5U6VR5CmD1/iQMVtCnwr1\n"
  "/q4AaOeMSQ+2b1tbFfLn\n"
  "-----END CERTIFICATE-----\n";
#endif

struct TlsSocket::Impl {
  TcpSocket tcp;
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_x509_crt ca;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  bool up = false;
  Impl() {
    mbedtls_ssl_init(&ssl); mbedtls_ssl_config_init(&conf); mbedtls_x509_crt_init(&ca);
    mbedtls_entropy_init(&entropy); mbedtls_ctr_drbg_init(&drbg);
  }
  ~Impl() {
    if (up) mbedtls_ssl_close_notify(&ssl);
    mbedtls_ssl_free(&ssl); mbedtls_ssl_config_free(&conf); mbedtls_x509_crt_free(&ca);
    mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
  }
};

// BIO: the TcpSocket (non-blocking fd behind poll), with mbedTLS's read timeout
static int bio_send(void* ctx, const unsigned char* buf, size_t len) {
  return static_cast<TcpSocket*>(ctx)->write(buf, len) ? int(len) : MBEDTLS_ERR_NET_SEND_FAILED;
}
static int bio_recv_timeout(void* ctx, unsigned char* buf, size_t len, uint32_t timeout) {
  int n = static_cast<TcpSocket*>(ctx)->read(buf, len, timeout ? int(timeout) : 1000);
  if (n == 0) return MBEDTLS_ERR_SSL_TIMEOUT;
  if (n < 0) return MBEDTLS_ERR_NET_CONN_RESET;
  return n;
}

static std::string tls_err(int rc) { char b[120]; mbedtls_strerror(rc, b, sizeof(b)); return b; }

#ifndef ESP_PLATFORM
static int load_system_roots(mbedtls_x509_crt* ca) {
  int ok = 0;
  struct stat st;
  static const char* files[] = { "/etc/ssl/cert.pem", "/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt" };
  for (const char* f : files) if (stat(f, &st) == 0 && mbedtls_x509_crt_parse_file(ca, f) >= 0) ok++;
  static const char* dirs[] = { "/system/etc/security/cacerts", "/apex/com.android.conscrypt/cacerts" };   // Android
  for (const char* d : dirs) if (stat(d, &st) == 0 && mbedtls_x509_crt_parse_path(ca, d) >= 0) ok++;
  return ok;
}
#endif

TlsSocket::TlsSocket() : _p(new Impl) {}
TlsSocket::~TlsSocket() = default;

bool TlsSocket::open(const std::string& host, int port, std::string* err, int timeout_ms) {
#ifndef ESP_PLATFORM
  static bool psa = psa_crypto_init() == PSA_SUCCESS;   // TLS 1.3 needs PSA crypto
  if (!psa) { if (err) *err = "TLS: crypto init failed"; return false; }
#endif
  if (!_p->tcp.open(host, port, err, timeout_ms)) return false;
  Impl& p = *_p;
  int rc = mbedtls_ctr_drbg_seed(&p.drbg, mbedtls_entropy_func, &p.entropy, (const unsigned char*)"meshsyd", 7);
  if (rc == 0) rc = mbedtls_ssl_config_defaults(&p.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
  if (rc) { if (err) *err = "TLS: " + tls_err(rc); return false; }
#ifdef ESP_PLATFORM
  esp_crt_bundle_attach(&p.conf);
#else
  load_system_roots(&p.ca);
  mbedtls_x509_crt_parse(&p.ca, (const unsigned char*)kBuiltinRoots, sizeof(kBuiltinRoots));
  mbedtls_ssl_conf_ca_chain(&p.conf, &p.ca, nullptr);
#endif
  mbedtls_ssl_conf_authmode(&p.conf, MBEDTLS_SSL_VERIFY_REQUIRED);
  mbedtls_ssl_conf_rng(&p.conf, mbedtls_ctr_drbg_random, &p.drbg);
  mbedtls_ssl_conf_read_timeout(&p.conf, uint32_t(timeout_ms));
  if ((rc = mbedtls_ssl_setup(&p.ssl, &p.conf)) || (rc = mbedtls_ssl_set_hostname(&p.ssl, host.c_str()))) {
    if (err) *err = "TLS: " + tls_err(rc); return false;
  }
  mbedtls_ssl_set_bio(&p.ssl, &p.tcp, bio_send, nullptr, bio_recv_timeout);
#ifdef ESP_PLATFORM   // seconds of arithmetic: one login at a time, and let the idle task (its watchdog) run between steps
  static std::mutex one;
  std::lock_guard<std::mutex> lk(one);
  while ((rc = mbedtls_ssl_handshake_step(&p.ssl)) != 0 || p.ssl.state != MBEDTLS_SSL_HANDSHAKE_OVER) {
    vTaskDelay(pdMS_TO_TICKS(20));
    if (rc == 0) continue;
#else
  while ((rc = mbedtls_ssl_handshake(&p.ssl)) != 0) {
#endif
    if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
    uint32_t v = mbedtls_ssl_get_verify_result(&p.ssl);
    if (err) {
      if (v && v != uint32_t(-1)) {
        char info[160]; mbedtls_x509_crt_verify_info(info, sizeof(info), "", v);
        std::string s = info; while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
        *err = host + ": certificate: " + s;
      } else *err = host + ": TLS: " + (rc == MBEDTLS_ERR_SSL_TIMEOUT ? std::string("timed out") : tls_err(rc));
    }
    return false;
  }
  p.up = true;
  return true;
}

bool TlsSocket::write(const uint8_t* data, size_t len) {
  if (!_p->up) return false;
  while (len) {
    int n = mbedtls_ssl_write(&_p->ssl, data, len);
    if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
    if (n <= 0) return false;
    data += n; len -= size_t(n);
  }
  return true;
}

int TlsSocket::read(uint8_t* buf, size_t cap, int timeout_ms) {
  if (!_p->up) return -1;
  mbedtls_ssl_conf_read_timeout(&_p->conf, uint32_t(timeout_ms > 0 ? timeout_ms : 1));
  int n = mbedtls_ssl_read(&_p->ssl, buf, cap);
  if (n > 0) return n;
  if (n == MBEDTLS_ERR_SSL_TIMEOUT || n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) return 0;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
  if (n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) return 0;   // TLS 1.3: not data
#endif
  return -1;   // close notify (0), reset, or a TLS error
}

// ---- WebSocket ----
bool WsStream::handshake(const std::string& host, const std::string& path, std::string* err, int timeout_ms) {
  uint8_t nonce[16];
  std::mt19937 rng((uint32_t)std::chrono::steady_clock::now().time_since_epoch().count() ^ (uint32_t)(uintptr_t)this);
  for (auto& b : nonce) b = uint8_t(rng());
  unsigned char key[32]; size_t kl = 0;
  mbedtls_base64_encode(key, sizeof(key), &kl, nonce, sizeof(nonce));
  std::string k((const char*)key, kl);
  std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Key: " + k + "\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: mqtt\r\n\r\n";
  if (!_u->write((const uint8_t*)req.data(), req.size())) { if (err) *err = "WebSocket: write failed"; return false; }
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  std::string resp;
  size_t hdr_end;
  while ((hdr_end = resp.find("\r\n\r\n")) == std::string::npos) {
    if (std::chrono::steady_clock::now() > end || resp.size() > 8192) { if (err) *err = "WebSocket: no answer"; return false; }
    uint8_t b[1024];
    int n = _u->read(b, sizeof(b), 500);
    if (n < 0) { if (err) *err = "WebSocket: closed by the server"; return false; }
    resp.append((const char*)b, size_t(n));
  }
  std::string head = resp.substr(0, hdr_end);
  _raw.assign(resp.begin() + hdr_end + 4, resp.end());   // frames that came along
  if (head.compare(0, 12, "HTTP/1.1 101") != 0) {
    if (err) *err = "WebSocket: " + head.substr(0, head.find("\r\n"));
    return false;
  }
  // Sec-WebSocket-Accept = base64(sha1(key + GUID))
  std::string g = k + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  unsigned char sha[20], acc[40]; size_t al = 0;
#if MBEDTLS_VERSION_NUMBER < 0x03000000
  mbedtls_sha1_ret((const unsigned char*)g.data(), g.size(), sha);
#else
  mbedtls_sha1((const unsigned char*)g.data(), g.size(), sha);
#endif
  mbedtls_base64_encode(acc, sizeof(acc), &al, sha, sizeof(sha));
  std::string lower = head; for (auto& c : lower) c = char(tolower((unsigned char)c));
  size_t a = lower.find("sec-websocket-accept:");
  std::string got = a == std::string::npos ? "" : head.substr(a + 21, head.find("\r\n", a) - a - 21);
  while (!got.empty() && got[0] == ' ') got.erase(0, 1);
  while (!got.empty() && (got.back() == ' ' || got.back() == '\r')) got.pop_back();
  if (got != std::string((const char*)acc, al)) { if (err) *err = "WebSocket: bad handshake"; return false; }
  return true;
}

bool WsStream::sendFrame(uint8_t opcode, const uint8_t* data, size_t len) {
  std::vector<uint8_t> f;
  f.push_back(uint8_t(0x80 | opcode));
  if (len < 126) f.push_back(uint8_t(0x80 | len));
  else if (len < 65536) { f.push_back(0x80 | 126); f.push_back(uint8_t(len >> 8)); f.push_back(uint8_t(len)); }
  else { f.push_back(0x80 | 127); for (int i = 7; i >= 0; i--) f.push_back(uint8_t(uint64_t(len) >> (8 * i))); }
  static std::mt19937 rng((uint32_t)std::chrono::steady_clock::now().time_since_epoch().count());
  uint8_t m[4]; for (auto& b : m) b = uint8_t(rng());
  f.insert(f.end(), m, m + 4);
  for (size_t i = 0; i < len; i++) f.push_back(data[i] ^ m[i & 3]);   // client frames are masked
  return _u->write(f.data(), f.size());
}

bool WsStream::write(const uint8_t* data, size_t len) { return !_closed && sendFrame(0x2, data, len); }

int WsStream::read(uint8_t* buf, size_t cap, int timeout_ms) {
  for (;;) {
    if (!_data.empty()) {
      size_t n = std::min(cap, _data.size());
      memcpy(buf, _data.data(), n);
      _data.erase(_data.begin(), _data.begin() + n);
      return int(n);
    }
    if (_closed) return -1;
    // a whole frame in _raw?
    if (_raw.size() >= 2) {
      uint8_t op = _raw[0] & 0x0F; bool masked = _raw[1] & 0x80;
      uint64_t len = _raw[1] & 0x7F; size_t i = 2;
      if (len == 126) { if (_raw.size() < 4) goto more; len = (uint64_t(_raw[2]) << 8) | _raw[3]; i = 4; }
      else if (len == 127) { if (_raw.size() < 10) goto more; len = 0; for (int k = 0; k < 8; k++) len = (len << 8) | _raw[2 + k]; i = 10; }
      if (len > (1u << 20)) { _closed = true; return -1; }   // nothing an observer sends is this big
      if (_raw.size() < i + (masked ? 4 : 0) + len) goto more;
      uint8_t mk[4] = { 0, 0, 0, 0 };
      if (masked) { memcpy(mk, &_raw[i], 4); i += 4; }
      std::vector<uint8_t> pl(_raw.begin() + i, _raw.begin() + i + size_t(len));
      if (masked) for (size_t k = 0; k < pl.size(); k++) pl[k] ^= mk[k & 3];
      _raw.erase(_raw.begin(), _raw.begin() + i + size_t(len));
      if (op == 0x0 || op == 0x1 || op == 0x2) _data.insert(_data.end(), pl.begin(), pl.end());
      else if (op == 0x9) sendFrame(0xA, pl.data(), pl.size());   // ping -> pong
      else if (op == 0x8) { _closed = true; return -1; }        // close
      continue;
    }
  more:
    uint8_t b[2048];
    int n = _u->read(b, sizeof(b), timeout_ms);
    if (n <= 0) return n;
    _raw.insert(_raw.end(), b, b + n);
    timeout_ms = 0;   // got something: only drain what's there now
  }
}

Transport* openFeedTransport(const std::string& url, std::string* err, int timeout_ms) {
  std::string u = url, scheme;
  size_t s = u.find("://");
  if (s != std::string::npos) { scheme = u.substr(0, s); u = u.substr(s + 3); for (auto& c : scheme) c = char(tolower((unsigned char)c)); }
  bool ws = scheme == "ws" || scheme == "wss", tls = scheme == "wss" || scheme == "mqtts" || scheme == "ssl";
  if (!scheme.empty() && !ws && !tls && scheme != "mqtt" && scheme != "tcp") { if (err) *err = "unknown scheme " + scheme + "://"; return nullptr; }
  std::string path = ws ? "/mqtt" : "";
  size_t sl = u.find('/');
  if (sl != std::string::npos) { if (ws) path = u.substr(sl); u = u.substr(0, sl); }
  int port = ws ? (tls ? 443 : 80) : (tls ? 8883 : 1883);
  std::string host = u;
  size_t c = u.rfind(':');
  if (c != std::string::npos && u.find(']') == std::string::npos) { port = atoi(u.c_str() + c + 1); host = u.substr(0, c); }
  Transport* t = nullptr;
  if (tls) {
    auto* x = new TlsSocket();
    if (!x->open(host, port, err, timeout_ms)) { delete x; return nullptr; }
    t = x;
  } else {
    auto* x = new TcpSocket();
    if (!x->open(host, port, err, timeout_ms)) { delete x; return nullptr; }
    t = x;
  }
  if (!ws) return t;
  auto* w = new WsStream(t);
  if (!w->handshake(host, path, err, timeout_ms)) { if (err) *err = host + ": " + *err; delete w; return nullptr; }
  return w;
}

}  // namespace meshsyd
#endif  // __EMSCRIPTEN__
