// New-message sound on the T-Deck's speaker (MAX98357A amplifier on I2S; ui/ calls this: MESHSYD_BOARD_SOUND).
// A short task plays it, so the mesh and the screen don't wait. The I2S driver is there only while it plays: without
// a clock the amplifier shuts itself down.
#include <Arduino.h>
#include <driver/i2s.h>
#include "target.h"

#ifdef MESHSYD_BOARD_SOUND

#define SND_PORT   I2S_NUM_0
#define SND_RATE   16000
#define SND_LEVEL  9000    // peak, of 32767
#define SND_BUF    256     // samples per DMA buffer
#define SND_BUFS   4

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

static void sound_task(void* arg) {
  i2s_config_t c = {};
  c.mode = i2s_mode_t(I2S_MODE_MASTER | I2S_MODE_TX);
  c.sample_rate = SND_RATE;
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
  if (i2s_driver_install(SND_PORT, &c, 0, nullptr) == ESP_OK) {
    if (i2s_set_pin(SND_PORT, &p) == ESP_OK) {
      if (arg) { note(880, 110); note(1319, 260); }   // direct message: two notes, up
      else note(1047, 220);                           // channel: one
      int16_t z[128] = {};   // silence through all the buffers: the end of the sound is out before the driver goes
      for (int i = 0; i < SND_BUF * (SND_BUFS + 1); i += 128) put(z, 128);
    }
    i2s_driver_uninstall(SND_PORT);
  }
  g_playing = false;
  vTaskDelete(nullptr);
}

void meshsyd_board_sound(bool dm) {
  if (g_playing) return;
  g_playing = true;
  if (xTaskCreate(sound_task, "sound", 4096, dm ? (void*)1 : nullptr, 2, nullptr) != pdPASS) g_playing = false;
}

#endif
