// MeshSyd desktop: the touch view (ui/touch/, unchanged) in an SDL2 window, driving a real
// MeshCore companion node over USB serial.
//
//   meshsyd-desktop <serial-port | host:port> [--scale N] [--size WxH] [--density D] [--headless] [--script "cmd; cmd; ..."]
//   handheld build (MESHSYD_HANDHELD, host/rg35xx): no arguments = the node on USB; script: pad up|down|left|right|a|b|select|l1|r1
//   script commands: wait <ms> · tap <x> <y> · hold <x> <y> [ms] · rclick <x> <y> · textsize <i> · size <W>x<H> (headless) · drag <x1> <y1> <x2> <y2> · key space|h · shot <file.bmp> · quit
//   (coordinates in panel pixels, 240x320; used for screenshots and UI smoke tests)
//   mouse = touch · Space = BOOT click (screen off/on) · H = BOOT hold (Home) · Esc = back (closes a dialog) · close = quit
#include "MqttFeed.h"
#include <SDL.h>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <SPIFFS.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sstream>
#include <string>
#include <vector>
#include "Client.h"
#include "TcpSocket.h"
#ifdef MESHSYD_HANDHELD
#include "UsbCdcPort.h"
#include <limits.h>
#endif
#include "UITask.h"
#ifndef __ANDROID__
#include "icon_bmp.h"
#endif
#include <lvgl.h>
#include "target.h"

using namespace meshsyd;

// The concrete transport (serial or TCP) is chosen at runtime; the client talks to this forwarder.
struct ForwardTransport : Transport {
  Transport* t = nullptr;
  bool write(const uint8_t* d, size_t n) override { return t && t->write(d, n); }
  int read(uint8_t* b, size_t cap, int ms) override { return t ? t->read(b, cap, ms) : -1; }
  bool setDtr(bool on) override { return t && t->setDtr(on); }
  bool mayBeConsole() override { return t && t->mayBeConsole(); }
};
static ForwardTransport g_port;

#ifdef __EMSCRIPTEN__
// ---- web build: the node link lives in JavaScript (host/web/meshsyd.js: Web Serial or Web Bluetooth). It
// speaks the serial framing ('<' len16 payload out, '>' len16 payload in), like Android's BleLink. ----
#include <emscripten.h>
EM_JS(int, web_link_write, (const uint8_t* d, int n), { return Module.meshsydLinkWrite(HEAPU8.slice(d, d + n)) ? 1 : 0; });
EM_JS(void, web_status, (int code, const char* msg), { Module.meshsydStatus(code, UTF8ToString(msg)); });
EM_ASYNC_JS(void, web_mount_storage, (), { await Module.meshsydMount(); });
EM_JS(int, web_coarse_pointer, (), { return matchMedia('(pointer: coarse)').matches ? 1 : 0; });
EM_JS(int, web_view_w, (), { return window.innerWidth; });
EM_JS(int, web_view_h, (), { return window.innerHeight; });
EM_JS(int, web_pixel_ratio100, (), { return Math.round((window.devicePixelRatio || 1) * 100); });
struct WebLink : Transport {
  std::vector<uint8_t> in;
  bool closed = false;
  bool write(const uint8_t* d, size_t n) override { return !closed && web_link_write(d, int(n)) != 0; }
  int read(uint8_t* b, size_t cap, int ms) override {
    uint32_t until = SDL_GetTicks() + uint32_t(ms > 0 ? ms : 0);
    while (in.empty() && !closed && ms > 0 && int32_t(SDL_GetTicks() - until) < 0) emscripten_sleep(4);   // yield to the browser
    if (in.empty()) return closed ? -1 : 0;
    size_t n = std::min(cap, in.size());
    memcpy(b, in.data(), n);
    in.erase(in.begin(), in.begin() + long(n));
    return int(n);
  }
};
static WebLink g_web;
static int g_web_choice = 0;   // set by the page: 1 = a link is open, 2 = open the last node offline
extern "C" {
EMSCRIPTEN_KEEPALIVE void meshsyd_web_rx(const uint8_t* d, int n) {
  if (n < 0) { g_web.closed = true; return; }
  g_web.in.insert(g_web.in.end(), d, d + n);
}
EMSCRIPTEN_KEEPALIVE void meshsyd_web_choose(int c) { g_web.closed = false; g_web.in.clear(); g_web_choice = c; }
}
#endif
static Client g_client(g_port);
MyMesh the_mesh(g_client);
HostDisplay display;
static NodePrefs g_prefs;
static MultiSerialInterface g_iface;
static UITask ui_task(&board);

// ---- panel: LVGL flushes swapped RGB565 into this frame buffer; SDL shows it scaled ----
// The panel follows the window: (window size / g_scale) logical pixels, so the UI relayouts on resize and
// rotation (UITask::resize). Starts at the CYD's 240x320; --size WxH picks another (headless screenshots).
static int W = 240, H = 320;
static std::vector<uint16_t> g_fb(W * H);
static SDL_Texture* g_tex = nullptr;
// Density: the UI draws at the screen's real resolution with sizes and fonts scaled by D = 1..3
// (ui/fonts/hd/meshsyd_density.cpp). total = output pixels per CYD pixel (window --scale x HiDPI factor,
// or the tablet/phone rule on Android), times Settings > Text size; D takes as much of it as fonts exist
// for, the panel is scaled by the rest (g_k). Whole totals keep k whole (crisp); others round D up and
// shrink rather than blow up (e.g. Fire HD 8: total 2 -> D 2, k 1; 130%: 2.6 -> D 3, k 0.87; 60%: 1.2 -> D 2, k 0.6).
void meshsyd_set_density(int d);
static int g_density = 0;   // --density D for headless runs; 0 = from the window
static float g_k = 1;       // output pixels per panel pixel
static float g_total = 1;   // at 100%
static int g_text_size = 5; // the index applied (SydPrefs::text_size; 5 = 100%)
static float g_zoom_cap = 9;   // the screen's short side stays at least 240 CYD pixels (the layouts' minimum)
static float textZoom() {
  static const int PCT[] = MESHSYD_TEXT_SIZES;
  return std::max(0.5f, std::min(g_zoom_cap, PCT[g_text_size % MESHSYD_TEXT_SIZE_N] / 100.0f));
}
static void capZoom(int ow, int oh, float total) { g_zoom_cap = std::max(1.0f, float(std::min(ow, oh)) / (240.0f * total)); }
static void pickDensity(float total) {
  g_total = total < 1 ? 1 : total;
  float t = g_total * textZoom();
  int it = int(std::lround(t)), d;
  if (std::fabs(t - it) < 0.01f && it >= 1)   // whole: as before (3 -> D 3; 4 -> D 2 k 2; 6 -> D 3 k 2)
    d = it <= 3 ? it : it % 3 == 0 ? 3 : it % 2 == 0 ? 2 : 3;
  else
    d = std::min(3, std::max(1, int(std::ceil(t - 0.1f))));   // bigger fonts shrunk: sharper than smaller ones enlarged
  g_density = d;
  g_k = t / float(d);
}
static bool g_fb_dirty = true;
static int g_scale = 2;
static bool g_mouse_down = false;
static bool g_press_seen = false;   // a press LVGL hasn't read yet (down+up within one event batch)
static int g_mx = 0, g_my = 0;

void HostGfx::pushImage(int32_t x, int32_t y, int32_t w, int32_t h, const lgfx::swap565_t* px) {
  for (int32_t r = 0; r < h; r++) {
    if (y + r < 0 || y + r >= H) continue;
    for (int32_t c = 0; c < w; c++) {
      if (x + c < 0 || x + c >= W) continue;
      uint16_t v = px[r * w + c].raw;
      g_fb[(y + r) * W + (x + c)] = uint16_t((v >> 8) | (v << 8));   // LV_COLOR_16_SWAP → native RGB565
    }
  }
  g_fb_dirty = true;
}

uint8_t HostGfx::getTouch(uint16_t* x, uint16_t* y) {
  // a quick tap (adb input, a light finger) can go down and up between two reads: report it once anyway
  bool pressed = g_mouse_down || g_press_seen;
  g_press_seen = false;
  if (!pressed) return 0;
  *x = uint16_t(g_mx); *y = uint16_t(g_my);
  return 1;
}

// ---- presentation: fit the panel into the window at any (non-integer) scale, "sharp bilinear":
// nearest-neighbour up to the next whole multiple into a render target, then a smooth downscale to the
// exact fit. Crisp edges without uneven pixel sizes. Also maps window coordinates back to the panel.
static SDL_Rect g_dst{ 0, 0, W, H };    // panel area in renderer output pixels
static float g_px_per_pt = 1;           // output pixels per window point (HiDPI)
static SDL_Texture* g_big = nullptr;
static int g_big_k = 0;

static void setPanelSize(int w, int h) {
  if (w < 160) w = 160;
  if (h < 160) h = 160;
  if (w > MESHSYD_MAX_W) w = MESHSYD_MAX_W;
  if (w == W && h == H) return;
  W = w; H = h;
  g_fb.assign(size_t(W) * H, 0);
  g_fb_dirty = true;
}

// Android: output pixels at the bottom covered by the system keyboard while it's up. The fullscreen
// window doesn't shrink for it, so the panel does (like a rotation: the screen relayouts above it).
static int g_ime_inset = 0;
#ifdef __ANDROID__
int meshsyd_ime_inset();   // android_glue.cpp, from the activity's visible frame
#endif

#ifdef __EMSCRIPTEN__
static float g_web_css = 2;   // CSS pixels per CYD pixel (chosen at start, see run())
#endif

static SDL_Renderer* g_ren = nullptr;   // nullptr: headless
#ifdef MESHSYD_HANDHELD
static SDL_Window* g_hh_win = nullptr;     // made for the wait screen, kept for the UI
static SDL_Renderer* g_hh_ren = nullptr;
#endif
// The framebuffer to the window.
static void present() {
  SDL_Renderer* ren = g_ren;
  if (!ren) return;
  SDL_UpdateTexture(g_tex, nullptr, g_fb.data(), W * 2);
  uint8_t b = display.gfx()->brightness;
  uint8_t m = b == 0 ? 0 : uint8_t(96 + (159 * b) / 255);   // dim like a backlight; 0 = dark
  SDL_SetTextureColorMod(g_tex, m, m, m);
  SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
  if (g_big && g_big_k > 1) {
    SDL_SetRenderTarget(ren, g_big);
    SDL_RenderCopy(ren, g_tex, nullptr, nullptr);   // nearest, whole multiple
    SDL_SetRenderTarget(ren, nullptr);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, g_big, nullptr, &g_dst);  // smooth, exact fit
  } else {
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, g_tex, nullptr, &g_dst);
  }
  SDL_RenderPresent(ren);
}
// UITask::busy(): draw and show the screen now, before something that blocks the loop
void meshsyd_present_now() { lv_refr_now(nullptr); present(); }

static void layoutPanel(SDL_Window* win, SDL_Renderer* ren) {
  int ow, oh, ww, wh;
  SDL_GetRendererOutputSize(ren, &ow, &oh);
  if (g_ime_inset > 0 && g_ime_inset < oh * 3 / 4) oh -= g_ime_inset;   // keep at least a quarter
  SDL_GetWindowSize(win, &ww, &wh);
  g_px_per_pt = ww > 0 ? float(ow) / float(ww) : 1.0f;
#ifdef __EMSCRIPTEN__
  // the page can move to a screen with another pixel ratio (or zoom): the fonts stay, the upscale follows
  if (g_density > 0) g_k = std::max(0.5f, g_web_css * g_px_per_pt * textZoom() / float(g_density));
#endif
  int pw = W, ph = H;
  setPanelSize(int(ow / g_k), int(oh / g_k));
  if (W != pw || H != ph || !g_tex) {
    if (g_tex) SDL_DestroyTexture(g_tex);
    g_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, W, H);
    SDL_SetTextureScaleMode(g_tex, SDL_ScaleModeNearest);
    g_big_k = 0;   // re-create the upscale target below
  }
  float sc = std::min(float(ow) / W, float(oh) / H);
  g_dst.w = int(W * sc); g_dst.h = int(H * sc);
  g_dst.x = (ow - g_dst.w) / 2; g_dst.y = (oh - g_dst.h) / 2;
  int k = int(std::ceil(sc - 0.001f));
  if (k < 1) k = 1;
  if (k != g_big_k) {
    if (g_big) SDL_DestroyTexture(g_big);
    g_big = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_TARGET, W * k, H * k);
    if (g_big) SDL_SetTextureScaleMode(g_big, SDL_ScaleModeLinear);
    g_big_k = k;
  }
}

static void windowToPanel(int x, int y) {
  float px = x * g_px_per_pt, py = y * g_px_per_pt;
  int lx = g_dst.w > 0 ? int((px - g_dst.x) * W / g_dst.w) : 0;
  int ly = g_dst.h > 0 ? int((py - g_dst.y) * H / g_dst.h) : 0;
  g_mx = lx < 0 ? 0 : lx >= W ? W - 1 : lx;
  g_my = ly < 0 ? 0 : ly >= H ? H - 1 : ly;
}

#ifdef __EMSCRIPTEN__
static SDL_Window* g_win = nullptr;
extern "C" EMSCRIPTEN_KEEPALIVE void meshsyd_web_debug() {   // from the console: Module._meshsyd_web_debug()
  int ww = 0, wh = 0, ow = 0, oh = 0;
  if (g_win) SDL_GetWindowSize(g_win, &ww, &wh);
  if (g_ren) SDL_GetRendererOutputSize(g_ren, &ow, &oh);
  fprintf(stderr, "web: window %dx%d output %dx%d panel %dx%d k %.2f density %d dst %d,%d %dx%d px/pt %.2f mouse %d,%d down %d\n",
          ww, wh, ow, oh, W, H, g_k, g_density, g_dst.x, g_dst.y, g_dst.w, g_dst.h, g_px_per_pt, g_mx, g_my, g_mouse_down);
}
#endif

// Mouse wheel / trackpad: scroll the scrollable object under the pointer (popups on the top layer first).
// SDL's value already follows the system's direction setting (natural scrolling): positive = towards the
// start, which is lv_obj_scroll_by's positive direction. Units: the browser sends 100 CSS px per step
// (SDL's emscripten port), macOS line-sized steps.
static float g_wheel_rest = 0;   // sub-pixel remainder, so slow trackpad scrolls still move
static void wheelScroll(float steps) {
#ifdef __EMSCRIPTEN__
  const float pts_per_step = 100;
#else
  const float pts_per_step = 16;
#endif
  float px = steps * pts_per_step * g_px_per_pt / g_k + g_wheel_rest;
  int dy = int(px);
  g_wheel_rest = px - float(dy);
  if (dy == 0) return;
  lv_point_t pt{ lv_coord_t(g_mx), lv_coord_t(g_my) };
  lv_obj_t* o = lv_indev_search_obj(lv_layer_top(), &pt);
  if (!o) o = lv_indev_search_obj(lv_scr_act(), &pt);
  for (; o; o = lv_obj_get_parent(o)) {
    if (!lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE)) continue;
    if (dy > 0 ? lv_obj_get_scroll_top(o) > 0 : lv_obj_get_scroll_bottom(o) > 0) {
      lv_obj_scroll_by(o, 0, dy, LV_ANIM_OFF);
      g_fb_dirty = true;
      return;
    }
  }
  g_wheel_rest = 0;   // nothing to scroll here
}

// Right click (mouse, trackpad two-finger click) = the hold action, like a long press on a touch screen: message,
// chat and advert menus. The topmost object under the pointer, or the nearest parent, with an LV_EVENT_LONG_PRESSED
// handler gets the event; elsewhere nothing happens. LVGL 8.3 keeps the handler list private (lv_event.c):
// its record layout is mirrored here to look for one.
struct LvEventDsc { lv_event_cb_t cb; void* user_data; lv_event_code_t filter : 8; };
static bool handlesLongPress(lv_obj_t* o) {
  if (!o->spec_attr) return false;
  const LvEventDsc* d = (const LvEventDsc*)o->spec_attr->event_dsc;
  for (int i = 0; i < o->spec_attr->event_dsc_cnt; i++) if (d[i].filter == LV_EVENT_LONG_PRESSED) return true;
  return false;
}
static void contextClick() {
  lv_point_t pt{ lv_coord_t(g_mx), lv_coord_t(g_my) };
  lv_obj_t* o = lv_indev_search_obj(lv_layer_top(), &pt);   // a modal: its own objects only
  if (!o) o = lv_indev_search_obj(lv_scr_act(), &pt);
  for (; o; o = lv_obj_get_parent(o))
    if (handlesLongPress(o)) { lv_event_send(o, LV_EVENT_LONG_PRESSED, nullptr); g_fb_dirty = true; return; }
}

#ifdef MESHSYD_HANDHELD
#include "Handheld.inc"
static meshsyd::UsbCdcPort g_usb;
#endif

static bool saveShot(const char* path) {
  SDL_Surface* src = SDL_CreateRGBSurfaceWithFormatFrom(g_fb.data(), W, H, 16, W * 2, SDL_PIXELFORMAT_RGB565);
  if (!src) return false;
  SDL_Surface* rgb = SDL_ConvertSurfaceFormat(src, SDL_PIXELFORMAT_RGB24, 0);
  bool ok = rgb && SDL_SaveBMP(rgb, path) == 0;
  if (rgb) SDL_FreeSurface(rgb);
  SDL_FreeSurface(src);
  fprintf(stderr, ok ? "MeshSyd: saved %s\n" : "MeshSyd: could not save %s\n", path);
  return ok;
}

// Scripted input: one step at a time, each may hold the "finger" for a while.
struct Script {
  std::vector<std::vector<std::string>> steps;
  size_t pos = 0;
  uint32_t resume_at = 0;
  int phase = 0;
  explicit Script(const std::string& src) {
    std::stringstream ss(src);
    std::string part;
    while (std::getline(ss, part, ';')) {
      std::stringstream ws(part); std::vector<std::string> w; std::string t;
      while (ws >> t) w.push_back(t);
      if (!w.empty()) steps.push_back(w);
    }
  }
  // returns false when the script says quit
  bool tick(uint32_t now) {
    if (pos >= steps.size() || now < resume_at) return true;
    auto& w = steps[pos];
    auto num = [&](size_t i) { return i < w.size() ? atoi(w[i].c_str()) : 0; };
    const std::string& c = w[0];
    if (c == "quit") return false;
    if (c == "wait") { resume_at = now + uint32_t(num(1)); pos++; return true; }
    if (c == "shot") { if (w.size() > 1) saveShot(w[1].c_str()); pos++; return true; }
    if (c == "key") { user_btn.pending = w.size() > 1 && w[1] == "h" ? BUTTON_EVENT_LONG_PRESS : BUTTON_EVENT_CLICK; pos++; resume_at = now + 100; return true; }
    if (c == "type") {  // device keyboard text: type hello world
      std::string t;
      for (size_t i = 1; i < w.size(); i++) t += (i > 1 ? " " : "") + w[i];
      ui_task.textInput(t.c_str()); pos++; resume_at = now + 100; return true;
    }
    if (c == "tkey") {  // device keyboard editing key: tkey bksp|del|left|right|home|end|enter
      static const char* names[] = { "", "bksp", "enter", "left", "right", "del", "home", "end" };
      for (int k = 1; k < 8; k++) if (w.size() > 1 && w[1] == names[k]) ui_task.textKey(k);
      pos++; resume_at = now + 100; return true;
    }
    if (c == "link" && w.size() > 1) { ui_task.openLink(w[1].c_str()); pos++; resume_at = now + 200; return true; }
    if (c == "pastecontact" && w.size() > 1) { ui_task.addContactFromText(w[1].c_str()); pos++; resume_at = now + 200; return true; }
    if (c == "hwkb") { ui_task.setHardwareKeyboard(num(1) != 0); pos++; resume_at = now + 100; return true; }
    if (c == "textsize") { ui_task.prefs().text_size = uint8_t(num(1)); pos++; resume_at = now + 400; return true; }   // index, as Settings
#ifdef MESHSYD_HANDHELD
    if (c == "pad" && w.size() > 1) {   // handheld buttons: pad up|down|left|right|a|b|select|l1|r1 [hold ms]
      static const char* names[] = { "", "up", "down", "left", "right", "a", "b", "select", "l1", "r1" };
      int b = 0; for (int k = 1; k < 10; k++) if (w[1] == names[k]) b = k;
      if (phase == 0) { hh::button(b, true); phase = 1; resume_at = now + uint32_t(w.size() > 2 ? num(2) : b == hh::B_A ? 120 : 30); }
      else { hh::button(b, false); phase = 0; pos++; resume_at = now + 300; }
      return true;
    }
#endif
    if (c == "rclick") { g_mx = num(1); g_my = num(2); contextClick(); pos++; resume_at = now + 300; return true; }   // right click
    if (c == "tap") {   // press for 80 ms, release, settle 300 ms
      if (phase == 0) { g_mx = num(1); g_my = num(2); g_mouse_down = true; phase = 1; resume_at = now + 80; }
      else { g_mouse_down = false; phase = 0; pos++; resume_at = now + 300; }
      return true;
    }
    if (c == "size") {  // headless only: new screen size mid-run, like a rotation: size 320x240
      int nw = 0, nh = 0;
      if (w.size() > 1 && sscanf(w[1].c_str(), "%dx%d", &nw, &nh) == 2) { setPanelSize(nw, nh); ui_task.resize(W, H); }
      pos++; resume_at = now + 300; return true;
    }
    if (c == "hold") {  // press for <ms> (default 800: an LVGL long press), release, settle 300 ms
      if (phase == 0) { g_mx = num(1); g_my = num(2); g_mouse_down = true; phase = 1; resume_at = now + uint32_t(w.size() > 3 ? num(3) : 800); }
      else { g_mouse_down = false; phase = 0; pos++; resume_at = now + 300; }
      return true;
    }
    if (c == "drag") {  // 10 steps over ~200 ms
      int x1 = num(1), y1 = num(2), x2 = num(3), y2 = num(4);
      if (phase <= 10) { g_mx = x1 + (x2 - x1) * phase / 10; g_my = y1 + (y2 - y1) * phase / 10; g_mouse_down = true; phase++; resume_at = now + 20; }
      else { g_mouse_down = false; phase = 0; pos++; resume_at = now + 400; }
      return true;
    }
    fprintf(stderr, "MeshSyd: unknown script command '%s'\n", c.c_str());
    pos++;
    return true;
  }
};

#ifdef __EMSCRIPTEN__
static const char* kAppName = "meshsyd-web";
#endif
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
// desktop: no picture picker or camera yet (pictures still show if the file is there)
bool meshsyd_can_pick_picture() { return false; }
void meshsyd_pick_picture(const uint8_t*) {}
bool meshsyd_can_scan_qr() { return false; }
void meshsyd_scan_qr() {}
#endif
#ifdef __EMSCRIPTEN__
// The browser's file chooser (web/meshsyd.js): the page crops, scales and writes the picture, then calls
// meshsyd_pictures_changed (exported). Right after the tap, so the browser lets it open the chooser.
EM_JS(void, web_pick_picture, (const char* path), { Module.meshsydPickPicture(UTF8ToString(path)); });
bool meshsyd_can_pick_picture() { return true; }
void meshsyd_pick_picture(const uint8_t* key4) { web_pick_picture(meshsyd_picture_path(key4).c_str()); }
bool meshsyd_can_scan_qr() { return false; }
void meshsyd_scan_qr() {}
extern "C" EMSCRIPTEN_KEEPALIVE void meshsyd_web_pictures_changed() { meshsyd_pictures_changed(); }
#endif
#ifndef __ANDROID__
void meshsyd_notify(const char*, const char*) {}   // desktop: no system notifications (yet)
static void meshsyd_keep_awake(bool) {}            // desktop: the computer's own power settings
bool meshsyd_can_open_map() { return true; }
void meshsyd_open_map(const char* maps, const char*) {   // desktop / browser: one map, in the system browser
  // "first\nname\turl\n...": the first map, or the one given (a contact's position: one that can center on it)
  std::string m(maps ? maps : "");
  int first = atoi(m.c_str());
  size_t p = m.find('\n');
  for (int i = 0; p != std::string::npos; i++) {
    size_t e = m.find('\n', p + 1), t = m.find('\t', p + 1);
    if (t == std::string::npos || (e != std::string::npos && t > e)) break;
    if (i == (first < 0 ? 0 : first)) { SDL_OpenURL(m.substr(t + 1, e - t - 1).c_str()); return; }
    p = e;
  }
}
#else
void meshsyd_keep_awake(bool on);                  // android_glue.cpp: CPU + Wi-Fi locks
void meshsyd_ime_kind(int kind);                   // android_glue.cpp: the keyboard's input type
void meshsyd_ime_text(const char* before);         // android_glue.cpp: the field's text before the cursor
#endif
#ifdef __ANDROID__
// android/app/src/main/cpp/android_glue.cpp
meshsyd::Transport* androidLinkTransport(std::string* err, std::string* label, std::string* offline_id);
void androidSetup();
void androidConnectFailed(const std::string& why);
void androidConnected(const std::string& node_name, const std::string& id, bool offline);
void androidRestart(const std::string& why);
bool androidTakeLink(std::string* url);   // a meshcore:// link the activity was opened with
// Back to the connection screen: the activity restarts the process (LVGL/UI are singletons), so this
// thread just waits to be killed.
[[noreturn]] static void restartToConnect(const std::string& why) {
  fprintf(stderr, "MeshSyd: back to the connection screen%s%s\n", why.empty() ? "" : ": ", why.c_str());
  the_mesh.saveState();   // the node snapshot for offline browsing, with the last changes
  meshsyd::MqttFeed::get().shutdown();   // observer: "offline" before the process goes
  fflush(stderr);
  androidRestart(why);
  for (;;) SDL_Delay(1000);
}
static const char* kAppName = "meshsyd-android";
#elif !defined(__EMSCRIPTEN__)
static const char* kAppName = "meshsyd-desktop";
#endif

static int fail(const std::string& msg) {
  fprintf(stderr, "MeshSyd: %s\n", msg.c_str());
#ifdef __ANDROID__
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MeshSyd", msg.c_str(), nullptr);
  fflush(stderr);
  _exit(1);   // fresh process next time (LVGL/UI are singletons); no static destructors while the USB/log threads run
#endif
#ifdef __EMSCRIPTEN__
  web_status(3, msg.c_str());   // the page offers Reload (LVGL/UI are singletons)
#endif
  return 1;
}

static int run(int argc, char** argv);

// Text input follows the UI: on while a text field is open (Android: and typing goes through the
// device keyboard, since starting it shows the IME). Tapping the field re-shows a dismissed IME.
// Settings > Text size changed (or the saved one, read by UITask::begin after the window was sized):
// new fonts and panel size, then the screen is rebuilt at them.
static void syncTextSize(SDL_Window* win, SDL_Renderer* ren) {
  int ts = ui_task.prefs().text_size % MESHSYD_TEXT_SIZE_N;
  if (ts == g_text_size) return;
  g_text_size = ts;
  if (!win) {   // headless: --size is the screen in output pixels, --density its total at 100%
    static int ow = W, oh = H, d0 = std::max(1, g_density);
    capZoom(ow, oh, float(d0));
    pickDensity(float(d0));
    meshsyd_set_density(g_density);
    setPanelSize(int(ow / g_k), int(oh / g_k));
    ui_task.resize(W, H, true);
    return;
  }
  int ow = 0, oh = 0;
  SDL_GetRendererOutputSize(ren, &ow, &oh);
#ifdef __EMSCRIPTEN__
  capZoom(ow, oh, g_web_css * g_px_per_pt);
  pickDensity(g_web_css * g_px_per_pt);
#else
  capZoom(ow, oh, g_total);
  pickDensity(g_total);
#endif
  meshsyd_set_density(g_density);
  layoutPanel(win, ren);
  ui_task.resize(W, H, true);
  g_fb_dirty = true;
}

#ifdef __ANDROID__
// The system keyboard edits a copy of its own of the text before the cursor (MeshSydEdit) and deletes no more than it
// has there. This is what that copy holds; when the field differs (a quick reply, a tap that moved the cursor, paste,
// Enter), syncTextInput() gives the keyboard the field's text again.
static std::string g_ime_before;
static std::string textBefore() { char b[1024]; ui_task.textInputBefore(b, sizeof(b)); return b; }
#endif
// An edit the system keyboard made: its copy has it already
template <class F> static void imeEdit(F edit) {
#ifdef __ANDROID__
  bool same = textBefore() == g_ime_before;
  edit();
  if (same) g_ime_before = textBefore();
#else
  edit();
#endif
}

static void syncTextInput(SDL_Window* win, SDL_Renderer* ren) {
  if (!win) return;   // headless
  static bool on = false;
  bool want = ui_task.textInputActive();
#ifdef __ANDROID__
  want = want && ui_task.deviceKeyboard();
#endif
  bool again = ui_task.takeKeyboardRequest();
#ifdef __ANDROID__
  static int kind = -1;   // message (sentence capitals) or another field (none): before the keyboard shows
  if (want && ui_task.textInputKind() != kind) { kind = ui_task.textInputKind(); meshsyd_ime_kind(kind); }
  // A field opened with text in it (editing a name...): the keyboard must see that text, or it has nothing to
  // delete and backspace does nothing (Fire keyboard). SDL's hidden field starts empty; this fills it.
  static const void* field = nullptr;
  if (want && (ui_task.textInputField() != field || textBefore() != g_ime_before)) {
    field = ui_task.textInputField();
    g_ime_before = textBefore();
    meshsyd_ime_text(g_ime_before.c_str());
  } else if (!want) field = nullptr;
#endif
  if (want != on) { on = want; if (on) SDL_StartTextInput(); else SDL_StopTextInput(); }
  else if (on && again) SDL_StartTextInput();
#ifdef __ANDROID__
  int ins = on ? meshsyd_ime_inset() : 0;
  if (ins != g_ime_inset) { g_ime_inset = ins; layoutPanel(win, ren); ui_task.resize(W, H); g_fb_dirty = true; }
#else
  (void)ren;
#endif
}

int main(int argc, char** argv) {
#ifdef __ANDROID__
  androidSetup();
  int rc = run(argc, argv);
  fflush(stderr);
  _exit(rc);
#else
  return run(argc, argv);
#endif
}

static int run(int argc, char** argv) {
#ifdef MESHSYD_HANDHELD
  static char usb_arg[] = "usb";
  static char* usb_argv[] = { argv[0], usb_arg, nullptr };
  if (argc < 2) { argc = 2; argv = usb_argv; }   // muOS starts it with no arguments: the node on USB
#endif
  if (argc < 2) { fprintf(stderr, "usage: %s <serial-port | host:port> [--scale N] [--size WxH] [--density D] [--headless] [--script \"...\"]\n", argv[0]); return 2; }
  bool headless = false;
  std::string script_src;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--scale") && i + 1 < argc) { g_scale = atoi(argv[++i]); if (g_scale < 1) g_scale = 2; }
    else if (!strcmp(argv[i], "--headless")) headless = true;
    else if (!strcmp(argv[i], "--density") && i + 1 < argc) g_density = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--size") && i + 1 < argc) { int w = 0, h = 0; if (sscanf(argv[++i], "%dx%d", &w, &h) == 2) setPanelSize(w, h); }
    else if (!strcmp(argv[i], "--script") && i + 1 < argc) script_src = argv[++i];
  }
  Script script(script_src);

  std::string err;
  std::string label = argv[1];
  // saved state (history, MeshSyd prefs, node snapshot) per node: <base>/<first 4 bytes of its public key>
#ifdef __EMSCRIPTEN__
  setenv("MESHSYD_HOME", "/meshsyd", 0);   // IndexedDB-backed (host/web/meshsyd.js)
  web_mount_storage();
#endif
  static std::string base = getenv("MESHSYD_HOME") ? getenv("MESHSYD_HOME") : std::string(getenv("HOME") ? getenv("HOME") : ".") + "/.meshsyd";
  std::string offline_id;   // offline: browse a node's saved data, no link ("offline" = the last node)
  if (!strncmp(argv[1], "offline", 7) && (argv[1][7] == 0 || argv[1][7] == ':')) {
    offline_id = argv[1][7] ? argv[1] + 8 : "";
    if (offline_id.empty()) { FILE* f = fopen((base + "/last").c_str(), "r"); char b[16] = ""; if (f) { if (!fgets(b, sizeof(b), f)) b[0] = 0; fclose(f); } offline_id = std::string(b).substr(0, 8); }
    if (offline_id.empty()) return fail("offline: no node has been connected yet");
  }
#ifdef __ANDROID__
  else if (!strcmp(argv[1], "link")) {   // MeshSydActivity's connection screen: USB, Bluetooth, TCP, or offline
    for (;;) {   // until a node answers; a failed attempt goes back to the screen with the reason
      g_port.t = androidLinkTransport(&err, &label, &offline_id);
      if (!offline_id.empty()) {   // "Open offline" on a Recent node
        if (the_mesh.startOffline(base + "/" + offline_id, &g_prefs, &err)) break;
        offline_id.clear(); androidConnectFailed(err); continue;
      }
      if (!g_port.t && err.empty()) { fflush(stderr); _exit(0); }   // the user quit
      if (!g_port.t) { androidConnectFailed(err); continue; }
      fprintf(stderr, "MeshSyd: connecting to %s ...\n", label.c_str());
      if (the_mesh.start(kAppName, &g_prefs, &err)) break;
      androidConnectFailed(err);   // the screen names the target itself
    }
  }
#endif
#ifdef __EMSCRIPTEN__
  else if (!strcmp(argv[1], "web")) {   // the page's connect buttons: USB (Web Serial), Bluetooth, or offline
    for (;;) {
      web_status(0, "");   // show the connect screen
      g_web_choice = 0;
      while (!g_web_choice) emscripten_sleep(50);
      if (g_web_choice == 2) {   // the last node, read-only
        FILE* f = fopen((base + "/last").c_str(), "r"); char b[16] = ""; if (f) { if (!fgets(b, sizeof(b), f)) b[0] = 0; fclose(f); }
        offline_id = std::string(b).substr(0, 8);
        if (!offline_id.empty() && the_mesh.startOffline(base + "/" + offline_id, &g_prefs, &err)) break;
        offline_id.clear(); web_status(2, err.empty() ? "No saved node yet." : err.c_str()); continue;
      }
      g_port.t = &g_web;
      web_status(1, "Connecting to the node\xE2\x80\xA6");
      if (the_mesh.start(kAppName, &g_prefs, &err)) break;
      web_status(2, err.c_str());   // back to the connect screen with the reason (the page closes the link)
      g_port.t = nullptr;
    }
  }
#endif
#ifdef MESHSYD_HANDHELD
  else if (!strcmp(argv[1], "usb")) {   // the handheld's USB-C OTG port, userspace CDC-ACM; a wait screen until a node answers
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK) != 0) return fail(std::string("SDL: ") + SDL_GetError());
    SDL_ShowCursor(SDL_DISABLE);
#ifdef __linux__
    g_hh_win = SDL_CreateWindow("MeshSyd", 0, 0, 640, 480, SDL_WINDOW_FULLSCREEN);
#else
    g_hh_win = SDL_CreateWindow("MeshSyd", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 480, 0);
#endif
    if (!g_hh_win) return fail(std::string("SDL window: ") + SDL_GetError());
    g_hh_ren = SDL_CreateRenderer(g_hh_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC | SDL_RENDERER_TARGETTEXTURE);
    if (!g_hh_ren) g_hh_ren = SDL_CreateRenderer(g_hh_win, -1, 0);
    std::string last; { FILE* f = fopen((base + "/last").c_str(), "r"); char b[16] = ""; if (f) { if (!fgets(b, sizeof(b), f)) b[0] = 0; fclose(f); } last = std::string(b).substr(0, 8); }
    if (last.size() < 8) last.clear();
    for (uint32_t hold = 0;; hold = 8000) {
      int r = hh::waitForUsb(g_hh_ren, g_usb, &label, err, last, err.empty() ? 0 : hold);
      if (r == 0) { SDL_Quit(); return 0; }
      if (r == 2) {
        if (the_mesh.startOffline(base + "/" + last, &g_prefs, &err)) { offline_id = last; break; }
        continue;
      }
      g_port.t = &g_usb;
      hh::drawWait(g_hh_ren, "Connecting to " + label + "...", "", "");
      fprintf(stderr, "MeshSyd: connecting to %s ...\n", label.c_str());
      if (the_mesh.start(kAppName, &g_prefs, &err)) break;
      fprintf(stderr, "MeshSyd: %s: %s\n", label.c_str(), err.c_str());
      err = label + ": " + err;
      g_usb.close();
      g_port.t = nullptr;
    }
  }
#endif
  else {
    g_port.t = openTransport(argv[1], &err);   // /dev/... = USB serial, host:port = TCP (WiFi companion, fake node)
    if (!g_port.t) return fail(err);
    fprintf(stderr, "MeshSyd: connecting to %s ...\n", label.c_str());
    if (!the_mesh.start(kAppName, &g_prefs, &err)) return fail(label + ": " + err);
  }
  if (!offline_id.empty() && !the_mesh.uiOffline() && !the_mesh.startOffline(base + "/" + offline_id, &g_prefs, &err))
    return fail("offline " + offline_id + ": " + err);
  g_iface.connected = !the_mesh.uiOffline();
  {
    char id[9]; const uint8_t* k = the_mesh.selfPubKey();
    snprintf(id, sizeof(id), "%02x%02x%02x%02x", k[0], k[1], k[2], k[3]);
    mkdir(base.c_str(), 0700);
    setenv("MESHSYD_PICS", (base + "/pics").c_str(), 1);   // pictures of nodes: app wide
    mkdir((base + "/pics").c_str(), 0700);
    setenv("MESHSYD_HOME", (base + "/" + id).c_str(), 1);
    setenv("MESHSYD_FEED_CONF", (base + "/mqtt.conf").c_str(), 1);   // the MQTT feed: one for the app
    setenv("MESHSYD_PW", (base + "/meshsyd_pw").c_str(), 1);         // repeater/room passwords: app wide
    setenv("MESHSYD_NAMES", (base + "/meshsyd_names").c_str(), 1);   // names heard in adverts: app wide
    setenv("MESHSYD_NOTES", (base + "/meshsyd_notes").c_str(), 1);   // notes on contacts: app wide
    if (!the_mesh.uiOffline()) { FILE* f = fopen((base + "/last").c_str(), "w"); if (f) { fprintf(f, "%s\n", id); fclose(f); } }
#ifdef __ANDROID__
    if (!strcmp(argv[1], "link")) androidConnected(g_prefs.node_name, id, the_mesh.uiOffline());
#endif
#ifdef __EMSCRIPTEN__
    web_status(4, g_prefs.node_name);   // running: hide the connect screen
#endif
  }
  fprintf(stderr, "MeshSyd: %s %s, %d contacts\n", the_mesh.uiOffline() ? "offline:" : "connected to", g_prefs.node_name, the_mesh.getNumContacts());

  SDL_Window* win = nullptr; SDL_Renderer* ren = nullptr;
#ifdef __ANDROID__
  SDL_SetHint(SDL_HINT_ORIENTATIONS, "Portrait PortraitUpsideDown LandscapeLeft LandscapeRight");
  SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");   // Back = Home screen, not "close the app"
  SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");     // no keep-screen-on: the system's sleep timeout applies
  const Uint32 win_flags = SDL_WINDOW_RESIZABLE;   // not fullscreen: status + navigation bars stay; resizable: SDL allows rotation
  SDL_SetHint(SDL_HINT_ANDROID_BLOCK_ON_PAUSE, "0");   // keep the link and the UI loop running in the background
  {   // logical pixels: ~1 per 2 physical on a 800-px-tall tablet, 3 on a 1080-px phone (until real density scaling)
    SDL_DisplayMode dm;
    if (SDL_Init(SDL_INIT_VIDEO) == 0 && SDL_GetDesktopDisplayMode(0, &dm) == 0) g_scale = std::max(1, (std::min(dm.w, dm.h) + 200) / 400);
  }
#elif defined(__EMSCRIPTEN__)
  const Uint32 win_flags = SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE;
  int view_w = web_view_w(), view_h = web_view_h();
#else
  const Uint32 win_flags = SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE;
#endif
  if (SDL_Init(headless ? SDL_INIT_TIMER : SDL_INIT_VIDEO) != 0) return fail(std::string("SDL: ") + SDL_GetError());
  if (!headless) {
    std::string title = std::string("MeshSyd \xE2\x80\x94 ") + g_prefs.node_name;
#ifdef __EMSCRIPTEN__
    win = SDL_CreateWindow(title.c_str(), 0, 0, view_w, view_h, win_flags);   // the canvas fills the page
#else
#ifdef MESHSYD_HANDHELD
    if (g_hh_win) win = g_hh_win; else
#endif
    win = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W * g_scale, H * g_scale, win_flags);
#endif
#ifndef __ANDROID__
    if (SDL_Surface* ic = SDL_LoadBMP_RW(SDL_RWFromConstMem(meshsyd_icon_bmp, sizeof(meshsyd_icon_bmp)), 1)) {
      SDL_SetWindowIcon(win, ic);   // docs/icon_source.png, 64x64
      SDL_FreeSurface(ic);
    }
#endif
#ifdef MESHSYD_HANDHELD
    if (g_hh_ren) ren = g_hh_ren; else
#endif
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC | SDL_RENDERER_TARGETTEXTURE);
    g_ren = ren;
    {
      int ow = 0, oh = 0, ww = 1, wh = 1;
      SDL_GetRendererOutputSize(ren, &ow, &oh);
      SDL_GetWindowSize(win, &ww, &wh);
#ifdef __EMSCRIPTEN__
      // CSS pixels per CYD pixel: 2 with a mouse (like the desktop app's default); on touch screens the
      // shorter side holds about 240 CYD pixels (a phone ~1.6). Times the device pixel ratio.
      g_web_css = web_coarse_pointer() ? std::max(1.0f, std::min(view_w, view_h) / 240.0f) : 2.0f;
      pickDensity(g_web_css * float(ow) / float(ww));
#else
      pickDensity(float(g_scale * std::max(1, int(std::lround(float(ow) / float(ww))))));
#endif
    }
#ifdef __ANDROID__
    SDL_EnableScreenSaver();   // let the tablet sleep on its own timeout
#endif
    layoutPanel(win, ren);
  }
#ifdef __EMSCRIPTEN__
  g_win = win; g_ren = ren;
#endif

  the_mesh.setListener(&ui_task);
  meshsyd::MqttFeed::get().load();   // starts if it was on
  bool first_run = !SPIFFS.exists("/meshsyd");
  meshsyd_set_density(g_density ? g_density : 1);   // before begin(): picks the fonts
  ui_task.begin(&display, &sensors, &g_prefs, &g_iface, nullptr, 0, "host", __DATE__);
#ifdef __ANDROID__
  if (!strcmp(argv[1], "link")) ui_task.setDisconnectHandler([] { restartToConnect(""); });
#endif
  ui_task.resize(W, H);
#if defined(__EMSCRIPTEN__)
  ui_task.setHardwareKeyboard(!web_coarse_pointer());   // touch screens: the on-screen keyboard (no browser IME yet)
#elif defined(MESHSYD_HANDHELD)
  ui_task.setHardwareKeyboard(false);  // no keyboard: the on-screen one, driven by the D-pad
#elif !defined(__ANDROID__)
  ui_task.setHardwareKeyboard(true);   // desktop: type on the computer's keyboard (Settings > Keyboard)
#else
  ui_task.setHardwareKeyboard(false);  // Android: the system keyboard unless Settings says On-screen
#endif
  if (first_run) {   // no saved MeshSyd prefs yet: start in the computer's time zone (whole hours, like the UI)
    time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
    ui_task.prefs().tz_hours = int8_t(lt.tm_gmtoff / 3600);
  }

  bool quit = false;
  bool background = false;   // Android: another app on screen; keep the link, skip drawing
  uint32_t last_present = 0;
  while (!quit) {
    if (!script.tick(SDL_GetTicks())) quit = true;
#ifdef __EMSCRIPTEN__
    {   // SDL resizes the canvas itself on the browser's resize event (also zoom / pixel ratio: the canvas'
      // CSS size is the page, index.html). A safety net for the layout: relayout a moment after any change.
      static uint32_t relayout_at = 0; static int last_w = 0, last_h = 0, last_ratio = 0;
      int vw = web_view_w(), vh = web_view_h(), ratio = web_pixel_ratio100();
      if (vw != last_w || vh != last_h || ratio != last_ratio) {
        if (last_ratio) relayout_at = SDL_GetTicks() + 100;
        last_w = vw; last_h = vh; last_ratio = ratio;
      }
      if (relayout_at && int32_t(SDL_GetTicks() - relayout_at) >= 0) {
        relayout_at = 0;
        layoutPanel(win, ren); ui_task.resize(W, H); g_fb_dirty = true;
      }
    }
#endif
    SDL_Event e;
    while (!headless && SDL_PollEvent(&e)) {
#ifdef MESHSYD_HANDHELD
      if (hh::event(e)) continue;
#endif
      switch (e.type) {
        case SDL_QUIT: quit = true; break;
        case SDL_APP_WILLENTERBACKGROUND: background = true; g_ren = nullptr; fprintf(stderr, "MeshSyd: background\n"); break;
        case SDL_APP_DIDENTERFOREGROUND: background = false; g_ren = ren; g_fb_dirty = true; fprintf(stderr, "MeshSyd: foreground\n"); break;
        case SDL_WINDOWEVENT:
          if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {   // resize / rotation
            layoutPanel(win, ren);
            ui_task.resize(W, H);
            g_fb_dirty = true;
          }
          break;
        case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: {
          int lx = e.type == SDL_MOUSEMOTION ? e.motion.x : e.button.x;
          int ly = e.type == SDL_MOUSEMOTION ? e.motion.y : e.button.y;
          windowToPanel(lx, ly);
          if (getenv("MESHSYD_TRACE_TOUCH") && e.type != SDL_MOUSEMOTION) fprintf(stderr, "mouse %s %d,%d\n", e.type == SDL_MOUSEBUTTONDOWN ? "down" : "up", g_mx, g_my);
          if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) g_mouse_down = g_press_seen = true;
          if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) g_mouse_down = false;
          if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_RIGHT && !g_mouse_down) contextClick();
          break;
        }
        case SDL_MOUSEWHEEL:   // trackpad two-finger scroll, mouse wheel
          if (e.wheel.preciseY != 0) wheelScroll(e.wheel.preciseY);
          break;
        case SDL_TEXTINPUT:   // typed text from a physical keyboard or the system keyboard (IME)
          if (ui_task.textInputActive()) imeEdit([&] { ui_task.textInput(e.text.text); });
          break;
        case SDL_KEYDOWN: {
          SDL_Keycode k = e.key.keysym.sym;
#ifdef __ANDROID__
          // letter keys arrive as key events only from a physical keyboard (the IME sends text)
          if (k >= SDLK_a && k <= SDLK_z && !ui_task.deviceKeyboard()) ui_task.setHardwareKeyboard(true);
#endif
#ifndef __EMSCRIPTEN__   // (the browser: the page's copy/cut/paste events, web/meshsyd.js)
          if (ui_task.textInputActive() && (e.key.keysym.mod & (KMOD_GUI | KMOD_CTRL))) {   // clipboard
            if (k == SDLK_v) { if (char* c = SDL_GetClipboardText()) { ui_task.textInput(c); SDL_free(c); } break; }
            if (k == SDLK_c || k == SDLK_x) {
              if (const char* t = ui_task.textValue()) { SDL_SetClipboardText(t); if (k == SDLK_x) ui_task.textClear(); }
              break;
            }
          }
#endif
          if (ui_task.textInputActive()) {   // editing keys; text itself comes as SDL_TEXTINPUT
            int tk = k == SDLK_BACKSPACE ? UITask::TK_BACKSPACE : k == SDLK_RETURN || k == SDLK_KP_ENTER ? UITask::TK_ENTER :
                     k == SDLK_LEFT ? UITask::TK_LEFT : k == SDLK_RIGHT ? UITask::TK_RIGHT : k == SDLK_DELETE ? UITask::TK_DELETE :
                     k == SDLK_HOME ? UITask::TK_HOME : k == SDLK_END ? UITask::TK_END : 0;
            if (tk == UITask::TK_BACKSPACE) imeEdit([&] { ui_task.textKey(tk); });
            else if (tk) ui_task.textKey(tk);
            if (k == SDLK_AC_BACK || k == SDLK_ESCAPE) user_btn.pending = BUTTON_EVENT_CLICK;   // back: closes the editor
            break;
          }
#ifndef __ANDROID__
          if (k == SDLK_SPACE) user_btn.pending = BUTTON_EVENT_CLICK;   // the CYD's BOOT button: back
#endif
          // back: closes a dialog, else the previous screen (Esc used to quit: in the browser that left a black page)
          if (k == SDLK_AC_BACK || k == SDLK_BACKSPACE || k == SDLK_ESCAPE) user_btn.pending = BUTTON_EVENT_CLICK;
          if (k == SDLK_h) user_btn.pending = BUTTON_EVENT_LONG_PRESS;                         // BOOT hold: Home
          break;
        }
      }
    }
#ifdef __ANDROID__
    // The pointer is SDL's mouse emulation of the first finger. With overlapping touches (two fingers,
    // or adb input while a finger is down) its button-up can be lost and LVGL would see one endless press,
    // so no tap ever clicks again: when no finger is on the screen, the pointer is up.
    if (g_mouse_down) {
      int fingers = 0;
      for (int d = 0; d < SDL_GetNumTouchDevices(); d++) fingers += SDL_GetNumTouchFingers(SDL_GetTouchDevice(d));
      if (fingers == 0) g_mouse_down = false;
    }
#endif
    the_mesh.loop();
    if (!the_mesh.connected()) {
      g_iface.connected = false;
#ifdef __ANDROID__
      restartToConnect("The node disconnected.");
#endif
      fprintf(stderr, "MeshSyd: node disconnected\n");
#ifdef MESHSYD_HANDHELD
      if (!strcmp(argv[1], "usb")) {   // back to the wait screen: a fresh process (LVGL/UI are singletons)
        the_mesh.saveState();
        meshsyd::MqttFeed::get().shutdown();
        g_usb.close();
        SDL_Quit();
        char self[PATH_MAX]; ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
        if (n > 0) { self[n] = 0; char* av[] = { self, nullptr }; execv(self, av); }
      }
#endif
#ifdef __EMSCRIPTEN__
      the_mesh.saveState();
      web_status(3, "The node disconnected.");
#endif
      quit = true;
    }
    ui_task.loop();
#ifdef MESHSYD_HANDHELD
    hh::tick(); if (hh::s_quit) quit = true;
#endif
    {   // a picture was set or removed: show it
      static unsigned pics = meshsyd_pictures_generation();
      if (pics != meshsyd_pictures_generation()) { pics = meshsyd_pictures_generation(); ui_task.show(ui_task.screen()); }
    }
#ifdef __ANDROID__
    { std::string url;   // camera-scanned QR / a meshcore:// link; "paste:" the clipboard (Contacts > + > Paste)
      if (androidTakeLink(&url)) { if (!url.compare(0, 6, "paste:")) ui_task.addContactFromText(url.c_str() + 6); else ui_task.openLink(url.c_str()); } }
#endif
    syncTextSize(win, ren);
    syncTextInput(win, ren);
    if (getenv("MESHSYD_TRACE_TOUCH")) {   // which object LVGL thinks is pressed
      static lv_obj_t* last = nullptr; static bool was = false;
      lv_indev_t* id = lv_indev_get_next(nullptr);
      lv_obj_t* a = id ? id->proc.types.pointer.act_obj : nullptr;
      if (a != last || g_mouse_down != was) {
        lv_area_t ar; if (a) lv_obj_get_coords(a, &ar);
        fprintf(stderr, "touch %s %d,%d act=%p %s [%d,%d..%d,%d]\n", g_mouse_down ? "down" : "up", g_mx, g_my, (void*)a,
                a ? (a->class_p == &lv_label_class ? "label" : a->class_p == &lv_btn_class ? "btn" : "obj") : "-",
                a ? ar.x1 : 0, a ? ar.y1 : 0, a ? ar.x2 : 0, a ? ar.y2 : 0);
        last = a; was = g_mouse_down;
      }
    }

    uint32_t now = SDL_GetTicks();
    if (!headless && !background && (g_fb_dirty || now - last_present > 250)) {
      g_fb_dirty = false;
      last_present = now;
      present();
    }
    {   // "Stay awake" (MQTT feed settings): connected to a node with the feed on
      static uint32_t next_awake = 0; static int awake = -1;
      if (now >= next_awake) {
        next_awake = now + 1000;
        meshsyd::FeedConfig fc = meshsyd::MqttFeed::get().config();
        int want = !the_mesh.uiOffline() && meshsyd_feed_any() && fc.awake;
        if (want != awake) {
          awake = want;
          meshsyd_keep_awake(want);
          fprintf(stderr, "MeshSyd: %s\n", want ? "staying awake (MQTT feed)" : "not holding the device awake");
        }
      }
    }
    if (background) {   // a sign of life in the log while another app is on screen
      static uint32_t next_beat = 0;
      if (now >= next_beat) { next_beat = now + 60000; fprintf(stderr, "MeshSyd: running in the background\n"); }
    }
#ifdef __EMSCRIPTEN__
    emscripten_sleep(background ? 20 : 4);   // yields to the browser (JSPI): events, the link, drawing
#else
    SDL_Delay(background ? 20 : 4);
#endif
  }
  the_mesh.saveState();   // the node snapshot for offline browsing, with the last changes
  meshsyd::MqttFeed::get().shutdown();
  if (g_big) SDL_DestroyTexture(g_big);
  if (g_tex) SDL_DestroyTexture(g_tex);
  if (ren) SDL_DestroyRenderer(ren);
  if (win) SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}

#ifdef __EMSCRIPTEN__
// The browser's clipboard (SDL's is internal there). Called right after a tap on "Copy": the tap still counts
// as the user's action, which the browser wants for writing the clipboard.
EM_JS(void, web_clipboard_write, (const char* t), {
  const s = UTF8ToString(t);
  if (navigator.clipboard) navigator.clipboard.writeText(s).catch((e) => console.warn('clipboard', e));
});
void meshsyd_copy(const char* text) { web_clipboard_write(text ? text : ""); }
// Reading the clipboard is async; Chrome asks once. The text comes back through meshsyd_web_paste.
EM_JS(void, web_clipboard_read, (), {
  if (!navigator.clipboard || !navigator.clipboard.readText) return;
  navigator.clipboard.readText().then((t) => {
    if (!t) return;
    const n = new TextEncoder().encode(t + '\0'), p = Module._malloc(n.length);
    HEAPU8.set(n, p); Module._meshsyd_web_paste(p); Module._free(p);
  }).catch((e) => console.warn('clipboard', e));
});
static bool g_paste_contact = false;   // the clipboard read is for Contacts > + > Paste
void meshsyd_paste() { g_paste_contact = false; web_clipboard_read(); }
void meshsyd_paste_contact() { g_paste_contact = true; web_clipboard_read(); }
// Copy, cut and paste in text fields: the page's copy/cut/paste events (web/meshsyd.js) call these.
extern "C" {
// The browser's Back (web/meshsyd.js): the app's back, as the BOOT button; 0 = nothing to go back to (the page
// then goes back in the browser's history).
EMSCRIPTEN_KEEPALIVE int meshsyd_web_back() {
  if (!ui_task.canGoBack() && !ui_task.textInputActive()) return 0;
  user_btn.pending = BUTTON_EVENT_CLICK;
  return 1;
}
EMSCRIPTEN_KEEPALIVE void meshsyd_web_paste(const char* utf8) {
  if (g_paste_contact) { g_paste_contact = false; ui_task.addContactFromText(utf8); return; }
  if (ui_task.textInputActive() && utf8) ui_task.textInput(utf8);
}
EMSCRIPTEN_KEEPALIVE const char* meshsyd_web_copy(int cut) {   // the open field's text, or null
  static std::string held;
  const char* t = ui_task.textInputActive() ? ui_task.textValue() : nullptr;
  if (!t) return nullptr;
  held = t;
  if (cut) ui_task.textClear();
  return held.c_str();
}
}
#else
void meshsyd_copy(const char* text) { SDL_SetClipboardText(text ? text : ""); }   // Android: the system clipboard
#ifdef __ANDROID__
void meshsyd_paste_contact_android();   // android_glue.cpp: the activity reads the clipboard, then "paste:..."
void meshsyd_paste_contact() { meshsyd_paste_contact_android(); }
#else
void meshsyd_paste_contact() {
  char* c = SDL_GetClipboardText();
  ui_task.addContactFromText(c ? c : "");
  if (c) SDL_free(c);
}
#endif
void meshsyd_paste() {
  if (!ui_task.textInputActive()) return;
  if (char* c = SDL_GetClipboardText()) { if (*c) ui_task.textInput(c); SDL_free(c); }
}
#endif
