// New-message sound on the T-Deck's speaker (MAX98357A amplifier on I2S; ui/ calls this: MESHSYD_BOARD_SOUND).
// With MESHSYD_BOARD_SPEECH also messages read aloud, by a Wyoming server on the Wi-Fi (companion/Speech.h).
// A short task plays it, so the mesh and the screen don't wait. The I2S driver is there only while it plays: without
// a clock the amplifier shuts itself down.
#include <Arduino.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include "target.h"
#include "UITask.h"
#ifdef MESHSYD_BOARD_SPEECH
#include "TcpSocket.h"
#include "Speech.h"
#endif

#ifdef MESHSYD_BOARD_SOUND

#define SND_PORT   I2S_NUM_0
#define SND_RATE   16000
#define SND_LEVEL  9000    // peak, of 32767
#define SND_BUF    256     // samples per DMA buffer
#define SND_BUFS   4
#define SAY_PERCENT 60     // speech comes near full scale: quieter

static volatile bool g_playing = false;

static void put(const int16_t* s, size_t n) {
  size_t w;
  i2s_write(SND_PORT, s, n * sizeof(int16_t), &w, pdMS_TO_TICKS(500));
}

static void note(float hz, int ms) {   // a sine: 4 ms attack, then fades to nothing
  int16_t b[128];
  const int total = SND_RATE * ms / 1000, attack = SND_RATE * 4 / 1000;
  const float step = 2 * PI * hz / SND_RATE;
  float ph = 0;
  for (int i = 0; i < total; ) {
    int n = 0;
    for (; n < 128 && i < total; n++, i++) {
      float left = float(total - i) / total;
      float env = i < attack ? float(i) / attack : left * left;
      b[n] = int16_t(sinf(ph) * env * SND_LEVEL);
      ph += step;
      if (ph > 2 * PI) ph -= 2 * PI;
    }
    put(b, n);
  }
}

static bool i2s_open(int rate) {
  i2s_config_t c = {};
  c.mode = i2s_mode_t(I2S_MODE_MASTER | I2S_MODE_TX);
  c.sample_rate = rate;
  c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  c.dma_buf_count = SND_BUFS;
  c.dma_buf_len = SND_BUF;
  c.tx_desc_auto_clear = true;
  i2s_pin_config_t p = {};
  p.mck_io_num = I2S_PIN_NO_CHANGE;
  p.bck_io_num = PIN_I2S_BCK;
  p.ws_io_num = PIN_I2S_WS;
  p.data_out_num = PIN_I2S_DOUT;
  p.data_in_num = I2S_PIN_NO_CHANGE;
  if (i2s_driver_install(SND_PORT, &c, 0, nullptr) != ESP_OK) return false;
  if (i2s_set_pin(SND_PORT, &p) == ESP_OK) return true;
  i2s_driver_uninstall(SND_PORT);
  return false;
}
static void i2s_end() {   // silence through all the buffers: the end of the sound is out before the driver goes
  int16_t z[128] = {};
  for (int i = 0; i < SND_BUF * (SND_BUFS + 1); i += 128) put(z, 128);
  i2s_driver_uninstall(SND_PORT);
}

static void beep(bool dm) {
  if (!i2s_open(SND_RATE)) return;
  if (dm) { note(880, 110); note(1319, 260); }   // direct message: two notes, up
  else note(1047, 220);                          // channel: one
  i2s_end();
}

// What to play, in order; one task plays it and ends when there's nothing left.
struct Job { char* text; bool dm; };   // text: read this aloud (PSRAM), else the sound
static Job g_jobs[12];
static int g_job_n = 0;
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

#ifdef MESHSYD_BOARD_SPEECH
static volatile uint32_t g_stop = 0;            // counts up: give up what's being read
static const char* volatile g_say_error = nullptr;
static char g_server[48] = "";                  // (under g_mux)

// May it start? 'have' bytes came in 'ms'; 'bps' are played in a second. Half a second ahead, and on a slow link as much
// more as it takes for the rest to arrive in time (the length is a guess from the text: about 13 letters a second).
static bool enough(size_t have, uint32_t ms, uint32_t bps, size_t letters) {
  if (have < bps / 2 || ms < 250) return false;
  const float total = max(float(have), float(letters) / 13 * bps), rate = float(have) / ms * 1000;
  return (total - have) / rate < total / bps * 0.85f;
}

// Plays while it still arrives, the rest from PSRAM.
static const char* say(const char* text) {   // null, or what went wrong
  const uint32_t stop = g_stop, began = millis();
  char srv[sizeof(g_server)];
  portENTER_CRITICAL(&g_mux); memcpy(srv, g_server, sizeof(srv)); portEXIT_CRITICAL(&g_mux);
  std::string host; int port;
  speech::address(srv, host, port);
  if (host.empty()) return "Speech: no server set";
  if (!meshsyd_wifi_up()) return "Speech: no Wi-Fi";
  meshsyd::TcpSocket sock;
  for (int i = 0; i < 3 && !sock.isOpen() && stop == g_stop; i++) sock.open(host, port, nullptr, 3000);   // (a .local name's answer can get lost)
  if (!sock.isOpen()) return "Speech: server not found";
  const std::string req = speech::synthesize(text);
  if (!sock.write((const uint8_t*)req.data(), req.size())) return "Speech: server error";

  uint8_t* pcm = nullptr; size_t len = 0, cap = 0, pos = 0;
  bool full = false;
  speech::Reader rd;
  rd.audio = [&](const uint8_t* p, size_t n) {
    if (len + n > cap && !full) {
      uint8_t* q = cap < 3 * 1024 * 1024 ? (uint8_t*)heap_caps_realloc(pcm, cap + 256 * 1024, MALLOC_CAP_SPIRAM) : nullptr;
      if (q) { pcm = q; cap += 256 * 1024; } else full = true;
    }
    if (full) return;   // over a minute, or no memory: what fits
    memcpy(pcm + len, p, n); len += n;
  };
  uint8_t* in = (uint8_t*)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
  bool open = false, playing = false, eof = !in;
  const size_t letters = strlen(text);
  uint32_t came = 0;   // the first sound
  uint32_t first = 0, got = 0; int dry = 0;   // for the debug line
  uint32_t heard = millis();
  while (stop == g_stop) {
    bool more = !eof && !rd.done && !rd.failed;
    int n = 0;
    if (more) {
      n = sock.read(in, 4096, playing ? 0 : 50);
      if (n < 0 || millis() - heard > 15000) eof = true;
      else if (n) { heard = millis(); rd.feed(in, n); got = heard - began; if (!came && len) came = heard; }
    }
    const size_t have = len & ~size_t(1);
    if (!playing && pos < have && (!more || (have - pos >= size_t(rd.rate) && enough(have, millis() - came, rd.rate * 2, letters)))) {   // (16-bit sound)
      if (!open && !(open = i2s_open(rd.rate))) break;
      playing = true;
      if (!first) first = millis() - began;
    }
    if (playing && pos < have) {
      int16_t b[256];
      size_t k = min(sizeof(b), have - pos), w = 0;
      memcpy(b, pcm + pos, k);
      for (size_t i = 0; i < k / 2; i++) b[i] = int16_t(b[i] * SAY_PERCENT / 100);
      i2s_write(SND_PORT, b, k, &w, pdMS_TO_TICKS(n > 0 ? 0 : 20));
      pos += w & ~size_t(1);
    } else if (!more) break;
    else { dry += playing; playing = false; }   // ran dry: gather again
  }
  if (open) i2s_end();
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: SPEECH %u bytes at %d Hz, playing after %u ms, all here after %u ms, %d gaps, done %u ms, stack left %u\n", (unsigned)len, rd.rate,
                (unsigned)first, (unsigned)got, dry, (unsigned)(millis() - began), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
#else
  (void)first; (void)got; (void)dry;
#endif
  free(in); free(pcm);
  return len || stop != g_stop ? nullptr : "Speech: server error";
}
#endif

static void sound_task(void*) {
  for (;;) {
    Job j = {}; bool any;
    portENTER_CRITICAL(&g_mux);
    any = g_job_n > 0;
    if (any) { j = g_jobs[0]; g_job_n--; memmove(g_jobs, g_jobs + 1, g_job_n * sizeof(Job)); }
    else g_playing = false;
    portEXIT_CRITICAL(&g_mux);
    if (!any) break;
#ifdef MESHSYD_BOARD_SPEECH
    while (meshsyd_mic_busy()) vTaskDelay(pdMS_TO_TICKS(100));   // not into the microphone
    if (j.text) { const char* e = say(j.text); if (e) g_say_error = e; free(j.text); continue; }
#endif
    beep(j.dm);
  }
  vTaskDelete(nullptr);
}

static void add(Job j) {
  bool start = false, ok = false;
  portENTER_CRITICAL(&g_mux);
  if (g_job_n < int(sizeof(g_jobs) / sizeof(g_jobs[0]))) { g_jobs[g_job_n++] = j; ok = true; }
  if (ok && !g_playing) g_playing = start = true;
  portEXIT_CRITICAL(&g_mux);
  if (!ok) { free(j.text); return; }   // a flood: the rest stay unread, as on screen
  if (start && xTaskCreate(sound_task, "sound", 6144, nullptr, 2, nullptr) != pdPASS) {
    portENTER_CRITICAL(&g_mux); g_playing = false; portEXIT_CRITICAL(&g_mux);   // (the next one tries again)
  }
}

void meshsyd_board_sound(bool dm) { add({ nullptr, dm }); }

#ifdef MESHSYD_BOARD_SPEECH
void meshsyd_say(const char* server, const char* text) {
  std::string t = speech::speakable(text);
  char* c = (char*)heap_caps_malloc(t.size() + 1, MALLOC_CAP_SPIRAM);
  if (!c) return;
  memcpy(c, t.c_str(), t.size() + 1);
  portENTER_CRITICAL(&g_mux); strncpy(g_server, server, sizeof(g_server) - 1); portEXIT_CRITICAL(&g_mux);
  add({ c, false });
}
void meshsyd_say_stop() {
  Job old[sizeof(g_jobs) / sizeof(g_jobs[0])]; int n = 0, keep = 0;
  portENTER_CRITICAL(&g_mux);
  for (int i = 0; i < g_job_n; i++) if (g_jobs[i].text) old[n++] = g_jobs[i]; else g_jobs[keep++] = g_jobs[i];
  g_job_n = keep;
  g_stop = g_stop + 1;
  portEXIT_CRITICAL(&g_mux);
  for (int i = 0; i < n; i++) free(old[i].text);
}
const char* meshsyd_say_error() { const char* e = g_say_error; g_say_error = nullptr; return e; }
#endif

#endif
