// companion/Speech.h, companion/VoiceCommand.h: a server's answer in pieces of any size, its errors, and text made speakable.
#include <cstdio>
#include "../../companion/Speech.h"
#include "../../companion/VoiceCommand.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static std::string event(const char* type, const std::string& data, const std::string& payload = "") {
  std::string h = std::string("{\"type\": \"") + type + "\", \"version\": \"1.12.0\", \"data_length\": " + std::to_string(data.size());
  if (!payload.empty()) h += ", \"payload_length\": " + std::to_string(payload.size());
  return h + "}\n" + data + payload;
}

int main() {
  const std::string fmt = "{\"rate\": 22050, \"width\": 2, \"channels\": 1, \"timestamp\": null}";
  std::string pcm1, pcm2;
  for (int i = 0; i < 4096; i++) pcm1 += char(i * 7);   // has newlines, braces, quotes
  for (int i = 0; i < 100; i++) pcm2 += "\n{\""[i % 3];
  const std::string all = event("audio-start", fmt) + event("audio-chunk", fmt, pcm1) + event("audio-chunk", fmt, pcm2) + event("audio-stop", "{\"timestamp\": null}");
  for (size_t step : { size_t(1), size_t(3), size_t(61), size_t(1000), all.size() }) {
    speech::Reader r; std::string got;
    r.audio = [&](const uint8_t* p, size_t n) { got.append((const char*)p, n); };
    for (size_t i = 0; i < all.size(); i += step) r.feed((const uint8_t*)all.data() + i, all.size() - i < step ? all.size() - i : step);
    CHECK(r.done && !r.failed && r.rate == 22050 && got == pcm1 + pcm2);
  }
  auto one = [](const std::string& s) { speech::Reader r; r.feed((const uint8_t*)s.data(), s.size()); return r.failed; };
  CHECK(one(event("error", "{\"text\": \"no voice\"}")));
  CHECK(one("HTTP/1.1 400 Bad Request\n"));
  CHECK(one(std::string(5000, 'x')));
  CHECK(one(event("audio-start", "{\"rate\": 22050, \"width\": 4, \"channels\": 1}")));
  CHECK(one(event("audio-chunk", fmt, pcm2)));   // sound before its format
  CHECK(!one("{\"type\": \"audio-start\", \"data\": {\"rate\": 16000, \"width\": 2, \"channels\": 1}}\n"));   // data in the line (older servers)

  CHECK(speech::speakable("@[Bob] see https://a.b/c?d now") == "Bob, see link now");
  CHECK(speech::speakable("ok \xF0\x9F\x91\x8D!") == "ok  !");
  CHECK(speech::speakable("caf\xC3\xA9") == "caf\xC3\xA9");
  CHECK(speech::speakable("cut \xC3") == "cut  ");       // a letter cut in half at the end
  CHECK(speech::speakable("cut \xE2\x82") == "cut  ");
  CHECK(speech::synthesize("say \"hi\"") == "{\"type\": \"synthesize\", \"data\": {\"text\": \"say \\\"hi\\\"\"}}\n");
  std::string h; int p;
  speech::address("speech.local", h, p); CHECK(h == "speech.local" && p == 10200);
  speech::address("192.168.1.5:1234", h, p); CHECK(h == "192.168.1.5" && p == 1234);

  {   // speech to text: Wyoming
    speech::Listener l("speech.local"); CHECK(l.host == "speech.local" && l.port == 10300);
    CHECK(l.audio((const uint8_t*)"abcd", 4) == "{\"type\": \"audio-chunk\", \"data\": {\"rate\": 16000, \"width\": 2, \"channels\": 1}, \"payload_length\": 4}\nabcd");
    std::string a = event("transcript", "{\"text\": \" Say \\\"hi\\\" caf\\u00e9\\n\"}");
    for (char c : a) l.feed((const uint8_t*)&c, 1);
    CHECK(l.done && !l.failed && l.text == "Say \"hi\" caf\xC3\xA9");
  }
  {   // whisper.cpp's HTTP server
    speech::Listener l("http://10.0.0.2:8080/"); CHECK(l.host == "10.0.0.2" && l.port == 8080);
    CHECK(l.begin().find("RIFF") != std::string::npos && l.end().find("0\r\n\r\n") != std::string::npos);
    std::string a = "HTTP/1.1 200 OK\r\nServer: whisper.cpp\r\n\r\n{\"text\":\" On my way.\\n\"}";
    l.feed((const uint8_t*)a.data(), a.size()); CHECK(!l.done); l.closed(); CHECK(l.done && l.text == "On my way.");
    speech::Listener e("http://h"); a = "HTTP/1.1 500 Error\r\n\r\n{\"text\":\"x\"}";
    e.feed((const uint8_t*)a.data(), a.size()); e.closed(); CHECK(e.failed && !e.done && e.port == 8080);
  }
  CHECK(speech::Listener::tidy(" [BLANK_AUDIO]\n").empty() && speech::Listener::tidy("(wind blowing)").empty());

  {
    using namespace voice;
    struct { const char* said; Kind kind; Topic topic; const char* name; } T[] = {
      { "Read new.", READ_NEW, T_ALL, "" }, { "Read knew", READ_NEW, T_ALL, "" }, { "Red new.", READ_NEW, T_ALL, "" }, { "Read new messages, please.", READ_NEW, T_ALL, "" },
      { "Wi-Fi settings.", SETTINGS, T_WIFI, "" }, { "WiFi setting", SETTINGS, T_WIFI, "" }, { "MQTT settings", SETTINGS, T_MQTT, "" }, { "M Q T T settings.", SETTINGS, T_MQTT, "" },
      { "MQTD settings", SETTINGS, T_MQTT, "" }, { "Time settings.", SETTINGS, T_TIME, "" }, { "Open the clock settings", SETTINGS, T_TIME, "" }, { "Settings.", SETTINGS, T_ALL, "" },
      { "Radio settings", SETTINGS, T_RADIO, "" }, { "Notification settings", SETTINGS, T_NOTIFY, "" }, { "Banana settings", NONE, T_ALL, "" },
      { "Advert.", ADVERT, T_ALL, "" }, { "Send advert", ADVERT, T_ALL, "" }, { "Flood advert", FLOOD_ADVERT, T_ALL, "" },
      { "Avid", NONE, T_ALL, "" }, { "Advice", NONE, T_ALL, "" }, { "Alert", NONE, T_ALL, "" }, { "Expert.", NONE, T_ALL, "" },   // must not transmit
      { "Contact Alice.", CONTACT, T_ALL, "alice" }, { "Contacts", OPEN, T_CONTACTS, "" }, { "Contact ridge repeater", CONTACT, T_ALL, "ridge repeater" },
      { "Reply.", REPLY, T_ALL, "" }, { "Reply to Alice.", REPLY, T_ALL, "alice" }, { "Reply public chat", REPLY, T_ALL, "public" }, { "Reply in the OKC channel.", REPLY, T_ALL, "okc" },
      { "Read public.", NONE, T_ALL, "" }, { "Read the public channel", NONE, T_ALL, "" }, { "Read new messages from Alice.", NONE, T_ALL, "" },
      { "Red Alice", NONE, T_ALL, "" }, { "Read Neil", NONE, T_ALL, "" }, { "Read Alice's messages", NONE, T_ALL, "" },
      { "Advertise.", ADVERT, T_ALL, "" }, { "Send advertisement", ADVERT, T_ALL, "" }, { "Flood advertisement.", FLOOD_ADVERT, T_ALL, "" },
      { "For advertisement.", NONE, T_ALL, "" }, { "Send that bird.", NONE, T_ALL, "" }, { "Open", NONE, T_ALL, "" },
      { "Review.", READ_NEW, T_ALL, "" }, { "Republic", NONE, T_ALL, "" }, { "View public.", VIEW, T_ALL, "public" }, { "Chat with Alice.", VIEW, T_ALL, "alice" },
      { "Open the OKC channel", VIEW, T_ALL, "okc" }, { "View contacts", OPEN, T_CONTACTS, "" }, { "View map", OPEN, T_MAP, "" }, { "Chat", OPEN, T_CHATS, "" },
      { "View.", NONE, T_ALL, "" }, { "View contact Alice", CONTACT, T_ALL, "alice" },
      { "Home", OPEN, T_HOME, "" }, { "Go to chats.", OPEN, T_CHATS, "" }, { "I'm on my way, see you at noon.", NONE, T_ALL, "" }, { "Thank you.", NONE, T_ALL, "" }, { "", NONE, T_ALL, "" },
    };
    for (auto& t : T) {
      Command c = parse(t.said);
      if (c.kind != t.kind || c.topic != t.topic || c.name != t.name) { printf("FAIL '%s': kind %d topic %d name '%s'\n", t.said, c.kind, c.topic, c.name.c_str()); fails++; }
    }
    CHECK(name_match("wy six y h t four", "WY6Y-HT4") > 0.95f);
    CHECK(name_match("ridge", "Ridge Repeater") > 0.9f && name_match("ridge repeater", "Ridge Repeater") == 1.0f);
    CHECK(name_match("greg", "Craig O") < name_match("craig", "Craig O") && name_match("craig", "Craig O") >= VOICE_NAME_MIN);
    CHECK(name_match("banana", "Alice") < VOICE_NAME_MIN && name_match("okc", "#okc") == 1.0f);
  }
  printf(fails ? "%d failed\n" : "all passed\n", fails);
  return fails != 0;
}
