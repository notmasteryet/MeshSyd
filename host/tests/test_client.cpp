// Protocol client tests against a scripted fake node. Frames are built the way
// meshcore/examples/companion_radio/MyMesh.cpp builds them.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <vector>
#include <chrono>
#include <thread>
#include "../companion/Client.h"

using namespace meshsyd;
using namespace meshsyd::proto;
using Bytes = std::vector<uint8_t>;

static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); g_fail++; } } while (0)

// Fake node: records frames from the client; a responder may answer each command.
struct FakeNode : Transport {
  std::vector<Bytes> sent;              // decoded payloads the client wrote
  Bytes rx;                             // bytes waiting to be read by the client
  std::function<void(const Bytes&)> responder;
  bool write(const uint8_t* d, size_t n) override {
    assert(n >= 3 && d[0] == '<');
    size_t len = d[1] | (d[2] << 8);
    assert(len == n - 3);
    sent.emplace_back(d + 3, d + n);
    if (responder) responder(sent.back());
    return true;
  }
  int read(uint8_t* b, size_t cap, int timeout_ms) override {
    if (rx.empty() && timeout_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(timeout_ms));
    size_t n = rx.size() < cap ? rx.size() : cap;
    memcpy(b, rx.data(), n);
    rx.erase(rx.begin(), rx.begin() + long(n));
    return int(n);
  }
  void reply(const Bytes& payload) {
    rx.push_back('>'); rx.push_back(uint8_t(payload.size())); rx.push_back(uint8_t(payload.size() >> 8));
    rx.insert(rx.end(), payload.begin(), payload.end());
  }
  void garbage(const char* s) { rx.insert(rx.end(), s, s + strlen(s)); }
};

static void put32(Bytes& b, uint32_t x) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(x >> (8 * i))); }
static void putStr(Bytes& b, const char* s, size_t field) { size_t n = strlen(s); for (size_t i = 0; i < field; i++) b.push_back(i < n ? uint8_t(s[i]) : 0); }

static Bytes deviceInfo() {
  Bytes f{ RESP_DEVICE_INFO, 14, 75, 16 };
  put32(f, 123456);
  putStr(f, "3 Dec 2026", 12);
  putStr(f, "CYD LR1121", 40);
  putStr(f, "v1.18.0", 20);
  f.push_back(0); f.push_back(0);
  assert(f.size() == 82);   // same as the BLE log: writeBytes sz=82
  return f;
}
static Bytes selfInfo(const char* name) {
  Bytes f{ RESP_SELF_INFO, ADV_CHAT, 22, 22 };
  for (int i = 0; i < 32; i++) f.push_back(uint8_t(0xA0 + i));
  put32(f, uint32_t(int32_t(35123456))); put32(f, uint32_t(int32_t(-97654321)));
  f.push_back(0); f.push_back(0); f.push_back(0); f.push_back(0);
  put32(f, 910525); put32(f, 62500); f.push_back(7); f.push_back(5);
  f.insert(f.end(), name, name + strlen(name));
  return f;
}
static Bytes contact(uint8_t code, uint8_t first, const char* name, uint8_t path_len) {
  Bytes f{ code };
  for (int i = 0; i < 32; i++) f.push_back(uint8_t(first + i));
  f.push_back(ADV_CHAT); f.push_back(0); f.push_back(path_len);
  for (int i = 0; i < 64; i++) f.push_back(0);
  putStr(f, name, 32);
  put32(f, 1764700000); put32(f, 0); put32(f, 0); put32(f, 1764700100);
  assert(f.size() == 148);  // same as the BLE log: writeBytes sz=148
  return f;
}

static void pollAll(Client& c, int n = 20) { for (int i = 0; i < n; i++) c.poll(0); }

static void testHandshakeWithBootGarbage() {
  printf("handshake through boot garbage\n");
  FakeNode node;
  Client c(node);
  node.garbage("ets Jul 29 2019 12:21:46\r\nrst:0x1 (POWERON_RESET),boot:0x13 > junk\r\n");
  node.responder = [&](const Bytes& cmd) {
    if (cmd[0] == CMD_DEVICE_QUERY) { CHECK(cmd.size() == 2 && cmd[1] == APP_TARGET_VER); node.reply(deviceInfo()); }
    if (cmd[0] == CMD_APP_START) { CHECK(cmd.size() >= 8); node.reply(selfInfo("Pocket")); }
  };
  SelfInfo got; bool ok = false;
  c.connect("test", [&](const SelfInfo* s, int e) { ok = !e && s; if (s) got = *s; });
  pollAll(c);
  CHECK(ok);
  CHECK(got.name == "Pocket");
  CHECK(got.freq_mhz > 910.52 && got.freq_mhz < 910.53);
  CHECK(got.bw_khz == 62.5 && got.sf == 7 && got.cr == 5);
  CHECK(got.lat > 35.12 && got.lon < -97.65);
  CHECK(c.device().max_contacts == 150 && c.device().max_channels == 16);
  CHECK(c.device().version == "v1.18.0");
}

static void testContactsStream() {
  printf("contacts stream\n");
  FakeNode node;
  Client c(node);
  node.responder = [&](const Bytes& cmd) {
    if (cmd[0] != CMD_GET_CONTACTS) return;
    Bytes start{ RESP_CONTACTS_START }; put32(start, 2); node.reply(start);
    node.reply(contact(RESP_CONTACT, 0x10, "Alice", 0xFF));
    node.reply(contact(RESP_CONTACT, 0x20, "Repeater-1", 2));
    Bytes end{ RESP_END_OF_CONTACTS }; put32(end, 1764700100); node.reply(end);
  };
  std::vector<Contact> got;
  c.getContacts([&](const std::vector<Contact>* l, int e) { CHECK(!e); if (l) got = *l; });
  pollAll(c);
  CHECK(got.size() == 2);
  CHECK(got.size() == 2 && got[0].name == "Alice" && !got[0].hasRoute());
  CHECK(got.size() == 2 && got[1].name == "Repeater-1" && got[1].hasRoute() && got[1].pub[0] == 0x20);
  CHECK(c.idle());
}

static void testMessageWaitingDrain() {
  printf("MSG_WAITING drains the queue (DM v3, signed DM, channel v3)\n");
  FakeNode node;
  Client c(node);
  std::deque<Bytes> queue;
  { Bytes m{ RESP_CONTACT_MSG_RECV_V3, uint8_t(int8_t(-22)), 0, 0, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 3, TXT_PLAIN };
    put32(m, 1764701000); const char* t = "hello there"; m.insert(m.end(), t, t + strlen(t)); queue.push_back(m); }
  { Bytes m{ RESP_CONTACT_MSG_RECV_V3, 40, 0, 0, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0xFF, TXT_SIGNED_PLAIN };
    put32(m, 1764701001); m.push_back(1); m.push_back(2); m.push_back(3); m.push_back(4);
    const char* t = "signed"; m.insert(m.end(), t, t + strlen(t)); queue.push_back(m); }
  { Bytes m{ RESP_CHANNEL_MSG_RECV_V3, 20, 0, 0, 2, 1, TXT_PLAIN };
    put32(m, 1764701002); const char* t = "Bob: on channel"; m.insert(m.end(), t, t + strlen(t)); queue.push_back(m); }
  int syncs = 0;
  node.responder = [&](const Bytes& cmd) {
    if (cmd[0] != CMD_SYNC_NEXT_MESSAGE) return;
    syncs++;
    if (queue.empty()) node.reply({ RESP_NO_MORE_MESSAGES });
    else { node.reply(queue.front()); queue.pop_front(); }
  };
  std::vector<InMessage> got;
  c.events.onMessage = [&](const InMessage& m) { got.push_back(m); };
  node.reply({ PUSH_MSG_WAITING });
  pollAll(c, 40);
  CHECK(got.size() == 3);
  CHECK(syncs == 4);
  if (got.size() == 3) {
    CHECK(!got[0].channel && got[0].text == "hello there" && got[0].snr == -5.5f && got[0].path_len == 3);
    CHECK(got[0].pub_prefix[0] == 0x10 && got[0].sender_ts == 1764701000);
    CHECK(got[1].text == "signed" && got[1].path_len == 0xFF);
    CHECK(got[2].channel && got[2].chan_idx == 2 && got[2].text == "Bob: on channel" && got[2].snr == 5.0f);
  }
}

static void testErrorAndTimeout() {
  printf("error frame and command timeout\n");
  FakeNode node;
  Client c(node);
  c.commandTimeoutMs = 1;
  node.responder = [&](const Bytes& cmd) { if (cmd[0] == CMD_GET_CHANNEL && cmd[1] == 5) node.reply({ RESP_ERR, ERR_NOT_FOUND }); };
  int e1 = -1, e2 = -1;
  c.getChannel(5, [&](const Channel*, int e) { e1 = e; });
  c.getChannel(6, [&](const Channel*, int e) { e2 = e; });   // fake node never answers this one
  pollAll(c, 3);
  CHECK(e1 == ERR_NOT_FOUND);
  for (int i = 0; i < 50 && e2 < 0; i++) { c.poll(1); }
  CHECK(e2 == ERR_TIMEOUT);
  CHECK(c.idle());
}

static void testRadioStats() {
  printf("radio stats (noise floor)\n");
  FakeNode node;
  Client c(node);
  node.responder = [&](const Bytes& cmd) {
    if (cmd[0] != CMD_GET_STATS || cmd[1] != STATS_RADIO) return;
    Bytes f{ RESP_STATS, STATS_RADIO };
    int16_t nf = -112; f.push_back(uint8_t(nf)); f.push_back(uint8_t(uint16_t(nf) >> 8));
    f.push_back(uint8_t(int8_t(-95))); f.push_back(uint8_t(int8_t(26)));
    put32(f, 12); put32(f, 340);
    node.reply(f);
  };
  RadioStats s; bool ok = false;
  c.getRadioStats([&](const RadioStats* r, int e) { ok = !e && r; if (r) s = *r; });
  pollAll(c);
  CHECK(ok && s.noise_floor == -112 && s.last_rssi == -95 && s.last_snr == 6.5f && s.rx_air_s == 340);
}

// DM retry: routed contact, no ACK for 3 direct tries, path reset, flood try ACKed.
static void testDmRetryRouted() {
  printf("DM retry: 3 direct + reset path + flood, ACK on the flood try\n");
  FakeNode node;
  Client c(node);
  uint32_t ack_base = 0x1000;
  node.responder = [&](const Bytes& cmd) {
    if (cmd[0] == CMD_SEND_TXT_MSG) {
      uint8_t attempt = cmd[2];
      Bytes f{ RESP_SENT, uint8_t(attempt == 3 ? 1 : 0) }; put32(f, ack_base + attempt); put32(f, 20);   // 20 ms ACK timeout keeps the test fast
      node.reply(f);
    } else if (cmd[0] == CMD_RESET_PATH) node.reply({ RESP_OK });
  };
  Contact to; to.pub[0] = 0x10; to.out_path_len = 1; to.name = "Alice";
  DmSender dm(c);
  dm.extraWaitMs = 0;
  std::vector<std::string> log;
  c.events.onSendConfirmed = [&](uint32_t ack, uint32_t) { dm.onAck(ack); };
  dm.send(to, "hi", 1764702000, [&](DmSender::State st, int a, int t) {
    log.push_back(std::to_string(int(st)) + ":" + std::to_string(a) + "/" + std::to_string(t));
    if (st == DmSender::State::Sending && a == 4) { Bytes p{ PUSH_SEND_CONFIRMED }; put32(p, ack_base + 3); put32(p, 1500); node.reply(p); }
  });
  for (int i = 0; i < 200 && dm.busy(); i++) { c.poll(1); dm.tick(); }
  // order of commands: 3 sends, reset path, 1 send; all with the same timestamp
  std::vector<uint8_t> codes;
  for (auto& s : node.sent) codes.push_back(s[0]);
  CHECK((codes == std::vector<uint8_t>{ CMD_SEND_TXT_MSG, CMD_SEND_TXT_MSG, CMD_SEND_TXT_MSG, CMD_RESET_PATH, CMD_SEND_TXT_MSG }));
  for (auto& s : node.sent) if (s[0] == CMD_SEND_TXT_MSG) CHECK(s[3] == (1764702000 & 0xFF) && s[7] == 0x10);
  CHECK(!log.empty() && log.back() == "1:4/4");
  if (log.empty() || log.back() != "1:4/4") { for (auto& l : log) printf("    %s\n", l.c_str()); }   // Delivered after attempt 4 of 4
}

static void testDmRetryNotConfirmedThenLateAck() {
  printf("DM retry: no route, 3 flood tries, not confirmed\n");
  FakeNode node;
  Client c(node);
  node.responder = [&](const Bytes& cmd) {
    if (cmd[0] == CMD_SEND_TXT_MSG) { Bytes f{ RESP_SENT, 1 }; put32(f, 0x2000 + cmd[2]); put32(f, 0); node.reply(f); }
  };
  Contact to; to.pub[0] = 0x30; to.out_path_len = kOutPathUnknown;
  DmSender dm(c);
  dm.extraWaitMs = 0; dm.lingerMs = 50;
  DmSender::State last = DmSender::State::Sending; int lastA = 0;
  dm.send(to, "anyone?", 1764703000, [&](DmSender::State st, int a, int) { last = st; lastA = a; });
  for (int i = 0; i < 200 && dm.busy(); i++) { c.poll(1); dm.tick(); }
  CHECK(last == DmSender::State::NotConfirmed && lastA == 3);
  int sends = 0; for (auto& s : node.sent) if (s[0] == CMD_SEND_TXT_MSG) sends++;
  CHECK(sends == 3);
  CHECK(dm.onAck(0x2001));                     // late ACK for attempt 2 within the linger window
  CHECK(last == DmSender::State::Delivered);
}

// The node's contact table was full: it overwrote its oldest contact and says which (PUSH_CONTACT_DELETED);
// a room post carries its author's key prefix before the text (TXT_SIGNED_PLAIN)
static void testPushesContactDeletedAndRoomPost() {
  printf("pushes: contact deleted, contacts full, room post author\n");
  FakeNode node;
  Client c(node);
  PubKey gone{}; bool full = false; InMessage got; bool msg = false;
  c.events.onContactDeleted = [&](const PubKey& k) { gone = k; };
  c.events.onContactsFull = [&]() { full = true; };
  c.events.onMessage = [&](const InMessage& m) { got = m; msg = true; };
  Bytes p{ PUSH_CONTACT_DELETED };
  for (int i = 0; i < 32; i++) p.push_back(uint8_t(0x40 + i));
  node.reply(p);
  node.reply({ PUSH_CONTACTS_FULL });
  // RESP_CONTACT_MSG_RECV_V3: snr, 2 reserved, 6 prefix, path_len, txt_type, ts, [author 4], text
  Bytes m{ RESP_CONTACT_MSG_RECV_V3, 20, 0, 0, 0x9E, 0xF0, 0x2F, 0x52, 0x11, 0x22, 1, TXT_SIGNED_PLAIN };
  put32(m, 1797206820);
  for (uint8_t b : { 0xA1, 0xB2, 0xC3, 0xD4 }) m.push_back(b);
  for (const char* t = "hello room"; *t; t++) m.push_back(uint8_t(*t));
  node.responder = [&](const Bytes& cmd) {
    if (cmd[0] == CMD_SYNC_NEXT_MESSAGE) { if (!msg) node.reply(m); else node.reply({ RESP_NO_MORE_MESSAGES }); }
  };
  node.reply({ PUSH_MSG_WAITING });
  for (int i = 0; i < 50 && !(msg && full); i++) c.poll(1);
  CHECK(gone[0] == 0x40 && gone[31] == 0x5F);
  CHECK(full);
  CHECK(msg && got.text == "hello room" && got.signer[0] == 0xA1 && got.signer[3] == 0xD4 && got.sender_ts == 1797206820u);
}

int main() {
  testPushesContactDeletedAndRoomPost();
  testHandshakeWithBootGarbage();
  testContactsStream();
  testMessageWaitingDrain();
  testErrorAndTimeout();
  testRadioStats();
  testDmRetryRouted();
  testDmRetryNotConfirmedThenLateAck();
  printf(g_fail ? "%d check(s) FAILED\n" : "all tests passed\n", g_fail);
  return g_fail ? 1 : 0;
}
