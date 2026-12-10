// Pictures of nodes (host builds): one square picture per node, keyed by the first 4 bytes of its public key,
// app wide (the same contact looks the same whichever node is connected): <MESHSYD_PICS>/<8 hex>.pic.
// The platform writes the file (Android: MeshSydActivity, web: meshsyd.js) already cropped to a square and
// decoded, so no image decoder is needed here:  "MSP1", width (u16 LE), height (u16 LE), then RGB, 3 bytes a
// pixel, row by row. Avatars ask for it at their size in real pixels; each size is scaled once and kept.
#include "UITask.h"
#include <lvgl.h>
#include <atomic>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {
struct Src { int w = 0, h = 0; std::vector<uint8_t> rgb; };
std::map<uint32_t, std::shared_ptr<Src>> g_src;        // null: no picture (don't look again)
std::map<uint64_t, lv_img_dsc_t*> g_scaled;            // (key, px) -> image
std::vector<lv_img_dsc_t*> g_old;                      // replaced; freed at the next change (screens rebuilt by then)
std::atomic<unsigned> g_gen{0};
unsigned g_seen = 0;

uint32_t key32(const uint8_t* k) { return (uint32_t)k[0] << 24 | (uint32_t)k[1] << 16 | (uint32_t)k[2] << 8 | k[3]; }

void freeImg(lv_img_dsc_t* d) { if (d) { free((void*)d->data); delete d; } }

void sync() {   // a picture changed (any thread): drop everything cached
  unsigned g = g_gen.load();
  if (g == g_seen) return;
  g_seen = g;
  for (auto* d : g_old) freeImg(d);
  g_old.clear();
  for (auto& kv : g_scaled) g_old.push_back(kv.second);
  g_scaled.clear();
  g_src.clear();
}

std::shared_ptr<Src> load(const uint8_t* key4) {
  uint32_t k = key32(key4);
  auto it = g_src.find(k);
  if (it != g_src.end()) return it->second;
  std::shared_ptr<Src> s;
  std::string path = meshsyd_picture_path(key4);
  if (FILE* f = path.empty() ? nullptr : fopen(path.c_str(), "rb")) {
    uint8_t h[8];
    if (fread(h, 1, 8, f) == 8 && !memcmp(h, "MSP1", 4)) {
      int w = h[4] | h[5] << 8, hh = h[6] | h[7] << 8;
      if (w > 0 && hh > 0 && w <= 1024 && hh <= 1024) {
        s = std::make_shared<Src>();
        s->w = w; s->h = hh; s->rgb.resize((size_t)w * hh * 3);
        if (fread(s->rgb.data(), 1, s->rgb.size(), f) != s->rgb.size()) s.reset();
      }
    }
    fclose(f);
  }
  g_src[k] = s;
  return s;
}

// The centre square of the source, averaged down (or repeated up) to px x px.
lv_img_dsc_t* scale(const Src& s, int px) {
  int side = s.w < s.h ? s.w : s.h, ox = (s.w - side) / 2, oy = (s.h - side) / 2;
  lv_color_t* out = (lv_color_t*)malloc(sizeof(lv_color_t) * px * px);
  if (!out) return nullptr;
  for (int y = 0; y < px; y++) {
    int y0 = oy + y * side / px, y1 = oy + (y + 1) * side / px; if (y1 <= y0) y1 = y0 + 1;
    for (int x = 0; x < px; x++) {
      int x0 = ox + x * side / px, x1 = ox + (x + 1) * side / px; if (x1 <= x0) x1 = x0 + 1;
      unsigned r = 0, g = 0, b = 0, n = 0;
      for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) {
          const uint8_t* p = &s.rgb[((size_t)yy * s.w + xx) * 3];
          r += p[0]; g += p[1]; b += p[2]; n++;
        }
      out[y * px + x] = lv_color_make(r / n, g / n, b / n);
    }
  }
  lv_img_dsc_t* d = new lv_img_dsc_t();
  d->header.always_zero = 0;
  d->header.cf = LV_IMG_CF_TRUE_COLOR;
  d->header.w = px; d->header.h = px;
  d->data_size = sizeof(lv_color_t) * px * px;
  d->data = (const uint8_t*)out;
  return d;
}
}  // namespace

std::string meshsyd_picture_path(const uint8_t* key4) {
  const char* dir = getenv("MESHSYD_PICS");
  if (!dir || !*dir) return "";
  char n[16]; snprintf(n, sizeof(n), "/%02x%02x%02x%02x.pic", key4[0], key4[1], key4[2], key4[3]);
  return std::string(dir) + n;
}

const void* meshsyd_picture(const uint8_t* key4, int px) {
  if (!key4 || px <= 0 || px > 1024) return nullptr;
  sync();
  uint64_t k = (uint64_t)key32(key4) << 16 | (unsigned)px;
  auto it = g_scaled.find(k);
  if (it != g_scaled.end()) return it->second;
  auto s = load(key4);
  lv_img_dsc_t* d = s ? scale(*s, px) : nullptr;
  if (d) g_scaled[k] = d;
  return d;
}

bool meshsyd_has_picture(const uint8_t* key4) { sync(); return key4 && load(key4) != nullptr; }

void meshsyd_remove_picture(const uint8_t* key4) {
  std::string p = meshsyd_picture_path(key4);
  if (!p.empty()) remove(p.c_str());
  meshsyd_pictures_changed();
}

void meshsyd_pictures_changed() { g_gen++; }
unsigned meshsyd_pictures_generation() { return g_gen.load(); }
