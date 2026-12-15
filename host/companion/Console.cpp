#include "Console.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace meshsyd {

static uint32_t now_ms() {
  using namespace std::chrono;
  return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

static void trim_eol(std::string* s) {
  while (!s->empty() && (s->back() == '\n' || s->back() == '\r' || s->back() == ' ')) s->pop_back();
}

size_t Console::replyAt(const std::string& in) {   // (a post's text may hold "  -> " too: only at a line's start)
  for (size_t p = in.find("  -> "); p != std::string::npos; p = in.find("  -> ", p + 1))
    if (p > 0 && (in[p - 1] == '\r' || in[p - 1] == '\n')) return p;
  return std::string::npos;
}

bool Console::run(const std::string& cmd, std::string* reply, int timeout_ms, std::string* lines) {
  if (reply) reply->clear();
  if (lines) lines->clear();
  _last_cmd = cmd;
  _last_reply.clear();
  if (_dead) return false;
  uint8_t b[512];
  for (;;) {   // output nobody asked for (e.g. a late reply)
    int n = _t.read(b, sizeof(b), 0);
    if (n < 0) { _dead = true; return false; }
    if (n == 0) break;
  }
  std::string line = cmd + "\r";
  if (!_t.write((const uint8_t*)line.data(), line.size())) { _dead = true; return false; }
  std::string in;
  const uint32_t start = now_ms();
  uint32_t last = start;
  const bool multi = cmd.compare(0, 9, "neighbors") == 0 || cmd.compare(0, 11, "sensor list") == 0;   // replies with lines of their own: wait for quiet
  for (;;) {
    int n = _t.read(b, sizeof(b), 20);
    if (n < 0) { _dead = true; return false; }
    uint32_t now = now_ms();
    if (n > 0) { in.append((const char*)b, size_t(n)); last = now; }
    bool echoed = in.find('\r') != std::string::npos;   // our line came back
    bool got = replyAt(in) != std::string::npos;
    if (got && in.size() >= 2 && in.compare(in.size() - 2, 2, "\r\n") == 0 && (!multi || now - last >= 60)) break;
    if (echoed && !got && cmd.empty() && now - last >= 300) break;   // the empty line answers nothing
    if (now - start > uint32_t(timeout_ms)) { if (!echoed) return false; break; }
  }
  size_t r = replyAt(in);
  if (lines) {
    size_t a = in.find('\r');
    a = a == std::string::npos ? 0 : a + 1;
    if (a < in.size() && in[a] == '\n') a++;
    size_t e = r == std::string::npos ? in.size() : r;
    if (e > a) *lines = in.substr(a, e - a);
  }
  if (r != std::string::npos) { _last_reply = in.substr(r + 5); trim_eol(&_last_reply); }
  if (reply) *reply = _last_reply;
  return true;
}

bool Console::change(const std::string& cmd, std::string* err, const char* expect, int timeout_ms) {
  std::string r;
  bool answered = run(cmd, &r, timeout_ms);
  if (answered && r.compare(0, strlen(expect), expect) == 0) { if (err) err->clear(); return true; }
  if (err) *err = !answered || r.empty() ? "No answer" : r;
  return false;
}

bool Console::probe(int wait_ms, std::string* ver) {
  std::string r;
  if (!run("", &r, wait_ms)) return false;   // ends whatever is in its line buffer (our companion frames)
  if (!run("ver", &r, wait_ms) || r.empty() || r == "Unknown command") return false;
  if (ver) *ver = r;
  return true;
}

bool Console::get(const std::string& key, std::string* value) {
  std::string r;
  if (!run("get " + key, &r) || r.compare(0, 2, "> ") != 0) return false;
  if (value) *value = r.substr(2);
  return true;
}

// ---- reading ----
double Console::jsonNum(const std::string& js, const char* key) {
  std::string q = std::string("\"") + key + "\":";
  size_t p = js.find(q);
  return p == std::string::npos ? 0 : atof(js.c_str() + p + q.size());
}

bool Console::parseRadio(const std::string& v, ConsoleRadio* r) {
  ConsoleRadio x;
  if (sscanf(v.c_str(), "%f,%f,%d,%d", &x.freq, &x.bw, &x.sf, &x.cr) != 4) return false;
  *r = x;
  return true;
}

bool Console::parseClock(const std::string& v, uint32_t* epoch) {
  int hh, mm, d, mo, y;
  if (sscanf(v.c_str(), "%d:%d - %d/%d/%d", &hh, &mm, &d, &mo, &y) != 5 || y < 1970 || mo < 1 || mo > 12) return false;
  y -= mo <= 2;   // days from civil (UTC)
  long era = y / 400;
  unsigned yoe = unsigned(y - era * 400);
  unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = era * 146097 + long(doe) - 719468;
  *epoch = uint32_t(days * 86400L + hh * 3600L + mm * 60L);
  return true;
}

static bool hex4(const char* h, uint8_t out[4]) {
  for (int k = 0; k < 4; k++) {
    char b2[3] = { h[2 * k], h[2 * k + 1], 0 };
    char* e;
    out[k] = (uint8_t)strtoul(b2, &e, 16);
    if (*e) return false;
  }
  return true;
}

void Console::parseNeighbors(const std::string& v, std::vector<ConsoleNeighbor>* out) {   // or "-none-"
  out->clear();
  for (size_t p = 0; p < v.size();) {
    size_t e = v.find('\n', p);
    if (e == std::string::npos) e = v.size();
    std::string ln = v.substr(p, e - p);
    p = e + 1;
    char hex[16]; unsigned long ago; int snr;
    if (sscanf(ln.c_str(), "%15[0-9A-Fa-f]:%lu:%d", hex, &ago, &snr) != 3 || strlen(hex) < 8) continue;
    ConsoleNeighbor nb;
    if (!hex4(hex, nb.prefix)) continue;
    nb.secs_ago = uint32_t(ago);
    nb.snr4 = int8_t(snr);
    out->push_back(nb);
  }
}

void Console::parsePosts(const std::string& lines, uint32_t since, std::vector<ConsolePost>* out) {
  out->clear();   // "<time> <author key, 8 hex> <text>" per line, oldest first
  for (size_t p = 0; p < lines.size();) {
    size_t e = lines.find('\n', p);
    if (e == std::string::npos) e = lines.size();
    std::string ln = lines.substr(p, e - p);
    p = e + 1;
    trim_eol(&ln);
    unsigned long ts; char who[9]; int off = 0;
    if (sscanf(ln.c_str(), "%lu %8[0-9A-Fa-f] %n", &ts, who, &off) < 2 || off <= 0 || ts <= since) continue;
    ConsolePost post;
    if (strlen(who) != 8 || !hex4(who, post.author)) continue;
    post.ts = uint32_t(ts);
    post.text = ln.substr(size_t(off));
    out->push_back(post);
  }
}

bool Console::radio(ConsoleRadio* r) {
  std::string v;
  return get("radio", &v) && parseRadio(v, r);
}

bool Console::defaultScope(std::string* name) {   // " default scope is <name>" / "<null>"
  std::string r;
  size_t at;
  if (!run("region default", &r) || (at = r.find("scope is ")) == std::string::npos) return false;
  std::string d = r.substr(at + 9);
  trim_eol(&d);
  if (!d.empty() && d[0] == '#') d.erase(0, 1);
  *name = d == "<null>" ? "" : d;
  return true;
}

bool Console::stats(ConsoleStats* s) {
  std::string r;
  bool any = false;
  if (run("stats-core", &r) && !r.empty()) {
    any = true;
    s->batt_mv = int(jsonNum(r, "battery_mv")); s->uptime = uint32_t(jsonNum(r, "uptime_secs"));
    s->errors = int(jsonNum(r, "errors")); s->queue = int(jsonNum(r, "queue_len"));
  }
  if (run("stats-radio", &r) && !r.empty()) {
    any = true;
    s->noise = int(jsonNum(r, "noise_floor")); s->rssi = int(jsonNum(r, "last_rssi")); s->snr = float(jsonNum(r, "last_snr"));
    s->tx_air = uint32_t(jsonNum(r, "tx_air_secs")); s->rx_air = uint32_t(jsonNum(r, "rx_air_secs"));
  }
  if (run("stats-packets", &r) && !r.empty()) {
    any = true;
    s->recv = uint32_t(jsonNum(r, "recv")); s->sent = uint32_t(jsonNum(r, "sent"));
    s->flood_tx = uint32_t(jsonNum(r, "flood_tx")); s->direct_tx = uint32_t(jsonNum(r, "direct_tx"));
    s->flood_rx = uint32_t(jsonNum(r, "flood_rx")); s->direct_rx = uint32_t(jsonNum(r, "direct_rx"));
    s->recv_err = uint32_t(jsonNum(r, "recv_errors"));
  }
  return any;
}

bool Console::clock(uint32_t* epoch) {
  std::string r;
  return run("clock", &r) && parseClock(r, epoch);
}

bool Console::neighbors(std::vector<ConsoleNeighbor>* out) {
  std::string r;
  if (!run("neighbors", &r, 3000)) return false;
  parseNeighbors(r, out);
  return true;
}

bool Console::posts(uint32_t since, std::vector<ConsolePost>* out) {
  std::string r, lines;
  if (!run("posts " + std::to_string(since), &r, 3000, &lines)) return false;
  if (r.find("posts") == std::string::npos) return false;   // "N posts"; a stock room: "Unknown command"
  parsePosts(lines, since, out);
  return true;
}

// ---- changes ----
bool Console::setTime(uint32_t epoch, std::string* err) { return change("time " + std::to_string(epoch), err); }

bool Console::setRadio(const ConsoleRadio& r, std::string* err) {
  char c[64];
  snprintf(c, sizeof(c), "set radio %.3f,%.3f,%d,%d", r.freq, r.bw, r.sf, r.cr);
  return change(c, err);
}

bool Console::setTx(int dbm, std::string* err) { return change("set tx " + std::to_string(dbm), err); }
bool Console::setPathHashMode(int mode, std::string* err) { return change("set path.hash.mode " + std::to_string(mode), err); }
bool Console::setRepeat(bool on, std::string* err) { return change(on ? "set repeat on" : "set repeat off", err); }

bool Console::setDefaultScope(const std::string& name, std::string* err) {
  if (name.find(' ') != std::string::npos) { if (err) *err = "No spaces in a region"; return false; }
  return change("region default " + (name.empty() ? std::string("<null>") : name), err, " default scope is now");
}

bool Console::setName(const std::string& name, std::string* err) { return change("set name " + name, err); }
bool Console::setAdminPassword(const std::string& pw, std::string* err) { return change("password " + pw, err, "password now"); }
bool Console::setGuestPassword(const std::string& pw, std::string* err) { return change("set guest.password " + pw, err); }
bool Console::advert(bool flood, std::string* err) { return change(flood ? "advert" : "advert.zerohop", err); }
bool Console::roomPost(const std::string& text, std::string* err) { return change("room.post " + text, err); }
void Console::reboot() { std::string r; run("reboot", &r, 1000); }

}  // namespace meshsyd
