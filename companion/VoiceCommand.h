// What a spoken command means, from a speech-to-text server's guess at it: "Read new.", "Wi-Fi settings", "Reply Alice".
// Nothing matches letter by letter (names least of all), so words are compared by how alike they are. No Arduino here:
// host/tests use it too.
#pragma once
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace voice {

// Lower-case words of letters and digits; "Wi-Fi" and "M.Q.T.T." become one word; number words become digits.
inline std::vector<std::string> words(const std::string& s) {
  std::vector<std::string> w;
  std::string cur;
  auto flush = [&] {
    static const char* const N[] = { "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine" };
    for (int i = 0; i < 10; i++) if (cur == N[i]) cur = std::string(1, char('0' + i));
    if (!cur.empty()) w.push_back(cur);
    cur.clear();
  };
  for (unsigned char c : s) {
    if (c >= 0x80 || isalnum(c)) cur += char(tolower(c));
    else if (c == ' ' || c == ',' || c == '\n') flush();   // (other signs just go: wi-fi, m.q.t.t., what's)
  }
  flush();
  std::vector<std::string> o;   // letters said one by one: "m q t t"
  bool spelled = false;
  for (auto& x : w) {
    bool one = x.size() == 1 && isalpha((unsigned char)x[0]);
    if (one && spelled) o.back() += x; else o.push_back(x);
    spelled = one;
  }
  return o;
}
inline std::string join(const std::vector<std::string>& w, size_t from = 0, size_t to = size_t(-1), const char* sep = "") {
  std::string o;
  for (size_t i = from; i < w.size() && i < to; i++) { if (i > from) o += sep; o += w[i]; }
  return o;
}

// 0 (nothing alike) .. 1 (the same): edit distance against the longer one
inline float alike(const std::string& a, const std::string& b) {
  if (a.empty() || b.empty()) return 0;
  std::vector<int> d(b.size() + 1);
  for (size_t j = 0; j <= b.size(); j++) d[j] = int(j);
  for (size_t i = 1; i <= a.size(); i++) {
    int diag = d[0]; d[0] = int(i);
    for (size_t j = 1; j <= b.size(); j++) {
      int t = d[j];
      d[j] = std::min({ d[j] + 1, d[j - 1] + 1, diag + (a[i - 1] != b[j - 1]) });
      diag = t;
    }
  }
  return 1.0f - float(d[b.size()]) / float(std::max(a.size(), b.size()));
}

// How well a spoken name fits a contact's or channel's: as a whole, or some words of it ("ridge" for "Ridge Repeater")
inline float name_match(const std::string& said, const std::string& name) {
  const std::vector<std::string> s = words(said), n = words(name);
  const std::string sj = join(s);
  float best = alike(sj, join(n));
  if (sj.size() >= 3)
    for (size_t i = 0; i < n.size(); i++)
      for (size_t j = i + 1; j <= n.size(); j++)
        if (j - i < n.size()) best = std::max(best, alike(sj, join(n, i, j)) * (i ? 0.92f : 0.96f));
  return best;
}
#define VOICE_NAME_MIN 0.6f   // less alike than this: not that name

enum Kind { NONE, READ_NEW, VIEW, ADVERT, FLOOD_ADVERT, CONTACT, REPLY, SETTINGS, OPEN };
enum Topic { T_ALL, T_WIFI, T_MQTT, T_TIME, T_SPEECH, T_NOTIFY, T_RADIO, T_NODE, T_REGION, T_ABOUT,   // SETTINGS
             T_HOME, T_CHATS, T_CONTACTS, T_MAP, T_TRACE, T_ACTIVITY };                               // OPEN
struct Command { Kind kind = NONE; Topic topic = T_ALL; std::string name; };   // name: VIEW, CONTACT, REPLY (empty: the last one)

struct Phrase { const char* text; int value; };
inline int pick(const std::string& s, const Phrase* p, size_t n, float least) {   // the value of the phrase most alike, or -1
  int v = -1; float best = least;
  for (size_t i = 0; i < n; i++) { float a = alike(s, p[i].text); if (a >= best && (v < 0 || a > best)) { best = a; v = p[i].value; } }
  return v;
}

inline Command parse(const std::string& text) {
  static const Phrase ALONE[] = {
    { "readnew", READ_NEW }, { "readnews", READ_NEW }, { "readmessages", READ_NEW }, { "readnewmessages", READ_NEW }, { "readunread", READ_NEW },
    { "readthenewmessages", READ_NEW }, { "review", READ_NEW }, { "renew", READ_NEW },   // (whisper's mishearings)
  };
  static const Phrase SEND[] = {   // these transmit: nearly exact only
    { "advert", ADVERT }, { "sendadvert", ADVERT }, { "sendanadvert", ADVERT }, { "advertise", ADVERT }, { "advertisement", ADVERT }, { "sendadvertisement", ADVERT }, { "floodadvert", FLOOD_ADVERT }, { "sendfloodadvert", FLOOD_ADVERT }, { "floodadvertise", FLOOD_ADVERT }, { "floodadvertisement", FLOOD_ADVERT },
  };
  static const Phrase TOPICS[] = {
    { "wifi", T_WIFI }, { "network", T_WIFI }, { "mqtt", T_MQTT }, { "feed", T_MQTT }, { "time", T_TIME }, { "clock", T_TIME }, { "timezone", T_TIME },
    { "speech", T_SPEECH }, { "voice", T_SPEECH }, { "notification", T_NOTIFY }, { "notifications", T_NOTIFY }, { "sound", T_NOTIFY }, { "radio", T_RADIO },
    { "node", T_NODE }, { "name", T_NODE }, { "region", T_REGION }, { "about", T_ABOUT }, { "bluetooth", T_ALL }, { "gps", T_ALL }, { "screen", T_ALL },
    { "display", T_ALL }, { "brightness", T_ALL }, { "all", T_ALL },
  };
  static const Phrase PLACES[] = {
    { "home", T_HOME }, { "chats", T_CHATS }, { "chat", T_CHATS }, { "messages", T_CHATS }, { "contacts", T_CONTACTS }, { "map", T_MAP },
    { "trace", T_TRACE }, { "traceroute", T_TRACE }, { "activity", T_ACTIVITY },
  };
#define VOICE_PICK(s, list, least) pick(s, list, sizeof(list) / sizeof(*list), least)
  Command c;
  std::vector<std::string> w = words(text);
  while (w.size() > 1 && w[0] == "please") w.erase(w.begin());
  const bool view = !w.empty() && (w[0] == "view" || w[0] == "open" || w[0] == "show");   // a screen, else a chat
  while (w.size() > 1 && (w[0] == "view" || w[0] == "open" || w[0] == "show" || w[0] == "go" || w[0] == "to" || w[0] == "the" || w[0] == "my")) w.erase(w.begin());
  while (w.size() > 1 && w.back() == "please") w.pop_back();
  if (w.empty() || w.size() > 10) return c;
  const std::string all = join(w);

  int v = VOICE_PICK(all, SEND, 0.84f);
  if (v >= 0) { c.kind = Kind(v); return c; }
  if (alike(w.back(), "settings") >= 0.75f) {
    std::string t = join(w, 0, w.size() - 1);
    v = t.empty() ? T_ALL : VOICE_PICK(t, TOPICS, 0.5f);
    if (v >= 0) { c.kind = SETTINGS; c.topic = Topic(v); }
    return c;
  }
  const bool reply = w[0] == "reply" || w[0] == "replay" || w[0] == "replied" || w[0] == "apply" || w[0] == "message";
  if (reply || ((w[0] == "contact" || w[0] == "contacts") && w.size() > 1)) {
    size_t i = 1, n = w.size();
    while (i < n && (w[i] == "to" || w[i] == "2" || w[i] == "in" || w[i] == "the" || w[i] == "on")) i++;
    if (reply && n > i + 1 && (w[n - 1] == "chat" || w[n - 1] == "channel" || w[n - 1] == "chats")) n--;
    c.name = join(w, i, n, " ");
    if (w[0] == "message" && c.name.empty()) return c;
    c.kind = reply ? REPLY : CONTACT;
    return c;
  }
  if ((v = VOICE_PICK(all, ALONE, 0.8f)) >= 0) { c.kind = Kind(v); return c; }
  if ((v = VOICE_PICK(all, PLACES, 0.75f)) >= 0) { c.kind = OPEN; c.topic = Topic(v); return c; }
  const bool chat = w[0] == "chat" && w.size() > 1;
  if (chat || view) {   // "chat with Alice", "view Public"
    size_t i = chat, n = w.size();
    while (i + 1 < n && (w[i] == "with" || w[i] == "to" || w[i] == "the" || w[i] == "in")) i++;
    while (n > i + 1 && (w[n - 1] == "chat" || w[n - 1] == "channel" || w[n - 1] == "messages")) n--;
    c.name = join(w, i, n, " ");
    if (c.name != "view" && c.name != "open" && c.name != "show") c.kind = VIEW; else c.name.clear();
  }
  return c;
#undef VOICE_PICK
}

}  // namespace voice
