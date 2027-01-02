// Voice typing with the T-Deck's microphone (ES7210 ADC, I2C 0x40, sound on I2S): ui/touch/Dictate.cpp calls these
// (MESHSYD_BOARD_SPEECH). One task records into PSRAM, another sends it on while it grows (companion/Speech.h), so a slow
// network loses no sound. The ADC setup follows Espressif's es7210 driver (MIT), for 16 kHz with a 256x clock.
#include <Arduino.h>
#include <Wire.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include <atomic>
#include "target.h"
#include "UITask.h"

#ifdef MESHSYD_BOARD_SPEECH
#include "TcpSocket.h"
#include "Speech.h"

#define MIC_PORT    I2S_NUM_1     // (the speaker has 0)
#define MIC_RATE    16000
#define MIC_ADDR    0x40
#define MIC_GAIN    13            // 36 dB (the most is 14)
#define MIC_MAX_S   10            // longer clips take the server much longer
#define MIC_QUIET   200           // RMS below this: not speech
#define MIC_SPEECH  19            // blocks of 8 ms above it, at least (0.15 s): whisper makes words up for silence or a click

static uint8_t rd(uint8_t r) { Wire.beginTransmission(MIC_ADDR); Wire.write(r); Wire.endTransmission(false); Wire.requestFrom(MIC_ADDR, 1); return Wire.read(); }
static bool wr(uint8_t r, uint8_t v) { Wire.beginTransmission(MIC_ADDR); Wire.write(r); Wire.write(v); return Wire.endTransmission() == 0; }

static bool adc_on() {
  static const uint8_t S[][2] = {
    { 0x00, 0xFF }, { 0x00, 0x41 },                   // reset
    { 0x01, 0x1F }, { 0x09, 0x30 }, { 0x0A, 0x30 },   // clocks off while it's set up; start-up times
    { 0x23, 0x2A }, { 0x22, 0x0A },                   // high-pass: no DC
    { 0x40, 0xC3 }, { 0x41, 0x70 }, { 0x42, 0x70 },   // analogue on, microphone bias 2.87 V
    { 0x07, 0x20 }, { 0x02, 0xC1 }, { 0x04, 0x01 }, { 0x05, 0x00 },   // 16 kHz from 4.096 MHz
    { 0x11, 0x60 }, { 0x12, 0x00 },                   // I2S, 16 bits, microphones 1 and 2 on the first output
    { 0x43, 0x10 | MIC_GAIN }, { 0x44, 0x10 | MIC_GAIN }, { 0x45, 0x10 | MIC_GAIN }, { 0x46, 0x10 | MIC_GAIN },
    { 0x01, 0x00 }, { 0x06, 0x00 },                   // all clocks and power on
    { 0x47, 0x00 }, { 0x48, 0x00 }, { 0x49, 0x00 }, { 0x4A, 0x00 }, { 0x4B, 0x00 }, { 0x4C, 0x00 },
    { 0x00, 0x71 }, { 0x00, 0x41 },                   // start, with all that
  };
  for (auto& r : S) if (!wr(r[0], r[1])) return false;
  return rd(0x11) == 0x60;
}
static void adc_off() {
  static const uint8_t S[][2] = { { 0x47, 0xFF }, { 0x48, 0xFF }, { 0x4B, 0xFF }, { 0x4C, 0xFF }, { 0x01, 0x7F }, { 0x06, 0x07 } };
  for (auto& r : S) wr(r[0], r[1]);
}

#ifdef MESHSYD_DEVTOOLS
int16_t* g_dev_pcm = nullptr; uint32_t g_dev_pcm_n = 0;   // the last clip, for "clip"
#endif

// One recording. The two tasks and the UI share it; whoever lets go last frees it.
struct Take {
  int16_t* pcm = nullptr;
  std::atomic<uint32_t> n{0};              // samples recorded
  std::atomic<bool> stop{false}, cancel{false}, recorded{false}, sent{false};
  std::atomic<int> users{3};
  std::atomic<uint32_t> loud{0};         // blocks that could be speech
  const char* error = nullptr;             // (error, text: before sent)
  std::string text;
  char addr[56] = "";
#ifdef MESHSYD_DEVTOOLS
  ~Take() { free(g_dev_pcm); g_dev_pcm = pcm; g_dev_pcm_n = n; }
#else
  ~Take() { free(pcm); }
#endif
};
static Take* g_take = nullptr;
static std::atomic<bool> g_port_busy{false};
static void let_go(Take* t) { if (--t->users == 0) delete t; }

static void record_task(void* a) {
  Take* t = (Take*)a;
  int16_t b[256];   // left, right
  uint32_t seen = 0;
  float in = 0, out = 0;   // high-pass, about 75 Hz: rumble and the rest of the thump
  while (!t->stop && !t->cancel && t->n < MIC_RATE * MIC_MAX_S) {
    size_t got = 0;
    if (i2s_read(MIC_PORT, b, sizeof(b), &got, pdMS_TO_TICKS(200)) != ESP_OK || !got) { t->error = "Microphone: no sound"; break; }
    size_t k = got / 4;
    seen += k;
    if (seen < MIC_RATE / 4) continue;   // the first 0.25 s: a loud thump as the ADC powers up
    float sq = 0;
    for (size_t i = 0; i < k; i++) {   // the left input; the right is the same or noise
      const float v = b[i * 2];
      out = 0.97f * (out + v - in); in = v;
      b[i] = int16_t(constrain(out, -32767.0f, 32767.0f));
      sq += out * out;
    }
    const uint32_t rms = uint32_t(sqrtf(sq / k));
    if (seen > MIC_RATE / 2 && rms > MIC_QUIET) t->loud++;   // (the thump's tail doesn't count as speech)
    uint32_t n = t->n;
    for (size_t i = 0; i < k && n < MIC_RATE * MIC_MAX_S; i++) t->pcm[n++] = b[i];
    t->n = n;
  }
  i2s_driver_uninstall(MIC_PORT);
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: MIC %u samples, %u loud blocks, stack left %u\n", (unsigned)t->n, (unsigned)t->loud, (unsigned)uxTaskGetStackHighWaterMark(nullptr));
#endif
  g_port_busy = false;
  t->recorded = true;
  let_go(t);
  vTaskDelete(nullptr);
}

static const char* send(Take* t) {
  speech::Listener l(t->addr);
  meshsyd::TcpSocket sock;
  for (int i = 0; i < 3 && !sock.isOpen() && !t->cancel; i++) sock.open(l.host, l.port, nullptr, 3000);
  if (!sock.isOpen()) return "Speech: server not found";
  std::string o = l.begin();
  bool ok = sock.write((const uint8_t*)o.data(), o.size());
  uint32_t pos = 0;
  while (ok && !t->cancel) {
    bool all = t->recorded;
    uint32_t n = t->n;
    if (n - pos >= 1600 || (all && n > pos)) {   // 0.1 s at a time
      uint32_t k = min(n - pos, (uint32_t)1600);
      o = l.audio((const uint8_t*)(t->pcm + pos), k * 2);
      ok = sock.write((const uint8_t*)o.data(), o.size());
      pos += k;
    } else if (all) break;
    else vTaskDelay(pdMS_TO_TICKS(20));
  }
  if (t->cancel) return nullptr;
  if (t->error) return t->error;
  if (t->n < MIC_RATE / 4 || t->loud < MIC_SPEECH) return "Heard nothing";   // (hanging up: the server drops it)
  o = l.end();
  if (!ok || !sock.write((const uint8_t*)o.data(), o.size())) return "Speech: connection lost";
  const uint32_t began = millis();
  uint8_t b[512];
  while (!l.done && !l.failed && !t->cancel && millis() - began < 25000) {
    int k = sock.read(b, sizeof(b), 200);
    if (k < 0) l.closed(); else if (k) l.feed(b, k);
  }
#ifdef MESH_DEBUG
  Serial.printf("MeshSyd: MIC answer after %u ms, \"%s\", stack left %u\n", (unsigned)(millis() - began), l.text.c_str(), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
#endif
  if (!l.done) return l.failed ? "Speech: server error" : "Speech: no answer";
  t->text = l.text;
  return l.text.empty() ? "Heard nothing" : nullptr;
}

static void send_task(void* a) {
  Take* t = (Take*)a;
  const char* e = send(t);
  while (!t->recorded) { t->stop = true; vTaskDelay(pdMS_TO_TICKS(20)); }   // (the server failed first)
  t->error = e;
  t->sent = true;
  let_go(t);
  vTaskDelete(nullptr);
}

const char* meshsyd_mic_start(const char* server) {   // null, or why not
  if (g_take || g_port_busy) return "Microphone: busy";
  Take* t = new Take();
  snprintf(t->addr, sizeof(t->addr), "%s", server);
  t->pcm = (int16_t*)heap_caps_malloc(MIC_RATE * MIC_MAX_S * 2, MALLOC_CAP_SPIRAM);
  i2s_config_t c = {};
  c.mode = i2s_mode_t(I2S_MODE_MASTER | I2S_MODE_RX);
  c.sample_rate = MIC_RATE;
  c.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  c.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  c.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  c.dma_buf_count = 6;
  c.dma_buf_len = 256;
  c.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  i2s_pin_config_t p = {};
  p.mck_io_num = PIN_MIC_MCLK;
  p.bck_io_num = PIN_MIC_BCK;
  p.ws_io_num = PIN_MIC_WS;
  p.data_out_num = I2S_PIN_NO_CHANGE;
  p.data_in_num = PIN_MIC_DIN;
  bool i2s = t->pcm && i2s_driver_install(MIC_PORT, &c, 0, nullptr) == ESP_OK;
  if (!i2s || i2s_set_pin(MIC_PORT, &p) != ESP_OK || !adc_on()) {
    if (i2s) i2s_driver_uninstall(MIC_PORT);
    delete t;
    return "Microphone: not answering";
  }
  g_port_busy = true;
  if (xTaskCreate(record_task, "mic", 3072, t, 5, nullptr) != pdPASS) {
    i2s_driver_uninstall(MIC_PORT); adc_off(); g_port_busy = false; delete t;
    return "Microphone: no memory";
  }
  if (xTaskCreate(send_task, "stt", 6144, t, 2, nullptr) != pdPASS) {
    t->cancel = true; t->users -= 2; if (t->users <= 0) delete t;   // (the recorder lets go of its share)
    adc_off();
    return "Microphone: no memory";
  }
  g_take = t;
  return nullptr;
}
void meshsyd_mic_stop() { if (g_take) g_take->stop = true; }
static void finish() { let_go(g_take); g_take = nullptr; adc_off(); }
void meshsyd_mic_cancel() { if (g_take) { g_take->cancel = true; finish(); } }
bool meshsyd_mic_busy() { return g_take || g_port_busy; }

// 0 idle, 4 getting ready, 1 recording, 2 waiting for the text, 3 done: text (or error) is filled, once
int meshsyd_mic_poll(std::string& text, const char*& error) {
  if (!g_take) return 0;
  if (!g_take->sent) return g_take->recorded ? 2 : g_take->n ? 1 : 4;
  text = g_take->text; error = g_take->error;
  finish();
  return 3;
}
#endif
