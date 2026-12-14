// A MeshCore repeater's / room server's / sensor's USB console: its text CLI (not companion frames).
// Everything MeshSyd knows about that CLI lives here: how a command and its reply are framed, the
// commands it sends, and the formats of their replies (stats JSON, clock, neighbors, posts).
//
// Framing: the console echoes each byte as it comes (no '\n'); '\r' ends the line. The repeater's echo
// of '\r' is "\r\n", the room server's a bare "\r". Then the reply: one line "  -> <text>\r\n". Some
// commands print lines of their own before it ("neighbors" inside the reply, "posts" and "get acl" before).
// A "set" saves to flash first: on a RAK the reply comes ~0.5 s later.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "Client.h"   // Transport

namespace meshsyd {

struct ConsoleStats {   // stats-core, stats-radio, stats-packets
  int batt_mv = 0, errors = 0, queue = 0;
  uint32_t uptime = 0;
  int noise = 0, rssi = 0;
  float snr = 0;
  uint32_t tx_air = 0, rx_air = 0;
  uint32_t recv = 0, sent = 0, flood_tx = 0, direct_tx = 0, flood_rx = 0, direct_rx = 0, recv_err = 0;
};

struct ConsoleNeighbor { uint8_t prefix[4]; uint32_t secs_ago; int8_t snr4; };   // "HEX8:secs:snr4"

struct ConsolePost { uint32_t ts; uint8_t author[4]; std::string text; };   // MeshSyd's room/ "posts"

struct ConsoleRadio { float freq = 0, bw = 0; int sf = 0, cr = 0; };

class Console {
public:
  explicit Console(Transport& t) : _t(t) {}
  bool dead() const { return _dead; }   // the link closed
  // the last command and its reply (for a log of what was done)
  const std::string& lastCmd() const { return _last_cmd; }
  const std::string& lastReply() const { return _last_reply; }

  // One command line. false: the link closed, or nothing came back (no echo). reply = the "  -> " line's
  // text, "" when it answered nothing; lines = what it printed between our echo and the reply.
  bool run(const std::string& cmd, std::string* reply, int timeout_ms = 1500, std::string* lines = nullptr);
  // A change that answers "OK..." (or `expect`). false: refused or no answer; err = its words or "No answer".
  bool change(const std::string& cmd, std::string* err = nullptr, const char* expect = "OK", int timeout_ms = 3000);

  bool probe(int wait_ms, std::string* ver);             // a console there? ("" then "ver")
  bool get(const std::string& key, std::string* value);  // "get <key>" -> value ("> value")

  // what it is and how it's set
  bool radio(ConsoleRadio* r);
  bool defaultScope(std::string* name);   // "" = none
  bool stats(ConsoleStats* s);            // false only when none of the three answered
  bool clock(uint32_t* epoch);            // UTC, to the minute
  bool neighbors(std::vector<ConsoleNeighbor>* out);
  bool posts(uint32_t since, std::vector<ConsolePost>* out);   // false: no answer or a stock room firmware

  // changes (err: as change())
  bool setTime(uint32_t epoch, std::string* err);   // forward only (MeshCore)
  bool setRadio(const ConsoleRadio& r, std::string* err);   // applies after a reboot
  bool setTx(int dbm, std::string* err);
  bool setPathHashMode(int mode, std::string* err);   // 0..2 = 1..3 bytes
  bool setRepeat(bool on, std::string* err);           // a room server refuses "on"
  bool setDefaultScope(const std::string& name, std::string* err);   // "" = none
  bool setName(const std::string& name, std::string* err);
  bool setAdminPassword(const std::string& pw, std::string* err);
  bool setGuestPassword(const std::string& pw, std::string* err);   // "" = none
  bool advert(bool flood, std::string* err);
  bool roomPost(const std::string& text, std::string* err);
  void reboot();

  // reply formats (static: tested on their own)
  static size_t replyAt(const std::string& in);   // "  -> " at a line's start, or npos
  static double jsonNum(const std::string& js, const char* key);   // {"key":123,...} -> 123 (0: missing)
  static bool parseRadio(const std::string& v, ConsoleRadio* r);   // "910.525,62.5,7,5"
  static bool parseClock(const std::string& v, uint32_t* epoch);   // "23:06 - 13/12/2026 UTC"
  static void parseNeighbors(const std::string& v, std::vector<ConsoleNeighbor>* out);
  static void parsePosts(const std::string& lines, uint32_t since, std::vector<ConsolePost>* out);

private:
  Transport& _t;
  bool _dead = false;
  std::string _last_cmd, _last_reply;
};

}  // namespace meshsyd
