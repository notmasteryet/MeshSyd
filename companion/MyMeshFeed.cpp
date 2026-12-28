// MeshSyd firmware: the MQTT feed and observer (host/mqtt/MqttFeed.cpp, the same code as the apps') on the device
// itself. The host's counterpart is host/compat/HostMesh.cpp (loop, onFeedPacket, onRawRx).
//
// Feed packets are display-only. Never transmit, re-flood, ACK or re-publish them, or pass them to
// MqttFeed::observe(): with "Act as observer" on, that could loop between the broker and the mesh (MqttFeed.h, LOOPS).
#include "MyMesh.h"
#ifdef MESHSYD_FEED
#include <mbedtls/base64.h>
#include "MeshSydEvents.h"
#include "MqttFeed.h"
#include "meshsyd_ui.h"   // MESHSYD_VERSION

using meshsyd::MqttFeed;

static std::string hex_upper(const uint8_t* b, size_t n) {
  static const char* HX = "0123456789ABCDEF";
  std::string s;
  s.reserve(n * 2);
  for (size_t i = 0; i < n; i++) { s += HX[b[i] >> 4]; s += HX[b[i] & 15]; }
  return s;
}

void MyMesh::feedLoop() {
  static bool started = false;
  if (!started) { started = true; MqttFeed::get().load(); }
  meshsyd::FeedPacket fp;
  for (int i = 0; i < 4 && MqttFeed::get().take(fp); i++)   // a few per loop: the radio comes first
    onFeedPacket(fp.raw.data(), fp.raw.size(), fp.origin.c_str(), fp.origin_id.c_str(), fp.has_sig, fp.snr, fp.rssi);

  uint32_t now = millis();
  if (now - _feed_ident_ms >= 5000 || !_feed_ident_ms) {   // who the observer publishes as
    _feed_ident_ms = now ? now : 1;
    meshsyd::ObsIdentity id;
    id.id = hex_upper(self_id.pub_key, PUB_KEY_SIZE);
    id.name = _prefs.node_name; id.model = board.getManufacturerName(); id.fw = FIRMWARE_VERSION;
    char r[48]; snprintf(r, sizeof(r), "%g,%g,%u,%u", _prefs.freq, _prefs.bw, _prefs.sf, _prefs.cr);
    id.radio = r;
    MqttFeed::get().setIdentity(id);
  }
  // Node-key login: a MeshCore observer token (JWT: header.payload.signature-hex), valid 24 h; renewed by the feed
  std::string key, aud;
  if (MqttFeed::get().tokenWanted(&key, &aud)) {
    uint32_t iat = uint32_t(time(nullptr)), exp = iat + 86400;
    std::string pl = "{\"publicKey\":\"" + key + "\",\"aud\":\"" + aud + "\",\"iat\":" + std::to_string(iat) +
                     ",\"exp\":" + std::to_string(exp) + ",\"client\":\"meshsyd/" MESHSYD_VERSION "\"}";
    unsigned char b64[512]; size_t bl = 0;
    if (mbedtls_base64_encode(b64, sizeof(b64), &bl, (const unsigned char*)pl.data(), pl.size()) != 0) {
      MqttFeed::get().tokenFailed("server name too long");
      return;
    }
    std::string t = "eyJhbGciOiJFZDI1NTE5IiwidHlwIjoiSldUIn0.";   // {"alg":"Ed25519","typ":"JWT"}
    for (size_t i = 0; i < bl && b64[i] != '='; i++) t += b64[i] == '+' ? '-' : b64[i] == '/' ? '_' : char(b64[i]);
    uint8_t sig[SIGNATURE_SIZE];
    self_id.sign(sig, (const uint8_t*)t.data(), int(t.size()));
    MqttFeed::get().setToken(key, t + "." + hex_upper(sig, sizeof(sig)), exp);
  }
}

// The ONLY source of observer publications: what our radio heard on the air.
void MyMesh::feedObserve(const uint8_t* raw, int len, float snr, float rssi) {
  if (len > 0) MqttFeed::get().observe(raw, size_t(len), int8_t(constrain(snr * 4, -128.f, 127.f)), int8_t(constrain(rssi, -128.f, 0.f)));
}

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

// Anyone who can publish to the broker controls these bytes: every length is checked against the packet.
void MyMesh::onFeedPacket(const uint8_t* raw, size_t len, const char* origin, const char* origin_id, bool sig, float snr, int rssi) {
  if (len < 2 || len > 255 || !_ui_events) return;
  const uint8_t route = raw[0] & 3, type = (raw[0] >> 2) & 15;
  const bool flood = route == ROUTE_TYPE_FLOOD || route == ROUTE_TYPE_TRANSPORT_FLOOD;
  size_t i = route == ROUTE_TYPE_TRANSPORT_FLOOD || route == ROUTE_TYPE_TRANSPORT_DIRECT ? 5 : 1;   // transport codes
  if (i >= len) return;
  const uint8_t path_len = raw[i++];
  const int8_t snr4 = int8_t(constrain(snr * 4, -128.f, 127.f)), rs = int8_t(constrain(rssi, -128, 0));

  if (type == PAYLOAD_TYPE_TRACE) {   // how far a trace got: its "path" is one SNR byte per hop so far
    size_t reached = path_len;
    if (flood || reached >= MAX_PATH_SIZE || i + reached + 9 > len) return;
    const uint8_t* pl = raw + i + reached;
    uint32_t tag; memcpy(&tag, pl, 4);
    size_t hl = len - (i + reached + 9);
    if (hl > MAX_PATH_SIZE || (reached << (pl[8] & 3)) > hl) return;   // more hops than the path
    _ui_events->onTraceObserved(tag, pl[8], pl + 9, uint8_t(hl), (const int8_t*)raw + i, uint8_t(reached), origin);
    return;
  }

  const uint8_t* path = raw + i;
  size_t pb = size_t(path_len & 63) * size_t((path_len >> 6) + 1);
  if (pb > MAX_PATH_SIZE || i + pb > len) return;
  const uint8_t* pl = path + pb; size_t n = len - i - pb;

  if (flood) {   // what this observer hears: the last hop
    uint8_t ok[6]; bool hk = strlen(origin_id) >= 12;
    for (int k = 0; hk && k < 6; k++) {
      int hi = hexv(origin_id[2 * k]), lo = hexv(origin_id[2 * k + 1]);
      if (hi < 0 || lo < 0) hk = false; else ok[k] = uint8_t(hi << 4 | lo);
    }
    _ui_events->onFeedHeard(origin, hk ? ok : nullptr, path_len, path, type == PAYLOAD_TYPE_ADVERT && !pb && n >= 6 ? pl : nullptr,
                            sig ? snr4 : -128, rs, sig);
  }
  if ((type != PAYLOAD_TYPE_GRP_TXT && type != PAYLOAD_TYPE_TXT_MSG && type != PAYLOAD_TYPE_ACK) || n < 4) return;

  uint8_t id[MAX_HASH_SIZE];   // the packet hash, as mesh::Packet::calculatePacketHash (not a trace)
  mesh::Utils::sha256(id, MAX_HASH_SIZE, &type, 1, pl, int(n));
  uint32_t hv; memcpy(&hv, id, 4);
  uint32_t ho = hv;   // + the observer
  for (const char* c = origin; *c; c++) ho = ho * 31 + uint8_t(*c);
  for (uint32_t s : _feed_seen_o) if (s == ho) return;   // this observer, another path: once is enough
  FeedPkt p;
  for (uint32_t s : _feed_seen) if (s == hv) p.first = false;
  p.has_hash = true; memcpy(p.hash, id, 8);
  snprintf(p.origin, sizeof(p.origin), "%s", origin);
  p.path_len = path_len; memcpy(p.path, path, pb);
  p.has_sig = sig; p.snr = snr; p.rssi = rs;
  auto seen = [&]() {
    if (p.first) { _feed_seen[_feed_next] = hv; _feed_next = uint8_t((_feed_next + 1) % 32); }
    _feed_seen_o[_feed_next_o] = ho; _feed_next_o = uint8_t((_feed_next_o + 1) % 64);
  };

  if (type == PAYLOAD_TYPE_ACK) {   // one of ours, delivered? (the UI knows the crcs it waits for)
    uint32_t crc; memcpy(&crc, pl, 4);
    seen();
    _ui_events->onFeedAck(crc, &p);
  } else if (type == PAYLOAD_TYPE_TXT_MSG) {   // [dest hash, src hash, MAC 2, ciphertext]
    if (pl[1] == self_id.pub_key[0])   // from us? one we sent has the same packet hash
      for (auto& e : ui_echo)
        if (e.tag && memcmp(e.hash, id, MAX_HASH_SIZE) == 0) { seen(); _ui_events->onFeedEcho(e.tag, &p); return; }
    if (pl[0] == self_id.pub_key[0]) { seen(); _ui_events->onFeedDm(pl[1], &p); }
  } else {   // channel text: [channel hash, MAC 2, ciphertext], on a channel we have
    if (n < 1 + CIPHER_MAC_SIZE + CIPHER_BLOCK_SIZE) return;
    for (int k = 0; k < MAX_GROUP_CHANNELS; k++) {
      ChannelDetails cd;
      if (!getChannel(k, cd) || !cd.name[0] || cd.channel.hash[0] != pl[0]) continue;
      uint8_t plain[256 + 1];
      int m = mesh::Utils::MACThenDecrypt(cd.channel.secret, plain, pl + 1, int(n - 1));
      if (m < 6) continue;   // another channel with the same 1-byte hash
      seen();
      if ((plain[4] >> 2) != 0) return;   // TXT_TYPE_PLAIN only
      plain[m] = 0;
      memcpy(&p.sent_ts, plain, 4);
      _ui_events->onFeedChannel(cd, (const char*)plain + 5, &p);
      return;
    }
  }
}
#endif
