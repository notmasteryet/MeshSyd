// Host implementations: MyMesh bridge over the companion client, clock/board/radio shims,
// Arduino/SPIFFS stand-ins, SHA-256.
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
extern "C" void delay(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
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
uint32_t HostClock::getCurrentTime() { return uint32_t(time(nullptr)); }
uint32_t HostClock::getCurrentTimeUnique() {
  uint32_t t = getCurrentTime();
  _last_unique = t > _last_unique ? t : _last_unique + 1;
  return _last_unique;
}
void HostClock::setCurrentTime(uint32_t t) { the_mesh.setClock(t); }   // UI "use mesh time": tell the node

// =================================================================================================
// MyMesh bridge
MyMesh::MyMesh(Client& c) : _c(c) {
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
  if (!_c.poll(timeout_ms)) _connected = false;
}

bool MyMesh::waitOk(std::function<void(Client::DoneCb)> send) {
  bool done = false; int err = -1;
  send([&](int e) { err = e; done = true; });
  uint32_t end = millis() + 7000;
  while (!done && _connected && millis() < end) pump(20);
  return done && err == 0;
}

int MyMesh::waitSent(std::function<void(Client::Cb<SentInfo>)> send, uint32_t* ack, uint32_t& est_timeout) {
  bool done = false; SentInfo si; bool ok = false;
  send([&](const SentInfo* s, int e) { if (!e && s) { si = *s; ok = true; } done = true; });
  uint32_t end = millis() + 7000;
  while (!done && _connected && millis() < end) pump(20);
  if (!ok) return MSG_SEND_FAILED;
  if (ack) *ack = si.ack;
  est_timeout = si.timeout_ms;
  return si.flood ? MSG_SEND_SENT_FLOOD : MSG_SEND_SENT_DIRECT;
}

bool MyMesh::start(const char* app_name, NodePrefs* prefs, std::string* err) {
  _prefs = prefs;
  _connected = true;
  SelfInfo self; bool ok = false;
  for (int attempt = 0; attempt < 4 && !ok; attempt++) {   // opening the port may reboot the node (~2 s)
    bool done = false;
    _c.connect(app_name, [&](const SelfInfo* s, int e) { if (!e && s) { self = *s; ok = true; } done = true; });
    uint32_t end = millis() + 7000;
    while (!done && _connected && millis() < end) pump(50);
    if (!_connected) break;
  }
  if (!ok) { if (err) *err = "the node did not answer (is it running MeshCore companion firmware?)"; _connected = false; return false; }
  memcpy(_self_pub, self.pub.data(), PUB_KEY_SIZE);
  _repeat = _c.device().repeat;
  {
    bool done = false;
    _c.getDefaultScope([&](const std::string* s, int e) {
      if (!e && s) { memset(_scope, 0, sizeof(_scope)); strncpy(_scope, s->c_str(), sizeof(_scope) - 1); }
      done = true;
    });
    uint32_t end = millis() + 3000;
    while (!done && _connected && millis() < end) pump(50);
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
      _pkt.direct = m.path_len == 0xFF;
      _pkt.path_len = _pkt.direct ? 0 : uint8_t(m.path_len & 63);
      if (m.channel) {
        int k = findChannelByIdx(m.chan_idx);
        ChannelDetails cd;
        if (k >= 0) cd = _channels[k]; else { memset(&cd, 0, sizeof(cd)); strcpy(cd.name, "Unknown"); }
        _listener->onChannelMessageRecv(&_pkt, cd, m.text.c_str());
      } else {
        ContactInfo* ci = lookupContactByPubKey(m.pub_prefix.data(), 6);
        ContactInfo anon;
        if (!ci) { memset(&anon, 0, sizeof(anon)); memcpy(anon.id.pub_key, m.pub_prefix.data(), 6); strcpy(anon.name, "Unknown"); ci = &anon; }
        _listener->onMessageRecv(&_pkt, *ci, m.txt_type, m.sender_ts, m.text.c_str());
      }
    });
  };
  // The node reports a learned path (PATH_UPDATED) just before the ACK it came with: hold the ACK until the
  // contacts are refreshed, so the UI sees the route the message took.
  _c.events.onSendConfirmed = [this](uint32_t ack, uint32_t) {
    auto f = [this, ack]() { if (_listener) _listener->onACKRecv(ack); };
    if (_refresh_pending) _after_refresh.push_back(f); else defer(f);
  };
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
  bool done = false;
  _c.getContacts([&](const std::vector<Contact>* l, int) { if (l) for (auto& c : *l) upsert(c, nullptr); done = true; });
  uint32_t end = millis() + 20000;
  while (!done && _connected && millis() < end) pump(20);
  loadChannels();
  _c.setTime(uint32_t(time(nullptr)), nullptr);   // node clock from the computer (refused if it would go back)
  _c.syncMessages();
  return _connected;
}

void MyMesh::loadChannels() {
  int n = _c.device().max_channels ? _c.device().max_channels : MAX_GROUP_CHANNELS;
  if (n > MAX_GROUP_CHANNELS) n = MAX_GROUP_CHANNELS;
  auto left = std::make_shared<int>(n);   // shared: a late answer after the timeout must not dangle
  for (int i = 0; i < n; i++) {
    _c.getChannel(uint8_t(i), [this, i, left](const Channel* ch, int e) {
      (*left)--;
      _chan_used[i] = !e && ch && !ch->name.empty();
      memset(&_channels[i], 0, sizeof(_channels[i]));
      if (!_chan_used[i]) return;
      strncpy(_channels[i].name, ch->name.c_str(), sizeof(_channels[i].name) - 1);
      memcpy(_channels[i].channel.secret, ch->secret.data(), 16);
      mesh::Utils::sha256(_channels[i].channel.hash, PATH_HASH_SIZE, _channels[i].channel.secret, 16);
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
  uint32_t now = millis();
  if (_connected && now >= _next_stats) {
    _next_stats = now + 2000;
    _c.getRadioStats([this](const RadioStats* s, int e) { if (!e && s) { _noise = s->noise_floor; _rssi = float(s->last_rssi); } });
  }
  if (_connected && now >= _next_batt) {
    _next_batt = now + 60000;
    _c.getBattery([this](const uint16_t* mv, int e) { if (!e && mv) _batt_mv = *mv; });
  }
  while (!_events.empty()) {
    auto f = std::move(_events.front());
    _events.pop_front();
    f();
  }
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
bool MyMesh::applyPath(const ContactInfo& want) {
  if (want.out_path_len == OUT_PATH_UNKNOWN) return uiResetPath(want.id.pub_key);
  return uiSetPath(want.id.pub_key, want.out_path, want.out_path_len & 63, (want.out_path_len >> 6) + 1);
}

int MyMesh::sendMessage(const ContactInfo& to, uint32_t ts, uint8_t attempt, const char* text, uint32_t& expected_ack, uint32_t& est_timeout) {
  ContactInfo* cur = lookupContactByPubKey(to.id.pub_key, PUB_KEY_SIZE);
  bool swap = cur && cur != &to && cur->out_path_len != to.out_path_len;
  ContactInfo saved;
  if (swap) { saved = *cur; if (!applyPath(to)) return MSG_SEND_FAILED; }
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

bool MyMesh::uiAdvert(bool flood) { return waitOk([&](Client::DoneCb cb) { _c.sendAdvert(flood, cb); }); }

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

bool MyMesh::uiSetFavourite(const uint8_t* pub_key, bool fav) {
  ContactInfo* ci = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
  if (!ci) return false;
  Contact c;
  memcpy(c.pub.data(), ci->id.pub_key, PUB_KEY_SIZE);
  c.name = ci->name; c.type = ci->type;
  c.flags = fav ? (ci->flags | 0x01) : (ci->flags & ~0x01);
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
  for (int i = 0; i < _num_contacts; i++)
    if (memcmp(_contacts[i].id.pub_key, pub_key, PUB_KEY_SIZE) == 0) {
      memmove(&_contacts[i], &_contacts[i + 1], sizeof(ContactInfo) * size_t(_num_contacts - i - 1));
      _num_contacts--;
      break;
    }
  return true;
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
  uint8_t key[32] = {};
  if (n) {
    std::string tag = std::string("#") + name;
    mesh::Utils::sha256(key, 16, (const uint8_t*)tag.data(), (int)tag.size());
  }
  bool ok = waitOk([&](Client::DoneCb cb) { _c.setDefaultScope(name, key, cb); });
  if (ok) { memset(_scope, 0, sizeof(_scope)); memcpy(_scope, name, n); }
  return ok;
}

bool MyMesh::uiSetRepeat(bool en) {
  if (!_prefs) return false;
  bool ok = waitOk([&](Client::DoneCb cb) {
    _c.setRadioParams(uint32_t(_prefs->freq * 1000 + 0.5f), uint32_t(_prefs->bw * 1000 + 0.5f), _prefs->sf, _prefs->cr, en, cb);
  });
  if (ok) _repeat = en;
  return ok;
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
