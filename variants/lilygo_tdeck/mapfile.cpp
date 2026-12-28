// The offline map on the SD card: *.msmap and *.msdem in its top folder (docs/OFFLINE_MAPS.md). SdFat, because the SDK's own
// FAT driver has no exFAT, which is how bigger cards come. The card shares SPI2 with the display and the radio: all
// three are used from the main loop only.
#ifdef MESHSYD_OFFLINE_MAP
#include <Arduino.h>
#include <SPI.h>
#include <SdFat.h>

#ifdef MESHSYD_DEVTOOLS
#define MAP_LOG(...) Serial.printf(__VA_ARGS__)
#else
#define MAP_LOG(...) ((void)0)   // USB carries the companion protocol
#endif

static SdFs g_sd;
static FsFile g_f[8];   // 0-3 *.msmap, 4-7 *.msdem
static bool g_open = false;

bool meshsyd_map_open() {
  if (g_open) return true;
  static uint32_t next = 0;   // no card: don't look again on every screen
  if (next && (int32_t)(millis() - next) < 0) return false;
  next = (millis() + 5000) | 1;
  for (FsFile& f : g_f) f.close();
  if (!g_sd.begin(SdSpiConfig(PIN_SD_CS, SHARED_SPI, SD_SCK_MHZ(20), &SPI))) {
    MAP_LOG("map: no SD card (error 0x%02X)\n", g_sd.sdErrorCode());
    return false;
  }
  FsFile dir, f;
  if (!dir.open("/")) return false;
  char name[64]; int n[2] = { 0, 0 };
  while (f.openNext(&dir, O_RDONLY)) {
    size_t l = f.getName(name, sizeof(name));
    f.close();
    if (l <= 6 || name[0] == '.') continue;   // (macOS leaves ._ files)
    int k = !strcasecmp(name + l - 6, ".msmap") ? 0 : !strcasecmp(name + l - 6, ".msdem") ? 1 : -1;
    if (k < 0 || n[k] >= 4 || !g_f[k * 4 + n[k]].open(name, O_RDONLY)) continue;
    // In one piece (as a computer writes it to an empty card)? Asked once, SdFat then jumps to any place in it at once;
    // else it follows the file's cluster chain from the start each time, which is slow in a big file.
    Sector_t s0, s1;
    bool whole = g_f[k * 4 + n[k]].contiguousRange(&s0, &s1);
    MAP_LOG("map: %s, %u KB, %s\n", name, (unsigned)(g_f[k * 4 + n[k]].fileSize() / 1024), whole ? "in one piece" : "in pieces: slow");
    (void)whole;
    n[k]++;
  }
  if (!n[0]) MAP_LOG("map: no .msmap file on the card\n");
  return g_open = n[0] > 0;
}

bool meshsyd_map_read(int file, uint32_t at, void* buf, uint32_t n) {
  FsFile& f = g_f[file & 7];
  if (!f.isOpen()) return false;
  if (f.seekSet(at) && f.read(buf, n) == (int)n) return true;
  g_open = false;   // taken out? The next open looks again
  return false;
}
#endif
