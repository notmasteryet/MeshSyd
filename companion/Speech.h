// Speech services on the network, both ways.
//
// Text to speech from a Wyoming server (Piper, as Home Assistant uses it): one TCP connection a sentence, one
// "synthesize" event out; "audio-start", "audio-chunk"s (16-bit PCM), "audio-stop" back. An event is a line of JSON,
// then data_length bytes of more JSON, then payload_length bytes of sound. No Arduino here: host/tests use it too.
//
// Speech to text (Listener): a Wyoming server (faster-whisper, whisper.cpp), or whisper.cpp's own HTTP server when the
// address starts with http://. Sound goes out while it is being recorded; the text comes back after the end.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>

namespace speech {

// A message as it should be read: no emoji or broken UTF-8, "link" for a URL, "@[Name]" as the name.
inline std::string speakable(const char* s) {
  std::string o;
  const unsigned char* p = (const unsigned char*)s;
  while (*p) {
    if (!strncmp((const char*)p, "http://", 7) || !strncmp((const char*)p, "https://", 8)) {
      while (*p > ' ') p++;
      o += "link"; continue;
    }
    if (*p < 0x80) {
      if (*p == '@' && p[1] == '[') { p += 2; continue; }
      if (*p == ']') { o += ','; p++; continue; }
      o += *p < ' ' || strchr("[*_#|~^<>\\", *p) ? ' ' : char(*p);
      p++; continue;
    }
    int n = (*p & 0xE0) == 0xC0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : (*p & 0xF8) == 0xF0 ? 4 : 1;
    bool ok = n > 1;
    for (int i = 1; i < n; i++) if ((p[i] & 0xC0) != 0x80) { ok = false; n = i; break; }   // (also the end of the text)
    bool symbol = n == 4 || (n == 3 && p[0] == 0xE2 && p[1] >= 0x86) || (n == 3 && p[0] == 0xEF && p[1] == 0xB8);   // emoji, arrows
    if (ok && !symbol) o.append((const char*)p, n); else o += ' ';
    p += n;
  }
  return o;
}

inline std::string synthesize(const std::string& text) {   // the request (text: valid UTF-8)
  std::string o = "{\"type\": \"synthesize\", \"data\": {\"text\": \"";
  for (char c : text) {
    if (c == '"' || c == '\\') o += '\\';
    o += (unsigned char)c < ' ' ? ' ' : c;
  }
  return o + "\"}}\n";
}

// "host", "host:port" (10200 if not given)
inline void address(const char* s, std::string& host, int& port, int def = 10200) {
  if (!strncmp(s, "tcp://", 6)) s += 6;
  const char* c = strrchr(s, ':');
  host.assign(s, c ? size_t(c - s) : strlen(s));
  port = c ? atoi(c + 1) : 0;
  if (port <= 0 || port > 65535) port = def;
}

// A string value, its escapes undone
inline std::string json_text(const std::string& j, const char* key) {
  size_t i = j.find(std::string("\"") + key + "\"");
  if (i == std::string::npos) return "";
  i = j.find('"', i + strlen(key) + 2);
  std::string o;
  for (i = i == std::string::npos ? j.size() : i + 1; i < j.size() && j[i] != '"'; i++) {
    if (j[i] != '\\' || i + 1 >= j.size()) { o += j[i]; continue; }
    char c = j[++i];
    if (c == 'u' && i + 4 < j.size()) {
      unsigned u = unsigned(strtoul(j.substr(i + 1, 4).c_str(), nullptr, 16)); i += 4;
      if (u < 0x80) o += char(u);
      else if (u < 0x800) { o += char(0xC0 | u >> 6); o += char(0x80 | (u & 63)); }
      else if (u < 0xD800 || u > 0xDFFF) { o += char(0xE0 | u >> 12); o += char(0x80 | (u >> 6 & 63)); o += char(0x80 | (u & 63)); }
    } else o += c == 'n' || c == 't' || c == 'r' ? ' ' : c;
  }
  return o;
}

class Reader {
public:
  int rate = 0;                 // from audio-start
  bool done = false;            // audio-stop
  bool failed = false;          // an error event, or not Wyoming, or sound we can't play
  std::string text;             // transcript
  std::function<void(const uint8_t*, size_t)> audio;

  void feed(const uint8_t* p, size_t n) {
    while (n && !done && !failed) {
      if (_in_line) {
        char c = char(*p++); n--;
        if (c != '\n') { _head += c; if (_head.size() > 2048) failed = true; continue; }
        _type = str(_head, "type");
        _data = num(_head, "data_length"); _payload = num(_head, "payload_length");
        if (_type.empty() || _data < 0 || _data > 4096 || _payload < 0) { failed = true; return; }
        _in_line = false;
      } else if (_data > 0) {
        size_t k = n < size_t(_data) ? n : size_t(_data);
        _head.append((const char*)p, k); p += k; n -= k; _data -= long(k);
      } else {
        size_t k = n < size_t(_payload) ? n : size_t(_payload);
        if (k && _type == "audio-chunk" && audio) audio(p, k);
        p += k; n -= k; _payload -= long(k);
      }
      if (!_in_line && !_data && !_started) start();
      if (!_in_line && !_data && !_payload) { _in_line = true; _started = false; _head.clear(); }
    }
  }

private:
  bool _in_line = true, _started = false;
  std::string _head, _type;
  long _data = 0, _payload = 0;

  void start() {   // an event's JSON is all here
    _started = true;
    if (_type == "audio-start") {
      rate = int(num(_head, "rate"));
      if (num(_head, "width") != 2 || num(_head, "channels") != 1 || rate < 8000 || rate > 48000) failed = true;
    } else if (_type == "audio-chunk") { if (!rate) failed = true; }
    else if (_type == "audio-stop") done = true;
    else if (_type == "transcript") { text = json_text(_head, "text"); done = true; }
    else if (_type == "error") failed = true;
  }
  static const char* value(const std::string& j, const char* key) {
    std::string k = std::string("\"") + key + "\"";
    size_t i = j.find(k);
    if (i == std::string::npos) return nullptr;
    i += k.size();
    while (i < j.size() && (j[i] == ' ' || j[i] == ':')) i++;
    return j.c_str() + i;
  }
  static long num(const std::string& j, const char* key) { const char* v = value(j, key); return v ? atol(v) : 0; }
  static std::string str(const std::string& j, const char* key) {
    const char* v = value(j, key);
    if (!v || *v != '"') return "";
    const char* e = strchr(++v, '"');
    return e ? std::string(v, e) : "";
  }
};

// What to send for speech to text, and its answer. 16 kHz, 16-bit, mono.
class Listener {
public:
  std::string host; int port = 0;
  bool done = false, failed = false;
  std::string text;

  explicit Listener(const char* addr) {
    _http = !strncmp(addr, "http://", 7);
    std::string a = _http ? addr + 7 : addr;
    if (_http) a = a.substr(0, a.find('/'));
    address(a.c_str(), host, port, _http ? 8080 : 10300);
  }
  std::string begin() const {
    if (!_http) return "{\"type\": \"transcribe\", \"data\": {}}\n{\"type\": \"audio-start\", \"data\": " + fmt() + "}\n";
    std::string wav("RIFF\xff\xff\xff\xffWAVEfmt \x10\0\0\0\1\0\1\0\x80\x3e\0\0\0\x7d\0\0\2\0\x10\0data\xf0\xff\xff\x7f", 44);   // (the length isn't known yet)
    return "POST /inference HTTP/1.1\r\nHost: " + host + "\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n"
           "Content-Type: multipart/form-data; boundary=" + B() + "\r\n\r\n" +
           piece(std::string("--") + B() + "\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\njson\r\n--" + B() +
                 "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"a.wav\"\r\nContent-Type: audio/wav\r\n\r\n" + wav);
  }
  std::string audio(const uint8_t* p, size_t n) const {
    std::string s((const char*)p, n);
    return _http ? piece(s) : "{\"type\": \"audio-chunk\", \"data\": " + fmt() + ", \"payload_length\": " + std::to_string(n) + "}\n" + s;
  }
  std::string end() const {
    return _http ? piece(std::string("\r\n--") + B() + "--\r\n") + "0\r\n\r\n" : std::string("{\"type\": \"audio-stop\", \"data\": {}}\n");
  }
  void feed(const uint8_t* p, size_t n) {
    if (_http) { if (_in.size() < 8192) _in.append((const char*)p, n); return; }
    _rd.feed(p, n);
    if (_rd.failed) failed = true;
    if (_rd.done && !done) { done = true; text = tidy(_rd.text); }
  }
  void closed() {   // the server hung up: for HTTP, the answer is complete
    size_t b = _in.find("\r\n\r\n");
    if (!_http || done || b == std::string::npos || _in.find(" 200 ") > 12) { if (!done) failed = true; return; }
    text = tidy(json_text(_in.substr(b), "text")); done = true;
  }
  // Whisper's answer as one would type it: trimmed; nothing for "[BLANK_AUDIO]", "(wind)"
  static std::string tidy(std::string t) {
    std::string o;
    for (char c : t) {
      if ((unsigned char)c < ' ') c = ' ';
      if (c == ' ' && (o.empty() || o.back() == ' ')) continue;
      o += c;
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    if (!o.empty() && ((o[0] == '[' && o.back() == ']') || (o[0] == '(' && o.back() == ')') || o[0] == '*')) o.clear();
    return o;
  }
private:
  bool _http;
  std::string _in;
  Reader _rd;
  static const char* B() { return "meshsyd-a7Q"; }
  static std::string fmt() { return "{\"rate\": 16000, \"width\": 2, \"channels\": 1}"; }
  static std::string piece(const std::string& s) { char h[16]; snprintf(h, sizeof(h), "%x\r\n", (unsigned)s.size()); return h + s + "\r\n"; }
};

}  // namespace speech
