// MeshSyd touch view: the offline map, drawn from a .msmap file (tools/osm2map.py; the format is described there).
// Only the tiles in view are read, found through the file's index, and the last ones are kept in memory.
// Experimental: MESHSYD_OFFLINE_MAP. The platform supplies meshsyd_map_open / meshsyd_map_read.
#include "meshsyd_ui.h"
#include "touch.h"

#ifdef MESHSYD_OFFLINE_MAP
#include <math.h>
#ifdef ESP32
#include <esp_heap_caps.h>
static void* big_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
#else
static void* big_alloc(size_t n) { return malloc(n); }
#endif

enum { WATER = 1, ISLAND, STREAM, RIVER, RAIL, STREET, SECOND, PRIMARY, MOTORWAY, CITY = 20, TOWN, VILLAGE, HAMLET };
#define LAND 0x11171C
#define LAKE 0x173A57

// ---- the file ----
struct Level { uint32_t z, x0, y0, nx, ny, at; };
static Level g_lv[4];
static int g_nlv = -1;   // -1: not looked for yet

bool meshsyd_map_ready() {
  if (g_nlv > 0 && meshsyd_map_open()) return true;   // (opens it again if the card was out)
  g_nlv = 0;
  uint8_t h[8]; uint32_t n;
  if (!meshsyd_map_open() || !meshsyd_map_read(0, h, 8) || memcmp(h, "MSM1", 4)) return false;
  memcpy(&n, h + 4, 4);
  if (!n || n > 4 || !meshsyd_map_read(8, g_lv, n * sizeof(Level))) return false;
  for (uint32_t i = 0; i < n; i++)
    if (g_lv[i].z > 16 || !g_lv[i].nx || !g_lv[i].ny || g_lv[i].nx > 65536 || g_lv[i].ny > 65536) return false;
  g_nlv = (int)n;
  return true;
}

// ---- tiles kept in memory ----
struct Tile { uint32_t key, len, used; uint8_t* d; };
static const uint32_t CACHE_MAX = 1536 * 1024, TILE_MAX = 512 * 1024;
static Tile g_tiles[48];
static uint32_t g_cached = 0, g_tick = 0, g_reads = 0;

static void drop(Tile& t) { g_cached -= t.len; free(t.d); t = Tile{}; }

static const Tile* tile(int l, int x, int y) {   // null: outside the map, empty, or unreadable
  const Level& v = g_lv[l];
  if (x < (int)v.x0 || y < (int)v.y0 || x >= (int)(v.x0 + v.nx) || y >= (int)(v.y0 + v.ny)) return nullptr;
  uint32_t i = (y - v.y0) * v.nx + (x - v.x0), key = v.at + i * 4;   // the index entry's place: unique
  for (Tile& t : g_tiles) if (t.key == key) { t.used = ++g_tick; return t.len ? &t : nullptr; }
  uint32_t e[2];
  if (!meshsyd_map_read(key, e, 8) || e[1] < e[0] || e[1] - e[0] > TILE_MAX) return nullptr;
  uint32_t len = e[1] - e[0];
  Tile* slot;
  for (;;) {
    slot = nullptr; Tile* old = nullptr;
    for (Tile& t : g_tiles) {
      if (!t.key) slot = &t;
      else if (!old || t.used < old->used) old = &t;
    }
    if (slot && g_cached + len <= CACHE_MAX) break;
    if (!old) return nullptr;
    drop(*old);
  }
  uint8_t* d = len ? (uint8_t*)big_alloc(len) : nullptr;
  if (len && !d) return nullptr;
  if (len && !meshsyd_map_read(e[0], d, len)) { free(d); return nullptr; }
  g_reads++;
  *slot = Tile{ key, len, ++g_tick, d }; g_cached += len;
  return len ? slot : nullptr;
}

// ---- drawing into g_px ----
static lv_color_t* g_px = nullptr;
static int g_w = 0, g_h = 0;
static lv_img_dsc_t g_img;
struct Pt { int x, y; };

static void dot(int x, int y, int w, lv_color_t c) {
  int x0 = LV_MAX(0, x - w / 2), x1 = LV_MIN(g_w, x - w / 2 + w), y0 = LV_MAX(0, y - w / 2), y1 = LV_MIN(g_h, y - w / 2 + w);
  for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) g_px[j * g_w + i] = c;
}
static void disc(int x, int y, int r, lv_color_t c) {
  for (int j = -r; j <= r; j++) for (int i = -r; i <= r; i++)
    if (i * i + j * j <= r * r + r / 2 && x + i >= 0 && y + j >= 0 && x + i < g_w && y + j < g_h) g_px[(y + j) * g_w + x + i] = c;
}

static void line(Pt a, Pt b, int w, lv_color_t c, int dash = 0) {
  // clip to the picture (and a margin for the width) first: ends may be far outside
  float t0 = 0, t1 = 1, dx = b.x - a.x, dy = b.y - a.y;
  const float p[4] = { -dx, dx, -dy, dy }, q[4] = { float(a.x + w), float(g_w + w - a.x), float(a.y + w), float(g_h + w - a.y) };
  for (int i = 0; i < 4; i++) {
    if (p[i] == 0) { if (q[i] < 0) return; continue; }
    float r = q[i] / p[i];
    if (p[i] < 0) { if (r > t1) return; if (r > t0) t0 = r; }
    else { if (r < t0) return; if (r < t1) t1 = r; }
  }
  Pt s = { (int)lroundf(a.x + t0 * dx), (int)lroundf(a.y + t0 * dy) }, e = { (int)lroundf(a.x + t1 * dx), (int)lroundf(a.y + t1 * dy) };
  int ax = abs(e.x - s.x), ay = -abs(e.y - s.y), sx = s.x < e.x ? 1 : -1, sy = s.y < e.y ? 1 : -1, err = ax + ay;
  for (int k = 0;; k++) {
    if (!dash || (k / dash) % 2 == 0) dot(s.x, s.y, w, c);
    if (s.x == e.x && s.y == e.y) break;
    int e2 = 2 * err;
    if (e2 >= ay) { err += ay; s.x += sx; }
    if (e2 <= ax) { err += ax; s.y += sy; }
  }
}

static void fill(const Pt* p, int n, lv_color_t c) {
  int lo = g_h, hi = -1;
  for (int i = 0; i < n; i++) { lo = LV_MIN(lo, p[i].y); hi = LV_MAX(hi, p[i].y); }
  lo = LV_MAX(lo, 0); hi = LV_MIN(hi, g_h - 1);
  static int xs[256];
  for (int y = lo; y <= hi; y++) {
    int m = 0;
    for (int i = 0, j = n - 1; i < n; j = i++)
      if ((p[i].y > y) != (p[j].y > y) && m < 256)
        xs[m++] = p[i].x + (int)((int64_t)(y - p[i].y) * (p[j].x - p[i].x) / (p[j].y - p[i].y));
    for (int i = 1; i < m; i++) { int v = xs[i], k = i; while (k && xs[k - 1] > v) { xs[k] = xs[k - 1]; k--; } xs[k] = v; }
    for (int i = 0; i + 1 < m; i += 2)
      for (int x = LV_MAX(0, xs[i]), e = LV_MIN(g_w - 1, xs[i + 1]); x <= e; x++) g_px[y * g_w + x] = c;
  }
}

// ---- labels: plain LVGL labels over the picture, the most important first, none over another ----
struct Cand { int x, y; uint8_t rank; char text[41]; };
static Cand* g_cand = nullptr;
static const int CAND_MAX = 160;
static int g_ncand = 0;
static lv_area_t g_taken[48];
static int g_ntaken = 0;
static lv_obj_t* g_map_view = nullptr;
static lv_obj_t* g_map_img = nullptr;
static lv_obj_t* g_map_labels = nullptr;

static void want_label(int x, int y, uint8_t rank, const char* s, size_t n) {
  if (!n || x < 0 || y < 0 || x >= g_w || y >= g_h) return;
  if (n > 40) n = 40;
  for (int i = 0; i < g_ncand; i++) if (g_cand[i].rank == rank && strlen(g_cand[i].text) == n && !memcmp(g_cand[i].text, s, n)) return;   // a road comes in pieces: once
  if (g_ncand >= CAND_MAX) return;
  Cand& c = g_cand[g_ncand++];
  c.x = x; c.y = y; c.rank = rank; memcpy(c.text, s, n); c.text[n] = 0;
}

static bool place_label(int x, int y, const char* t, const lv_font_t* f, uint32_t color, bool beside) {
  lv_coord_t w = lv_txt_get_width(t, strlen(t), f, 0, LV_TEXT_FLAG_NONE), h = lv_font_get_line_height(f);
  lv_area_t a;
  a.x1 = beside ? x + DPS(7) : x - w / 2; a.y1 = y - h / 2; a.x2 = a.x1 + w; a.y2 = a.y1 + h;
  if (a.x1 < 0 || a.y1 < 0 || a.x2 >= g_w || a.y2 >= g_h || g_ntaken >= 48) return false;
  for (int i = 0; i < g_ntaken; i++)
    if (a.x1 < g_taken[i].x2 + DPS(4) && a.x2 + DPS(4) > g_taken[i].x1 && a.y1 < g_taken[i].y2 && a.y2 > g_taken[i].y1) return false;
  g_taken[g_ntaken++] = a;
  lv_obj_t* l = label(g_map_labels, t, f, color);
  lv_obj_set_pos(l, a.x1, a.y1);
  return true;
}

// ---- the view ----
static double g_cx = 0, g_cy = 0;   // the centre, 0..1 (Web Mercator)
static int g_zoom = 12;
static const int ZOOM_MIN = 6, ZOOM_MAX = 17;
static bool g_have_view = false;

static void to_merc(double lat, double lon, double& x, double& y) {
  x = (lon + 180) / 360; y = .5 - asinh(tan(lat * M_PI / 180)) / (2 * M_PI);
}
static int zoom_px() { return (int)DPS(256); }   // a zoom-z tile of zoom z, in pixels

static bool self_pos(double& lat, double& lon) {
#ifdef MESHSYD_HOST
  return the_mesh.uiSelfPos(lat, lon);
#else   // the position saved in the node's settings; the T-Deck's GPS fix is for the clock and telemetry only
  lat = the_mesh.getNodePrefs()->node_lat; lon = the_mesh.getNodePrefs()->node_lon;
  return lat != 0 || lon != 0;
#endif
}

static Pt on_screen(double x, double y) {
  double s = ldexp((double)zoom_px(), g_zoom);
  return { (int)lround((x - g_cx) * s) + g_w / 2, (int)lround((y - g_cy) * s) + g_h / 2 };
}

static uint32_t uv(const uint8_t*& p, const uint8_t* e) {
  uint32_t v = 0;
  for (int s = 0; p < e && s < 32; s += 7) { uint8_t b = *p++; v |= uint32_t(b & 127) << s; if (!(b & 128)) break; }
  return v;
}

static const int PTS = 4096;
static Pt* g_pt = nullptr;

static void draw_tile(const Tile& t, int ox, int oy, int size, int first, int last) {
  static const uint32_t COL[] = { 0, LAKE, LAND, 0x1D4260, 0x23577E, 0x4B4F57, 0x3A434D, 0x65717E, 0xA99A6B, 0xD39A45 };
  const uint8_t *p = t.d, *e = t.d + t.len;
  int z = g_zoom;
  while (p + 2 < e) {
    int cls = *p++, nl = *p++;
    const char* name = (const char*)p;
    if (p + nl > e) return;
    p += nl;
    uint32_t n = uv(p, e);
    bool mine = cls >= first && cls <= last;
    if (cls > last) return;   // tiles are sorted by class
    int64_t x = 0, y = 0; uint32_t m = 0;
    for (uint32_t i = 0; i < n && p < e; i++) {
      uint32_t a = uv(p, e), b = uv(p, e);
      x += int32_t(a >> 1) ^ -int32_t(a & 1); y += int32_t(b >> 1) ^ -int32_t(b & 1);
      if (!mine) continue;
      Pt q = { ox + (int)(x * size >> 12), oy + (int)(y * size >> 12) };
      if (m && m < n - 1 && i < n - 1 && q.x == g_pt[m - 1].x && q.y == g_pt[m - 1].y) continue;
      if (m < (uint32_t)PTS) g_pt[m++] = q;
    }
    if (!mine || !m) continue;
    if (cls >= CITY) { want_label(g_pt[0].x, g_pt[0].y, cls - CITY, name, nl); continue; }
    int x0 = g_pt[0].x, x1 = x0, y0 = g_pt[0].y, y1 = y0;
    for (uint32_t i = 1; i < m; i++) { x0 = LV_MIN(x0, g_pt[i].x); x1 = LV_MAX(x1, g_pt[i].x); y0 = LV_MIN(y0, g_pt[i].y); y1 = LV_MAX(y1, g_pt[i].y); }
    if (x1 < 0 || y1 < 0 || x0 >= g_w || y0 >= g_h || cls > MOTORWAY) continue;
    lv_color_t c = lv_color_hex(COL[cls]);
    if (cls <= ISLAND) { fill(g_pt, (int)m, c); continue; }
    int w = 1;
    if (cls == MOTORWAY) w = z >= 14 ? 5 : z >= 10 ? 3 : 2;
    else if (cls == PRIMARY) w = z >= 14 ? 4 : z >= 12 ? 3 : z >= 10 ? 2 : 1;
    else if (cls == SECOND) w = z >= 15 ? 4 : z >= 13 ? 2 : 1;
    else if (cls == STREET) w = z >= 16 ? 4 : z >= 15 ? 2 : 1;
    else if (cls == RIVER) w = z >= 13 ? 3 : 2;
    w = LV_MAX(1, (int)DPS(w));
    for (uint32_t i = 1; i < m; i++) line(g_pt[i - 1], g_pt[i], w, c, cls == RAIL ? (int)DPS(4) : 0);
    if (nl && (cls >= PRIMARY ? z >= 9 : cls == SECOND ? z >= 14 : z >= 16)) {
      const Pt &a = g_pt[(m - 1) / 2], &b = g_pt[(m - 1) / 2 + (m > 1)];   // the middle, if there's room along it
      if (cls >= PRIMARY || x1 - x0 + y1 - y0 > (int)DPS(50)) want_label((a.x + b.x) / 2, (a.y + b.y) / 2, 20 + MOTORWAY - cls, name, nl);
    }
  }
}

static void render() {
  if (!g_map_view || !g_px) return;
  uint32_t t0 = millis(), reads = g_reads;
  for (int i = 0; i < g_w * g_h; i++) g_px[i] = lv_color_hex(LAND);
  lv_obj_clean(g_map_labels);
  g_ncand = g_ntaken = 0;
  g_taken[g_ntaken++] = { 0, 0, (lv_coord_t)DPS(40), (lv_coord_t)DPS(38) };   // the buttons
  g_taken[g_ntaken++] = { (lv_coord_t)(g_w - DPS(42)), (lv_coord_t)(g_h - DPS(130)), (lv_coord_t)g_w, (lv_coord_t)g_h };
  int l = 0;
  for (int i = 0; i < g_nlv; i++) if (g_zoom >= (int)g_lv[i].z - 1) l = i;
  if (g_nlv > 1 && l == g_nlv - 1 && g_zoom < (int)g_lv[l].z) l--;   // the full detail only from its own zoom
  double s = ldexp((double)zoom_px(), g_zoom - (int)g_lv[l].z);   // one tile, pixels
  int size = LV_MAX(1, (int)lround(s));
  double tx = ldexp(g_cx, g_lv[l].z), ty = ldexp(g_cy, g_lv[l].z);
  int x0 = (int)floor(tx - g_w / 2 / s), x1 = (int)floor(tx + g_w / 2 / s), y0 = (int)floor(ty - g_h / 2 / s), y1 = (int)floor(ty + g_h / 2 / s);
  // water of every tile before the lines of any, so a lake doesn't cut a neighbour tile's road
  for (int pass = 0; pass < 2; pass++)
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++)
      if (const Tile* t = tile(l, x, y))
        draw_tile(*t, g_w / 2 + (int)lround((x - tx) * s), g_h / 2 + (int)lround((y - ty) * s), size, pass ? STREAM : WATER, pass ? 99 : ISLAND);

  // our node, then the contacts that share a position
  double la, lo, mx, my;
  if (self_pos(la, lo)) {
    to_merc(la, lo, mx, my); Pt p = on_screen(mx, my);
    disc(p.x, p.y, DPS(7), lv_color_hex(0xFFFFFF)); disc(p.x, p.y, DPS(5), lv_color_hex(C_ACCENT));
    if (p.x >= 0 && p.y >= 0 && p.x < g_w && p.y < g_h) place_label(p.x, p.y, "You", &F12B, C_ACCENT, true);
  }
  for (int i = 0, n = the_mesh.getNumContacts(); i < n; i++) {
    ContactInfo c;
    if (!the_mesh.getContactByIdx(i, c) || (!c.gps_lat && !c.gps_lon)) continue;
    to_merc(c.gps_lat / 1e6, c.gps_lon / 1e6, mx, my); Pt p = on_screen(mx, my);
    if (p.x < 0 || p.y < 0 || p.x >= g_w || p.y >= g_h) continue;
    disc(p.x, p.y, DPS(5), lv_color_hex(0x000000));
    disc(p.x, p.y, DPS(4), lv_color_hex(c.type == ADV_TYPE_CHAT ? C_GREEN : C_AMBER));
    if (g_zoom >= 9) place_label(p.x, p.y, c.name, &F12B, c.type == ADV_TYPE_CHAT ? C_GREEN : C_AMBER_TXT, true);
  }
  for (int r = 0; r < 24; r++)
    for (int i = 0; i < g_ncand; i++) {
      const Cand& c = g_cand[i];
      if (c.rank != r) continue;
      if (r < 20) {   // beside our own marker: a little higher, or below
        static const int OFF[] = { -13, -22, 20 };
        for (int k = 0; k < (r < 2 ? 3 : 1); k++)
          if (place_label(c.x, c.y + DPS(OFF[k]), c.text, r == 0 ? &F16B : r == 1 ? &F12B : &F12, r < 2 ? C_TXT : C_TXT2, false)) break;
      }
      else place_label(c.x, c.y, c.text, &F10, 0xC9D1D9, false);
    }
  lv_obj_set_pos(g_map_img, 0, 0); lv_obj_set_pos(g_map_labels, 0, 0);
  lv_obj_invalidate(g_map_img);
#if defined(MESHSYD_HOST) || defined(MESHSYD_DEVTOOLS)
  char b[96]; snprintf(b, sizeof(b), "map: zoom %d, %u ms, %u tiles read, %u KB kept", g_zoom, (unsigned)(millis() - t0), (unsigned)(g_reads - reads), (unsigned)(g_cached / 1024));
#ifdef MESHSYD_HOST
  if (getenv("MESHSYD_MAP_LOG")) fprintf(stderr, "%s\n", b);
#else
  Serial.println(b);
#endif
#endif
}

static void move_px(int dx, int dy) {
  double s = ldexp((double)zoom_px(), g_zoom);
  g_cx = LV_CLAMP(0.0, g_cx + dx / s, 1.0); g_cy = LV_CLAMP(0.0, g_cy + dy / s, 1.0);
}
static void zoom_by(int d) {
  int z = LV_CLAMP(ZOOM_MIN, g_zoom + d, ZOOM_MAX);
  if (z != g_zoom) { g_zoom = z; render(); }
}
static void go_home() {
  double la, lo;
  if (self_pos(la, lo)) { to_merc(la, lo, g_cx, g_cy); g_zoom = 13; }
  else {   // the middle of the map
    const Level& v = g_lv[0];
    g_cx = ldexp(v.x0 + v.nx / 2.0, -(int)v.z); g_cy = ldexp(v.y0 + v.ny / 2.0, -(int)v.z); g_zoom = 7;
  }
}

static void drag_cb(lv_event_t* e) {   // the picture follows the finger; drawn anew when it's let go
  static lv_point_t from; static bool moved;
  lv_indev_t* in = lv_indev_get_act();
  if (!in) return;
  lv_point_t p; lv_indev_get_point(in, &p);
  int dx = p.x - from.x, dy = p.y - from.y;
  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED: from = p; moved = false; break;
    case LV_EVENT_PRESSING:
      if (!moved && abs(dx) + abs(dy) < DPS(6)) break;
      moved = true;
      lv_obj_set_pos(g_map_img, dx, dy); lv_obj_set_pos(g_map_labels, dx, dy);
      break;
    case LV_EVENT_RELEASED: case LV_EVENT_PRESS_LOST:
      if (moved) { moved = false; move_px(-dx, -dy); render(); }
      break;
    default: break;
  }
}

// The trackball, keys: move by steps, zoom
void UITask::mapInput(int dx, int dy, int zoom) {
  if (_screen != SydScreen::OfflineMap || !g_map_view) return;
  if (dx || dy) { move_px((int)DPS(dx), (int)DPS(dy)); render(); }
  if (zoom) zoom_by(zoom);
}

void UITask::buildOfflineMap() {
  lv_obj_t* root = screen_root();
  g_map_view = nullptr;
  if (!meshsyd_map_ready()) { toast("No map (.msmap) on the SD card"); show(SydScreen::Settings); return; }
  int w = DPS(SW()), h = DPS(SH());
  if (w != g_w || h != g_h || !g_px) {
    free(g_px);
    g_px = (lv_color_t*)big_alloc(sizeof(lv_color_t) * w * h); g_w = w; g_h = h;
  }
  if (!g_pt) g_pt = (Pt*)big_alloc(sizeof(Pt) * PTS);
  if (!g_cand) g_cand = (Cand*)big_alloc(sizeof(Cand) * CAND_MAX);
  if (!g_px || !g_pt || !g_cand) { toast("Not enough memory for the map"); show(SydScreen::Settings); return; }
  g_img = lv_img_dsc_t{};
  g_img.header.cf = LV_IMG_CF_TRUE_COLOR; g_img.header.w = w; g_img.header.h = h;
  g_img.data_size = sizeof(lv_color_t) * w * h; g_img.data = (const uint8_t*)g_px;
  if (!g_have_view) { go_home(); g_have_view = true; }

  g_map_view = box(root, SW(), SH(), LAND);
  lv_obj_add_flag(g_map_view, LV_OBJ_FLAG_CLICKABLE);
  for (lv_event_code_t c : { LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST })
    lv_obj_add_event_cb(g_map_view, drag_cb, c, nullptr);
  lv_obj_add_event_cb(g_map_view, [](lv_event_t* e) { g_map_view = nullptr; }, LV_EVENT_DELETE, nullptr);
  g_map_img = lv_img_create(g_map_view);
  lv_img_set_src(g_map_img, &g_img);
  g_map_labels = box(g_map_view, SW(), SH(), 0, 0, false);
  lv_obj_clear_flag(g_map_labels, LV_OBJ_FLAG_CLICKABLE);

  lv_obj_align(icon_btn(g_map_view, I_LEFT, 34, 32, C_CARD, C_TXT, nav_cb, (void*)(intptr_t)SydScreen::Settings), LV_ALIGN_TOP_LEFT, DPS(4), DPS(4));
  lv_obj_t* c = col(g_map_view, 34, LV_SIZE_CONTENT, 6);
  lv_obj_align(c, LV_ALIGN_BOTTOM_RIGHT, -DPS(4), -DPS(18));
  icon_btn(c, I_PLUS, 34, 32, C_CARD, C_TXT, [](lv_event_t* e) { zoom_by(1); }, nullptr);
  lv_obj_t* m = icon_btn(c, "", 34, 32, C_CARD, C_TXT, [](lv_event_t* e) { zoom_by(-1); }, nullptr);
  lv_obj_center(label(m, "\xE2\x88\x92", &F16B, C_TXT));
  icon_btn(c, I_PIN, 34, 32, C_CARD, C_ACCENT, [](lv_event_t* e) { go_home(); render(); }, nullptr);
  lv_obj_t* credit = label(g_map_view, "\xC2\xA9 OpenStreetMap", &F10, C_TXT3);   // the licence asks for it
  lv_obj_align(credit, LV_ALIGN_BOTTOM_RIGHT, -DPS(4), -DPS(2));
  render();
}
#endif
