// MeshSyd touch view: the offline map, drawn from a .msmap file (tools/maps/meshsyd_maps/osm2map.py; the format is described there).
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

// ---- the files: up to 4 maps (states) and 4 terrains ----
struct Level { uint32_t z, x0, y0, nx, ny, at; };
struct MapFile { int n; Level lv[4]; };
static const int FILES = 4;
static MapFile g_file[FILES];
static Level g_dem[FILES];         // z: the pixel zoom; x0... in blocks of 64 x 64
static int g_nfile = 0, g_ndem = 0;
static bool good(const Level& l) { return l.z <= 16 && l.nx && l.ny && l.nx <= 65536 && l.ny <= 65536; }

bool meshsyd_map_ready() {
  if (!meshsyd_map_open()) { g_nfile = g_ndem = 0; return false; }
  if (g_nfile) return true;
  uint8_t h[8]; uint32_t n;
  for (int f = 0; f < FILES; f++) {
    if (meshsyd_map_read(f, 0, h, 8) && !memcmp(h, "MSM1", 4)) {
      MapFile& m = g_file[g_nfile]; m.n = 0;
      memcpy(&n, h + 4, 4);
      if (g_nfile == f && n && n <= 4 && meshsyd_map_read(f, 8, m.lv, n * sizeof(Level))) {
        bool ok = true;
        for (uint32_t i = 0; i < n; i++) ok = ok && good(m.lv[i]);
        if (ok) { m.n = (int)n; g_nfile++; }
      }
    }
    if (g_ndem == f && meshsyd_map_read(MESHSYD_MAP_DEM + f, 0, h, 4) && !memcmp(h, "MSD1", 4) &&
        meshsyd_map_read(MESHSYD_MAP_DEM + f, 4, &g_dem[f], sizeof(Level)) && good(g_dem[f])) g_ndem++;
  }
  return g_nfile > 0;
}
bool meshsyd_map_known() { return g_nfile > 0; }
bool meshsyd_terrain_ready() { return meshsyd_map_ready() && g_ndem > 0; }

// ---- tiles kept in memory ----
struct Tile { uint32_t key, len, used; uint8_t* d; int file; };
static const uint32_t CACHE_MAX = 1536 * 1024, TILE_MAX = 512 * 1024;
static Tile g_tiles[48];
static uint32_t g_cached = 0, g_tick = 0, g_reads = 0;

static void drop(Tile& t) { g_cached -= t.len; free(t.d); t = Tile{}; }

static const Tile* tile(int f, int l, int x, int y) {   // null: outside the map, empty, or unreadable
  const Level& v = g_file[f].lv[l];
  if (x < (int)v.x0 || y < (int)v.y0 || x >= (int)(v.x0 + v.nx) || y >= (int)(v.y0 + v.ny)) return nullptr;
  uint32_t i = (y - v.y0) * v.nx + (x - v.x0), key = v.at + i * 4;   // the index entry's place: unique
  for (Tile& t : g_tiles) if (t.key == key && t.file == f) { t.used = ++g_tick; return t.len ? &t : nullptr; }
  uint32_t e[2];
  if (!meshsyd_map_read(f, key, e, 8) || e[1] < e[0] || e[1] - e[0] > TILE_MAX) return nullptr;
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
  if (len && !meshsyd_map_read(f, e[0], d, len)) { free(d); return nullptr; }
  g_reads++;
  *slot = Tile{ key, len, ++g_tick, d, f }; g_cached += len;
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

static bool place_label(int x, int y, const char* t, const lv_font_t* f, uint32_t color, int beside) {   // beside: 1 right of the point, -1 left, 0 over it
  lv_coord_t w = lv_txt_get_width(t, strlen(t), f, 0, LV_TEXT_FLAG_NONE), h = lv_font_get_line_height(f);
  lv_area_t a;
  a.x1 = beside > 0 ? x + DPS(7) : beside < 0 ? x - DPS(7) - w : x - w / 2; a.y1 = y - h / 2; a.x2 = a.x1 + w; a.y2 = a.y1 + h;
  if (a.x1 < 0 || a.y1 < 0 || a.x2 >= g_w || a.y2 >= g_h || g_ntaken >= 48) return false;
  for (int i = 0; i < g_ntaken; i++)
    if (a.x1 < g_taken[i].x2 + DPS(4) && a.x2 + DPS(4) > g_taken[i].x1 && a.y1 < g_taken[i].y2 && a.y2 > g_taken[i].y1) return false;
  g_taken[g_ntaken++] = a;
  lv_obj_t* l = label(g_map_labels, t, f, color);
  lv_obj_set_pos(l, a.x1, a.y1);
  return true;
}

// ---- the view ----
static bool g_los_on = false, g_dragging = false;
static lv_obj_t* g_los_box = nullptr;
static void los_paint(); static void los_start(); static void los_legend();
static const uint8_t HEIGHTS[] = { 1, 2, 3, 5, 8, 10, 15, 20, 30, 40, 60, 80, 100, 150, 200 };
static int g_ter_ha = 1, g_ter_hb = 5;   // antennas above the ground, indexes of HEIGHTS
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
  static const uint32_t COL[] = { 0, LAKE, LAND, 0x1D4260, 0x23577E, 0x4B4F57, 0x55616D, 0x7D8A97, 0xA99A6B, 0xD39A45 };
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
    if (nl && (cls >= PRIMARY ? z >= 9 : cls == SECOND ? z >= 14 : z >= 15)) {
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
  if (g_los_on) g_taken[g_ntaken++] = { 0, (lv_coord_t)(g_h - DPS(40)), (lv_coord_t)DPS(178), (lv_coord_t)g_h };
  if (g_los_box) { lv_obj_del(g_los_box); g_los_box = nullptr; }
  los_legend();
  // water of every tile before the lines of any, so a lake doesn't cut a neighbour tile's road
  for (int pass = 0; pass < 2; pass++) {
  if (pass) los_paint();
  for (int f = 0; f < g_nfile; f++) {
  const Level* lv = g_file[f].lv; const int nlv = g_file[f].n;
  int l = 0;
  for (int i = 0; i < nlv; i++) if (g_zoom >= (int)lv[i].z - 1) l = i;
  if (nlv > 1 && l == nlv - 1 && g_zoom < (int)lv[l].z) l--;   // the full detail only from its own zoom
  double s = ldexp((double)zoom_px(), g_zoom - (int)lv[l].z);   // one tile, pixels
  int size = LV_MAX(1, (int)lround(s));
  double tx = ldexp(g_cx, lv[l].z), ty = ldexp(g_cy, lv[l].z);
  int x0 = (int)floor(tx - g_w / 2 / s), x1 = (int)floor(tx + g_w / 2 / s), y0 = (int)floor(ty - g_h / 2 / s), y1 = (int)floor(ty + g_h / 2 / s);
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++)
      if (const Tile* t = tile(f, l, x, y))
        draw_tile(*t, g_w / 2 + (int)lround((x - tx) * s), g_h / 2 + (int)lround((y - ty) * s), size, pass ? STREAM : WATER, pass ? 99 : ISLAND);
  }
  }

  // our node, then the contacts that share a position
  double la, lo, mx, my;
  if (self_pos(la, lo)) {
    to_merc(la, lo, mx, my); Pt p = on_screen(mx, my);
    disc(p.x, p.y, DPS(7), lv_color_hex(0xFFFFFF)); disc(p.x, p.y, DPS(5), lv_color_hex(C_ACCENT));
    if (p.x >= 0 && p.y >= 0 && p.x < g_w && p.y < g_h) place_label(p.x, p.y, "You", &F12B, C_ACCENT, 1);
  }
  for (int i = MAX_ANON_CONTACTS, n = the_mesh.getTotalContactSlots(); i < n; i++) {
    ContactInfo c;
    if (!the_mesh.getContactByIdx(i, c) || (!c.gps_lat && !c.gps_lon)) continue;
    to_merc(c.gps_lat / 1e6, c.gps_lon / 1e6, mx, my); Pt p = on_screen(mx, my);
    if (p.x < 0 || p.y < 0 || p.x >= g_w || p.y >= g_h) continue;
    disc(p.x, p.y, DPS(5), lv_color_hex(0x000000));
    disc(p.x, p.y, DPS(4), lv_color_hex(c.type == ADV_TYPE_CHAT ? C_GREEN : C_AMBER));
    if (g_zoom < 9) continue;
    const uint32_t col = c.type == ADV_TYPE_CHAT ? C_GREEN : C_AMBER_TXT;
    if (!place_label(p.x, p.y, c.name, &F12B, col, 1)) place_label(p.x, p.y, c.name, &F12B, col, -1);
  }
  for (int r = 0; r < 24; r++)
    for (int i = 0; i < g_ncand; i++) {
      const Cand& c = g_cand[i];
      if (c.rank != r) continue;
      if (r < 20) {   // beside our own marker: a little higher, or below
        static const int OFF[] = { -13, -22, 20 };
        for (int k = 0; k < (r < 2 ? 3 : 1); k++)
          if (place_label(c.x, c.y + DPS(OFF[k]), c.text, r == 0 ? &F16B : r == 1 ? &F12B : &F12, r < 2 ? C_TXT : C_TXT2, 0)) break;
      }
      else place_label(c.x, c.y, c.text, &F10, 0xC9D1D9, 0);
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
    const Level& v = g_file[0].lv[0];
    g_cx = ldexp(v.x0 + v.nx / 2.0, -(int)v.z); g_cy = ldexp(v.y0 + v.ny / 2.0, -(int)v.z); g_zoom = 7;
  }
}

static void tap_at(int x, int y) {   // a contact's dot (or its name): its page, or the ground to it
  int best = DPS(18) * DPS(18), at = -1;
  for (int i = MAX_ANON_CONTACTS, n = the_mesh.getTotalContactSlots(); i < n; i++) {
    ContactInfo c; double mx, my;
    if (!the_mesh.getContactByIdx(i, c) || (!c.gps_lat && !c.gps_lon)) continue;
    to_merc(c.gps_lat / 1e6, c.gps_lon / 1e6, mx, my); Pt p = on_screen(mx, my);
    int d = (p.x - x) * (p.x - x) + (p.y - y) * (p.y - y);
    if (abs(p.x - x) < 1000 && abs(p.y - y) < 1000 && d < best) { best = d; at = i; }
  }
  ContactInfo c;
  if (at < 0 || !the_mesh.getContactByIdx(at, c)) return;
  static uint8_t key[32]; memcpy(key, c.id.pub_key, 32);
  static const char* const names[] = { "Terrain to it", "Open contact" };
  choice_modal(c.name, "Terrain: the ground between you, and what's in the way of the radio.", names, 2, [](lv_event_t* e) {
    int k = (int)(intptr_t)lv_event_get_user_data(e);
    close_modal();
    if (k == 0) g_ui->openTerrain(key, SydScreen::OfflineMap); else g_ui->openContactPage(key);
  });
}

static void drag_cb(lv_event_t* e) {   // the picture follows the finger; drawn anew when it's let go
  static lv_point_t from; static bool moved;
  lv_indev_t* in = lv_indev_get_act();
  if (!in) return;
  lv_point_t p; lv_indev_get_point(in, &p);
  int dx = p.x - from.x, dy = p.y - from.y;
  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED: from = p; moved = false; g_dragging = true; break;
    case LV_EVENT_PRESSING:
      if (!moved && abs(dx) + abs(dy) < DPS(6)) break;
      moved = true;
      lv_obj_set_pos(g_map_img, dx, dy); lv_obj_set_pos(g_map_labels, dx, dy);
      break;
    case LV_EVENT_RELEASED: case LV_EVENT_PRESS_LOST:
      g_dragging = false;
      if (moved) { moved = false; move_px(-dx, -dy); render(); }
      else if (lv_event_get_code(e) == LV_EVENT_RELEASED) tap_at(p.x, p.y);
      break;
    default: break;
  }
}

static bool canvas() {   // the picture the map and the terrain draw into: the whole screen
  int w = DPS(SW()), h = DPS(SH());
  if (w != g_w || h != g_h || !g_px) {
    free(g_px);
    g_px = (lv_color_t*)big_alloc(sizeof(lv_color_t) * w * h); g_w = w; g_h = h;
  }
  if (!g_pt) g_pt = (Pt*)big_alloc(sizeof(Pt) * PTS);
  if (!g_cand) g_cand = (Cand*)big_alloc(sizeof(Cand) * CAND_MAX);
  if (!g_px || !g_pt || !g_cand) return false;
  g_img = lv_img_dsc_t{};
  g_img.header.cf = LV_IMG_CF_TRUE_COLOR; g_img.header.w = w; g_img.header.h = h;
  g_img.data_size = sizeof(lv_color_t) * w * h; g_img.data = (const uint8_t*)g_px;
  return true;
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
  if (!canvas()) { toast("Not enough memory for the map"); show(SydScreen::Settings); return; }
  if (!g_have_view) { go_home(); g_have_view = true; }

  g_map_view = box(root, SW(), SH(), LAND);
  lv_obj_add_flag(g_map_view, LV_OBJ_FLAG_CLICKABLE);
  for (lv_event_code_t c : { LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST })
    lv_obj_add_event_cb(g_map_view, drag_cb, c, nullptr);
  lv_obj_add_event_cb(g_map_view, [](lv_event_t* e) { g_map_view = nullptr; g_los_box = nullptr; g_dragging = false; }, LV_EVENT_DELETE, nullptr);
  g_map_img = lv_img_create(g_map_view);
  lv_img_set_src(g_map_img, &g_img);
  g_map_labels = box(g_map_view, SW(), SH(), 0, 0, false);
  lv_obj_clear_flag(g_map_labels, LV_OBJ_FLAG_CLICKABLE);

  lv_obj_align(icon_btn(g_map_view, I_LEFT, 34, 32, C_CARD, C_TXT, nav_cb, (void*)(intptr_t)SydScreen::Home), LV_ALIGN_TOP_LEFT, DPS(4), DPS(4));
  lv_obj_t* c = col(g_map_view, 34, LV_SIZE_CONTENT, 6);
  lv_obj_align(c, LV_ALIGN_BOTTOM_RIGHT, -DPS(4), -DPS(18));
  icon_btn(c, I_PLUS, 34, 32, C_CARD, C_TXT, [](lv_event_t* e) { zoom_by(1); }, nullptr);
  lv_obj_t* m = icon_btn(c, "", 34, 32, C_CARD, C_TXT, [](lv_event_t* e) { zoom_by(-1); }, nullptr);
  lv_obj_center(label(m, "\xE2\x88\x92", &F16B, C_TXT));
  icon_btn(c, I_PIN, 34, 32, C_CARD, C_ACCENT, [](lv_event_t* e) { go_home(); render(); }, nullptr);
  if (meshsyd_terrain_ready()) {   // line of sight on / off
    lv_obj_t* v = icon_btn(g_map_view, I_TOWER, 34, 32, g_los_on ? C_ACCENT : C_CARD, g_los_on ? C_ACC_INK : C_TXT, [](lv_event_t* e) {
      double la, lo;
      if (!g_los_on && !self_pos(la, lo)) { g_ui->toast("Your node's position isn't set"); return; }
      g_los_on = !g_los_on;
      g_ui->show(SydScreen::OfflineMap);
    }, nullptr);
    lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -DPS(4), DPS(4));
    if (g_los_on) los_start();
  }
  lv_obj_t* credit = label(g_map_view, "\xC2\xA9 OpenStreetMap", &F10, C_TXT3);   // the licence asks for it
  lv_obj_align(credit, LV_ALIGN_BOTTOM_RIGHT, -DPS(4), -DPS(2));
  render();
}

// ---- terrain: the ground between us and a contact, the straight line and the room the radio wave needs ----
struct Block { uint32_t key; int file; uint32_t used; int16_t* v; };
static uint32_t g_blk_reads = 0;
static const int SETS = 48;
static Block g_blk[SETS * 4];   // 8 KB each, taken as needed (1.5 MB)

// An index entry (two offsets), from pages of the index kept in memory
static bool dem_index(int f, uint32_t at, uint32_t e[2]) {
  static const uint32_t PAGE = 1024, N = 64;
  static uint8_t* mem = nullptr; static uint32_t tag[N];   // file and page + 1
  if (!mem) mem = (uint8_t*)big_alloc(PAGE * N);
  if (!mem) return meshsyd_map_read(MESHSYD_MAP_DEM + f, at, e, 8);
  for (int i = 0; i < 2; i++) {
    uint32_t a = at + i * 4 - g_dem[f].at, pg = a / PAGE, k = (pg + f * 17) % N, want = (uint32_t(f) << 28 | pg) + 1;
    if (tag[k] != want) {
      const uint32_t left = (g_dem[f].nx * g_dem[f].ny + 1) * 4 - pg * PAGE;
      tag[k] = 0;
      if (!meshsyd_map_read(MESHSYD_MAP_DEM + f, g_dem[f].at + pg * PAGE, mem + k * PAGE, LV_MIN(PAGE, left))) return false;
      tag[k] = want;
    }
    memcpy(&e[i], mem + k * PAGE + a % PAGE, 4);
  }
  return true;
}

static const int16_t* block(int f, int bx, int by) {   // 64 x 64 heights, null: none
  const Level& d = g_dem[f];
  if (bx < (int)d.x0 || by < (int)d.y0 || bx >= (int)(d.x0 + d.nx) || by >= (int)(d.y0 + d.ny)) return nullptr;
  uint32_t key = d.at + ((by - d.y0) * d.nx + (bx - d.x0)) * 4;
  Block *set = &g_blk[(uint32_t(bx) * 7 + uint32_t(by) * 13 + f) % SETS * 4], *old = set;
  for (Block* q = set; q < set + 4; q++) {
    Block& b = *q;
    if (b.key == key && b.file == f) { b.used = ++g_tick; return b.v; }
    if (b.used < old->used) old = &b;
  }
  uint32_t e[2];
  static uint8_t* raw = nullptr;
  static const uint32_t RAW = 2 + 8 * (1 + 64 * 20);
  if (!raw) raw = (uint8_t*)big_alloc(RAW);
  if (!raw || !dem_index(f, key, e) || e[1] <= e[0] || e[1] - e[0] > RAW) return nullptr;
  if (!old->v) old->v = (int16_t*)big_alloc(64 * 64 * 2);
  if (!old->v) return nullptr;
  old->key = 0;
  uint32_t len = e[1] - e[0], at = 2;
  if (len < 2 || !meshsyd_map_read(MESHSYD_MAP_DEM + f, e[0], raw, len)) return nullptr;
  int16_t base; memcpy(&base, raw, 2);
  static int32_t up[65], cur[65];
  memset(up, 0, sizeof(up)); cur[0] = 0;
  for (int g = 0; g < 8; g++) {
    if (at >= len) return nullptr;
    int bits = raw[at++];
    if (bits > 20 || at + 64 * bits > len) return nullptr;
    const uint8_t* p = raw + at; uint32_t bit = 0; at += 64 * bits;
    for (int y = 0; y < 8; y++) {
      for (int x = 0; x < 64; x++, bit += bits) {
        uint32_t z = 0;
        for (int k = 0, got = 0; got < bits; k++) {   // the bytes this value lies in
          int sh = k ? 0 : bit & 7;
          z |= uint32_t(p[(bit >> 3) + k] >> sh) << got; got += 8 - sh;
        }
        z &= (1u << bits) - 1;
        cur[x + 1] = (int32_t(z >> 1) ^ -int32_t(z & 1)) + cur[x] + up[x + 1] - up[x];
        old->v[(g * 8 + y) * 64 + x] = (int16_t)(cur[x + 1] + base);
      }
      memcpy(up, cur, sizeof(up));
    }
  }
  old->key = key; old->file = f; old->used = ++g_tick; g_blk_reads++;
  return old->v;
}

bool meshsyd_elevation(double lat, double lon, float& m) {   // metres above the sea
  double mx, my; to_merc(lat, lon, mx, my);
  for (int f = 0; f < g_ndem; f++) {
    double x = ldexp(mx, g_dem[f].z + 8) - .5, y = ldexp(my, g_dem[f].z + 8) - .5;
    int ix = (int)floor(x), iy = (int)floor(y); float q[4]; bool ok = true;
    for (int k = 0; k < 4 && ok; k++) {
      int px = ix + (k & 1), py = iy + (k >> 1);
      const int16_t* v = block(f, px >> 6, py >> 6);
      if (v) q[k] = v[(py & 63) * 64 + (px & 63)]; else ok = false;
    }
    if (!ok) continue;
    float fx = float(x - ix), fy = float(y - iy);
    m = (q[0] * (1 - fx) + q[1] * fx) * (1 - fy) + (q[2] * (1 - fx) + q[3] * fx) * fy;
    return true;
  }
  return false;
}

// ---- line of sight: from our antenna, how high would one have to be there? A polar table around us, worked out ray by
// ray in short slices (the mesh runs in between), then only looked up: moving and zooming the map cost nothing more.
static uint8_t* g_los = nullptr;                          // [ray][ring]: metres, 254 = more, 255 = not known
static const int RAYS = 1024, RINGS = 384;
static const float LOS_MAX = 60000;                       // metres; ring i is at LOS_MAX * (i / RINGS)^2: finer near us
static const int LOS_TOP = 100;                           // the gradient's end; higher isn't coloured
static uint32_t g_los_t0 = 0;
static const int ROUGH = 64;                               // first every 16th ray: the whole area, roughly
static int g_los_ray = 0;                                 // rays done
static double g_los_x = 0, g_los_y = 0; static int g_los_h = 0;   // worked out for: place, our antenna

static bool ground_px(int px, int py, int& m) {
  static int last = 0;
  for (int k = 0; k < g_ndem; k++) {
    int f = (last + k) % g_ndem, sh = (int)g_dem[0].z - (int)g_dem[f].z;
    if (sh) continue;   // (all made at one zoom)
    if (const int16_t* v = block(f, px >> 6, py >> 6)) { last = f; m = v[(py & 63) * 64 + (px & 63)]; return true; }
  }
  return false;
}

static void los_ray(int ray) {
  uint8_t* out = g_los + ray * RINGS; memset(out, 255, RINGS);
  const double world = ldexp(1.0, g_dem[0].z + 8), x0 = g_los_x * world, y0 = g_los_y * world;
  const float mpp = float(40075017.0 / world / cosh(M_PI * (1 - 2 * g_los_y)));   // metres in a pixel here
  const float a = ray * float(2 * M_PI / RAYS), dx = cosf(a), dy = sinf(a);
  int m;
  if (!ground_px((int)x0, (int)y0, m)) return;
  const float eye = m + g_los_h;
  float top = -1e9f, sum = 0; int n = 0, ring = 0;   // top: the steepest ground so far
  for (float px = 1; ; px += px * mpp > 15000 ? 2 : 1) {
    float d = px * mpp; int at = (int)(sqrtf(d / LOS_MAX) * RINGS);
    if (at != ring) {
      if (n) { uint8_t v = (uint8_t)LV_MIN(254.0f, sum / n + .5f); for (int k = ring; k < at && k < RINGS; k++) out[k] = v; }
      ring = at; sum = 0; n = 0;
    }
    if (at >= RINGS) return;
    if (!ground_px((int)(x0 + dx * px), (int)(y0 + dy * px), m)) continue;
    float z = m - d * d * (3.0f / 8 / 6371000);   // lowered by the earth's curve (4/3 radius)
    sum += LV_CLAMP(0.0f, eye + top * d - z, 254.0f); n++;
    top = LV_MAX(top, (z - eye) / d);
  }
}

static lv_color_t los_color(int h) {   // logarithmic: 2 m green, 10 yellow, 30 orange, 100 red
  static const uint8_t C[4][3] = { { 0x2F, 0xC4, 0x55 }, { 0xE6, 0xD2, 0x3A }, { 0xF0, 0x8A, 0x24 }, { 0xB0, 0x24, 0x2C } };
  float t = LV_CLAMP(0.0f, log10f(LV_MAX(h, 2) / 2.0f) / log10f(LOS_TOP / 2.0f) * 3, 2.999f); int i = (int)t; t -= i;
  return lv_color_make((uint8_t)(C[i][0] + (C[i + 1][0] - C[i][0]) * t), (uint8_t)(C[i][1] + (C[i + 1][1] - C[i][1]) * t), (uint8_t)(C[i][2] + (C[i + 1][2] - C[i][2]) * t));
}

static void los_paint() {   // over the land and water, under the roads
  if (!g_los_on || !g_los || !g_los_ray) return;
  static lv_color_t col[LOS_TOP + 1]; static bool made = false;
  if (!made) { made = true; for (int i = 0; i <= LOS_TOP; i++) col[i] = los_color(i); }
  const float mpp = float(40075017.0 / ldexp((double)zoom_px(), g_zoom) / cosh(M_PI * (1 - 2 * g_los_y)));
  const Pt c = on_screen(g_los_x, g_los_y); const int B = LV_MAX(2, (int)DPS(2));
  for (int y = 0; y < g_h; y += B) for (int x = 0; x < g_w; x += B) {
    float dx = x + B / 2 - c.x, dy = y + B / 2 - c.y, d = sqrtf(dx * dx + dy * dy) * mpp;
    if (d >= LOS_MAX) continue;
    int ray = (int)(atan2f(dy, dx) * float(RAYS / (2 * M_PI)) + RAYS + .5f) % RAYS;
    if (ray >= g_los_ray - ROUGH) {   // not yet: the nearest rough one
      const int step = RAYS / ROUGH, r0 = (ray + step / 2) / step % ROUGH;
      if (r0 >= g_los_ray) continue;
      ray = r0 * step;
    }
    int h = g_los[ray * RINGS + (int)(sqrtf(d / LOS_MAX) * RINGS)];
    if (h > LOS_TOP) continue;
    for (int j = y; j < y + B && j < g_h; j++) for (int i = x; i < x + B && i < g_w; i++) g_px[j * g_w + i] = lv_color_mix(col[h], g_px[j * g_w + i], 105);
  }
}

static void los_step(lv_timer_t* t) {
  if (!g_map_view || !g_los_on) { lv_timer_pause(t); return; }
  g_ui->drawingNow();
  if (g_dragging) return;
  static uint32_t drawn = 0;
  for (uint32_t t0 = millis(); g_los_ray < RAYS + ROUGH && millis() - t0 < 25; g_los_ray++)
    los_ray(g_los_ray < ROUGH ? g_los_ray * (RAYS / ROUGH) : g_los_ray - ROUGH);
  bool done = g_los_ray >= RAYS + ROUGH;
  if (done) {
    lv_timer_pause(t);
#ifdef MESHSYD_DEVTOOLS
    Serial.printf("map: line of sight took %u ms, %u blocks read\n", (unsigned)(millis() - g_los_t0), (unsigned)g_blk_reads);
#elif defined(MESHSYD_HOST)
    if (getenv("MESHSYD_MAP_LOG")) for (int i = MAX_ANON_CONTACTS; i < the_mesh.getTotalContactSlots(); i++) {   // to check it
      ContactInfo c; double x, y;
      if (!the_mesh.getContactByIdx(i, c) || (!c.gps_lat && !c.gps_lon)) continue;
      to_merc(c.gps_lat / 1e6, c.gps_lon / 1e6, x, y); x -= g_los_x; y -= g_los_y;
      double d = hypot(x, y) * 40075017.0 / cosh(M_PI * (1 - 2 * g_los_y));
      if (d < LOS_MAX) fprintf(stderr, "los: %s %.1f km needs %d m\n", c.name, d / 1000, g_los[((int)lround(atan2(y, x) * RAYS / (2 * M_PI)) + RAYS) % RAYS * RINGS + (int)(sqrt(d / LOS_MAX) * RINGS)]);
    }
#endif
  }
  if (done || millis() - drawn > 1500) { render(); drawn = millis(); }
}

static void los_start() {   // on, or our antenna's height changed
  static lv_timer_t* t = nullptr;
  double la, lo, x, y;
  if (!self_pos(la, lo) || !meshsyd_terrain_ready()) return;
  to_merc(la, lo, x, y);
  if (!g_los) g_los = (uint8_t*)big_alloc(RAYS * RINGS);
  if (!g_los) { g_los_on = false; return; }
  if (x != g_los_x || y != g_los_y || g_los_h != HEIGHTS[g_ter_ha]) { g_los_x = x; g_los_y = y; g_los_h = HEIGHTS[g_ter_ha]; g_los_ray = 0; g_los_t0 = millis(); }
  if (!t) t = lv_timer_create(los_step, 5, nullptr);
  if (g_los_ray < RAYS + ROUGH) lv_timer_resume(t); else lv_timer_pause(t);
}

static void los_legend() {
  if (!g_los_on) return;
  lv_obj_t* b = box(g_map_view, 172, 34, C_CARD, 8);
  g_los_box = b;
  lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, DPS(4), -DPS(4));
  pressable(b, C_KEY);
  lv_obj_add_event_cb(b, [](lv_event_t* e) {   // our antenna: 2, 5, 10, 20, 40 m, and around
    static const uint8_t NEXT[] = { 1, 3, 5, 7, 9 };
    int k = 0; while (k < 5 && NEXT[k] <= g_ter_ha) k++;
    g_ter_ha = NEXT[k % 5]; los_start(); render();
  }, LV_EVENT_CLICKED, nullptr);
  char t[64];
  if (g_los_ray < RAYS + ROUGH) snprintf(t, sizeof(t), "From %d m \xC2\xB7 working it out: %d%%", g_los_h, g_los_ray * 100 / (RAYS + ROUGH));
  else snprintf(t, sizeof(t), "Seen from %d m, by antennas at", g_los_h);
  lv_obj_set_pos(label(b, t, &F10, C_TXT2), DPS(8), DPS(3));
  static const int M[] = { 2, 10, 30, 100 };
  for (int i = 0; i < 4; i++) {
    lv_obj_t* c = box(b, 10, 10, 0, 3); lv_obj_set_style_bg_color(c, los_color(M[i]), 0);
    lv_obj_set_pos(c, DPS(8 + i * 40), DPS(20)); lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
    snprintf(t, sizeof(t), i == 3 ? "%d m" : "%d", M[i]);
    lv_obj_set_pos(label(b, t, &F10, C_TXT), DPS(21 + i * 40), DPS(18));
  }
}

static uint8_t g_ter_key[32];
static SydScreen g_ter_back = SydScreen::OfflineMap;

void UITask::openContactPage(const uint8_t* pub) {
  memcpy(_detail_pub, pub, 32);
  _delete_armed = false; _status_pending = false; _ping_result[0] = 0; _ping_tag = 0;
  show(SydScreen::ContactDetail);
}

void UITask::openTerrain(const uint8_t* pub, SydScreen back) {
  double la, lo;
  if (!self_pos(la, lo)) { toast("Your node's position isn't set"); return; }
  if (!meshsyd_terrain_ready()) { toast("No terrain (.msdem) on the SD card"); return; }
  ContactInfo* c = the_mesh.lookupContactByPubKey(pub, 32);
  if (!c) return;
  if (memcmp(g_ter_key, pub, 32)) g_ter_hb = c->type == ADV_TYPE_CHAT ? 1 : 5;   // a person 2 m, a repeater or room 10 m
  memcpy(g_ter_key, pub, 32); g_ter_back = back;
  show(SydScreen::Terrain);
}

void UITask::buildTerrain() {
  lv_obj_t* root = screen_root();
  ContactInfo* c = the_mesh.lookupContactByPubKey(g_ter_key, 32);
  double la, lo;
  if (!c || !self_pos(la, lo) || !meshsyd_terrain_ready() || !canvas()) { show(SydScreen::Settings); return; }
  const double lb = c->gps_lat / 1e6, ob = c->gps_lon / 1e6, RAD = M_PI / 180, R = 6371000;
  double h = pow(sin((lb - la) * RAD / 2), 2) + cos(la * RAD) * cos(lb * RAD) * pow(sin((ob - lo) * RAD / 2), 2);
  const float D = float(2 * R * asin(sqrt(LV_MIN(1.0, h))));
  const float ha = HEIGHTS[g_ter_ha], hb = HEIGHTS[g_ter_hb];
  float freq = _node_prefs->freq; if (freq < 100) freq = 915;

  // ground every ~30 m; per column the highest. Raised by the earth's curve, as radio sees it (4/3 of its radius)
  const int X0 = DPS(34), X1 = g_w - DPS(8), Y0 = DPS(62), Y1 = g_h - DPS(58), W = X1 - X0;
  static float* col_h = nullptr; static int col_n = 0;
  if (col_n < W + 1) { free(col_h); col_h = (float*)big_alloc(sizeof(float) * (W + 1)); col_n = col_h ? W + 1 : 0; }
  if (!col_h) { toast("Not enough memory for the terrain"); show(g_ter_back); return; }
  for (int i = 0; i <= W; i++) col_h[i] = -1e9f;
  const int N = LV_CLAMP(W, (int)(D / 30), 6000);
  float ga = 0, gb = 0, m = 0; bool all = true;
  for (int i = 0; i <= N; i++) {   // (a straight line on the map: metres off the great circle at these distances)
    double t = double(i) / N;
    if (!meshsyd_elevation(la + (lb - la) * t, lo + (ob - lo) * t, m)) { all = false; continue; }
    if (i == 0) ga = m;
    if (i == N) gb = m;
    float d = float(t) * D, bulge = d * (D - d) / (2 * 4.0f / 3 * float(R));
    int x = (int)(t * W + .5); col_h[x] = LV_MAX(col_h[x], m + bulge);
  }
  const float A = ga + ha, B = gb + hb;
  float lo_m = LV_MIN(A, B), hi_m = LV_MAX(A, B), worst = 1e9f, room = 1e9f, worst_d = 0; int worst_x = 0;
  for (int x = 0; x <= W; x++) {
    if (col_h[x] < -1e8f) continue;
    lo_m = LV_MIN(lo_m, col_h[x]); hi_m = LV_MAX(hi_m, col_h[x]);
    float t = float(x) / W, d = t * D, los = A + (B - A) * t, clear = los - col_h[x];
    float f1 = sqrtf(299.792f / freq * d * (D - d) / LV_MAX(D, 1.0f));   // radius of the first Fresnel zone
    if (x < 2 || x > W - 2) continue;   // the ends: the antennas' own ground
    if (clear < worst) { worst = clear; worst_x = x; worst_d = d; }
    room = LV_MIN(room, clear / LV_MAX(f1, .1f));
  }
  float pad = LV_MAX(5.0f, (hi_m - lo_m) * .12f); lo_m -= pad; hi_m += pad;
  auto Y = [&](float v) { return Y1 - (int)((v - lo_m) / (hi_m - lo_m) * (Y1 - Y0)); };

  for (int i = 0; i < g_w * g_h; i++) g_px[i] = lv_color_hex(C_BG);
  const uint32_t verdict = !all ? C_TXT2 : worst < 0 ? C_RED : room < .6f ? C_AMBER : C_GREEN;
  for (int x = 0; x <= W; x++) {
    float t = float(x) / W, d = t * D, los = A + (B - A) * t, f1 = .6f * sqrtf(299.792f / freq * d * (D - d) / LV_MAX(D, 1.0f));
    for (int y = LV_MAX(Y0, Y(los + f1)), e = LV_MIN(Y1, Y(los - f1)); y <= e; y++) g_px[y * g_w + X0 + x] = lv_color_hex(0x16303F);
    if (col_h[x] < -1e8f) continue;
    int top = LV_CLAMP(Y0, Y(col_h[x]), Y1);
    for (int y = top; y <= Y1; y++) {
      bool above = y < Y(los);   // ground over the line: in the way
      g_px[y * g_w + X0 + x] = lv_color_hex(y - top < (int)DPS(2) ? 0x8FA36B : above ? 0x8A3A34 : 0x3E4A34);
    }
  }
  line({ X0, Y(A) }, { X1, Y(B) }, LV_MAX(1, (int)DPS(1)), lv_color_hex(verdict), 0);
  line({ X0, Y(ga) }, { X0, Y(A) }, DPS(2), lv_color_hex(C_ACCENT)); line({ X1, Y(gb) }, { X1, Y(B) }, DPS(2), lv_color_hex(C_AMBER));
  if (all && worst < 0) disc(X0 + worst_x, Y(col_h[worst_x]), DPS(3), lv_color_hex(C_RED));
  lv_obj_t* im = lv_img_create(root);
  lv_img_set_src(im, &g_img); lv_obj_add_flag(im, LV_OBJ_FLAG_IGNORE_LAYOUT); lv_obj_set_pos(im, 0, 0); lv_obj_invalidate(im);

  auto at = [&](lv_obj_t* o, int x, int y) { lv_obj_add_flag(o, LV_OBJ_FLAG_IGNORE_LAYOUT); lv_obj_set_pos(o, x, y); return o; };
  char b[96];
  at(icon_btn(root, I_LEFT, 30, 26, 0, C_TXT, nav_cb, (void*)(intptr_t)g_ter_back), DPS(2), DPS(2));
  snprintf(b, sizeof(b), "Terrain to %s", c->name);
  lv_obj_t* tl = at(label(root, b, &F12B, C_TXT), DPS(34), DPS(7)); one_line(tl); lv_obj_set_width(tl, DPS(SW() - 100));
  if (D < 10000) snprintf(b, sizeof(b), "%.2f km", D / 1000); else snprintf(b, sizeof(b), "%.1f km", D / 1000);
  lv_obj_align(at(label(root, b, &F12B, C_TXT), 0, 0), LV_ALIGN_TOP_RIGHT, -DPS(8), DPS(7));
  if (!all) snprintf(b, sizeof(b), "Part of the way isn't in the terrain files");
  else if (worst < 0) snprintf(b, sizeof(b), "Blocked: %.0f m too high, %.1f km from you", LV_MAX(1.0f, -worst), worst_d / 1000);
  else if (room < .6f) snprintf(b, sizeof(b), "Tight: %.0f m above the ground %.1f km from you", worst, worst_d / 1000);
  else snprintf(b, sizeof(b), "Clear line (trees, buildings not counted)");
  lv_obj_t* vl = at(label(root, b, &F12, verdict), DPS(10), DPS(34)); one_line(vl); lv_obj_set_width(vl, DPS(SW() - 20));
  snprintf(b, sizeof(b), "%.0f m", hi_m); at(label(root, b, &F10, C_TXT3), DPS(2), Y0 - DPS(4));
  snprintf(b, sizeof(b), "%.0f m", lo_m); at(label(root, b, &F10, C_TXT3), DPS(2), Y1 - DPS(10));

  // antenna heights
  lv_obj_t* bar = at(row(root, 34, 4), 0, 0); lv_obj_align(bar, LV_ALIGN_BOTTOM_LEFT, 0, -DPS(4));
  lv_obj_set_style_pad_hor(bar, DPS(6), 0);
  lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  for (int k = 0; k < 2; k++) {
    lv_obj_t* g = box(bar, (SW() - 20) / 2, 34, C_CARD, 8);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(g, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    auto step = [](lv_event_t* e) {
      int v = (int)(intptr_t)lv_event_get_user_data(e), &i = v & 1 ? g_ter_hb : g_ter_ha;
      i = LV_CLAMP(0, i + (v & 2 ? 1 : -1), (int)sizeof(HEIGHTS) - 1);
      g_ui->show(SydScreen::Terrain);
    };
    lv_obj_t* mi = icon_btn(g, "", 34, 34, 0, C_TXT, step, (void*)(intptr_t)k);
    lv_obj_center(label(mi, "\xE2\x88\x92", &F16B, C_TXT));
    snprintf(b, sizeof(b), k ? "Theirs %d m" : "You %d m", HEIGHTS[k ? g_ter_hb : g_ter_ha]);
    label(g, b, &F12, k ? C_AMBER_TXT : C_ACCENT);
    icon_btn(g, I_PLUS, 34, 34, 0, C_TXT, step, (void*)(intptr_t)(k | 2));
  }
  lv_obj_align(at(label(root, "Antennas above the ground  \xC2\xB7  \xC2\xA9 Mapterhorn", &F10, C_TXT3), 0, 0), LV_ALIGN_BOTTOM_LEFT, DPS(10), -DPS(41));
}
#endif
