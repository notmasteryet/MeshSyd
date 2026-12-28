// Desktop: the offline map file, $MESHSYD_MAP (made by tools/osm2map.py).
#ifdef MESHSYD_OFFLINE_MAP
#include <cstdint>
#include <cstdio>
#include <cstdlib>
static FILE* g_f = nullptr;
bool meshsyd_map_open() {
  const char* p = getenv("MESHSYD_MAP");
  if (!g_f && p && *p) g_f = fopen(p, "rb");
  return g_f != nullptr;
}
bool meshsyd_map_read(uint32_t at, void* buf, uint32_t n) {
  return g_f && fseeko(g_f, off_t(at), SEEK_SET) == 0 && fread(buf, 1, n, g_f) == n;
}
#endif
