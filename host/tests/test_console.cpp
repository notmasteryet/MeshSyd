// Repeater / room server console tests: framing against a fake console that echoes like the firmware
// (examples/simple_repeater, examples/simple_room_server main.cpp) and the reply formats.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <thread>
#include "../companion/Console.h"

using namespace meshsyd;
static int g_fail = 0;
#define CHECK(x) do { if (!(x)) { printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); g_fail++; } } while (0)

static uint32_t ms() {
  using namespace std::chrono;
  return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// Echoes each line as typed; '\r' comes back as "\r\n" (repeater) or "\r" (room server). Then, after
// `delay_ms`, the lines `answer` gives and the reply "  -> <reply>\r\n" (none when the reply is empty).
struct FakeConsole : Transport {
  bool room = false;
  int delay_ms = 0;
  std::function<void(const std::string& cmd, std::string* reply, std::string* before)> answer;
  std::deque<std::pair<uint32_t, std::string>> out;   // (due, bytes)
  std::vector<std::string> cmds;
  std::string line;
  bool closed = false;
  bool write(const uint8_t* d, size_t n) override {
    for (size_t i = 0; i < n; i++) {
      char c = char(d[i]);
      if (c != '\r') { line += c; continue; }
      out.push_back({ ms(), line + (room ? "\r" : "\r\n") });
      cmds.push_back(line);
      std::string reply, before;
      if (answer) answer(line, &reply, &before);
      std::string txt = before + (reply.empty() ? "" : "  -> " + reply + "\r\n");
      if (!txt.empty()) out.push_back({ ms() + uint32_t(delay_ms), txt });
      line.clear();
    }
    return true;
  }
  int read(uint8_t* b, size_t cap, int timeout_ms) override {
    if (closed) return -1;
    uint32_t end = ms() + uint32_t(timeout_ms);
    for (;;) {
      if (!out.empty() && out.front().first <= ms()) {
        std::string& s = out.front().second;
        size_t n = s.size() < cap ? s.size() : cap;
        memcpy(b, s.data(), n);
        s.erase(0, n);
        if (s.empty()) out.pop_front();
        return int(n);
      }
      if (ms() >= end) return 0;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
};

static void test_framing(bool room) {
  printf("framing (%s echo)\n", room ? "room \\r" : "repeater \\r\\n");
  FakeConsole f; f.room = room;
  f.answer = [](const std::string& c, std::string* r, std::string*) {
    if (c == "ver") *r = "v1.19.0 (Build: 3 Dec 2026)";
    else if (c == "get tx") *r = "> 22";
    else if (c.compare(0, 4, "set ") == 0) *r = "OK";
  };
  Console con(f);
  std::string ver;
  CHECK(con.probe(500, &ver));
  CHECK(ver == "v1.19.0 (Build: 3 Dec 2026)");
  std::string v;
  CHECK(con.get("tx", &v) && v == "22");
  // a set answers after it saved to flash (~0.5 s on a RAK): wait for it (the 4f105f7 bug)
  f.delay_ms = 600;
  std::string err;
  CHECK(con.setTx(20, &err));
  f.delay_ms = 0;
  CHECK(f.cmds.back() == "set tx 20");
}

static void test_no_console() {
  printf("no console\n");
  FakeConsole f;
  f.answer = nullptr;
  struct Silent : Transport {
    bool write(const uint8_t*, size_t) override { return true; }
    int read(uint8_t*, size_t, int t) override { std::this_thread::sleep_for(std::chrono::milliseconds(t)); return 0; }
  } silent;
  Console con(silent);
  CHECK(!con.probe(200, nullptr));   // a companion: no echo
  FakeConsole closing; closing.closed = true;
  Console c2(closing);
  std::string r;
  CHECK(!c2.run("ver", &r));
  CHECK(c2.dead());
}

static void test_refusal() {
  printf("refusal\n");
  FakeConsole f; f.room = true;
  f.answer = [](const std::string& c, std::string* r, std::string*) {
    if (c == "set repeat on") *r = "ERR - repeat now deprecated";   // simple_room_server
    if (c == "time 5") *r = "(ERR: clock cannot go backwards)";
  };
  Console con(f);
  std::string err;
  CHECK(!con.setRepeat(true, &err) && err == "ERR - repeat now deprecated");
  CHECK(!con.setTime(5, &err) && err == "(ERR: clock cannot go backwards)");
  f.answer = nullptr;   // echoes, never answers
  CHECK(!con.setName("x", &err) && err == "No answer");
}

static void test_posts_and_lines() {
  printf("posts\n");
  FakeConsole f; f.room = true;
  f.answer = [](const std::string& c, std::string* r, std::string* before) {
    if (c == "posts 100") {
      *before = "150 A1B2C3D4 hello  -> not a reply\n200 0e0f1011 second\n90 A1B2C3D4 too old\n";
      *r = "2 posts";
    }
  };
  Console con(f);
  std::vector<ConsolePost> p;
  CHECK(con.posts(100, &p));
  CHECK(p.size() == 2);
  if (p.size() == 2) {
    CHECK(p[0].ts == 150 && p[0].author[0] == 0xA1 && p[0].author[3] == 0xD4 && p[0].text == "hello  -> not a reply");
    CHECK(p[1].ts == 200 && p[1].author[0] == 0x0E && p[1].text == "second");
  }
  f.answer = [](const std::string&, std::string* r, std::string*) { *r = "Unknown command"; };   // stock firmware
  CHECK(!con.posts(0, &p));
}

static void test_formats() {
  printf("formats\n");
  uint32_t e = 0;
  CHECK(Console::parseClock("00:07 - 14/12/2026 UTC", &e) && e == 1797206820u);
  CHECK(Console::parseClock("23:59 - 29/2/2024 UTC", &e) && e == 1709251140u);
  CHECK(!Console::parseClock("Unknown command", &e));
  ConsoleRadio r;
  CHECK(Console::parseRadio("910.5250244,62.5,7,5", &r) && r.sf == 7 && r.cr == 5 && r.bw == 62.5f);
  std::vector<ConsoleNeighbor> nb;
  Console::parseNeighbors("9EF02F52:120:-23\nC0C1C2C3:5:40", &nb);
  CHECK(nb.size() == 2 && nb[0].prefix[0] == 0x9E && nb[0].secs_ago == 120 && nb[0].snr4 == -23 && nb[1].snr4 == 40);
  Console::parseNeighbors("-none-", &nb);
  CHECK(nb.empty());
  CHECK(Console::jsonNum("{\"battery_mv\":4012,\"uptime_secs\":77}", "uptime_secs") == 77);
  CHECK(Console::jsonNum("{}", "x") == 0);
}

static void test_scope() {
  printf("default scope\n");
  FakeConsole f;
  std::string def = "<null>";
  f.answer = [&](const std::string& c, std::string* r, std::string*) {
    if (c == "region default") *r = " default scope is " + def;
    else if (c.compare(0, 15, "region default ") == 0) { def = c.substr(15); *r = " default scope is now " + def; }
  };
  Console con(f);
  std::string s = "x", err;
  CHECK(con.defaultScope(&s) && s.empty());
  CHECK(con.setDefaultScope("okc", &err) && def == "okc");
  CHECK(con.defaultScope(&s) && s == "okc");
  CHECK(con.setDefaultScope("", &err) && def == "<null>");
  CHECK(!con.setDefaultScope("a b", &err));
}

int main() {
  test_framing(false);
  test_framing(true);
  test_no_console();
  test_refusal();
  test_posts_and_lines();
  test_formats();
  test_scope();
  printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
  return g_fail ? 1 : 0;
}
