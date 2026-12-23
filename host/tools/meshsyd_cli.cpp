// meshsyd-cli: talks to a MeshCore companion node over USB serial (companion protocol).
//
//   meshsyd-cli <port|host:port> info                    node, radio, battery, noise floor
//   meshsyd-cli <port> contacts
//   meshsyd-cli <port> channels
//   meshsyd-cli <port> listen                  print incoming messages and adverts (Ctrl-C to stop)
//   meshsyd-cli <port> dm <name|hex-prefix> <text...>   with MeshSyd's retry policy
//   meshsyd-cli <port> chan <index> <text...>
//   meshsyd-cli <port> advert [flood]
//   meshsyd-cli <port> settime                 set the node clock from this computer
#include <chrono>
#include <csignal>
#include <memory>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include "../companion/Client.h"
#include "../platform/posix/TcpSocket.h"

using namespace meshsyd;

static volatile bool g_stop = false;

static std::string hex(const uint8_t* p, size_t n) {
  static const char* d = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; i++) { s += d[p[i] >> 4]; s += d[p[i] & 15]; }
  return s;
}
static const char* typeName(uint8_t t) {
  switch (t) { case 1: return "chat"; case 2: return "repeater"; case 3: return "room"; case 4: return "sensor"; default: return "?"; }
}
static std::string route(const Contact& c) {
  if (!c.hasRoute()) return "flood";
  int hops = c.out_path_len & 0x3F;
  return hops == 0 ? "direct" : std::to_string(hops) + " hop" + (hops == 1 ? "" : "s");
}

// Runs the client until `done` is set (or timeout / unplug). Returns false on timeout or close.
static bool runUntil(Client& c, DmSender* dm, bool& done, int timeout_ms) {
  auto end = Client::Clock::now() + std::chrono::milliseconds(timeout_ms);
  while (!done && !g_stop) {
    if (!c.poll(50)) { fprintf(stderr, "port closed\n"); return false; }
    if (dm) dm->tick();
    if (timeout_ms > 0 && Client::Clock::now() > end) return false;
  }
  return true;
}

int main(int argc, char** argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s <port> info|contacts|channels|listen|dm|chan|telemetry|advert|settime ...\n", argv[0]);
    return 2;
  }
  std::string cmd = argv[2];
  signal(SIGINT, [](int) { g_stop = true; });

  std::string err;
  std::unique_ptr<Transport> port(openTransport(argv[1], &err));   // /dev/... or host:port
  if (!port) { fprintf(stderr, "%s\n", err.c_str()); return 1; }
  Client c(*port);
  c.events.onUnhandled = [](const uint8_t* f, size_t n) {
    if (getenv("MESHSYD_TRACE")) fprintf(stderr, "[frame 0x%02x, %zu bytes]\n", f[0], n);
  };

  // Handshake, retried: opening the port may reset the board, which then needs ~2 s to boot.
  SelfInfo self;
  bool ok = false;
  for (int attempt = 0; attempt < 4 && !ok && !g_stop; attempt++) {
    bool done = false;
    c.connect("meshsyd-cli", [&](const SelfInfo* s, int e) { if (!e && s) { self = *s; ok = true; } done = true; });
    runUntil(c, nullptr, done, 7000);
    if (!ok) fprintf(stderr, "no answer from node, retrying...\n");
  }
  if (!ok) { fprintf(stderr, "node did not answer: is it running a *_usb (or USB companion) firmware?\n"); return 1; }

  std::vector<Contact> contacts;
  auto loadContacts = [&]() {
    bool done = false;
    c.getContacts([&](const std::vector<Contact>* l, int e) { if (!e && l) contacts = *l; done = true; });
    return runUntil(c, nullptr, done, 15000);
  };

  if (cmd == "info") {
    const DeviceInfo& d = c.device();
    printf("node      %s  (%s)\n", self.name.c_str(), hex(self.pub.data(), 4).c_str());
    printf("firmware  %s %s, protocol %u, %s\n", d.version.c_str(), d.build_date.c_str(), d.fw_ver, d.manufacturer.c_str());
    printf("radio     %.3f MHz  BW%g  SF%u  CR%u  %u dBm (max %u)\n", self.freq_mhz, self.bw_khz, self.sf, self.cr, self.tx_power, self.max_tx_power);
    printf("path hash %u byte(s) per hop\n", d.path_hash_mode + 1);
    c.getDefaultScope([&](const std::string* n, int e) { if (!e) printf("region    %s\n", n && !n->empty() ? n->c_str() : "none"); });
    bool done = false;
    c.getBattery([&](const uint16_t* mv, int e) { if (!e) printf("battery   %u mV\n", *mv); });
    c.getRadioStats([&](const RadioStats* s, int e) {
      if (!e) printf("noise     %d dBm   last RX %d dBm / SNR %.1f dB   airtime tx %us rx %us\n",
                     s->noise_floor, s->last_rssi, s->last_snr, s->tx_air_s, s->rx_air_s);
    });
    c.getTime([&](const uint32_t* t, int e) {
      if (!e) { long d = long(*t) - long(time(nullptr)); printf("clock     %u (%+ld s vs this computer)\n", *t, d); }
      done = true;
    });
    runUntil(c, nullptr, done, 10000);
  } else if (cmd == "contacts") {
    if (!loadContacts()) return 1;
    for (auto& k : contacts)
      printf("%-10s %-9s %-10s %s\n", hex(k.pub.data(), 4).c_str(), typeName(k.type), route(k).c_str(), k.name.c_str());
    printf("%zu contacts\n", contacts.size());
  } else if (cmd == "channels") {
    int n = c.device().max_channels ? c.device().max_channels : 8;
    int left = n;
    for (int i = 0; i < n; i++)
      c.getChannel(uint8_t(i), [&, i](const Channel* ch, int e) {
        if (!e && ch && !ch->name.empty()) printf("%2d  %-24s %s\n", i, ch->name.c_str(), hex(ch->secret.data(), 16).c_str());
        left--;
      });
    bool done = false;
    while (left > 0 && !g_stop) { if (!c.poll(50)) return 1; }
    (void)done;
  } else if (cmd == "listen") {
    loadContacts();
    auto nameOf = [&](const uint8_t* prefix) {
      for (auto& k : contacts) if (memcmp(k.pub.data(), prefix, 6) == 0) return k.name;
      return hex(prefix, 6);
    };
    c.events.onMessage = [&](const InMessage& m) {
      char when[16]; time_t t = m.sender_ts; strftime(when, sizeof(when), "%H:%M:%S", localtime(&t));
      std::string via = m.path_len == 0xFF ? "direct" : std::to_string(m.path_len & 0x3F) + " hops";
      if (m.channel) printf("[%s] #%u %s  (SNR %.1f, %s)\n", when, m.chan_idx, m.text.c_str(), m.snr, via.c_str());
      else printf("[%s] %s: %s  (SNR %.1f, %s)\n", when, nameOf(m.pub_prefix.data()).c_str(), m.text.c_str(), m.snr, via.c_str());
      fflush(stdout);
    };
    c.events.onNewContact = [](const Contact& k) { printf("new node heard: %s (%s)\n", k.name.c_str(), typeName(k.type)); fflush(stdout); };
    c.events.onAdvert = [&](const PubKey& k) { printf("advert: %s\n", nameOf(k.data()).c_str()); fflush(stdout); };
    if (argc > 3 && std::string(argv[3]) == "raw")   // listen raw: every packet the node hears
      c.events.onRawRx = [](int8_t snr4, int8_t rssi, const uint8_t* raw, size_t len) {
        printf("raw rssi %d snr %.1f len %zu: %s\n", rssi, snr4 / 4.0, len, hex(raw, len < 12 ? len : 12).c_str()); fflush(stdout); };
    c.syncMessages();   // anything that arrived before we connected
    printf("listening on %s as %s (Ctrl-C to stop)\n", argv[1], self.name.c_str());
    bool never = false;
    runUntil(c, nullptr, never, 0);
  } else if (cmd == "dm" && argc >= 5) {
    if (!loadContacts()) return 1;
    std::string who = argv[3];
    const Contact* to = nullptr;
    for (auto& k : contacts) if (k.name == who) { to = &k; break; }
    if (!to) for (auto& k : contacts) if (hex(k.pub.data(), 32).rfind(who, 0) == 0) { to = &k; break; }
    if (!to) { fprintf(stderr, "no contact '%s'\n", who.c_str()); return 1; }
    std::string text;
    for (int i = 4; i < argc; i++) { if (i > 4) text += ' '; text += argv[i]; }
    DmSender dm(c);
    dm.lingerMs = 0;
    bool done = false;
    int rc = 1;
    c.events.onSendConfirmed = [&](uint32_t ack, uint32_t rtt) { if (dm.onAck(ack)) printf("  round trip %u ms\n", rtt); };
    dm.send(*to, text, uint32_t(time(nullptr)), [&](DmSender::State st, int a, int total) {
      switch (st) {
        case DmSender::State::Sending: printf("attempt %d/%d sent\n", a, total); break;
        case DmSender::State::Delivered: printf("delivered\n"); rc = 0; done = true; break;
        case DmSender::State::NotConfirmed: printf("not confirmed after %d attempts\n", a); done = true; break;
        case DmSender::State::Failed: printf("node refused the send\n"); done = true; break;
      }
      fflush(stdout);
    });
    runUntil(c, &dm, done, 120000);
    return rc;
  } else if (cmd == "telemetry" && argc >= 4) {   // telemetry <name|hex prefix>: ask a contact, wait 60 s
    if (!loadContacts()) return 1;
    std::string who = argv[3];
    const Contact* to = nullptr;
    for (auto& k : contacts) if (k.name == who) { to = &k; break; }
    if (!to) for (auto& k : contacts) if (hex(k.pub.data(), 32).rfind(who, 0) == 0) { to = &k; break; }
    if (!to) { fprintf(stderr, "no contact '%s'\n", who.c_str()); return 1; }
    bool done = false; int rc = 1;
    auto t0 = std::chrono::steady_clock::now();
    c.events.onUnhandled = [&](const uint8_t* f, size_t n) {
      if (n < 8 || f[0] != meshsyd::proto::PUSH_TELEMETRY_RESPONSE) return;
      long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
      printf("telemetry from %s after %ld ms: %s\n", hex(f + 2, 6).c_str(), ms, hex(f + 8, n - 8).c_str());
      for (size_t i = 8; i + 2 <= n;) {   // Cayenne LPP: channel, type, value
        uint8_t ty = f[i + 1]; const uint8_t* v = f + i + 2;
        auto be = [&](int k) { long x = 0; for (int j = 0; j < k; j++) x = (x << 8) | v[j]; return x; };
        if (ty == 116 && i + 4 <= n) { printf("  ch%u voltage %.2f V\n", f[i], be(2) / 100.0); i += 4; }
        else if (ty == 103 && i + 4 <= n) { printf("  ch%u temperature %.1f C\n", f[i], (int16_t)be(2) / 10.0); i += 4; }
        else if (ty == 136 && i + 11 <= n) { printf("  ch%u gps\n", f[i]); i += 11; }
        else { printf("  ch%u type %u (not decoded)\n", f[i], ty); break; }
      }
      rc = 0; done = true;
    };
    c.sendTelemetryReq(to->pub, [&](const SentInfo* s, int e) {
      if (e || !s) { printf("node refused the request (%d)\n", e); done = true; return; }
      printf("request sent to %s (%s), timeout %u ms\n", to->name.c_str(), s->flood ? "flood" : "direct", s->timeout_ms);
      fflush(stdout);
    });
    runUntil(c, nullptr, done, 60000);
    if (!done || rc) printf("no telemetry reply\n");
    return rc;
  } else if (cmd == "chan" && argc >= 5) {
    std::string text;
    for (int i = 4; i < argc; i++) { if (i > 4) text += ' '; text += argv[i]; }
    bool done = false; int rc = 1;
    c.sendChannelText(uint8_t(atoi(argv[3])), uint32_t(time(nullptr)), text, [&](int e) {
      printf(e ? "send failed (%d)\n" : "sent\n", e); rc = e ? 1 : 0; done = true; });
    runUntil(c, nullptr, done, 10000);
    return rc;
  } else if (cmd == "power" && argc >= 4) {   // power <dBm>: TX power
    bool done = false; int rc = 1;
    c.setTxPower(int8_t(atoi(argv[3])), [&](int e) { printf(e ? "failed (%d)\n" : "tx power set\n", e); rc = e ? 1 : 0; done = true; });
    runUntil(c, nullptr, done, 10000);
    return rc;
  } else if (cmd == "advert") {
    bool flood = argc > 3 && std::string(argv[3]) == "flood";
    bool done = false;
    c.sendAdvert(flood, [&](int e) { printf(e ? "advert failed (%d)\n" : "advert sent\n", e); done = true; });
    runUntil(c, nullptr, done, 10000);
  } else if (cmd == "settime") {
    bool done = false;
    c.setTime(uint32_t(time(nullptr)), [&](int e) { printf(e ? "node refused (clock can't go backwards once trusted)\n" : "clock set\n"); done = true; });
    runUntil(c, nullptr, done, 10000);
  } else {
    fprintf(stderr, "unknown command '%s'\n", cmd.c_str());
    return 2;
  }
  return 0;
}
