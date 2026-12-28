// Host implementations: MyMesh bridge over the companion client, clock/board/radio shims,
// Arduino/SPIFFS stand-ins, SHA-256.
#include <algorithm>
#include <chrono>
#include <memory>
#include <cstdlib>
#include <ctime>
#include <random>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <Arduino.h>
#include <SPIFFS.h>
#include "MyMesh.h"
#include <helpers/CompanionNodePrefs.h>
#include "target.h"
#include "MqttFeed.h"
#include <mbedtls/base64.h>
#include "meshsyd_ui.h"   // MESHSYD_VERSION

using namespace meshsyd;

// =================================================================================================
// Arduino / ESP stand-ins
HostESP ESP;
HostSerial Serial;
HostFS SPIFFS;
static const auto g_t0 = std::chrono::steady_clock::now();
extern "C" uint32_t millis(void) {
  return uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_t0).count());
}
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
extern "C" void delay(uint32_t ms) { emscripten_sleep(ms); }   // yields to the browser (JSPI)
#else
extern "C" void delay(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#endif
static std::mt19937& rng() { static std::mt19937 g{ std::random_device{}() }; return g; }
extern "C" uint32_t esp_random(void) { return rng()(); }
extern "C" void esp_fill_random(void* buf, size_t len) {
  std::random_device rd;   // keys for new channels: use the OS entropy source
  auto* p = (uint8_t*)buf;
  for (size_t i = 0; i < len; i++) p[i] = uint8_t(rd());
}

std::string HostFS::full(const char* path) {
  const char* home = getenv("MESHSYD_HOME");
  std::string dir = home ? home : std::string(getenv("HOME") ? getenv("HOME") : ".") + "/.meshsyd";
  mkdir(dir.c_str(), 0700);
  return dir + (path[0] == '/' ? "" : "/") + path;
}
File HostFS::open(const char* path, const char* mode) {
  std::string m = mode;
  if (m.find('b') == std::string::npos) m += 'b';
  return File(fopen(full(path).c_str(), m.c_str()));
}
bool HostFS::exists(const char* path) { struct stat st; return stat(full(path).c_str(), &st) == 0; }
bool HostFS::remove(const char* path) { return ::remove(full(path).c_str()) == 0; }

// =================================================================================================
// SHA-256 (FIPS 180-4), small and dependency-free
namespace {
struct Sha256 {
  uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
  uint8_t buf[64]; size_t blen = 0; uint64_t total = 0;
  static uint32_t r(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
  void block(const uint8_t* p) {
    static const uint32_t k[64] = {
      0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
      0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
      0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
      0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
      0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = uint32_t(p[4*i]) << 24 | uint32_t(p[4*i+1]) << 16 | uint32_t(p[4*i+2]) << 8 | p[4*i+3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = r(w[i-15], 7) ^ r(w[i-15], 18) ^ (w[i-15] >> 3), s1 = r(w[i-2], 17) ^ r(w[i-2], 19) ^ (w[i-2] >> 10);
      w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t t1 = hh + (r(e,6)^r(e,11)^r(e,25)) + ((e&f)^(~e&g)) + k[i] + w[i];
      uint32_t t2 = (r(a,2)^r(a,13)^r(a,22)) + ((a&b)^(a&c)^(b&c));
      hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
  }
  void update(const uint8_t* p, size_t n) {
    total += n;
    while (n--) { buf[blen++] = *p++; if (blen == 64) { block(buf); blen = 0; } }
  }
  void final(uint8_t out[32]) {
    uint64_t bits = total * 8;
    uint8_t pad = 0x80; update(&pad, 1);
    uint8_t z = 0; while (blen != 56) update(&z, 1);
    uint8_t len[8]; for (int i = 0; i < 8; i++) len[i] = uint8_t(bits >> (56 - 8 * i));
    update(len, 8);
    for (int i = 0; i < 8; i++) { out[4*i] = uint8_t(h[i] >> 24); out[4*i+1] = uint8_t(h[i] >> 16); out[4*i+2] = uint8_t(h[i] >> 8); out[4*i+3] = uint8_t(h[i]); }
  }
};
}  // namespace

void mesh::Utils::sha256(uint8_t* hash, size_t hash_len, const uint8_t* msg, int msg_len) {
  sha256(hash, hash_len, msg, msg_len, nullptr, 0);
}
void mesh::Utils::sha256(uint8_t* hash, size_t hash_len, const uint8_t* a, int a_len, const uint8_t* b, int b_len) {
  Sha256 s; uint8_t out[32];
  s.update(a, size_t(a_len));
  if (b && b_len > 0) s.update(b, size_t(b_len));
  s.final(out);
  memcpy(hash, out, hash_len < 32 ? hash_len : 32);
}

// =================================================================================================
// AES-128 (encrypt only) + HMAC-SHA256: to rebuild our own channel packets and recognise their repeats
namespace {
const uint8_t kSbox[256] = {
  0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
  0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
  0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
  0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
  0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
  0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
  0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
  0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16 };
uint8_t xt(uint8_t x) { return uint8_t((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
void aes128Encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
  uint8_t rk[176];
  memcpy(rk, key, 16);
  uint8_t rcon = 1;
  for (int i = 16; i < 176; i += 4) {
    uint8_t t[4] = { rk[i-4], rk[i-3], rk[i-2], rk[i-1] };
    if (i % 16 == 0) {
      uint8_t a = t[0];
      t[0] = uint8_t(kSbox[t[1]] ^ rcon); t[1] = kSbox[t[2]]; t[2] = kSbox[t[3]]; t[3] = kSbox[a];
      rcon = xt(rcon);
    }
    for (int j = 0; j < 4; j++) rk[i+j] = rk[i-16+j] ^ t[j];
  }
  uint8_t s[16];
  for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];
  for (int r = 1; r <= 10; r++) {
    uint8_t t[16];
    for (int i = 0; i < 16; i++) t[i] = kSbox[s[(i + 4 * (i % 4)) % 16]];   // SubBytes + ShiftRows (column-major)
    if (r < 10)
      for (int c = 0; c < 4; c++) {
        uint8_t* p = t + 4 * c; uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3], x = a0 ^ a1 ^ a2 ^ a3;
        p[0] ^= x ^ xt(a0 ^ a1); p[1] ^= x ^ xt(a1 ^ a2); p[2] ^= x ^ xt(a2 ^ a3); p[3] ^= x ^ xt(a3 ^ a0);
      }
    for (int i = 0; i < 16; i++) s[i] = t[i] ^ rk[16 * r + i];
  }
  memcpy(out, s, 16);
}
// FIPS-197 inverse cipher (for channel text from the MQTT feed)
void aes128Decrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
  static uint8_t inv[256]; static bool init = false;
  if (!init) { for (int i = 0; i < 256; i++) inv[kSbox[i]] = uint8_t(i); init = true; }
  uint8_t rk[176];
  memcpy(rk, key, 16);
  uint8_t rcon = 1;
  for (int i = 16; i < 176; i += 4) {
    uint8_t t[4] = { rk[i-4], rk[i-3], rk[i-2], rk[i-1] };
    if (i % 16 == 0) {
      uint8_t a = t[0];
      t[0] = uint8_t(kSbox[t[1]] ^ rcon); t[1] = kSbox[t[2]]; t[2] = kSbox[t[3]]; t[3] = kSbox[a];
      rcon = xt(rcon);
    }
    for (int j = 0; j < 4; j++) rk[i+j] = rk[i-16+j] ^ t[j];
  }
  auto mul = [](uint8_t a, uint8_t b) { uint8_t r = 0; while (b) { if (b & 1) r ^= a; a = xt(a); b >>= 1; } return r; };
  uint8_t s[16];
  for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[160 + i];
  for (int r = 9; r >= 0; r--) {
    uint8_t t[16];
    for (int i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = inv[s[i]];   // InvShiftRows + InvSubBytes
    for (int i = 0; i < 16; i++) t[i] ^= rk[16 * r + i];
    if (r > 0)
      for (int c = 0; c < 4; c++) {
        uint8_t* p = t + 4 * c; uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
        p[0] = mul(a0,14) ^ mul(a1,11) ^ mul(a2,13) ^ mul(a3,9);
        p[1] = mul(a0,9) ^ mul(a1,14) ^ mul(a2,11) ^ mul(a3,13);
        p[2] = mul(a0,13) ^ mul(a1,9) ^ mul(a2,14) ^ mul(a3,11);
        p[3] = mul(a0,11) ^ mul(a1,13) ^ mul(a2,9) ^ mul(a3,14);
      }
    memcpy(s, t, 16);
  }
  memcpy(out, s, 16);
}
void hmacSha256(const uint8_t* key, size_t klen, const uint8_t* msg, size_t n, uint8_t out[32]) {
  uint8_t k[64] = {};
  memcpy(k, key, klen > 64 ? 64 : klen);
  uint8_t pad[64];
  for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
  Sha256 in; in.update(pad, 64); in.update(msg, n); uint8_t ih[32]; in.final(ih);
  for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
  Sha256 o; o.update(pad, 64); o.update(ih, 32); o.final(out);
}
}  // namespace

int mesh::Utils::encryptThenMAC(const uint8_t* secret, uint8_t* dest, const uint8_t* src, int src_len) {
  int n = 0;
  for (int i = 0; i < src_len; i += 16) {
    uint8_t blk[16] = {};
    memcpy(blk, src + i, size_t(src_len - i < 16 ? src_len - i : 16));
    aes128Encrypt(secret, blk, dest + 2 + n); n += 16;
  }
  uint8_t mac[32];
  hmacSha256(secret, PUB_KEY_SIZE, dest + 2, size_t(n), mac);
  memcpy(dest, mac, 2);
  return n + 2;
}

int mesh::Utils::MACThenDecrypt(const uint8_t* secret, uint8_t* dest, const uint8_t* src, int src_len) {
  if (src_len <= 2 || (src_len - 2) % 16) return 0;
  uint8_t mac[32];
  hmacSha256(secret, PUB_KEY_SIZE, src + 2, size_t(src_len - 2), mac);
  if (mac[0] != src[0] || mac[1] != src[1]) return 0;
  for (int i = 2; i < src_len; i += 16) aes128Decrypt(secret, src + i, dest + i - 2);
  return src_len - 2;
}

// =================================================================================================
// Board / radio / clock
HostBoard board;
HostRadio radio_driver;
HostClock rtc_clock;
SensorManager sensors;
HostButton user_btn;
bool rtc_hw_trusted = true;

uint16_t HostBoard::getBattMilliVolts() { return the_mesh.battMilliVolts(); }
int HostRadio::getNoiseFloor() const { return the_mesh.noiseFloor(); }
float HostRadio::getLastRSSI() const { return the_mesh.lastRssi(); }
uint32_t HostClock::getCurrentTime() { return uint32_t(int64_t(time(nullptr)) + _offset); }
uint32_t HostClock::getCurrentTimeUnique() {
  uint32_t t = getCurrentTime();
  _last_unique = t > _last_unique ? t : _last_unique + 1;
  return _last_unique;
}
// Settings > Clock (+/- minutes, mesh time): this app's time follows, and the node is told
void HostClock::setCurrentTime(uint32_t t) { _offset = int64_t(t) - int64_t(time(nullptr)); the_mesh.setClock(t); }

// =================================================================================================
// MyMesh bridge
MyMesh::MyMesh(Client& c) : _c(c), _con(c.transport()) {
  memset(_contacts, 0, sizeof(_contacts));
  memset(_channels, 0, sizeof(_channels));
}

void MyMesh::toInfo(const Contact& c, ContactInfo& ci) {
  memset(&ci, 0, sizeof(ci));
  memcpy(ci.id.pub_key, c.pub.data(), PUB_KEY_SIZE);
  strncpy(ci.name, c.name.c_str(), sizeof(ci.name) - 1);
  ci.type = c.type; ci.flags = c.flags; ci.out_path_len = c.out_path_len;
  memcpy(ci.out_path, c.out_path.data(), MAX_PATH_SIZE);
  ci.last_advert_timestamp = c.last_advert; ci.lastmod = c.lastmod;
  ci.gps_lat = int32_t(c.lat * 1e6); ci.gps_lon = int32_t(c.lon * 1e6);
}

void MyMesh::upsert(const Contact& c, bool* is_new) {
  if (c.lastmod > _contacts_since) _contacts_since = c.lastmod;
  for (int i = 0; i < _num_contacts; i++)
    if (memcmp(_contacts[i].id.pub_key, c.pub.data(), PUB_KEY_SIZE) == 0) { toInfo(c, _contacts[i]); if (is_new) *is_new = false; return; }
  if (_num_contacts < MAX_CONTACTS) toInfo(c, _contacts[_num_contacts++]);
  if (is_new) *is_new = true;
}

void MyMesh::pump(int timeout_ms) {
  if (_offline) { if (timeout_ms > 0) delay(timeout_ms); return; }   // no link: commands already failed
  if (!_c.poll(timeout_ms)) _connected = false;
}

// ---- offline: a snapshot of what the node told us (contacts, channels + keys, name, radio) ----
// Raw structs of this build (sizes checked on load); next to the node's history in <home>/<id>/.
namespace {
struct SnapHdr { uint32_t magic; uint16_t ver, ci_size, ch_size, np_size; uint16_t n_contacts, n_channels; };
constexpr uint32_t kSnapMagic = 0x4D534E31;   // "MSN1"
}

std::vector<uint8_t> MyMesh::snapshot() const {
  std::vector<uint8_t> b;
  auto put = [&](const void* p, size_t n) { const uint8_t* q = (const uint8_t*)p; b.insert(b.end(), q, q + n); };
  auto puts = [&](const std::string& s) { uint16_t n = uint16_t(s.size() > 200 ? 200 : s.size()); put(&n, 2); put(s.data(), n); };
  SnapHdr h = { kSnapMagic, 1, uint16_t(sizeof(ContactInfo)), uint16_t(sizeof(ChannelDetails)), uint16_t(sizeof(NodePrefs)),
                uint16_t(_num_contacts), uint16_t(MAX_GROUP_CHANNELS) };
  put(&h, sizeof(h));
  put(_self_pub, PUB_KEY_SIZE);
  NodePrefs p; if (_prefs) p = *_prefs;
  put(&p, sizeof(p));
  uint8_t misc[3] = { uint8_t(_max_tx), uint8_t(_repeat), uint8_t(_c.device().path_hash_mode) };
  put(misc, sizeof(misc));
  put(_scope, sizeof(_scope));
  puts(_c.device().version); puts(_c.device().build_date); puts(_c.device().manufacturer);
  put(_contacts, sizeof(ContactInfo) * size_t(_num_contacts));
  for (int k = 0; k < MAX_GROUP_CHANNELS; k++) { uint8_t u = _chan_used[k]; put(&u, 1); put(&_channels[k], sizeof(ChannelDetails)); }
  return b;
}

void MyMesh::saveSnapshot() {
  if (_offline || !_prefs || !getenv("MESHSYD_HOME")) return;   // (MESHSYD_HOME is per node once main_sdl set it)
  std::vector<uint8_t> b = snapshot();
  if (b == _snap_last) return;
  std::string path = std::string(getenv("MESHSYD_HOME")) + "/node.snap", tmp = path + ".tmp";
  FILE* f = fopen(tmp.c_str(), "wb");   // holds channel keys: owner-only, like the rest of the folder
  if (!f) return;
  bool ok = fwrite(b.data(), 1, b.size(), f) == b.size();
  ok = fclose(f) == 0 && ok;
  if (ok && rename(tmp.c_str(), path.c_str()) == 0) { chmod(path.c_str(), 0600); _snap_last = std::move(b); }
  else remove(tmp.c_str());
}

static bool read_file(const std::string& path, std::vector<uint8_t>& out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  uint8_t buf[4096]; size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
  fclose(f);
  return true;
}

bool MyMesh::hasSnapshot(const std::string& dir, std::string* name) {
  std::vector<uint8_t> b;
  if (!read_file(dir + "/node.snap", b) || b.size() < sizeof(SnapHdr) + PUB_KEY_SIZE + sizeof(NodePrefs)) return false;
  SnapHdr h; memcpy(&h, b.data(), sizeof(h));
  if (h.magic != kSnapMagic || h.np_size != sizeof(NodePrefs)) return false;
  if (name) { NodePrefs p; memcpy(&p, b.data() + sizeof(h) + PUB_KEY_SIZE, sizeof(p)); p.node_name[sizeof(p.node_name) - 1] = 0; *name = p.node_name; }
  return true;
}

bool MyMesh::startOffline(const std::string& dir, NodePrefs* prefs, std::string* err) {
  std::vector<uint8_t> b;
  if (!read_file(dir + "/node.snap", b)) { if (err) *err = "no saved data for this node (connect to it once first)"; return false; }
  size_t i = 0;
  auto get = [&](void* p, size_t n) { if (i + n > b.size()) return false; memcpy(p, b.data() + i, n); i += n; return true; };
  auto gets = [&](std::string& s) { uint16_t n; if (!get(&n, 2) || i + n > b.size()) return false; s.assign((const char*)b.data() + i, n); i += n; return true; };
  SnapHdr h;
  uint8_t misc[3];
  NodePrefs p;
  bool ok = get(&h, sizeof(h)) && h.magic == kSnapMagic && h.ver == 1 && h.ci_size == sizeof(ContactInfo) &&
            h.ch_size == sizeof(ChannelDetails) && h.np_size == sizeof(NodePrefs) && h.n_contacts <= MAX_CONTACTS &&
            h.n_channels <= MAX_GROUP_CHANNELS &&
            get(_self_pub, PUB_KEY_SIZE) && get(&p, sizeof(p)) && get(misc, sizeof(misc)) && get(_scope, sizeof(_scope)) &&
            gets(_off_ver) && gets(_off_date) && gets(_off_dev) && get(_contacts, sizeof(ContactInfo) * h.n_contacts);
  for (int k = 0; ok && k < h.n_channels; k++) { uint8_t u = 0; ok = get(&u, 1) && get(&_channels[k], sizeof(ChannelDetails)); _chan_used[k] = u; }
  if (!ok) { if (err) *err = "the saved data for this node is from another version or damaged"; return false; }
  _scope[sizeof(_scope) - 1] = 0;
  p.node_name[sizeof(p.node_name) - 1] = 0;
  _num_contacts = h.n_contacts;
  _max_tx = int8_t(misc[0]); _repeat = misc[1] != 0; _off_phm = misc[2];
  _prefs = prefs;
  if (prefs) *prefs = p;
  _offline = true;
  _connected = true;   // the app runs (there's just no link)
  _gps_set = -1; _gps_fix = false;
  return true;
}

// Waiting for a reply: the callbacks get shared state, never references to locals. The Client's own timeout
// starts only when the command leaves its queue (behind polls), so a reply may come after we stopped waiting.
namespace { template <class T> struct Wait { bool done = false; int err = -1; T val{}; }; }

bool MyMesh::waitOk(std::function<void(Client::DoneCb)> send) {
  auto w = std::make_shared<Wait<int>>();
  send([w](int e) { w->err = e; w->done = true; });
  bool& done = w->done; int& err = w->err;
  uint32_t end = millis() + 7000;
  while (!done && _connected && millis() < end) pump(20);
  return done && err == 0;
}

int MyMesh::waitSent(std::function<void(Client::Cb<SentInfo>)> send, uint32_t* ack, uint32_t& est_timeout) {
  auto w = std::make_shared<Wait<SentInfo>>();
  send([w](const SentInfo* s, int e) { if (!e && s) { w->val = *s; w->err = 0; } w->done = true; });
  uint32_t end = millis() + 7000;
  while (!w->done && _connected && millis() < end) pump(20);
  if (!w->done || w->err) return MSG_SEND_FAILED;
  const SentInfo& si = w->val;
  if (ack) *ack = si.ack;
  est_timeout = si.timeout_ms;
  return si.flood ? MSG_SEND_SENT_FLOOD : MSG_SEND_SENT_DIRECT;
}

// ---- repeater mode (USB console): see Console.h ----
bool MyMesh::startRepeater(NodePrefs* prefs) {
  std::string name, key, tx, repeat, phm, scope;
  _con.get("role", &_rpt_role);
  _con.get("name", &name);
  _con.get("public.key", &key);
  _con.get("tx", &tx);
  _con.get("repeat", &repeat);
  _con.get("path.hash.mode", &phm);
  _repeat = repeat != "off";
  _rpt_phm = phm.empty() ? 0 : uint8_t(atoi(phm.c_str()) % 3);
  _max_tx = 22;   // (the console doesn't say; the radio clamps to what it can)
  memset(_scope, 0, sizeof(_scope));
  if (_con.defaultScope(&scope)) snprintf(_scope, sizeof(_scope), "%s", scope.c_str());
  for (size_t i = 0; i < PUB_KEY_SIZE && 2 * i + 1 < key.size(); i++) _self_pub[i] = (uint8_t)strtoul(key.substr(2 * i, 2).c_str(), nullptr, 16);
  _prefs = prefs;
  if (prefs) {
    snprintf(prefs->node_name, sizeof(prefs->node_name), "%s", name.empty() ? "Repeater" : name.c_str());
    meshsyd::ConsoleRadio r;
    if (_con.radio(&r)) { prefs->freq = r.freq; prefs->bw = r.bw; prefs->sf = uint8_t(r.sf); prefs->cr = uint8_t(r.cr); }
    if (!tx.empty()) prefs->tx_power_dbm = int8_t(atoi(tx.c_str()));
  }
  _num_contacts = 0;
  _rpt = true;
  _offline = true;     // nothing goes to the companion side (pump, snapshots, commands)
  _connected = true;
  fprintf(stderr, "MeshSyd: repeater console: %s (%s, %s)\n", name.c_str(), _rpt_role.c_str(), _rpt_ver.c_str());
  return true;
}

bool MyMesh::start(const char* app_name, NodePrefs* prefs, std::string* err) {
  _prefs = prefs;
  _connected = true;
  _rpt = false; _offline = false;
  _gps_set = -1; _gps_fix = false; _next_vars = 0;   // a different node may have been connected before
  const bool console = _c.transport().mayBeConsole();
  if (console && _con.probe(500, &_rpt_ver)) return startRepeater(prefs);   // a repeater's USB console, not a companion
  if (_connected && _c.transport().setDtr(true)) {   // nRF52 (RAK, T114...): its USB console speaks only with DTR up
    delay(150);
    if (_con.probe(600, &_rpt_ver)) return startRepeater(prefs);
    _c.transport().setDtr(false);   // a companion: as before (DTR low)
  }
  if (!_connected) { if (err) *err = "the link closed"; return false; }
  SelfInfo self; bool ok = false;
  for (int attempt = 0; attempt < 4 && !ok; attempt++) {   // opening the port may reboot the node (~2 s)
    auto w = std::make_shared<Wait<SelfInfo>>();
    _c.connect(app_name, [w](const SelfInfo* s, int e) { if (!e && s) { w->val = *s; w->err = 0; } w->done = true; });
    uint32_t end = millis() + 7000;
    while (!w->done && _connected && millis() < end) pump(50);
    if (w->done && w->err == 0) { self = w->val; ok = true; }
    if (!_connected) break;
  }
  if (!ok && _connected && console && _con.probe(1500, &_rpt_ver)) return startRepeater(prefs);   // a console that was still booting
  if (!ok) {
    if (err) *err = _connected ? "the node did not answer (is it running MeshCore companion firmware?)"
                               : "the connection to the node dropped (pairing? try again)";
    _connected = false; return false;
  }
  memcpy(_self_pub, self.pub.data(), PUB_KEY_SIZE);
  _adv_lat = self.lat; _adv_lon = self.lon;
  _max_tx = int8_t(self.max_tx_power ? self.max_tx_power : 22);
  _app_name = app_name;
  _repeat = _c.device().repeat;
  _self_other[0] = self.multi_acks; _self_other[1] = self.loc_policy; _self_other[2] = self.telem_modes; _self_other[3] = self.manual_add;
  {
    auto w = std::make_shared<Wait<int>>();
    _c.getDefaultScope([this, w](const std::string* s, int e) {   // this: lives as long as the Client
      if (!e && s) { memset(_scope, 0, sizeof(_scope)); strncpy(_scope, s->c_str(), sizeof(_scope) - 1); }
      w->done = true;
    });
    uint32_t end = millis() + 3000;
    while (!w->done && _connected && millis() < end) pump(50);
  }
  if (prefs) {
    prefs->freq = float(self.freq_mhz); prefs->bw = float(self.bw_khz);
    prefs->sf = self.sf; prefs->cr = self.cr; prefs->tx_power_dbm = int8_t(self.tx_power);
    strncpy(prefs->node_name, self.name.c_str(), sizeof(prefs->node_name) - 1);
  }

  // pushes → queued UI events
  _c.events.onMessage = [this](const InMessage& m) {
    defer([this, m]() {
      if (!_listener) return;
      _pkt.snr = m.snr;
      _pkt.sent_ts = m.sender_ts;
      _pkt.direct = m.path_len == 0xFF;
      _pkt.path_len = _pkt.direct ? 0 : uint8_t(m.path_len & 63);
      if (m.channel) {
        int k = findChannelByIdx(m.chan_idx);
        if (k >= 0) { ChannelDetails cd = _channels[k]; _listener->onChannelMessageRecv(&_pkt, cd, m.text.c_str()); }
        else if (m.chan_idx < MAX_GROUP_CHANNELS) {   // a channel added on the node since we loaded the list (another app)
          _c.getChannel(m.chan_idx, [this, m](const Channel* ch, int e) {
            storeChannel(m.chan_idx, ch, e);
            defer([this, m]() {
              int k = findChannelByIdx(m.chan_idx);
              if (!_listener || k < 0) return;   // still nothing there: no chat to put it in
              _pkt.snr = m.snr; _pkt.sent_ts = m.sender_ts;
              _pkt.direct = m.path_len == 0xFF;
              _pkt.path_len = _pkt.direct ? 0 : uint8_t(m.path_len & 63);
              ChannelDetails cd = _channels[k];
              _listener->onChannelMessageRecv(&_pkt, cd, m.text.c_str());
            });
          });
        }
      } else {
        ContactInfo* ci = lookupContactByPubKey(m.pub_prefix.data(), 6);
        ContactInfo anon;
        if (!ci) { memset(&anon, 0, sizeof(anon)); memcpy(anon.id.pub_key, m.pub_prefix.data(), 6); strcpy(anon.name, "Unknown"); ci = &anon; }
        if (m.txt_type == TXT_TYPE_SIGNED_PLAIN) _listener->onRoomPost(&_pkt, *ci, m.signer.data(), m.sender_ts, m.text.c_str());
        else _listener->onMessageRecv(&_pkt, *ci, m.txt_type, m.sender_ts, m.text.c_str());
      }
    });
  };
  // The node reports a learned path (PATH_UPDATED) just before the ACK it came with: hold the ACK until the
  // contacts are refreshed, so the UI sees the route the message took.
  _c.events.onSendConfirmed = [this](uint32_t ack, uint32_t) {
    auto f = [this, ack]() { if (_listener) _listener->onACKRecv(ack); };
    if (_refresh_pending) _after_refresh.push_back(f); else defer(f);
  };
  // its contact table was full and auto-add overwrote the oldest contact: drop ours too
  _c.events.onContactDeleted = [this](const PubKey& k) { defer([this, k]() { forget(k.data()); }); };
  _c.events.onContactsFull = []() { fprintf(stderr, "MeshSyd: the node's contact table is full\n"); };
  _c.events.onNewContact = [this](const Contact& c) {
    bool is_new = true;
    upsert(c, &is_new);
    defer([this, c, is_new]() {
      ContactInfo* ci = lookupContactByPubKey(c.pub.data(), PUB_KEY_SIZE);
      if (ci && _listener) _listener->onDiscoveredContact(*ci, is_new, 0, nullptr);
    });
  };
  _c.events.onAdvert = [this](const PubKey&) { refreshContacts(); };
  _c.events.onPathUpdated = [this](const PubKey& k) { _path_updates.push_back(k); refreshContacts(); };
  _c.events.onBinaryResponse = [this](uint32_t tag, const uint8_t* data, size_t len) {
    std::vector<uint8_t> d(data, data + len);
    PubKey k = _req_pub;
    defer([this, tag, d, k]() {
      ContactInfo* ci = lookupContactByPubKey(k.data(), PUB_KEY_SIZE);
      if (ci && _listener) _listener->onUnhandledResponse(*ci, tag, d.data(), uint8_t(d.size() > 255 ? 255 : d.size()));
    });
  };
  _c.events.onDeviceSent = [this](uint8_t kind, const uint8_t* id6, uint32_t ts, const std::string& text) {
    std::array<uint8_t, 6> id; memcpy(id.data(), id6, 6);
    defer([this, kind, id, ts, text]() { if (_listener) _listener->onDeviceSent(kind, id.data(), ts, text.c_str()); });
  };
  _c.events.onConvRead = [this](uint8_t kind, const uint8_t* id6) {
    std::array<uint8_t, 6> id; memcpy(id.data(), id6, 6);
    defer([this, kind, id]() { if (_listener) _listener->onConvRead(kind, id.data()); });   // after the messages before it
  };
  _c.events.onLoginResult = [this](const uint8_t* prefix, bool ok2, uint8_t perms) {
    std::array<uint8_t, 6> p; memcpy(p.data(), prefix, 6);
    defer([this, p, ok2, perms]() {
      ContactInfo* ci = lookupContactByPubKey(p.data(), 6);
      if (ci && _listener) _listener->onLoginResult(*ci, ok2, perms);
    });
  };
  _c.events.onStatusResponse = [this](const uint8_t* prefix, const uint8_t* data, size_t len) {
    std::array<uint8_t, 6> p; memcpy(p.data(), prefix, 6);
    std::vector<uint8_t> d(data, data + len);
    defer([this, p, d]() {
      ContactInfo* ci = lookupContactByPubKey(p.data(), 6);
      if (ci && _listener) _listener->onStatusResult(*ci, d.data(), uint8_t(d.size()));
    });
  };
  _c.events.onRawRx = [this](int8_t snr4, int8_t rssi, const uint8_t* raw, size_t len) { onRawRx(snr4, rssi, raw, len); };
  _c.events.onTrace = [this](uint32_t tag, uint32_t auth, uint8_t flags, uint8_t path_len, const uint8_t* hashes,
                             const int8_t* snrs, int8_t final_snr4) {
    std::vector<uint8_t> h(hashes, hashes + path_len);
    std::vector<uint8_t> s((const uint8_t*)snrs, (const uint8_t*)snrs + (path_len >> (flags & 3)));
    defer([this, tag, auth, flags, path_len, h, s, final_snr4]() {
      _pkt.snr = final_snr4 / 4.0f;
      if (_listener) _listener->onTraceRecv(&_pkt, tag, auth, flags, s.data(), h.data(), path_len);
    });
  };

  // initial data
  auto wc = std::make_shared<Wait<int>>();
  _c.getContacts([this, wc](const std::vector<Contact>* l, int) { if (l) for (auto& c : *l) upsert(c, nullptr); wc->done = true; });
  uint32_t end = millis() + 20000;
  while (!wc->done && _connected && millis() < end) pump(20);
  loadChannels();
  _c.setTime(uint32_t(time(nullptr)), nullptr);   // node clock from the computer (refused if it would go back)
  _c.syncMessages();
  return _connected;
}

void MyMesh::storeChannel(int i, const meshsyd::Channel* ch, int e) {
  if (i < 0 || i >= MAX_GROUP_CHANNELS) return;
  _chan_used[i] = !e && ch && !ch->name.empty();
  memset(&_channels[i], 0, sizeof(_channels[i]));
  if (!_chan_used[i]) return;
  strncpy(_channels[i].name, ch->name.c_str(), sizeof(_channels[i].name) - 1);
  memcpy(_channels[i].channel.secret, ch->secret.data(), 16);
  mesh::Utils::sha256(_channels[i].channel.hash, PATH_HASH_SIZE, _channels[i].channel.secret, 16);
}

void MyMesh::loadChannels() {
  int n = _c.device().max_channels ? _c.device().max_channels : MAX_GROUP_CHANNELS;
  if (n > MAX_GROUP_CHANNELS) n = MAX_GROUP_CHANNELS;
  auto left = std::make_shared<int>(n);   // shared: a late answer after the timeout must not dangle
  for (int i = 0; i < n; i++) {
    _c.getChannel(uint8_t(i), [this, i, left](const Channel* ch, int e) {
      (*left)--;
      storeChannel(i, ch, e);
    });
  }
  uint32_t end = millis() + 15000;
  while (*left > 0 && _connected && millis() < end) pump(20);
}

void MyMesh::refreshContacts() {
  if (_refresh_pending) { _refresh_again = true; return; }
  _refresh_pending = true;
  _c.getContacts([this](const std::vector<Contact>* l, int) {
    _refresh_pending = false;
    if (l) for (auto& c : *l) {
      bool is_new = false;
      upsert(c, &is_new);
      PubKey k = c.pub;
      defer([this, k, is_new]() {
        ContactInfo* ci = lookupContactByPubKey(k.data(), PUB_KEY_SIZE);
        if (ci && _listener) _listener->onDiscoveredContact(*ci, is_new, 0, nullptr);
      });
    }
    if (_refresh_again) { _refresh_again = false; refreshContacts(); return; }   // keep the rest for that one
    for (auto& k : _path_updates)
      defer([this, k]() {
        ContactInfo* ci = lookupContactByPubKey(k.data(), PUB_KEY_SIZE);
        if (ci && _listener) _listener->onPathUpdated(*ci);
      });
    _path_updates.clear();
    for (auto& f : _after_refresh) defer(std::move(f));
    _after_refresh.clear();
  }, _contacts_since);
}

void MyMesh::loop() {
  pump(0);
  for (meshsyd::FeedPacket fp; meshsyd::MqttFeed::get().take(fp); )
    onFeedPacket(fp.raw.data(), fp.raw.size(), fp.origin, fp.origin_id, fp.has_sig ? int8_t(std::max(-128.f, std::min(127.f, fp.snr * 4))) : int8_t(-128),
                 fp.has_sig ? int8_t(std::max(-128, std::min(0, fp.rssi))) : int8_t(0));
  uint32_t now = millis();
  if (_offline) {   // nothing to poll; the feed's events still run
    while (!_events.empty()) { auto f = std::move(_events.front()); _events.pop_front(); f(); }
    return;
  }
  if (now >= _next_snap) { _next_snap = now + 30000; saveSnapshot(); }   // first right after connecting
  if (_connected && _prefs && now >= _next_ident) {   // who the MQTT observer publishes as
    _next_ident = now + 5000;
    meshsyd::ObsIdentity id;
    static const char* HX = "0123456789ABCDEF";
    for (int k = 0; k < PUB_KEY_SIZE; k++) { id.id += HX[_self_pub[k] >> 4]; id.id += HX[_self_pub[k] & 15]; }
    id.name = _prefs->node_name; id.model = uiDeviceName(); id.fw = uiFwVersion();
    char r[48]; snprintf(r, sizeof(r), "%g,%g,%u,%u", _prefs->freq, _prefs->bw, _prefs->sf, _prefs->cr);
    id.radio = r;
    meshsyd::MqttFeed::get().setIdentity(id);
  }
  // MQTT observer, node-key login: the node signs a MeshCore observer token (JWT: header.payload.signature-hex,
  // as MeshCore-observer's JWTHelper), so the private key never leaves the node. Valid 24 h; renewed by the feed.
  std::string tk_key, tk_aud;
  if (_connected && !_signing && meshsyd::MqttFeed::get().tokenWanted(&tk_key, &tk_aud)) {
    static const char* HDR = "eyJhbGciOiJFZDI1NTE5IiwidHlwIjoiSldUIn0";   // {"alg":"Ed25519","typ":"JWT"}
    uint32_t iat = uint32_t(time(nullptr)), exp = iat + 86400;
    std::string pl = "{\"publicKey\":\"" + tk_key + "\",\"aud\":\"" + tk_aud + "\",\"iat\":" + std::to_string(iat) +
                     ",\"exp\":" + std::to_string(exp) + ",\"client\":\"meshsyd/" MESHSYD_VERSION "\"}";
    unsigned char b64[512]; size_t bl = 0;
    mbedtls_base64_encode(b64, sizeof(b64), &bl, (const unsigned char*)pl.data(), pl.size());
    std::string p64((const char*)b64, bl);
    for (auto& ch : p64) ch = ch == '+' ? '-' : ch == '/' ? '_' : ch;
    while (!p64.empty() && p64.back() == '=') p64.pop_back();
    std::string signing = std::string(HDR) + "." + p64;
    _signing = true;
    _c.sign(std::vector<uint8_t>(signing.begin(), signing.end()), [this, signing, tk_key, exp](const std::array<uint8_t, 64>* sg, int err) {
      _signing = false;
      if (!sg) { meshsyd::MqttFeed::get().tokenFailed("the node didn't sign (" + std::to_string(err) + ")"); return; }
      static const char* HX = "0123456789ABCDEF";
      std::string t = signing + ".";
      for (uint8_t b : *sg) { t += HX[b >> 4]; t += HX[b & 15]; }
      meshsyd::MqttFeed::get().setToken(tk_key, t, exp);
    });
  }
  if (_connected && now >= _next_stats) {
    _next_stats = now + 2000;
    _c.getRadioStats([this](const RadioStats* s, int e) { if (!e && s) { _noise = s->noise_floor; _rssi = float(s->last_rssi); } });
  }
  if (_connected && now >= _next_mem) {   // MeshSyd firmware's heap, for About (stock firmware: an error, no row)
    _next_mem = now + 30000;
    _c.getMemStats([this](const MemStats* s, int e) {
      _mem_ok = !e && s;
      if (_mem_ok) { _mem[0] = s->free; _mem[1] = s->min_free; _mem[2] = s->largest; }
    });
  }
  if (_connected && now >= _next_batt) {
    _next_batt = now + 60000;
    _c.getBattery([this](const uint16_t* mv, int e) { if (!e && mv) _batt_mv = *mv; });
  }
  if (_connected && now >= _next_vars) {   // does it have a GPS, is it on (it can change from another app)
    _next_vars = now + 60000;
    _c.getCustomVars([this](const std::string* v, int e) {
      if (e || !v) return;
      std::string s = "," + *v + ",";
      size_t i = s.find(",gps:");
      int8_t was = _gps_set;
      _gps_set = i == std::string::npos ? -1 : s[i + 5] == '1' ? 1 : 0;
      if (_gps_set != 1) _gps_fix = false;
      if (_gps_set == 1 && was != 1) _next_gps = 0;   // just turned on: ask now
    });
  }
  if (_connected && _gps_set == 1 && now >= _next_gps) {   // local to the node: nothing is transmitted
    _next_gps = now + 10000;
    _c.getSelfTelemetry([this](const SelfTelemetry* t, int e) {
      if (e || !t) return;
      _gps_fix = t->has_gps && (t->lat != 0 || t->lon != 0);   // before a first fix it reports 0, 0
      if (_gps_fix) { _gps_lat = t->lat; _gps_lon = t->lon; _gps_alt = t->alt; _gps_ms = millis(); }
    });
  }
  while (!_events.empty()) {
    auto f = std::move(_events.front());
    _events.pop_front();
    f();
  }
}

bool MyMesh::uiSetGps(bool on) {
  if (_gps_set < 0) return false;
  if (!waitOk([&](Client::DoneCb cb) { _c.setCustomVar("gps", on ? "1" : "0", cb); })) return false;
  _gps_set = on ? 1 : 0;
  _gps_fix = false;
  _next_gps = 0;   // on: ask for a fix now
  _next_vars = millis() + 30000;
  return true;
}

int MyMesh::uiGps(double* lat, double* lon, double* alt, uint32_t* age_s) const {
  if (_gps_set < 0) return 0;
  if (_gps_set == 0) return 1;
  if (!_gps_fix) return 2;
  if (lat) *lat = _gps_lat;
  if (lon) *lon = _gps_lon;
  if (alt) *alt = _gps_alt;
  if (age_s) *age_s = (millis() - _gps_ms) / 1000;
  return 3;
}

bool MyMesh::uiSelfPos(double& lat, double& lon) const {
  if (_gps_fix) { lat = _gps_lat; lon = _gps_lon; return true; }
  if (_adv_lat != 0 || _adv_lon != 0) { lat = _adv_lat; lon = _adv_lon; return true; }
  return false;
}

bool MyMesh::getContactByIdx(int idx, ContactInfo& out) {
  int i = idx - MAX_ANON_CONTACTS;
  if (i < 0 || i >= _num_contacts) return false;
  out = _contacts[i];
  return true;
}

ContactInfo* MyMesh::lookupContactByPubKey(const uint8_t* key, int len) {
  for (int i = 0; i < _num_contacts; i++) if (memcmp(_contacts[i].id.pub_key, key, size_t(len)) == 0) return &_contacts[i];
  return nullptr;
}

int MyMesh::findChannelByIdx(int idx) { return idx >= 0 && idx < MAX_GROUP_CHANNELS && _chan_used[idx] ? idx : -1; }

bool MyMesh::getChannel(int idx, ChannelDetails& out) {
  if (idx < 0 || idx >= MAX_GROUP_CHANNELS) return false;
  out = _channels[idx];   // empty slots come back with an empty name, like the firmware
  return true;
}

const char* MyMesh::getNodeName() const { return _prefs ? _prefs->node_name : ""; }

void MyMesh::savePrefs() {
  if (_prefs) waitOk([&](Client::DoneCb cb) { _c.setAdvertName(_prefs->node_name, cb); });
}

void MyMesh::setClock(uint32_t epoch) { _c.setTime(epoch, nullptr); }

// The node routes a DM by the path it has stored for the contact. When the UI asks for another route for
// one message (to.out_path_len differs: zero-hop direct or flood), set it for this send and put the old
// path back. Pushes received meanwhile (e.g. a path learned from the ACK) are queued and applied after.
static void packet_id(uint8_t type, const uint8_t* pl, size_t n, uint8_t out[8]);   // (below)

bool MyMesh::applyPath(const ContactInfo& want) {
  if (want.out_path_len == OUT_PATH_UNKNOWN) return uiResetPath(want.id.pub_key);
  return uiSetPath(want.id.pub_key, want.out_path, want.out_path_len & 63, (want.out_path_len >> 6) + 1);
}

int MyMesh::sendMessage(const ContactInfo& to, uint32_t ts, uint8_t attempt, const char* text, uint32_t& expected_ack, uint32_t& est_timeout) {
  ContactInfo* cur = lookupContactByPubKey(to.id.pub_key, PUB_KEY_SIZE);
  bool swap = cur && cur != &to && cur->out_path_len != to.out_path_len;
  ContactInfo saved;
  if (swap) { saved = *cur; if (!applyPath(to)) return MSG_SEND_FAILED; }
  uint8_t pre[2] = { to.id.pub_key[0], _self_pub[0] };
  if (_track_type == PAYLOAD_TYPE_TXT_MSG) echoStart(nullptr, 0, pre);
  int rc = waitSent([&](Client::Cb<SentInfo> cb) { _c.sendText(to.id.pub_key, ts, attempt, text, cb); }, &expected_ack, est_timeout);
  if (swap) applyPath(saved);
  return rc;
}

bool MyMesh::sendGroupMessage(uint32_t ts, mesh::GroupChannel& ch, const char*, const char* text, int len) {
  int idx = -1;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++)
    if (_chan_used[i] && memcmp(_channels[i].channel.secret, ch.secret, 16) == 0) { idx = i; break; }
  if (idx < 0) return false;
  std::string t(text, size_t(len));
  if (_track_type == PAYLOAD_TYPE_GRP_TXT) {   // the node's packet: hash + MAC + AES(ts, 0, "<node name>: <text>")
    std::vector<uint8_t> plain(5);
    memcpy(plain.data(), &ts, 4); plain[4] = 0;
    std::string body = std::string(getNodeName()) + ": " + t;
    plain.insert(plain.end(), body.begin(), body.end());
    std::vector<uint8_t> pl(1 + 2 + plain.size() + 16);
    pl[0] = _channels[idx].channel.hash[0];
    int n = mesh::Utils::encryptThenMAC(_channels[idx].channel.secret, pl.data() + 1, plain.data(), int(plain.size()));
    uint32_t tag = _track_tag;
    echoStart(pl.data(), size_t(1 + n), nullptr);
    if (!waitOk([&](Client::DoneCb cb) { _c.sendChannelText(uint8_t(idx), ts, t, cb); })) return false;
    std::array<uint8_t, 8> id; packet_id(PAYLOAD_TYPE_GRP_TXT, pl.data(), size_t(1 + n), id.data());
    defer([this, tag, id]() { if (_listener && tag) _listener->onSentId(tag, id.data()); });
    return true;
  }
  return waitOk([&](Client::DoneCb cb) { _c.sendChannelText(uint8_t(idx), ts, t, cb); });
}

bool MyMesh::uiResetPath(const uint8_t* pub_key) {
  PubKey k; memcpy(k.data(), pub_key, PUB_KEY_SIZE);
  bool ok = waitOk([&](Client::DoneCb cb) { _c.resetPath(k, cb); });
  if (ok) if (ContactInfo* ci = lookupContactByPubKey(pub_key, PUB_KEY_SIZE)) ci->out_path_len = OUT_PATH_UNKNOWN;
  return ok;
}

int MyMesh::uiAddChannel(const char* name, const uint8_t* secret16) {
  int free_idx = -1;
  int n = _c.device().max_channels ? _c.device().max_channels : MAX_GROUP_CHANNELS;
  for (int i = 0; i < n && i < MAX_GROUP_CHANNELS; i++) {
    if (_chan_used[i] && memcmp(_channels[i].channel.secret, secret16, 16) == 0) return -2;
    if (!_chan_used[i] && free_idx < 0) free_idx = i;
  }
  if (free_idx < 0) return -1;
  if (!waitOk([&](Client::DoneCb cb) { _c.setChannel(uint8_t(free_idx), name, secret16, cb); })) return -1;
  ChannelDetails& c = _channels[free_idx];
  memset(&c, 0, sizeof(c));
  strncpy(c.name, name, sizeof(c.name) - 1);
  memcpy(c.channel.secret, secret16, 16);
  mesh::Utils::sha256(c.channel.hash, PATH_HASH_SIZE, c.channel.secret, 16);
  _chan_used[free_idx] = true;
  return free_idx;
}

bool MyMesh::uiRemoveChannel(int idx) {
  uint8_t zero[16] = {};
  if (!waitOk([&](Client::DoneCb cb) { _c.setChannel(uint8_t(idx), "", zero, cb); })) return false;
  memset(&_channels[idx], 0, sizeof(_channels[idx]));
  _chan_used[idx] = false;
  return true;
}

int MyMesh::uiAddContact(const char* name, const uint8_t* pub_key, uint8_t type) {
  if (lookupContactByPubKey(pub_key, PUB_KEY_SIZE)) return -1;
  Contact c;
  memcpy(c.pub.data(), pub_key, PUB_KEY_SIZE);
  c.name = name; c.type = type; c.out_path_len = OUT_PATH_UNKNOWN;
  c.lastmod = uint32_t(time(nullptr));
  if (!waitOk([&](Client::DoneCb cb) { _c.addUpdateContact(c, cb); })) return 0;
  upsert(c, nullptr);
  return 1;
}

bool MyMesh::uiAdvert(bool flood) {
  if (_track_type == PAYLOAD_TYPE_ADVERT) echoStart(nullptr, 0, nullptr);
  return waitOk([&](Client::DoneCb cb) { _c.sendAdvert(flood, cb); });
}

// MeshCore's packet hash (Packet::calculatePacketHash): SHA-256 of the type, then the payload; first 8 bytes.
static void packet_id(uint8_t type, const uint8_t* pl, size_t n, uint8_t out[8]) {
  std::vector<uint8_t> b(1 + n);
  b[0] = type; memcpy(b.data() + 1, pl, n);
  mesh::Utils::sha256(out, 8, b.data(), int(b.size()));
}

void MyMesh::echoStart(const uint8_t* payload, size_t len, const uint8_t* prefix2) {
  Echo& e = _echo[_echo_next];
  _echo_next = uint8_t((_echo_next + 1) % 6);
  e = Echo();
  e.tag = _track_tag; e.type = _track_type; e.since = millis();
  if (payload) e.payload.assign(payload, payload + len);
  if (prefix2) memcpy(e.prefix, prefix2, 2);
  _track_tag = 0; _track_type = 0;
}

// A packet from the MQTT feed (heard by another observer): channel text on a channel we have goes to the UI
// marked remote; it shows it dimmed unless our radio got it too. Nothing here is transmitted.
// Feed packets are display-only. Never transmit, re-flood, ACK or re-publish them, or pass them to
// MqttFeed::observe(): with "Act as observer" on, that could loop between the broker and the mesh (MqttFeed.h).
void MyMesh::onFeedPacket(const uint8_t* raw, size_t len, const std::string& origin, const std::string& origin_id,
                          int8_t snr4, int8_t rssi) {
  // Anyone who can publish to the broker controls these bytes: nothing longer than a real packet (and the
  // decrypt buffer below is sized for that).
  if (len < 2 || len > 255 || !_listener) return;
  uint8_t hdr = raw[0], route = hdr & 3, type = (hdr >> 2) & 15;
  {   // every packet: what this observer hears (the last hop), for "who hears this repeater"
    size_t o = (route == 0 || route == 3) ? 5 : 1;
    bool flood = route == 1 || route == 0;   // flood, or flood + transport codes
    if (o < len && flood && type != PAYLOAD_TYPE_TRACE) {
      uint8_t pl_len = raw[o];
      size_t pb = size_t(pl_len & 63) * size_t((pl_len >> 6) + 1);
      if (o + 1 + pb <= len && pb <= 64) {
        std::string pth((const char*)raw + o + 1, pb), ak;
        if (type == PAYLOAD_TYPE_ADVERT && !pb && o + 1 + 6 <= len) ak.assign((const char*)raw + o + 1, 6);   // advert: [pub key, ...]
        auto hx = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        uint8_t ok[6]; bool hk = origin_id.size() >= 12;   // its key's first 6 bytes
        for (int k = 0; hk && k < 6; k++) {
          int hi = hx(origin_id[2 * k]), lo = hx(origin_id[2 * k + 1]);
          if (hi < 0 || lo < 0) hk = false; else ok[k] = uint8_t(hi << 4 | lo);
        }
        std::string oks = hk ? std::string((const char*)ok, 6) : std::string();
        defer([this, origin, oks, pl_len, pth, ak, snr4, rssi]() {
          if (_listener) _listener->onFeedHeard(origin.c_str(), oks.empty() ? nullptr : (const uint8_t*)oks.data(), pl_len,
                                                (const uint8_t*)pth.data(), ak.empty() ? nullptr : (const uint8_t*)ak.data(),
                                                snr4, rssi, snr4 != -128);
        });
      }
    }
  }
  if (type == PAYLOAD_TYPE_TRACE && (route == ROUTE_TYPE_DIRECT || route == ROUTE_TYPE_TRANSPORT_DIRECT)) {
    // how far a trace got (the UI matches its own by tag)
    size_t o = route == ROUTE_TYPE_TRANSPORT_DIRECT ? 5 : 1;   // transport codes
    if (o >= len) return;
    uint8_t reached = raw[o++];   // trace: path = one SNR byte per hop so far
    if (reached >= MAX_PATH_SIZE || o + reached + 9 > len) return;
    const uint8_t* pl = raw + o + reached;
    uint32_t tag; memcpy(&tag, pl, 4);
    uint8_t flags = pl[8];
    std::string snrs((const char*)raw + o, reached), hashes((const char*)pl + 9, len - (o + reached + 9));
    uint8_t hsz = 1 << (flags & 3);
    if (hashes.size() > MAX_PATH_SIZE || size_t(reached) * hsz > hashes.size()) return;   // more hops than the path
    defer([this, tag, flags, snrs, hashes, origin]() {
      if (_listener) _listener->onTraceObserved(tag, flags, (const uint8_t*)hashes.data(), uint8_t(hashes.size()),
                                                (const int8_t*)snrs.data(), uint8_t(snrs.size()), origin.c_str());
    });
    return;
  }
  if (type != PAYLOAD_TYPE_GRP_TXT && type != PAYLOAD_TYPE_TXT_MSG && type != PAYLOAD_TYPE_ACK) return;
  size_t i = 1;
  if (route == 0 || route == 3) i += 4;
  if (i >= len) return;
  uint8_t path_len = raw[i++];
  const uint8_t* path = raw + i;
  size_t path_bytes = size_t(path_len & 63) * size_t((path_len >> 6) + 1);
  i += path_bytes;
  if (i + 4 > len) return;
  const uint8_t* pl = raw + i; size_t n = len - i;
  uint8_t h[4]; mesh::Utils::sha256(h, 4, pl, int(n));   // the same packet from several observers / paths
  uint32_t hv; memcpy(&hv, h, 4);
  hv ^= uint32_t(type) << 24;
  uint32_t ho = hv;   // + the observer
  for (char ch : origin) ho = ho * 31 + uint8_t(ch);
  for (uint32_t s : _feed_seen_o) if (s == ho) return;   // this observer, another path: once is enough
  bool first = true;
  for (uint32_t s : _feed_seen) if (s == hv) first = false;
  std::string pth((const char*)path, path_bytes > 64 ? 64 : path_bytes);
  std::array<uint8_t, 8> id; packet_id(type, pl, n, id.data());
  auto remote_pkt = [first, origin, path_len, pth, snr4, rssi, id](mesh::Packet& p) {
    p.remote = true; p.first = first;
    p.has_hash = true; memcpy(p.hash, id.data(), 8);
    snprintf(p.origin, sizeof(p.origin), "%s", origin.c_str());
    p.path_len = path_len; memcpy(p.path, pth.data(), pth.size());
    p.has_sig = snr4 != -128; p.snr = snr4 / 4.0f; p.rssi = rssi;
  };
  auto seen = [&]() {
    if (first) { _feed_seen[_feed_next] = hv; _feed_next = uint8_t((_feed_next + 1) % 32); }
    _feed_seen_o[_feed_next_o] = ho; _feed_next_o = uint8_t((_feed_next_o + 1) % 64);
  };
  if (type == PAYLOAD_TYPE_ACK) {   // [ack crc, 4]: one of ours, delivered? (the UI knows the crcs it waits for)
    uint32_t crc; memcpy(&crc, pl, 4);
    seen();
    defer([this, crc, remote_pkt]() { mesh::Packet p; remote_pkt(p); if (_listener) _listener->onFeedAck(crc, &p); });
    return;
  }
  if (type == PAYLOAD_TYPE_TXT_MSG) {   // [dest hash, src hash, MAC 2, ciphertext]
    if (pl[1] == _self_pub[0]) {   // from us: which tracked DM (newest first; the first copy fixes its bytes)
      uint32_t now = millis();
      for (int k = 0; k < 6; k++) {
        Echo& e = _echo[(_echo_next + 5 - k) % 6];
        if (!e.tag || e.type != PAYLOAD_TYPE_TXT_MSG || now - e.since > 120000 || e.prefix[0] != pl[0]) continue;
        if (e.payload.empty()) {   // this attempt's packet, first heard here: its ID
          e.payload.assign(pl, pl + n);
          uint32_t t = e.tag;
          defer([this, t, id]() { if (_listener) _listener->onSentId(t, id.data()); });
        } else if (e.payload.size() != n || memcmp(e.payload.data(), pl, n) != 0) continue;
        seen();
        uint32_t tag = e.tag;
        defer([this, tag, remote_pkt]() { mesh::Packet p; remote_pkt(p); if (_listener) _listener->onFeedEcho(tag, &p); });
        return;
      }
    }
    if (pl[0] == _self_pub[0]) {   // to us
      seen();
      uint8_t src = pl[1];
      defer([this, src, remote_pkt]() { mesh::Packet p; remote_pkt(p); if (_listener) _listener->onFeedDm(src, &p); });
    }
    return;
  }
  if (i + 1 + 2 + 16 > len) return;
  for (int k = 0; k < MAX_GROUP_CHANNELS; k++) {
    if (!_chan_used[k] || _channels[k].channel.hash[0] != pl[0]) continue;
    uint8_t plain[256];   // n <= 255 (checked above)
    if (n - 1 > sizeof(plain)) return;
    int m = mesh::Utils::MACThenDecrypt(_channels[k].channel.secret, plain, pl + 1, int(n - 1));
    if (m < 6) continue;   // another channel with the same 1-byte hash
    seen();
    if ((plain[4] >> 2) != 0) return;   // TXT_TYPE_PLAIN only
    plain[m < 255 ? m : 255] = 0;
    uint32_t ts; memcpy(&ts, plain, 4);
    std::string text((const char*)plain + 5);
    ChannelDetails cd = _channels[k];
    defer([this, cd, text, ts, remote_pkt]() mutable {
      mesh::Packet p; remote_pkt(p); p.sent_ts = ts;
      if (_listener) _listener->onChannelMessageRecv(&p, cd, text.c_str());
    });
    return;
  }
}

// A packet the node heard (raw): one of ours coming back from a repeater?
void MyMesh::onRawRx(int8_t snr4, int8_t rssi, const uint8_t* raw, size_t len) {
  if (len < 2) return;
  // the ONLY source of observer publications: what our radio heard on the air (never feed packets: MqttFeed.h)
  meshsyd::MqttFeed::get().observe(raw, len, snr4, rssi);   // no-op unless "Act as observer" is on
  uint8_t hdr = raw[0], route = hdr & 3, type = (hdr >> 2) & 15;
  size_t i = 1;
  if (route == 0 || route == 3) i += 4;   // transport codes
  if (i >= len) return;
  uint8_t path_len = raw[i++];
  size_t pb = size_t(path_len & 63) * size_t((path_len >> 6) + 1);
  if (i + pb >= len) return;
  const uint8_t* path = raw + i; i += pb;
  const uint8_t* pl = raw + i; size_t n = len - i;
  if (type == PAYLOAD_TYPE_ADVERT || type == PAYLOAD_TYPE_TRACE) {   // Activity: heard adverts and traces
    std::vector<uint8_t> p(path, path + pb), q(pl, pl + n);
    defer([this, type, path_len, p, q, snr4]() {
      if (_listener) _listener->onOverheard(type, path_len, p.data(), q.data(), q.size(), snr4);
    });
  }
  if (type == PAYLOAD_TYPE_TXT_MSG && n > 4 && pl[0] == _self_pub[0] && pl[1] != _self_pub[0]) {   // a DM to us
    std::array<uint8_t, 8> id; packet_id(type, pl, n, id.data());
    uint8_t src = pl[1];
    std::string pth((const char*)path, pb);
    defer([this, src, id, path_len, pth]() { if (_listener) _listener->onRxId(PAYLOAD_TYPE_TXT_MSG, src, 0, id.data(), path_len, (const uint8_t*)pth.data()); });
  } else if (type == PAYLOAD_TYPE_GRP_TXT && n > 1 + 2 + 16 && n <= 256) {   // a channel message: which, and its time
    for (int k = 0; k < MAX_GROUP_CHANNELS; k++) {
      if (!_chan_used[k] || _channels[k].channel.hash[0] != pl[0]) continue;
      uint8_t plain[256];
      int m = mesh::Utils::MACThenDecrypt(_channels[k].channel.secret, plain, pl + 1, int(n - 1));
      if (m < 6) continue;
      uint32_t sts; memcpy(&sts, plain, 4);
      std::array<uint8_t, 8> id; packet_id(type, pl, n, id.data());
      std::string pth((const char*)path, pb);
      defer([this, k, sts, id, path_len, pth]() {
        if (_listener) _listener->onRxId(PAYLOAD_TYPE_GRP_TXT, uint8_t(k), sts, id.data(), path_len, (const uint8_t*)pth.data());
      });
      break;
    }
  }
  uint32_t now = millis();
  for (auto& e : _echo) {
    if (!e.tag || e.type != type || now - e.since > 120000) continue;
    if (e.payload.empty()) {   // first one heard: DM by its hashes, advert by our key
      if (type == PAYLOAD_TYPE_TXT_MSG && !(n > 2 && pl[0] == e.prefix[0] && pl[1] == e.prefix[1])) continue;
      if (type == PAYLOAD_TYPE_ADVERT && !(n > PUB_KEY_SIZE && memcmp(pl, _self_pub, PUB_KEY_SIZE) == 0)) continue;
      e.payload.assign(pl, pl + n);
      if (type == PAYLOAD_TYPE_TXT_MSG) {   // this DM attempt's packet: its ID
        std::array<uint8_t, 8> id; packet_id(type, pl, n, id.data());
        uint32_t t = e.tag;
        defer([this, t, id]() { if (_listener) _listener->onSentId(t, id.data()); });
      }
    } else if (e.payload.size() != n || memcmp(e.payload.data(), pl, n) != 0) continue;
    if (e.count < 255) e.count++;
    uint32_t tag = e.tag; uint8_t cnt = e.count;
    std::vector<uint8_t> p(path, path + pb);
    defer([this, tag, cnt, snr4, rssi, path_len, p]() {
      _pkt.snr = snr4 / 4.0f; _pkt.rssi = rssi; _pkt.direct = false; _pkt.path_len = path_len;
      memcpy(_pkt.path, p.data(), p.size() < sizeof(_pkt.path) ? p.size() : sizeof(_pkt.path));
      if (_listener) { _listener->onEchoPacket(tag, &_pkt); _listener->onEchoHeard(tag, cnt); }
    });
    break;
  }
}

bool MyMesh::uiSetPath(const uint8_t* pub_key, const uint8_t* path, uint8_t hops, uint8_t hash_size) {
  ContactInfo* ci = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
  if (!ci || hops * hash_size > MAX_PATH_SIZE || hash_size < 1 || hash_size > 4) return false;
  Contact c;
  memcpy(c.pub.data(), ci->id.pub_key, PUB_KEY_SIZE);
  c.name = ci->name; c.type = ci->type; c.flags = ci->flags;
  c.out_path_len = uint8_t(((hash_size - 1) << 6) | hops);
  memcpy(c.out_path.data(), path, size_t(hops * hash_size));
  c.last_advert = ci->last_advert_timestamp; c.lastmod = uint32_t(time(nullptr));
  c.lat = ci->gps_lat / 1e6; c.lon = ci->gps_lon / 1e6;
  if (!waitOk([&](Client::DoneCb cb) { _c.addUpdateContact(c, cb); })) return false;
  upsert(c, nullptr);
  return true;
}

bool MyMesh::uiSetTelemetryModes(uint8_t modes) {
  if (!_connected) return false;
  if (!waitOk([&](Client::DoneCb cb) { _c.setOtherParams(_self_other[3], modes, _self_other[1], _self_other[0], cb); })) return false;
  _self_other[2] = modes;
  return true;
}

// A contact's flags via CMD_ADD_UPDATE_CONTACT: bit 0 favourite, bits 1..3 telemetry permissions.
bool MyMesh::uiSetFavourite(const uint8_t* pub_key, bool fav) {
  ContactInfo* ci = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
  if (!ci) return false;
  return setContactFlags(ci, fav ? (ci->flags | 0x01) : (ci->flags & ~0x01));
}

bool MyMesh::uiSetContactPerms(const uint8_t* pub_key, uint8_t perms) {
  ContactInfo* ci = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
  if (!ci) return false;
  return setContactFlags(ci, (ci->flags & ~0x0E) | ((perms & 7) << 1));
}

bool MyMesh::setContactFlags(ContactInfo* ci, uint8_t flags) {
  Contact c;
  memcpy(c.pub.data(), ci->id.pub_key, PUB_KEY_SIZE);
  c.name = ci->name; c.type = ci->type;
  c.flags = flags;
  c.out_path_len = ci->out_path_len;
  memcpy(c.out_path.data(), ci->out_path, sizeof(ci->out_path) < c.out_path.size() ? sizeof(ci->out_path) : c.out_path.size());
  c.last_advert = ci->last_advert_timestamp; c.lastmod = ci->lastmod;
  c.lat = ci->gps_lat / 1e6; c.lon = ci->gps_lon / 1e6;
  if (!waitOk([&](Client::DoneCb cb) { _c.addUpdateContact(c, cb); })) return false;
  upsert(c, nullptr);
  return true;
}

bool MyMesh::uiRemoveContact(const uint8_t* pub_key) {
  PubKey k; memcpy(k.data(), pub_key, PUB_KEY_SIZE);
  if (!waitOk([&](Client::DoneCb cb) { _c.removeContact(k, cb); })) return false;
  forget(pub_key);
  return true;
}

void MyMesh::forget(const uint8_t* pub_key) {   // a contact the node no longer has
  for (int i = 0; i < _num_contacts; i++)
    if (memcmp(_contacts[i].id.pub_key, pub_key, PUB_KEY_SIZE) == 0) {
      memmove(&_contacts[i], &_contacts[i + 1], sizeof(ContactInfo) * size_t(_num_contacts - i - 1));
      _num_contacts--;
      return;
    }
}

bool MyMesh::uiSendTrace(const uint8_t* path, uint8_t path_len, uint8_t flags, uint32_t tag, uint32_t& est_timeout) {
  return waitSent([&](Client::Cb<SentInfo> cb) { _c.sendTrace(tag, 0, flags, path, path_len, cb); }, nullptr, est_timeout) != MSG_SEND_FAILED;
}

int MyMesh::uiSendLogin(const uint8_t* pub_key, const char* password, uint32_t& est_timeout) {
  PubKey k; memcpy(k.data(), pub_key, PUB_KEY_SIZE);
  return waitSent([&](Client::Cb<SentInfo> cb) { _c.sendLogin(k, password, cb); }, nullptr, est_timeout);
}

int MyMesh::uiSendStatusReq(const uint8_t* pub_key, uint32_t& est_timeout) {
  PubKey k; memcpy(k.data(), pub_key, PUB_KEY_SIZE);
  return waitSent([&](Client::Cb<SentInfo> cb) { _c.sendStatusReq(k, cb); }, nullptr, est_timeout);
}

int MyMesh::uiSendRequest(const uint8_t* pub_key, const uint8_t* data, uint8_t len, uint32_t& tag, uint32_t& est_timeout) {
  PubKey k; memcpy(k.data(), pub_key, PUB_KEY_SIZE);
  _req_pub = k;
  return waitSent([&](Client::Cb<SentInfo> cb) { _c.sendBinaryReq(k, data, len, cb); }, &tag, est_timeout);
}

bool MyMesh::uiSetDefaultScope(const char* name) {
  if (name[0] == '#') name++;
  size_t n = strlen(name);
  if (n >= sizeof(_scope)) return false;
  if (_rpt) {   // a repeater: its region table's default (made, flood allowed, when it isn't there yet)
    if (!_con.setDefaultScope(name, &_err)) return false;
    memset(_scope, 0, sizeof(_scope)); memcpy(_scope, name, n);
    return true;
  }
  uint8_t key[32] = {};
  if (n) {
    std::string tag = std::string("#") + name;
    mesh::Utils::sha256(key, 16, (const uint8_t*)tag.data(), (int)tag.size());
  }
  bool ok = waitOk([&](Client::DoneCb cb) { _c.setDefaultScope(name, key, cb); });
  if (ok) { memset(_scope, 0, sizeof(_scope)); memcpy(_scope, name, n); }
  return ok;
}

bool MyMesh::uiSetPathHashSize(uint8_t bytes) {
  if (_rpt) {
    if (bytes < 1 || bytes > 3 || !_con.setPathHashMode(bytes - 1, &_err)) return false;
    _rpt_phm = uint8_t(bytes - 1);
    return true;
  }
  if (_offline || bytes < 1 || bytes > 3) return false;
  if (!waitOk([&](Client::DoneCb cb) { _c.setPathHashMode(uint8_t(bytes - 1), cb); })) return false;
  _c.notePathHashMode(uint8_t(bytes - 1));
  return true;
}

bool MyMesh::uiSetRepeat(bool en) {
  if (_rpt) {
    if (!_con.setRepeat(en, &_err)) return false;
    _repeat = en;
    return true;
  }
  if (!_prefs) return false;
  bool ok = waitOk([&](Client::DoneCb cb) {
    _c.setRadioParams(uint32_t(_prefs->freq * 1000 + 0.5f), uint32_t(_prefs->bw * 1000 + 0.5f), _prefs->sf, _prefs->cr, en, cb);
  });
  if (ok) _repeat = en;
  return ok;
}

bool MyMesh::uiSetRadio(float freq, float bw, uint8_t sf, uint8_t cr) {
  if (!_prefs) return false;
  if (_rpt) {   // saved; it takes effect after a reboot
    meshsyd::ConsoleRadio r; r.freq = freq; r.bw = bw; r.sf = sf; r.cr = cr;
    if (!_con.setRadio(r, &_err)) return false;
    _prefs->freq = freq; _prefs->bw = bw; _prefs->sf = sf; _prefs->cr = cr;
    return true;
  }
  uint32_t f = uint32_t(freq * 1000 + 0.5f), b = uint32_t(bw * 1000 + 0.5f);
  bool rep = _repeat;
  bool ok = waitOk([&](Client::DoneCb cb) { _c.setRadioParams(f, b, sf, cr, rep, cb); });
  if (!ok && rep) {   // repeat isn't allowed on the new frequency: set it without
    rep = false;
    ok = waitOk([&](Client::DoneCb cb) { _c.setRadioParams(f, b, sf, cr, false, cb); });
  }
  if (!ok) return false;
  _repeat = rep;
  _prefs->freq = freq; _prefs->bw = bw; _prefs->sf = sf; _prefs->cr = cr;
  return true;
}

bool MyMesh::uiSetTxPower(int8_t dbm) {
  if (_rpt && _prefs) {   // at once
    if (!_con.setTx(dbm, &_err)) return false;
    _prefs->tx_power_dbm = dbm;
    return true;
  }
  if (!_prefs || !waitOk([&](Client::DoneCb cb) { _c.setTxPower(dbm, cb); })) return false;
  _prefs->tx_power_dbm = dbm;
  return true;
}

int MyMesh::uiExportKey(uint8_t out[64]) {
  auto w = std::make_shared<Wait<std::array<uint8_t, 64>>>();
  _c.exportPrivateKey([w](const std::array<uint8_t, 64>* k, int e) { w->err = e; if (!e && k) w->val = *k; w->done = true; });
  uint32_t end = millis() + 7000;
  while (!w->done && _connected && millis() < end) pump(20);
  int rc = w->done && w->err == 0 ? 1 : w->done && w->err == meshsyd::proto::ERR_UNSUPPORTED_CMD ? -1 : 0;
  if (rc == 1) memcpy(out, w->val.data(), 64);
  memset(w->val.data(), 0, 64);   // (a late reply still lands in w, freed with it)
  return rc;
}

int MyMesh::uiImportKey(const uint8_t key[64]) {
  auto w = std::make_shared<Wait<int>>();
  _c.importPrivateKey(key, [w](int e) { w->err = e; w->done = true; });
  uint32_t end = millis() + 7000;
  while (!w->done && _connected && millis() < end) pump(20);
  if (!w->done) return -2;
  if (w->err == meshsyd::proto::ERR_UNSUPPORTED_CMD) return -1;
  if (w->err == meshsyd::proto::ERR_ILLEGAL_ARG) return 0;
  if (w->err) return -2;
  // our public key changed: ask the node again (a late reply still updates _self_pub)
  auto w2 = std::make_shared<Wait<int>>();
  _c.appStart(_app_name, [this, w2](const SelfInfo* s, int e) { if (!e && s) memcpy(_self_pub, s->pub.data(), PUB_KEY_SIZE); w2->done = true; });
  end = millis() + 7000;
  while (!w2->done && _connected && millis() < end) pump(20);
  // Saved state lives in <home>/<first 4 bytes of the public key> (main_sdl): move it with the identity, so the
  // next start finds it. Not when that folder already exists (this identity was used here before): kept apart.
  const char* home = getenv("MESHSYD_HOME");
  if (w2->done && home) {
    std::string cur = home;
    size_t sl = cur.rfind('/');
    char id[9]; snprintf(id, sizeof(id), "%02x%02x%02x%02x", _self_pub[0], _self_pub[1], _self_pub[2], _self_pub[3]);
    if (sl != std::string::npos && cur.size() - sl - 1 == 8) {
      std::string nw = cur.substr(0, sl + 1) + id;
      struct stat st;
      if (nw != cur && stat(nw.c_str(), &st) != 0 && rename(cur.c_str(), nw.c_str()) == 0) setenv("MESHSYD_HOME", nw.c_str(), 1);
    }
  }
  return 1;
}

void MyMesh::uiMarkRead(uint8_t kind, const uint8_t* id6) {
  if (!_connected || _offline || _rpt) return;
  _c.markRead(kind, id6);
}

int MyMesh::uiSendCli(const uint8_t* pub_key, const char* text, uint32_t& est_timeout) {
  return waitSent([&](Client::Cb<SentInfo> cb) { _c.sendCli(pub_key, text, cb); }, nullptr, est_timeout);
}

// =================================================================================================
// base64 decode (firmware gets these from densaugeo/base64 via MeshCore); used for pasted channel keys
static int b64v(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+' || c == '-') return 62;
  if (c == '/' || c == '_') return 63;
  return -1;
}
unsigned int decode_base64_length(const unsigned char input[]) {
  unsigned int n = 0;
  while (b64v(input[n]) >= 0) n++;
  return n * 3 / 4;
}
unsigned int decode_base64(const unsigned char input[], unsigned char output[]) {
  unsigned int out = 0, bits = 0; uint32_t acc = 0;
  for (const unsigned char* p = input; b64v(*p) >= 0; p++) {
    acc = (acc << 6) | uint32_t(b64v(*p)); bits += 6;
    if (bits >= 8) { bits -= 8; output[out++] = uint8_t(acc >> bits); }
  }
  return out;
}
