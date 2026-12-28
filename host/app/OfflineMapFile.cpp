// Desktop: the offline map files, $MESHSYD_MAP: a folder with *.msmap and *.msdem (docs/OFFLINE_MAPS.md).
#ifdef MESHSYD_OFFLINE_MAP
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>
static FILE* g_f[8];
bool meshsyd_map_open() {
  static bool tried = false;
  const char* p = getenv("MESHSYD_MAP");
  if (!tried && p && *p) {
    tried = true;
    std::error_code ec;
    std::vector<std::string> names[2];
    for (auto& e : std::filesystem::directory_iterator(p, ec)) {
      std::string x = e.path().extension().string();
      if (e.path().filename().string()[0] != '.' && (x == ".msmap" || x == ".msdem")) names[x == ".msdem"].push_back(e.path().string());
    }
    for (int k = 0; k < 2; k++) {
      std::sort(names[k].begin(), names[k].end());
      for (size_t i = 0; i < names[k].size() && i < 4; i++) g_f[k * 4 + i] = fopen(names[k][i].c_str(), "rb");
    }
  }
  return g_f[0] != nullptr;
}
bool meshsyd_map_read(int file, uint32_t at, void* buf, uint32_t n) {
  FILE* f = g_f[file & 7];
  return f && fseeko(f, off_t(at), SEEK_SET) == 0 && fread(buf, 1, n, f) == n;
}
#endif
