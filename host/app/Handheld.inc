// Game handhelds (Anbernic RG35XX on muOS: D-pad + buttons, no touch screen): the touch view driven by
// spatial navigation. The D-pad moves a focus ring between the objects a tap would act on (anything with
// a click handler, text fields, switches, each key of a keyboard); up/down scroll half a page first when
// the next one isn't in sight (text with nothing to tap stays readable); A presses there like a finger (hold A
// = long press), B = back, Select = Home (hold 1.5 s: quit), L1/R1 = scroll a page (in a text field:
// cursor left/right). Included by main_sdl.cpp (MESHSYD_HANDHELD): uses its pointer and button state.
// muOS button numbers (SDL joystick): A 3, B 4, L1 7, R1 8, Select 9, L2 12, R2 13; D-pad = hat 0.
// On a computer (testing): arrows = D-pad, Enter = A, Backspace/Esc = B, Tab = Select, PgUp/PgDn = L1/R1.

namespace hh {

struct Cand { lv_obj_t* o; int btn; lv_area_t a; };   // btn >= 0: a key of a btnmatrix (the keyboard)

static lv_obj_t* f_obj = nullptr;   // the focus
static int f_btn = -1;
static lv_area_t f_area{ 0, 0, 0, 0 };
static bool f_have = false;
static lv_obj_t* g_ring = nullptr;
static bool a_down = false;

static bool hasTapHandler(lv_obj_t* o) {
  if (!o->spec_attr) return false;
  const LvEventDsc* d = (const LvEventDsc*)o->spec_attr->event_dsc;
  for (int i = 0; i < o->spec_attr->event_dsc_cnt; i++) {
    switch (d[i].filter) {
      case LV_EVENT_ALL: case LV_EVENT_PRESSED: case LV_EVENT_CLICKED: case LV_EVENT_SHORT_CLICKED:
      case LV_EVENT_RELEASED: case LV_EVENT_LONG_PRESSED: case LV_EVENT_VALUE_CHANGED:
        return true;
      default: break;
    }
  }
  return false;
}

static bool inScroller(lv_obj_t* o) {   // off screen but reachable by scrolling
  for (lv_obj_t* p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p))
    if (lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE) &&
        (lv_obj_get_scroll_top(p) > 0 || lv_obj_get_scroll_bottom(p) > 0 || lv_obj_get_scroll_left(p) > 0 || lv_obj_get_scroll_right(p) > 0))
      return true;
  return false;
}

static lv_obj_t* g_root = nullptr;   // the layer being collected
// Is the point on o (or inside it), not on something drawn over it (the tab bar over a list)?
static bool onTop(lv_obj_t* o, const lv_area_t& a) {
  lv_point_t pt{ lv_coord_t((a.x1 + a.x2) / 2), lv_coord_t((a.y1 + a.y2) / 2) };
  for (lv_obj_t* h = lv_indev_search_obj(g_root, &pt); h; h = lv_obj_get_parent(h)) if (h == o) return true;
  return false;
}

// The whole of o in sight: inside every clipping parent, and neither edge under a bar drawn over it.
static bool fullyShown(lv_obj_t* o, const lv_area_t& a) {
  for (lv_obj_t* p = lv_obj_get_parent(o); p; p = lv_obj_get_parent(p)) {
    if (lv_obj_has_flag(p, LV_OBJ_FLAG_OVERFLOW_VISIBLE)) continue;
    lv_area_t pa; lv_obj_get_coords(p, &pa);
    const int t = 3;   // edge items may poke a pixel or two out (the tab bar's last tab)
    if (a.x1 < pa.x1 - t || a.x2 > pa.x2 + t || a.y1 < pa.y1 - t || a.y2 > pa.y2 + t) return false;
  }
  int h = a.y2 - a.y1, m = h > 8 ? 3 : h / 3;
  lv_area_t top = a, bot = a;
  top.y1 = top.y2 = a.y1 + m; bot.y1 = bot.y2 = a.y2 - m;
  return onTop(o, top) && onTop(o, bot);
}

static void collect(lv_obj_t* o, std::vector<Cand>& out) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || o == g_ring) return;
  bool clickable = lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE) && !lv_obj_has_state(o, LV_STATE_DISABLED);
  if (clickable && lv_obj_check_type(o, &lv_btnmatrix_class)) {
    auto* bm = (lv_btnmatrix_t*)o;
    lv_area_t oc; lv_obj_get_coords(o, &oc);
    if (lv_obj_is_visible(o))
      for (int i = 0; i < bm->btn_cnt; i++) {
        if (bm->ctrl_bits && (bm->ctrl_bits[i] & (LV_BTNMATRIX_CTRL_HIDDEN | LV_BTNMATRIX_CTRL_DISABLED))) continue;
        lv_area_t a = bm->button_areas[i];
        a.x1 += oc.x1; a.x2 += oc.x1; a.y1 += oc.y1; a.y2 += oc.y1;
        if (onTop(o, a)) out.push_back({ o, i, a });
      }
  } else if (clickable && (hasTapHandler(o) || lv_obj_check_type(o, &lv_textarea_class) || lv_obj_check_type(o, &lv_switch_class) ||
                           lv_obj_check_type(o, &lv_slider_class) ||
                           lv_obj_check_type(o, &lv_roller_class))) {
    lv_area_t a; lv_obj_get_coords(o, &a);
    if ((lv_obj_is_visible(o) && onTop(o, a)) || inScroller(o)) out.push_back({ o, -1, a });   // covered or off screen: by scrolling
  }
  uint32_t n = lv_obj_get_child_cnt(o);
  for (uint32_t i = 0; i < n; i++) collect(lv_obj_get_child(o, i), out);
}

static std::vector<Cand> candidates() {
  std::vector<Cand> c;
  g_root = lv_layer_top(); collect(g_root, c);   // a dialog: its own objects only
  if (c.empty()) { g_root = lv_scr_act(); collect(g_root, c); }
  return c;
}

static int cx(const lv_area_t& a) { return (a.x1 + a.x2) / 2; }
static int cy(const lv_area_t& a) { return (a.y1 + a.y2) / 2; }
static int gap(int a1, int a2, int b1, int b2) { return b1 > a2 ? b1 - a2 : a1 > b2 ? a1 - b2 : 0; }   // 0 = overlap

static bool same(const Cand& c) { return c.o == f_obj && c.btn == f_btn; }

static void setFocus(const Cand& c, bool scroll = true) {
  f_obj = c.o; f_btn = c.btn; f_area = c.a; f_have = true;
  if (scroll && c.btn < 0 && !fullyShown(c.o, c.a)) {   // cut off by the list's edge or under a bar: scroll it into sight
    lv_obj_scroll_to_view_recursive(c.o, LV_ANIM_OFF);
    lv_obj_update_layout(c.o);
    lv_obj_get_coords(c.o, &f_area);
    lv_obj_t* sc = lv_obj_get_parent(c.o);
    while (sc && !lv_obj_has_flag(sc, LV_OBJ_FLAG_SCROLLABLE)) sc = lv_obj_get_parent(sc);
    int m = std::min(3, (f_area.y2 - f_area.y1) / 3);
    for (int edge = 0; edge < 2 && sc; edge++) {   // a bar drawn over the list (the tab bar): scroll it clear
      lv_point_t pt{ lv_coord_t(cx(f_area)), lv_coord_t(edge ? f_area.y2 - m : f_area.y1 + m) };
      lv_obj_t* cover = lv_indev_search_obj(g_root, &pt);
      bool covered = true;
      for (lv_obj_t* h = cover; h; h = lv_obj_get_parent(h)) if (h == c.o) covered = false;
      if (!covered || !cover) continue;
      while (lv_obj_get_parent(cover) && lv_obj_get_parent(cover) != g_root) cover = lv_obj_get_parent(cover);
      lv_area_t ca; lv_obj_get_coords(cover, &ca);
      int by = edge ? -(f_area.y2 - ca.y1 + 4) : (ca.y2 - f_area.y1 + 4);
      lv_obj_scroll_by(sc, 0, by, LV_ANIM_OFF);
      lv_obj_update_layout(c.o);
      lv_obj_get_coords(c.o, &f_area);
    }
  }
  if (getenv("MESHSYD_TRACE_FOCUS")) fprintf(stderr, "focus %p btn %d [%d,%d..%d,%d]\n", (void*)c.o, c.btn, f_area.x1, f_area.y1, f_area.x2, f_area.y2);
  g_fb_dirty = true;
}

// Keep the focus valid across screen rebuilds: the same object if it still exists, else the one nearest
// to where the focus was.
static void validate() {
  auto c = candidates();
  if (c.empty()) { f_have = false; return; }
  for (auto& x : c) if (f_have && same(x)) { f_area = x.a; return; }
  int px = f_have ? cx(f_area) : 0, py = f_have ? cy(f_area) : 0;
  long best = -1; size_t bi = 0;
  for (size_t i = 0; i < c.size(); i++) {
    long dx = cx(c[i].a) - px, dy = cy(c[i].a) - py, d = dx * dx + dy * dy;
    if (c[i].btn < 0 && !(lv_obj_is_visible(c[i].o) && onTop(c[i].o, c[i].a))) d += 100000000L;   // on screen first
    if (best < 0 || d < best) { best = d; bi = i; }
  }
  if (!f_have) {   // first: the top-left one on screen
    for (size_t i = 0; i < c.size(); i++)
      if ((c[i].btn >= 0 || (lv_obj_is_visible(c[i].o) && onTop(c[i].o, c[i].a))) && c[i].a.y1 < c[bi].a.y1 || (c[i].a.y1 == c[bi].a.y1 && c[i].a.x1 < c[bi].a.x1)) bi = i;
  }
  setFocus(c[bi], false);   // no scrolling here: the D-pad may have scrolled it away on purpose
}

// The scrollable that can still move that way (dir -1 up, +1 down): around the focus, else the screen's.
static lv_obj_t* scroller(int dir) {
  for (int pass = 0; pass < 2; pass++) {
    lv_obj_t* o = pass == 0 ? (f_have ? f_obj : nullptr) : nullptr;
    if (pass == 1) {
      lv_point_t pt{ lv_coord_t(W / 2), lv_coord_t(H / 2) };
      o = lv_indev_search_obj(lv_layer_top(), &pt);
      if (!o) o = lv_indev_search_obj(lv_scr_act(), &pt);
    }
    for (; o; o = lv_obj_get_parent(o))
      if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && (dir < 0 ? lv_obj_get_scroll_top(o) > 0 : lv_obj_get_scroll_bottom(o) > 0))
        return o;
  }
  return nullptr;
}

static bool scrollBy(int dir, int num, int den) {   // num/den of a page; false: nothing to scroll
  lv_obj_t* o = scroller(dir);
  if (!o) return false;
  lv_obj_scroll_by(o, 0, -dir * lv_obj_get_height(o) * num / den, LV_ANIM_OFF);
  lv_obj_update_layout(o);
  g_fb_dirty = true;
  if (f_have && !(lv_obj_is_valid(f_obj) && lv_obj_is_visible(f_obj))) f_obj = nullptr;   // scrolled away: the nearest one
  return true;
}
static void scrollPage(int dir) { scrollBy(dir, 3, 4); }

static void move(int dx, int dy) {
  validate();
  if (!f_have) return;
  if (dy && f_btn < 0 && !fullyShown(f_obj, f_area) && scrollBy(dy, 1, 2)) {   // reading text: keep scrolling
    f_obj = nullptr;   // the next check picks what's now in sight, nearest to where the focus was
    return;
  }
  auto c = candidates();
  long best = -1; const Cand* pick = nullptr;
  for (auto& x : c) {
    if (same(x)) continue;
    int primary, ortho;
    if (dx > 0)      { if (cx(x.a) <= cx(f_area) || x.a.x1 < f_area.x1 + 1) continue; primary = std::max(0, x.a.x1 - f_area.x2); ortho = gap(f_area.y1, f_area.y2, x.a.y1, x.a.y2); }
    else if (dx < 0) { if (cx(x.a) >= cx(f_area) || x.a.x2 > f_area.x2 - 1) continue; primary = std::max(0, f_area.x1 - x.a.x2); ortho = gap(f_area.y1, f_area.y2, x.a.y1, x.a.y2); }
    else if (dy > 0) { if (cy(x.a) <= cy(f_area) || x.a.y1 < f_area.y1 + 1) continue; primary = std::max(0, x.a.y1 - f_area.y2); ortho = gap(f_area.x1, f_area.x2, x.a.x1, x.a.x2); }
    else             { if (cy(x.a) >= cy(f_area) || x.a.y2 > f_area.y2 - 1) continue; primary = std::max(0, f_area.y1 - x.a.y2); ortho = gap(f_area.x1, f_area.x2, x.a.x1, x.a.x2); }
    int centre = dx ? std::abs(cy(x.a) - cy(f_area)) : std::abs(cx(x.a) - cx(f_area));
    long score = long(primary) * 4 + long(ortho) * 12 + centre;
    if (best < 0 || score < best) { best = score; pick = &x; }
  }
  if (dy && !(pick && (pick->btn >= 0 || fullyShown(pick->o, pick->a)))) {
    // the next item isn't in sight (text in between, or the end of a list): show half a page more first,
    // so text with nothing to tap (ping results, status) can be read
    if (scrollBy(dy, 1, 2)) {
      if (pick && pick->btn < 0 && lv_obj_is_valid(pick->o)) {
        lv_area_t a; lv_obj_get_coords(pick->o, &a);
        if (fullyShown(pick->o, a)) { Cand p2{ pick->o, -1, a }; setFocus(p2); }
      }
      return;
    }
  }
  if (pick) setFocus(*pick);
}

static void press(bool down) {   // A: a finger on the focus
  if (down) {
    validate();
    if (!f_have) return;
    if (f_btn < 0 && !fullyShown(f_obj, f_area)) { setFocus(Cand{ f_obj, -1, f_area }); return; }
    g_mx = cx(f_area); g_my = cy(f_area);
    g_mouse_down = g_press_seen = true;
    a_down = true;
  } else if (a_down) {
    g_mouse_down = false;
    a_down = false;
  }
  g_fb_dirty = true;
}

static void drawRing() {
  if (!g_ring) {
    g_ring = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(g_ring);
    lv_obj_clear_flag(g_ring, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_width(g_ring, 2, 0);
    lv_obj_set_style_border_color(g_ring, lv_color_hex(0xFFD24D), 0);
    lv_obj_set_style_radius(g_ring, 5, 0);
  }
  static uint32_t next = 0;
  if (SDL_GetTicks() < next && f_have && lv_obj_is_valid(f_obj)) {   // cheap path between full checks
    lv_area_t a = f_area;
    if (f_btn < 0) lv_obj_get_coords(f_obj, &a);
    if (memcmp(&a, &f_area, sizeof(a)) == 0) return;
  }
  next = SDL_GetTicks() + 150;
  validate();
  if (!f_have || (f_btn < 0 && !fullyShown(f_obj, f_area))) { lv_obj_add_flag(g_ring, LV_OBJ_FLAG_HIDDEN); return; }
  lv_obj_clear_flag(g_ring, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_pos(g_ring, f_area.x1 - 2, f_area.y1 - 2);
  lv_obj_set_size(g_ring, lv_area_get_width(&f_area) + 4, lv_area_get_height(&f_area) + 4);
}

// ---- buttons ----
enum Btn { B_NONE, B_UP, B_DOWN, B_LEFT, B_RIGHT, B_A, B_B, B_SELECT, B_L1, B_R1 };
static int s_held = B_NONE;          // D-pad direction held (auto-repeat)
static uint32_t s_repeat_at = 0;
static uint32_t s_select_at = 0;     // Select went down
static bool s_quit = false;

static void dir(int b) {
  switch (b) { case B_UP: move(0, -1); break; case B_DOWN: move(0, 1); break; case B_LEFT: move(-1, 0); break; case B_RIGHT: move(1, 0); break; }
}

static void button(int b, bool down) {
  uint32_t now = SDL_GetTicks();
  switch (b) {
    case B_UP: case B_DOWN: case B_LEFT: case B_RIGHT:
      if (down) { dir(b); s_held = b; s_repeat_at = now + 380; }
      else if (s_held == b) s_held = B_NONE;
      break;
    case B_A: press(down); break;
    case B_B: if (down) user_btn.pending = BUTTON_EVENT_CLICK; break;   // back: closes a dialog / the editor
    case B_SELECT:
      if (down) s_select_at = now;
      else if (s_select_at) { s_select_at = 0; user_btn.pending = BUTTON_EVENT_LONG_PRESS; }   // Home
      break;
    case B_L1: case B_R1:
      if (!down) break;
      if (ui_task.textInputActive()) ui_task.textKey(b == B_L1 ? UITask::TK_LEFT : UITask::TK_RIGHT);
      else scrollPage(b == B_L1 ? -1 : 1);
      break;
  }
}

static int s_hat = 0;
// true: the event was the handheld's
static bool event(const SDL_Event& e) {
  switch (e.type) {
    case SDL_JOYDEVICEADDED: SDL_JoystickOpen(e.jdevice.which); return true;
    case SDL_JOYHATMOTION: {
      int v = e.jhat.value, was = s_hat; s_hat = v;
      auto edge = [&](int bit, int b) { if ((v & bit) != (was & bit)) button(b, (v & bit) != 0); };
      edge(SDL_HAT_UP, B_UP); edge(SDL_HAT_DOWN, B_DOWN); edge(SDL_HAT_LEFT, B_LEFT); edge(SDL_HAT_RIGHT, B_RIGHT);
      return true;
    }
    case SDL_JOYBUTTONDOWN: case SDL_JOYBUTTONUP: {
      bool down = e.type == SDL_JOYBUTTONDOWN;
      if (getenv("MESHSYD_TRACE_BUTTONS")) fprintf(stderr, "button %d %s\n", e.jbutton.button, down ? "down" : "up");
      switch (e.jbutton.button) {
        case 3: button(B_A, down); break;
        case 4: button(B_B, down); break;
        case 9: button(B_SELECT, down); break;
        case 7: case 12: button(B_L1, down); break;
        case 8: case 13: button(B_R1, down); break;
      }
      return true;
    }
    case SDL_KEYDOWN: case SDL_KEYUP: {   // a computer's keyboard, for testing
      if (e.type == SDL_KEYDOWN && e.key.repeat) return true;
      bool down = e.type == SDL_KEYDOWN;
      switch (e.key.keysym.sym) {
        case SDLK_UP: button(B_UP, down); return true;
        case SDLK_DOWN: button(B_DOWN, down); return true;
        case SDLK_LEFT: button(B_LEFT, down); return true;
        case SDLK_RIGHT: button(B_RIGHT, down); return true;
        case SDLK_RETURN: button(B_A, down); return true;
        case SDLK_BACKSPACE: case SDLK_ESCAPE: button(B_B, down); return true;
        case SDLK_TAB: button(B_SELECT, down); return true;
        case SDLK_PAGEUP: button(B_L1, down); return true;
        case SDLK_PAGEDOWN: button(B_R1, down); return true;
      }
      return false;
    }
  }
  return false;
}

static void tick() {
  uint32_t now = SDL_GetTicks();
  if (s_held && int32_t(now - s_repeat_at) >= 0) { dir(s_held); s_repeat_at = now + 110; }
  if (s_select_at && now - s_select_at > 1500) s_quit = true;
  drawRing();
}

// ---- before the UI: wait for a node on USB ----
#include "font8x8_basic.h"   // public domain (Daniel Hepper): text before LVGL is up

static void text(SDL_Renderer* r, int x, int y, int k, const std::string& t) {
  for (size_t i = 0; i < t.size(); i++) {
    unsigned char ch = (unsigned char)t[i];
    if (ch >= 128) ch = '?';
    for (int row = 0; row < 8; row++)
      for (int col = 0; col < 8; col++)
        if (font8x8_basic[ch][row] & (1 << col)) { SDL_Rect px{ x + int(i) * 8 * k + col * k, y + row * k, k, k }; SDL_RenderFillRect(r, &px); }
  }
}
static void centred(SDL_Renderer* r, int w, int y, int k, const std::string& t) { text(r, (w - int(t.size()) * 8 * k) / 2, y, k, t); }

static void drawWait(SDL_Renderer* r, const std::string& status, const std::string& err, const std::string& offline_name) {
  int w = 640, h = 480;
  SDL_GetRendererOutputSize(r, &w, &h);
  SDL_SetRenderDrawColor(r, 0x0D, 0x11, 0x17, 255);
  SDL_RenderClear(r);
#ifndef __ANDROID__
  static SDL_Texture* icon = nullptr;
  if (!icon) if (SDL_Surface* s = SDL_LoadBMP_RW(SDL_RWFromConstMem(meshsyd_icon_bmp, sizeof(meshsyd_icon_bmp)), 1)) { icon = SDL_CreateTextureFromSurface(r, s); SDL_FreeSurface(s); }
  if (icon) { SDL_Rect d{ w / 2 - 64, h / 8, 128, 128 }; SDL_RenderCopy(r, icon, nullptr, &d); }
#endif
  int y = h / 8 + 150;
  SDL_SetRenderDrawColor(r, 0xE6, 0xED, 0xF3, 255);
  centred(r, w, y, 3, "MeshSyd"); y += 44;
  centred(r, w, y, 2, status); y += 28;
  SDL_SetRenderDrawColor(r, 0x8B, 0x94, 0x9E, 255);
  for (size_t i = 0; i < err.size(); i += 76) { centred(r, w, y, 1, err.substr(i, 76)); y += 12; }
  y = h - 56;
  if (!offline_name.empty()) { centred(r, w, y, 2, "A: open " + offline_name + " offline"); }
  centred(r, w, h - 26, 2, "Select: quit");
  SDL_RenderPresent(r);
}

// 1: a node is on USB (port open) · 2: open the last node offline · 0: quit
// hold_ms: show err that long before trying again (the last attempt failed)
static int waitForUsb(SDL_Renderer* r, meshsyd::UsbCdcPort& port, std::string* label, std::string& err, const std::string& offline_name,
                      uint32_t hold_ms = 0) {
  uint32_t next_try = SDL_GetTicks() + hold_ms;
  if (hold_ms) drawWait(r, "Retrying in a few seconds...", err, offline_name);
  for (;;) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      if (e.type == SDL_QUIT) return 0;
      if (e.type == SDL_JOYDEVICEADDED) SDL_JoystickOpen(e.jdevice.which);
      int b = -1;
      if (e.type == SDL_JOYBUTTONDOWN) b = e.jbutton.button;
      if (e.type == SDL_KEYDOWN) b = e.key.keysym.sym == SDLK_RETURN ? 3 : e.key.keysym.sym == SDLK_TAB ? 9 : -1;
      if (b == 9) return 0;
      if (b == 3 && !offline_name.empty()) return 2;
    }
    if (SDL_GetTicks() >= next_try) {
      std::string e2;
      if (port.open(label, &e2)) return 1;
      if (e2 != err) fprintf(stderr, "MeshSyd: %s\n", e2.c_str());
      err = e2;
      next_try = SDL_GetTicks() + 1000;
      drawWait(r, "Connect a MeshCore node by USB", err, offline_name);
    }
    SDL_Delay(30);
  }
}

}  // namespace hh
