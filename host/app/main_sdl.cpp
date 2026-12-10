// MeshSyd desktop: the CYD touch view (ui/UITask.cpp, unchanged) in an SDL2 window, driving a real
// MeshCore companion node over USB serial.
//
//   meshsyd-desktop <serial-port | host:port> [--scale N] [--size WxH] [--density D] [--headless] [--script "cmd; cmd; ..."]
//   script commands: wait <ms> · tap <x> <y> · hold <x> <y> [ms] · size <W>x<H> (headless) · drag <x1> <y1> <x2> <y2> · key space|h · shot <file.bmp> · quit
//   (coordinates in panel pixels, 240x320; used for screenshots and UI smoke tests)
//   mouse = touch · Space = BOOT click (screen off/on) · H = BOOT hold (Home) · Esc / close = quit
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
};
static ForwardTransport g_port;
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
// or the tablet/phone rule on Android); D takes as much of it as fonts exist for, the panel is upscaled
// by the rest (g_k, a whole number). E.g. Fire HD 8: total 2 -> D 2, k 1; Retina at --scale 2: D 2, k 2.
void meshsyd_set_density(int d);
static int g_density = 0;   // --density D for headless runs; 0 = from the window
static int g_k = 1;         // output pixels per panel pixel
static void pickDensity(int total) {
  if (total < 1) total = 1;
  int d = total <= 3 ? total : total % 3 == 0 ? 3 : total % 2 == 0 ? 2 : 3;
  g_density = d;
  g_k = std::max(1, total / d);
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

static void layoutPanel(SDL_Window* win, SDL_Renderer* ren) {
  int ow, oh, ww, wh;
  SDL_GetRendererOutputSize(ren, &ow, &oh);
  if (g_ime_inset > 0 && g_ime_inset < oh * 3 / 4) oh -= g_ime_inset;   // keep at least a quarter
  SDL_GetWindowSize(win, &ww, &wh);
  g_px_per_pt = ww > 0 ? float(ow) / float(ww) : 1.0f;
  int pw = W, ph = H;
  setPanelSize(ow / g_k, oh / g_k);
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
    if (c == "hwkb") { ui_task.setHardwareKeyboard(num(1) != 0); pos++; resume_at = now + 100; return true; }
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

#ifndef __ANDROID__
void meshsyd_notify(const char*, const char*) {}   // desktop: no system notifications (yet)
static void meshsyd_keep_awake(bool) {}            // desktop: the computer's own power settings
#else
void meshsyd_keep_awake(bool on);                  // android_glue.cpp: CPU + Wi-Fi locks
void meshsyd_ime_kind(int kind);                   // android_glue.cpp: the keyboard's input type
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
#else
static const char* kAppName = "meshsyd-desktop";
#endif

static int fail(const std::string& msg) {
  fprintf(stderr, "MeshSyd: %s\n", msg.c_str());
#ifdef __ANDROID__
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MeshSyd", msg.c_str(), nullptr);
  fflush(stderr);
  _exit(1);   // fresh process next time (LVGL/UI are singletons); no static destructors while the USB/log threads run
#endif
  return 1;
}

static int run(int argc, char** argv);

// Text input follows the UI: on while a text field is open (Android: and typing goes through the
// device keyboard, since starting it shows the IME). Tapping the field re-shows a dismissed IME.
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
    setenv("MESHSYD_HOME", (base + "/" + id).c_str(), 1);
    setenv("MESHSYD_FEED_CONF", (base + "/mqtt.conf").c_str(), 1);   // the MQTT feed: one for the app
    if (!the_mesh.uiOffline()) { FILE* f = fopen((base + "/last").c_str(), "w"); if (f) { fprintf(f, "%s\n", id); fclose(f); } }
#ifdef __ANDROID__
    if (!strcmp(argv[1], "link")) androidConnected(g_prefs.node_name, id, the_mesh.uiOffline());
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
#else
  const Uint32 win_flags = SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE;
#endif
  if (SDL_Init(headless ? SDL_INIT_TIMER : SDL_INIT_VIDEO) != 0) return fail(std::string("SDL: ") + SDL_GetError());
  if (!headless) {
    std::string title = std::string("MeshSyd \xE2\x80\x94 ") + g_prefs.node_name;
    win = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W * g_scale, H * g_scale, win_flags);
#ifndef __ANDROID__
    if (SDL_Surface* ic = SDL_LoadBMP_RW(SDL_RWFromConstMem(meshsyd_icon_bmp, sizeof(meshsyd_icon_bmp)), 1)) {
      SDL_SetWindowIcon(win, ic);   // docs/icon_source.png, 64x64
      SDL_FreeSurface(ic);
    }
#endif
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC | SDL_RENDERER_TARGETTEXTURE);
    {
      int ow = 0, oh = 0, ww = 1, wh = 1;
      SDL_GetRendererOutputSize(ren, &ow, &oh);
      SDL_GetWindowSize(win, &ww, &wh);
      pickDensity(g_scale * std::max(1, int(std::lround(float(ow) / float(ww)))));
    }
#ifdef __ANDROID__
    SDL_EnableScreenSaver();   // let the tablet sleep on its own timeout
#endif
    layoutPanel(win, ren);
  }

  the_mesh.setListener(&ui_task);
  meshsyd::MqttFeed::get().load();   // starts if it was on
  bool first_run = !SPIFFS.exists("/meshsyd");
  meshsyd_set_density(g_density ? g_density : 1);   // before begin(): picks the fonts
  ui_task.begin(&display, &sensors, &g_prefs, &g_iface, nullptr, 0, "host", __DATE__);
#ifdef __ANDROID__
  if (!strcmp(argv[1], "link")) ui_task.setDisconnectHandler([] { restartToConnect(""); });
#endif
  ui_task.resize(W, H);
#ifndef __ANDROID__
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
    SDL_Event e;
    while (!headless && SDL_PollEvent(&e)) {
      switch (e.type) {
        case SDL_QUIT: quit = true; break;
        case SDL_APP_WILLENTERBACKGROUND: background = true; fprintf(stderr, "MeshSyd: background\n"); break;
        case SDL_APP_DIDENTERFOREGROUND: background = false; g_fb_dirty = true; fprintf(stderr, "MeshSyd: foreground\n"); break;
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
          break;
        }
        case SDL_TEXTINPUT:   // typed text from a physical keyboard or the system keyboard (IME)
          if (ui_task.textInputActive()) ui_task.textInput(e.text.text);
          break;
        case SDL_KEYDOWN: {
          SDL_Keycode k = e.key.keysym.sym;
#ifdef __ANDROID__
          // letter keys arrive as key events only from a physical keyboard (the IME sends text)
          if (k >= SDLK_a && k <= SDLK_z && !ui_task.deviceKeyboard()) ui_task.setHardwareKeyboard(true);
#endif
          if (ui_task.textInputActive()) {   // editing keys; text itself comes as SDL_TEXTINPUT
            int tk = k == SDLK_BACKSPACE ? UITask::TK_BACKSPACE : k == SDLK_RETURN || k == SDLK_KP_ENTER ? UITask::TK_ENTER :
                     k == SDLK_LEFT ? UITask::TK_LEFT : k == SDLK_RIGHT ? UITask::TK_RIGHT : k == SDLK_DELETE ? UITask::TK_DELETE :
                     k == SDLK_HOME ? UITask::TK_HOME : k == SDLK_END ? UITask::TK_END : 0;
            if (tk) ui_task.textKey(tk);
            if (k == SDLK_AC_BACK) user_btn.pending = BUTTON_EVENT_CLICK;   // back: closes the editor
            break;
          }
          if (k == SDLK_ESCAPE) quit = true;
#ifndef __ANDROID__
          if (k == SDLK_SPACE) user_btn.pending = BUTTON_EVENT_CLICK;   // the CYD's BOOT button: back
#endif
          if (k == SDLK_AC_BACK || k == SDLK_BACKSPACE) user_btn.pending = BUTTON_EVENT_CLICK;   // back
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
      quit = true;
    }
    ui_task.loop();
#ifdef __ANDROID__
    { std::string url; if (androidTakeLink(&url)) ui_task.openLink(url.c_str()); }   // camera-scanned QR
#endif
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
    {   // "Stay awake" (MQTT feed settings): connected to a node with the feed on
      static uint32_t next_awake = 0; static int awake = -1;
      if (now >= next_awake) {
        next_awake = now + 1000;
        meshsyd::FeedConfig fc = meshsyd::MqttFeed::get().config();
        int want = !the_mesh.uiOffline() && fc.on && !fc.server.empty() && fc.awake;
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
    SDL_Delay(background ? 20 : 4);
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

void meshsyd_copy(const char* text) { SDL_SetClipboardText(text ? text : ""); }
