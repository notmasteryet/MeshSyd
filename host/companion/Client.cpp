#include "Client.h"
#include <cstring>
#include <memory>

namespace meshsyd {
using namespace proto;

namespace {
uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back(uint8_t(x >> (8 * i))); }
std::string cstr(const uint8_t* p, size_t max) { size_t n = 0; while (n < max && p[n]) n++; return std::string((const char*)p, n); }

constexpr size_t CONTACT_FRAME = 1 + 32 + 3 + kMaxPathSize + 32 + 16;   // 148

bool parseContact(const uint8_t* f, size_t n, Contact& c) {
  if (n < CONTACT_FRAME) return false;
  size_t i = 1;
  memcpy(c.pub.data(), f + i, 32); i += 32;
  c.type = f[i++]; c.flags = f[i++]; c.out_path_len = f[i++];
  memcpy(c.out_path.data(), f + i, kMaxPathSize); i += kMaxPathSize;
  c.name = cstr(f + i, 32); i += 32;
  c.last_advert = u32(f + i); i += 4;
  c.lat = int32_t(u32(f + i)) / 1e6; i += 4;
  c.lon = int32_t(u32(f + i)) / 1e6; i += 4;
  c.lastmod = u32(f + i);
  return true;
}

// Contact/channel message frames, v3 (with SNR) and legacy.
bool parseMessage(const uint8_t* f, size_t n, InMessage& m) {
  size_t i = 1;
  uint8_t code = f[0];
  if (code == RESP_CONTACT_MSG_RECV_V3 || code == RESP_CHANNEL_MSG_RECV_V3) {
    if (n < 4) return false;
    m.snr = int8_t(f[1]) / 4.0f; i = 4;
  }
  m.channel = code == RESP_CHANNEL_MSG_RECV || code == RESP_CHANNEL_MSG_RECV_V3;
  if (m.channel) {
    if (n < i + 7) return false;
    m.chan_idx = f[i++];
  } else {
    if (n < i + 12) return false;
    memcpy(m.pub_prefix.data(), f + i, 6); i += 6;
  }
  m.path_len = f[i++];
  m.txt_type = f[i++];
  m.sender_ts = u32(f + i); i += 4;
  if (!m.channel && m.txt_type == TXT_SIGNED_PLAIN) {   // a room post: its author's key prefix precedes the text
    if (n < i + 4) return false;
    memcpy(m.signer.data(), f + i, 4); i += 4;
  }
  if (i > n) return false;
  m.text.assign((const char*)f + i, n - i);
  return true;
}

bool isMessageFrame(uint8_t c) {
  return c == RESP_CONTACT_MSG_RECV || c == RESP_CHANNEL_MSG_RECV || c == RESP_CONTACT_MSG_RECV_V3 || c == RESP_CHANNEL_MSG_RECV_V3;
}
}  // namespace

// ---------------------------------------------------------------------------------------------
void Client::enqueue(Pending p) { _queue.push_back(std::move(p)); pump(); }

void Client::pump() {
  if (_inflight || _queue.empty()) return;
  _cur = std::move(_queue.front());
  _queue.pop_front();
  _inflight = true;
  _deadline = Clock::now() + std::chrono::milliseconds(commandTimeoutMs);
  auto bytes = encodeFrame(_cur.payload.data(), _cur.payload.size());
  if (!_t.write(bytes.data(), bytes.size())) fail(ERR_TIMEOUT);
}

void Client::fail(int err) {
  if (!_inflight) return;
  auto f = std::move(_cur.onFail);
  _inflight = false;
  _cur = {};
  if (f) f(err);
  pump();
}

bool Client::poll(int timeout_ms) {
  uint8_t buf[512];
  int n = _t.read(buf, sizeof(buf), timeout_ms);
  if (n < 0) return false;
  if (n > 0) _dec.feed(buf, size_t(n));
  if (_inflight && Clock::now() > _deadline) fail(ERR_TIMEOUT);
  pump();
  return true;
}

void Client::onFrame(const uint8_t* f, size_t n) {
  if (n == 0) return;
  if (isPush(f[0]) && !(_inflight && _cur.push_reply == f[0])) { onPush(f, n); return; }
  if (!_inflight) { if (events.onUnhandled) events.onUnhandled(f, n); return; }
  if (f[0] == RESP_ERR || f[0] == RESP_DISABLED) {
    // An error always ends the command in flight.
    fail(f[0] == RESP_ERR && n > 1 ? f[1] : ERR_UNSUPPORTED_CMD);
    return;
  }
  bool done = _cur.onResp ? _cur.onResp(f, n) : true;
  if (done) { _inflight = false; _cur = {}; pump(); }
  else _deadline = Clock::now() + std::chrono::milliseconds(commandTimeoutMs);   // streaming (contacts)
}

void Client::onPush(const uint8_t* f, size_t n) {
  switch (f[0]) {
    case PUSH_MSG_WAITING: syncMessages(); return;
    case PUSH_SEND_CONFIRMED:
      if (n >= 9 && events.onSendConfirmed) events.onSendConfirmed(u32(f + 1), u32(f + 5));
      return;
    case PUSH_NEW_ADVERT: {
      Contact c;
      if (parseContact(f, n, c) && events.onNewContact) events.onNewContact(c);
      return;
    }
    case PUSH_LOGIN_SUCCESS: case PUSH_LOGIN_FAIL:
      if (n >= 8 && events.onLoginResult) events.onLoginResult(f + 2, f[0] == PUSH_LOGIN_SUCCESS, f[1]);
      return;
    case PUSH_BINARY_RESPONSE:
      if (n >= 6 && events.onBinaryResponse) events.onBinaryResponse(u32(f + 2), f + 6, n - 6);
      return;
    case PUSH_STATUS_RESPONSE:
      if (n >= 8 && events.onStatusResponse) events.onStatusResponse(f + 2, f + 8, n - 8);
      return;
    case PUSH_TRACE_DATA: {
      if (n < 12) break;
      uint8_t path_len = f[2], flags = f[3];
      size_t hops = path_len >> (flags & 3);
      if (n < 12 + path_len + hops + 1) break;
      if (events.onTrace) events.onTrace(u32(f + 4), u32(f + 8), flags, path_len, f + 12,
                                         (const int8_t*)(f + 12 + path_len), int8_t(f[12 + path_len + hops]));
      return;
    }
    case PUSH_LOG_RX_DATA:
      if (n >= 4 && events.onRawRx) events.onRawRx(int8_t(f[1]), int8_t(f[2]), f + 3, n - 3);
      return;
    case PUSH_CONTACT_DELETED: {
      if (n < 1 + kPubKeySize) break;
      PubKey k; memcpy(k.data(), f + 1, kPubKeySize);
      if (events.onContactDeleted) events.onContactDeleted(k);
      return;
    }
    case PUSH_MESHSYD_READ:
      if (n >= 8 && events.onConvRead) events.onConvRead(f[1], f + 2);
      return;
    case PUSH_MESHSYD_SENT:
      if (n >= 12 && events.onDeviceSent) events.onDeviceSent(f[1], f + 2, u32(f + 8), std::string((const char*)f + 12, n - 12));
      return;
    case PUSH_CONTACTS_FULL:
      if (events.onContactsFull) events.onContactsFull();
      return;
    case PUSH_ADVERT: case PUSH_PATH_UPDATED: {
      if (n < 1 + kPubKeySize) break;
      PubKey k; memcpy(k.data(), f + 1, kPubKeySize);
      auto& h = f[0] == PUSH_ADVERT ? events.onAdvert : events.onPathUpdated;
      if (h) h(k);
      return;
    }
  }
  if (events.onUnhandled) events.onUnhandled(f, n);
}

// ---------------------------------------------------------------------------------------------
void Client::connect(const std::string& app_name, Cb<SelfInfo> cb) {
  deviceQuery([this, app_name, cb](const DeviceInfo*, int err) {
    if (err) { cb(nullptr, err); return; }
    appStart(app_name, cb);
  });
}

void Client::deviceQuery(Cb<DeviceInfo> cb) {
  Pending p;
  p.payload = { CMD_DEVICE_QUERY, APP_TARGET_VER };
  p.onResp = [this, cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_DEVICE_INFO || n < 80) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    DeviceInfo d;
    d.fw_ver = f[1]; d.max_contacts = uint8_t(f[2] * 2); d.max_channels = f[3];
    d.ble_pin = u32(f + 4);
    d.build_date = cstr(f + 8, 12);
    d.manufacturer = cstr(f + 20, 40);
    d.version = cstr(f + 60, 20);
    d.repeat = n > 80 && f[80] != 0;
    d.path_hash_mode = n > 81 ? f[81] : 0;
    _dev = d;
    cb(&_dev, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::appStart(const std::string& app_name, Cb<SelfInfo> cb) {
  Pending p;
  p.payload = { CMD_APP_START, 0, 0, 0, 0, 0, 0, 0 };
  p.payload.insert(p.payload.end(), app_name.begin(), app_name.end());
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_SELF_INFO || n < 58) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    SelfInfo s;
    size_t i = 1;
    s.adv_type = f[i++]; s.tx_power = f[i++]; s.max_tx_power = f[i++];
    memcpy(s.pub.data(), f + i, 32); i += 32;
    s.lat = int32_t(u32(f + i)) / 1e6; i += 4;
    s.lon = int32_t(u32(f + i)) / 1e6; i += 4;
    s.multi_acks = f[i++]; s.loc_policy = f[i++]; s.telem_modes = f[i++]; s.manual_add = f[i++];
    s.freq_mhz = u32(f + i) / 1000.0; i += 4;
    s.bw_khz = u32(f + i) / 1000.0; i += 4;
    s.sf = f[i++]; s.cr = f[i++];
    s.name.assign((const char*)f + i, n - i);
    cb(&s, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::getContacts(Cb<std::vector<Contact>> cb, uint32_t since) {
  Pending p;
  p.payload = { CMD_GET_CONTACTS };
  if (since) put32(p.payload, since);
  auto list = std::make_shared<std::vector<Contact>>();
  p.onResp = [cb, list](const uint8_t* f, size_t n) {
    if (f[0] == RESP_CONTACTS_START) { if (n >= 5) list->reserve(u32(f + 1)); return false; }
    if (f[0] == RESP_CONTACT) { Contact c; if (parseContact(f, n, c)) list->push_back(c); return false; }
    if (f[0] == RESP_END_OF_CONTACTS) { cb(list.get(), 0); return true; }
    return false;   // ignore anything else mid-stream
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::getChannel(uint8_t idx, Cb<Channel> cb) {
  Pending p;
  p.payload = { CMD_GET_CHANNEL, idx };
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_CHANNEL_INFO || n < 2 + 32 + 16) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    Channel c;
    c.idx = f[1];
    c.name = cstr(f + 2, 32);
    memcpy(c.secret.data(), f + 34, 16);
    cb(&c, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::sendText(const uint8_t pub_prefix6[6], uint32_t ts, uint8_t attempt, const std::string& text, Cb<SentInfo> cb) {
  Pending p;
  p.payload = { CMD_SEND_TXT_MSG, TXT_PLAIN, attempt };
  put32(p.payload, ts);
  p.payload.insert(p.payload.end(), pub_prefix6, pub_prefix6 + 6);
  p.payload.insert(p.payload.end(), text.begin(), text.end());
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_SENT || n < 10) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    SentInfo s{ f[1] == 1, u32(f + 2), u32(f + 6) };
    cb(&s, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::expectOk(Pending& p, DoneCb cb) {
  p.onResp = [cb](const uint8_t* f, size_t) { if (cb) cb(f[0] == RESP_OK ? 0 : ERR_ILLEGAL_ARG); return true; };
  p.onFail = [cb](int e) { if (cb) cb(e); };
}

void Client::sendChannelText(uint8_t idx, uint32_t ts, const std::string& text, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SEND_CHANNEL_TXT_MSG, TXT_PLAIN, idx };
  put32(p.payload, ts);
  p.payload.insert(p.payload.end(), text.begin(), text.end());
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::resetPath(const PubKey& pub, DoneCb cb) {
  Pending p;
  p.payload = { CMD_RESET_PATH };
  p.payload.insert(p.payload.end(), pub.begin(), pub.end());
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::sendAdvert(bool flood, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SEND_SELF_ADVERT, uint8_t(flood ? 1 : 0) };
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::markRead(uint8_t kind, const uint8_t id6[6]) {
  Pending p;
  p.payload = { CMD_MESHSYD_READ, kind };
  p.payload.insert(p.payload.end(), id6, id6 + 6);
  expectOk(p, nullptr);
  enqueue(std::move(p));
}

void Client::setTime(uint32_t epoch, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_DEVICE_TIME };
  put32(p.payload, epoch);
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::getTime(Cb<uint32_t> cb) {
  Pending p;
  p.payload = { CMD_GET_DEVICE_TIME };
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_CURR_TIME || n < 5) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    uint32_t t = u32(f + 1);
    cb(&t, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::getRadioStats(Cb<RadioStats> cb) {
  Pending p;
  p.payload = { CMD_GET_STATS, STATS_RADIO };
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_STATS || n < 14 || f[1] != STATS_RADIO) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    RadioStats s;
    s.noise_floor = int16_t(u16(f + 2));
    s.last_rssi = int8_t(f[4]);
    s.last_snr = int8_t(f[5]) / 4.0f;
    s.tx_air_s = u32(f + 6);
    s.rx_air_s = u32(f + 10);
    cb(&s, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::getMemStats(Cb<MemStats> cb) {
  Pending p;
  p.payload = { CMD_GET_STATS, STATS_MESHSYD_MEM };
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_STATS || n < 14 || f[1] != STATS_MESHSYD_MEM) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    MemStats s;
    s.free = u32(f + 2); s.min_free = u32(f + 6); s.largest = u32(f + 10);
    cb(&s, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::getBattery(Cb<uint16_t> cb) {
  Pending p;
  p.payload = { CMD_GET_BATT_AND_STORAGE };
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_BATT_AND_STORAGE || n < 3) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    uint16_t mv = u16(f + 1);
    cb(&mv, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

// Cayenne LPP as MeshCore writes it: [channel][type][big-endian data]...; GPS = 3 B lat, 3 B lon (1e-4 deg),
// 3 B altitude (0.01 m), all signed. Stops at a type it doesn't know the size of.
static void parse_lpp(const uint8_t* d, size_t n, SelfTelemetry& t) {
  auto be = [](const uint8_t* p, int k) { int32_t v = 0; for (int i = 0; i < k; i++) v = (v << 8) | p[i];
                                           if (p[0] & 0x80) v -= (int32_t)1 << (8 * k); return v; };
  for (size_t i = 0; i + 2 <= n; ) {
    uint8_t type = d[i + 1]; const uint8_t* v = d + i + 2;
    int len;
    switch (type) {
      case 0: case 1: case 102: case 104: case 120: case 142: len = 1; break;
      case 2: case 3: case 101: case 103: case 115: case 116: case 117: case 121: case 125: case 128: case 132: len = 2; break;
      case 135: len = 3; break;
      case 100: case 118: case 130: case 131: case 133: len = 4; break;
      case 113: case 134: len = 6; break;
      case 136: len = 9; break;
      default: return;
    }
    if (i + 2 + len > n) return;
    if (type == 136) { t.has_gps = true; t.lat = be(v, 3) / 1e4; t.lon = be(v + 3, 3) / 1e4; t.alt = be(v + 6, 3) / 100.0; }
    else if (type == 116 && std::isnan(t.volts)) t.volts = (uint16_t)be(v, 2) / 100.0f;
    else if (type == 103 && std::isnan(t.temp_c)) t.temp_c = be(v, 2) / 10.0f;
    i += 2 + len;
  }
}

void Client::getSelfTelemetry(Cb<SelfTelemetry> cb) {
  Pending p;
  p.payload = { CMD_SEND_TELEMETRY_REQ, 0, 0, 0 };   // no contact key: the node itself
  p.push_reply = PUSH_TELEMETRY_RESPONSE;
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != PUSH_TELEMETRY_RESPONSE || n < 8) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    SelfTelemetry t;
    parse_lpp(f + 8, n - 8, t);
    cb(&t, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::getCustomVars(Cb<std::string> cb) {
  Pending p;
  p.payload = { CMD_GET_CUSTOM_VARS };
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_CUSTOM_VARS) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    std::string s((const char*)f + 1, n - 1);
    cb(&s, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::setCustomVar(const std::string& name, const std::string& value, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_CUSTOM_VAR };
  std::string kv = name + ":" + value;
  p.payload.insert(p.payload.end(), kv.begin(), kv.end());
  expectOk(p, cb);
  enqueue(std::move(p));
}

static Client::Cb<SentInfo> noop_sent() { return [](const SentInfo*, int) {}; }

void Client::addUpdateContact(const Contact& c, DoneCb cb) {
  Pending p;
  p.payload = { CMD_ADD_UPDATE_CONTACT };
  p.payload.insert(p.payload.end(), c.pub.begin(), c.pub.end());
  p.payload.push_back(c.type); p.payload.push_back(c.flags); p.payload.push_back(c.out_path_len);
  p.payload.insert(p.payload.end(), c.out_path.begin(), c.out_path.end());
  for (size_t i = 0; i < 32; i++) p.payload.push_back(i < c.name.size() ? uint8_t(c.name[i]) : 0);
  put32(p.payload, c.last_advert);
  put32(p.payload, uint32_t(int32_t(c.lat * 1e6)));
  put32(p.payload, uint32_t(int32_t(c.lon * 1e6)));
  put32(p.payload, c.lastmod);
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::removeContact(const PubKey& pub, DoneCb cb) {
  Pending p;
  p.payload = { CMD_REMOVE_CONTACT };
  p.payload.insert(p.payload.end(), pub.begin(), pub.end());
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::setChannel(uint8_t idx, const std::string& name, const uint8_t secret16[16], DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_CHANNEL, idx };
  for (size_t i = 0; i < 32; i++) p.payload.push_back(i < name.size() ? uint8_t(name[i]) : 0);
  p.payload.insert(p.payload.end(), secret16, secret16 + 16);
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::setOtherParams(uint8_t manual_add, uint8_t telem_modes, uint8_t loc_policy, uint8_t multi_acks, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_OTHER_PARAMS, manual_add, telem_modes, loc_policy, multi_acks };
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::setPathHashMode(uint8_t mode, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_PATH_HASH_MODE, 0, mode };
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::setAdvertName(const std::string& name, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_ADVERT_NAME };
  p.payload.insert(p.payload.end(), name.begin(), name.end());
  expectOk(p, cb);
  enqueue(std::move(p));
}

static bool parseSent(const uint8_t* f, size_t n, SentInfo& s) {
  if (f[0] != RESP_SENT || n < 10) return false;
  s = SentInfo{ f[1] == 1, u32(f + 2), u32(f + 6) };
  return true;
}

void Client::sendLogin(const PubKey& pub, const std::string& password, Cb<SentInfo> cb) {
  if (!cb) cb = noop_sent();
  Pending p;
  p.payload = { CMD_SEND_LOGIN };
  p.payload.insert(p.payload.end(), pub.begin(), pub.end());
  p.payload.insert(p.payload.end(), password.begin(), password.end());
  p.onResp = [cb](const uint8_t* f, size_t n) { SentInfo s; if (parseSent(f, n, s)) cb(&s, 0); else cb(nullptr, ERR_ILLEGAL_ARG); return true; };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::sendStatusReq(const PubKey& pub, Cb<SentInfo> cb) {
  if (!cb) cb = noop_sent();
  Pending p;
  p.payload = { CMD_SEND_STATUS_REQ };
  p.payload.insert(p.payload.end(), pub.begin(), pub.end());
  p.onResp = [cb](const uint8_t* f, size_t n) { SentInfo s; if (parseSent(f, n, s)) cb(&s, 0); else cb(nullptr, ERR_ILLEGAL_ARG); return true; };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::sendTelemetryReq(const PubKey& pub, Cb<SentInfo> cb) {
  if (!cb) cb = noop_sent();
  Pending p;
  p.payload = { CMD_SEND_TELEMETRY_REQ, 0, 0, 0 };
  p.payload.insert(p.payload.end(), pub.begin(), pub.end());
  p.onResp = [cb](const uint8_t* f, size_t n) { SentInfo s; if (parseSent(f, n, s)) cb(&s, 0); else cb(nullptr, ERR_ILLEGAL_ARG); return true; };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::sendBinaryReq(const PubKey& pub, const uint8_t* data, size_t len, Cb<SentInfo> cb) {
  if (!cb) cb = noop_sent();
  Pending p;
  p.payload = { CMD_SEND_BINARY_REQ };
  p.payload.insert(p.payload.end(), pub.begin(), pub.end());
  p.payload.insert(p.payload.end(), data, data + len);
  p.onResp = [cb](const uint8_t* f, size_t n) { SentInfo s; if (parseSent(f, n, s)) cb(&s, 0); else cb(nullptr, ERR_ILLEGAL_ARG); return true; };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::getDefaultScope(Cb<std::string> cb) {
  Pending p;
  p.payload = { CMD_GET_DEFAULT_FLOOD_SCOPE };
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_DEFAULT_FLOOD_SCOPE) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    std::string s = n > 1 ? cstr(f + 1, n - 1 < 31 ? n - 1 : 31) : "";
    cb(&s, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::setDefaultScope(const std::string& name, const uint8_t key16[16], DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_DEFAULT_FLOOD_SCOPE };
  if (!name.empty()) {
    uint8_t nm[31] = {};
    memcpy(nm, name.data(), name.size() < 30 ? name.size() : 30);
    p.payload.insert(p.payload.end(), nm, nm + 31);
    p.payload.insert(p.payload.end(), key16, key16 + 16);
  }
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::setRadioParams(uint32_t freq_khz, uint32_t bw_hz, uint8_t sf, uint8_t cr, bool repeat, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_RADIO_PARAMS };
  put32(p.payload, freq_khz);
  put32(p.payload, bw_hz);
  p.payload.push_back(sf);
  p.payload.push_back(cr);
  p.payload.push_back(repeat ? 1 : 0);
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::setTxPower(int8_t dbm, DoneCb cb) {
  Pending p;
  p.payload = { CMD_SET_RADIO_TX_POWER, uint8_t(dbm) };
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::exportPrivateKey(Cb<std::array<uint8_t, 64>> cb) {
  Pending p;
  p.payload = { CMD_EXPORT_PRIVATE_KEY };
  p.onResp = [cb](const uint8_t* f, size_t n) {
    if (f[0] != RESP_PRIVATE_KEY || n < 65) { cb(nullptr, ERR_ILLEGAL_ARG); return true; }
    std::array<uint8_t, 64> k; memcpy(k.data(), f + 1, 64);
    cb(&k, 0);
    return true;
  };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::sign(const std::vector<uint8_t>& data, Cb<std::array<uint8_t, 64>> cb) {
  auto failed = std::make_shared<bool>(false);
  auto fail1 = [cb, failed](int e) { if (!*failed) { *failed = true; cb(nullptr, e); } };
  Pending st;
  st.payload = { CMD_SIGN_START };
  st.onResp = [fail1](const uint8_t* f, size_t n) { if (f[0] != RESP_SIGN_START || n < 6) fail1(ERR_ILLEGAL_ARG); return true; };
  st.onFail = fail1;
  enqueue(std::move(st));
  for (size_t o = 0; o < data.size(); o += 120) {   // chunks that fit a BLE frame
    Pending d;
    d.payload = { CMD_SIGN_DATA };
    d.payload.insert(d.payload.end(), data.begin() + o, data.begin() + std::min(data.size(), o + 120));
    expectOk(d, [fail1](int e) { if (e) fail1(e); });
    enqueue(std::move(d));
  }
  Pending fin;
  fin.payload = { CMD_SIGN_FINISH };
  fin.onResp = [cb, failed, fail1](const uint8_t* f, size_t n) {
    if (*failed) return true;
    if (f[0] != RESP_SIGNATURE || n < 65) { fail1(ERR_ILLEGAL_ARG); return true; }
    std::array<uint8_t, 64> sg; memcpy(sg.data(), f + 1, 64);
    *failed = true;   // (done)
    cb(&sg, 0);
    return true;
  };
  fin.onFail = fail1;
  enqueue(std::move(fin));
}

void Client::importPrivateKey(const uint8_t key[64], DoneCb cb) {
  Pending p;
  p.payload = { CMD_IMPORT_PRIVATE_KEY };
  p.payload.insert(p.payload.end(), key, key + 64);
  expectOk(p, cb);
  enqueue(std::move(p));
}

void Client::sendCli(const uint8_t pub_prefix6[6], const std::string& cmd, Cb<SentInfo> cb) {
  if (!cb) cb = noop_sent();
  Pending p;
  p.payload = { CMD_SEND_TXT_MSG, TXT_CLI_DATA, 0 };
  put32(p.payload, 0);   // the node substitutes its own clock for CLI data (replay protection)
  p.payload.insert(p.payload.end(), pub_prefix6, pub_prefix6 + 6);
  p.payload.insert(p.payload.end(), cmd.begin(), cmd.end());
  p.onResp = [cb](const uint8_t* f, size_t n) { SentInfo s; if (parseSent(f, n, s)) cb(&s, 0); else cb(nullptr, ERR_ILLEGAL_ARG); return true; };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::sendTrace(uint32_t tag, uint32_t auth, uint8_t flags, const uint8_t* path, size_t path_len, Cb<SentInfo> cb) {
  if (!cb) cb = noop_sent();
  Pending p;
  p.payload = { CMD_SEND_TRACE_PATH };
  put32(p.payload, tag);
  put32(p.payload, auth);
  p.payload.push_back(flags);
  p.payload.insert(p.payload.end(), path, path + path_len);
  p.onResp = [cb](const uint8_t* f, size_t n) { SentInfo s; if (parseSent(f, n, s)) cb(&s, 0); else cb(nullptr, ERR_ILLEGAL_ARG); return true; };
  p.onFail = [cb](int e) { cb(nullptr, e); };
  enqueue(std::move(p));
}

void Client::syncMessages() {
  if (_syncing) return;
  _syncing = true;
  Pending p;
  p.payload = { CMD_SYNC_NEXT_MESSAGE };
  p.onResp = [this](const uint8_t* f, size_t n) {
    _syncing = false;
    if (isMessageFrame(f[0])) {
      InMessage m;
      if (parseMessage(f, n, m) && events.onMessage) events.onMessage(m);
      syncMessages();   // there may be more
    }
    return true;        // RESP_NO_MORE_MESSAGES (or anything else) ends the drain
  };
  p.onFail = [this](int) { _syncing = false; };
  enqueue(std::move(p));
}

// ---------------------------------------------------------------------------------------------
void DmSender::send(const Contact& to, const std::string& text, uint32_t ts, Progress cb) {
  _to = to; _text = text; _ts = ts; _cb = std::move(cb);
  _attempt = 0; _acks.clear();
  _total = to.hasRoute() ? 4 : 3;
  _active = true; _done = false; _waiting = false;
  next();
}

void DmSender::next() {
  bool last = _attempt + 1 == _total;
  auto doSend = [this]() {
    _waiting = true;   // until the node answers RESP_SENT
    _c.sendText(_to.pub.data(), _ts, uint8_t(_attempt), _text, [this](const SentInfo* s, int err) {
      if (_done) return;
      if (err || !s) { _done = true; _waiting = false; if (_cb) _cb(State::Failed, _attempt, _total); return; }
      _acks.push_back(s->ack);
      _attempt++;
      _waiting = false;
      _deadline = Client::Clock::now() + std::chrono::milliseconds(s->timeout_ms + extraWaitMs);
      if (_cb) _cb(State::Sending, _attempt, _total);
    });
  };
  if (last && _total == 4 && _to.hasRoute()) {
    _waiting = true;
    _c.resetPath(_to.pub, [this, doSend](int) { _to.out_path_len = proto::kOutPathUnknown; doSend(); });
  } else {
    doSend();
  }
}

void DmSender::tick() {
  if (!_active || _waiting || Client::Clock::now() < _deadline) return;
  if (_done) { _active = false; return; }   // linger window over
  if (_attempt < _total) { next(); return; }
  _done = true;
  _deadline = Client::Clock::now() + std::chrono::milliseconds(lingerMs);
  if (_cb) _cb(State::NotConfirmed, _attempt, _total);
}

bool DmSender::onAck(uint32_t ack) {
  if (!_active) return false;
  for (uint32_t a : _acks) {
    if (a != ack) continue;
    _active = false; _done = true;
    if (_cb) _cb(State::Delivered, _attempt, _total);
    return true;
  }
  return false;
}

}  // namespace meshsyd
