// MeshSyd desktop: the CYD touch view (ui/UITask.cpp, unchanged) in an SDL2 window, driving a real
// MeshCore companion node over USB serial.
//
//   meshsyd-desktop <serial-port | host:port> [--scale N] [--headless] [--script "cmd; cmd; ..."]
//   script commands: wait <ms> · tap <x> <y> · drag <x1> <y1> <x2> <y2> · key space|h · shot <file.bmp> · quit
//   (coordinates in panel pixels, 240x320; used for screenshots and UI smoke tests)
//   mouse = touch · Space = BOOT click (screen off/on) · H = BOOT hold (Home) · Esc / close = quit
#include <SDL.h>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <SPIFFS.h>
#include <sstream>
#include <string>
#include <vector>
#include "Client.h"
#include "TcpSocket.h"
#include "UITask.h"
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
static UITask ui_task(&board, &g_iface);

// ---- panel: LVGL flushes swapped RGB565 into this frame buffer; SDL shows it scaled ----
static const int W = 240, H = 320;
static uint16_t g_fb[W * H];
static bool g_fb_dirty = true;
static int g_scale = 2;
static bool g_mouse_down = false;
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
  if (!g_mouse_down) return 0;
  *x = uint16_t(g_mx); *y = uint16_t(g_my);
  return 1;
}

static bool saveShot(const char* path) {
  SDL_Surface* src = SDL_CreateRGBSurfaceWithFormatFrom(g_fb, W, H, 16, W * 2, SDL_PIXELFORMAT_RGB565);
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
    if (c == "tap") {   // press for 80 ms, release, settle 300 ms
      if (phase == 0) { g_mx = num(1); g_my = num(2); g_mouse_down = true; phase = 1; resume_at = now + 80; }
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

#ifdef __ANDROID__
// android/app/src/main/cpp/android_glue.cpp
meshsyd::Transport* androidUsbTransport(std::string* err);
void androidSetup();
static const char* kAppName = "meshsyd-android";
#else
static const char* kAppName = "meshsyd-desktop";
#endif

static int fail(const std::string& msg) {
  fprintf(stderr, "MeshSyd: %s\n", msg.c_str());
#ifdef __ANDROID__
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MeshSyd", msg.c_str(), nullptr);
  exit(1);   // a fresh process next time: LVGL and the UI are process-wide singletons
#endif
  return 1;
}

static int run(int argc, char** argv);

int main(int argc, char** argv) {
#ifdef __ANDROID__
  androidSetup();
  int rc = run(argc, argv);
  exit(rc);
#else
  return run(argc, argv);
#endif
}

static int run(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s <serial-port | host:port> [--scale N] [--headless] [--script \"...\"]\n", argv[0]); return 2; }
  bool headless = false;
  std::string script_src;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--scale") && i + 1 < argc) { g_scale = atoi(argv[++i]); if (g_scale < 1) g_scale = 2; }
    else if (!strcmp(argv[i], "--headless")) headless = true;
    else if (!strcmp(argv[i], "--script") && i + 1 < argc) script_src = argv[++i];
  }
  Script script(script_src);

  std::string err;
#ifdef __ANDROID__
  if (!strcmp(argv[1], "usb")) g_port.t = androidUsbTransport(&err);   // UsbLink.java: permission + port
  else
#endif
  g_port.t = openTransport(argv[1], &err);   // /dev/... = USB serial, host:port = TCP (WiFi companion, fake node)
  if (!g_port.t) return fail(err);
  fprintf(stderr, "MeshSyd: connecting to %s ...\n", argv[1]);
  if (!the_mesh.start(kAppName, &g_prefs, &err)) return fail(std::string(argv[1]) + ": " + err);
  g_iface.connected = true;
  fprintf(stderr, "MeshSyd: connected to %s, %d contacts\n", g_prefs.node_name, the_mesh.getNumContacts());

  SDL_Window* win = nullptr; SDL_Renderer* ren = nullptr; SDL_Texture* tex = nullptr;
#ifdef __ANDROID__
  SDL_SetHint(SDL_HINT_ORIENTATIONS, "Portrait");
  SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");   // Back = Home screen, not "close the app"
  const Uint32 win_flags = SDL_WINDOW_FULLSCREEN;
#else
  const Uint32 win_flags = SDL_WINDOW_ALLOW_HIGHDPI;
#endif
  if (SDL_Init(headless ? SDL_INIT_TIMER : SDL_INIT_VIDEO) != 0) return fail(std::string("SDL: ") + SDL_GetError());
  if (!headless) {
    std::string title = std::string("MeshSyd \xE2\x80\x94 ") + g_prefs.node_name;
    win = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W * g_scale, H * g_scale, win_flags);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    SDL_RenderSetLogicalSize(ren, W, H);
    SDL_RenderSetIntegerScale(ren, SDL_TRUE);   // crisp pixels: 3x on an 800x1280 tablet
#ifdef __ANDROID__
    SDL_EnableScreenSaver();   // let the tablet sleep on its own timeout
#endif
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, W, H);
  }

  the_mesh.setListener(&ui_task);
  bool first_run = !SPIFFS.exists("/meshsyd");
  ui_task.begin(&display, &sensors, &g_prefs);
  if (first_run) {   // no saved MeshSyd prefs yet: start in the computer's time zone (whole hours, like the UI)
    time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
    ui_task.prefs().tz_hours = int8_t(lt.tm_gmtoff / 3600);
  }

  bool quit = false;
  uint32_t last_present = 0;
  while (!quit) {
    if (!script.tick(SDL_GetTicks())) quit = true;
    SDL_Event e;
    while (!headless && SDL_PollEvent(&e)) {
      switch (e.type) {
        case SDL_QUIT: quit = true; break;
        case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: {
          int lx = e.type == SDL_MOUSEMOTION ? e.motion.x : e.button.x;
          int ly = e.type == SDL_MOUSEMOTION ? e.motion.y : e.button.y;
          // SDL already maps mouse events to the logical 240x320 size (SDL_RenderSetLogicalSize)
          g_mx = lx < 0 ? 0 : lx >= W ? W - 1 : lx;
          g_my = ly < 0 ? 0 : ly >= H ? H - 1 : ly;
          if (getenv("MESHSYD_TRACE_TOUCH") && e.type != SDL_MOUSEMOTION) fprintf(stderr, "mouse %s %d,%d\n", e.type == SDL_MOUSEBUTTONDOWN ? "down" : "up", g_mx, g_my);
          if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) g_mouse_down = true;
          if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) g_mouse_down = false;
          break;
        }
        case SDL_KEYDOWN:
          if (e.key.keysym.sym == SDLK_ESCAPE) quit = true;
          if (e.key.keysym.sym == SDLK_SPACE) user_btn.pending = BUTTON_EVENT_CLICK;
          if (e.key.keysym.sym == SDLK_h || e.key.keysym.sym == SDLK_AC_BACK) user_btn.pending = BUTTON_EVENT_LONG_PRESS;
          break;
      }
    }
    the_mesh.loop();
    if (!the_mesh.connected()) {
      g_iface.connected = false;
#ifdef __ANDROID__
      return fail("The node disconnected.");
#endif
      fprintf(stderr, "MeshSyd: node disconnected\n");
      quit = true;
    }
    ui_task.loop();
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
    if (!headless && (g_fb_dirty || now - last_present > 250)) {
      g_fb_dirty = false;
      last_present = now;
      SDL_UpdateTexture(tex, nullptr, g_fb, W * 2);
      uint8_t b = display.gfx()->brightness;
      uint8_t m = b == 0 ? 0 : uint8_t(96 + (159 * b) / 255);   // dim like a backlight; 0 = dark
      SDL_SetTextureColorMod(tex, m, m, m);
      SDL_RenderClear(ren);
      SDL_RenderCopy(ren, tex, nullptr, nullptr);
      SDL_RenderPresent(ren);
    }
    SDL_Delay(4);
  }
  if (tex) SDL_DestroyTexture(tex);
  if (ren) SDL_DestroyRenderer(ren);
  if (win) SDL_DestroyWindow(win);
  SDL_Quit();
  return 0;
}
