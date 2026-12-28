// The offline map on the SD card: the first *.msmap in its top folder (tools/osm2map.py). SdFat, because the SDK's own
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
static FsFile g_map;

bool meshsyd_map_open() {
  if (g_map.isOpen()) return true;
  static uint32_t next = 0;   // no card: don't look again on every screen
  if (next && (int32_t)(millis() - next) < 0) return false;
  next = (millis() + 5000) | 1;
  if (!g_sd.begin(SdSpiConfig(PIN_SD_CS, SHARED_SPI, SD_SCK_MHZ(20), &SPI))) {
    MAP_LOG("map: no SD card (error 0x%02X)\n", g_sd.sdErrorCode());
    return false;
  }
  FsFile dir, f;
  if (!dir.open("/")) return false;
  char name[64];
  while (f.openNext(&dir, O_RDONLY)) {
    size_t n = f.getName(name, sizeof(name));
    if (n > 6 && name[0] != '.' && !strcasecmp(name + n - 6, ".msmap")) {   // (macOS leaves ._ files)
      f.close();
      if (!g_map.open(&dir, name, O_RDONLY)) return false;
      MAP_LOG("map: %s, %u KB\n", name, (unsigned)(g_map.fileSize() / 1024));
      return true;
    }
    f.close();
  }
  MAP_LOG("map: no .msmap file on the card\n");
  return false;
}

bool meshsyd_map_read(uint32_t at, void* buf, uint32_t n) {
  if (g_map.isOpen() && g_map.seekSet(at) && g_map.read(buf, n) == (int)n) return true;
  g_map.close();   // taken out? The next open looks again
  return false;
}
#endif
