// MeshSyd core: long lists (all contacts) within a small heap. Every row exists, empty, so scrolling, the scroll bar
// and the knob's focus work as usual; its contents (labels, avatar) are there only on and near the visible part.
#include "meshsyd_ui.h"

static lv_obj_t* g_list = nullptr;
static RowFill g_fill = nullptr;
static bool g_busy = false;
static lv_style_t g_row_st, g_press_st;

lv_obj_t* lazy_row(lv_obj_t* list, int id) {
  lv_obj_t* r = lv_obj_create(list);
  lv_obj_remove_style_all(r);
  lv_obj_add_style(r, &g_row_st, 0);   // shared: a row's own style properties would be most of its size
  lv_obj_add_style(r, &g_press_st, LV_STATE_PRESSED);
  lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_user_data(r, (void*)(intptr_t)(id + 1));
  return r;
}

void lazy_begin(lv_obj_t* list, lv_coord_t h, lv_coord_t gap, lv_coord_t pad, bool divider, uint32_t pressed_bg, RowFill fill) {
  static bool init = false;
  if (init) { lv_style_reset(&g_row_st); lv_style_reset(&g_press_st); }   // (the old rows are gone: one such list at a time)
  init = true;
  lv_style_t* s = &g_row_st;
  lv_style_init(s); lv_style_init(&g_press_st);
  lv_style_set_width(s, lv_pct(100));
  lv_style_set_height(s, DPS(h));
  lv_style_set_layout(s, LV_LAYOUT_FLEX);
  lv_style_set_flex_flow(s, LV_FLEX_FLOW_ROW);
  lv_style_set_flex_main_place(s, LV_FLEX_ALIGN_START);
  lv_style_set_flex_cross_place(s, LV_FLEX_ALIGN_CENTER);
  lv_style_set_flex_track_place(s, LV_FLEX_ALIGN_CENTER);
  lv_style_set_pad_column(s, DP(gap));
  lv_style_set_pad_left(s, DPS(pad));
  lv_style_set_pad_right(s, DPS(pad));
  if (divider) {
    lv_style_set_border_side(s, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_width(s, DPS(1));
    lv_style_set_border_color(s, lv_color_hex(C_DIVIDER));
  }
  lv_style_set_bg_color(&g_press_st, lv_color_hex(pressed_bg));
  lv_style_set_bg_opa(&g_press_st, LV_OPA_COVER);
  g_list = list;
  g_fill = fill;
}

static void not_clickable(lv_obj_t* o) {   // presses go to the row: a pressed object that goes away would stop the scrolling
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
    lv_obj_t* c = lv_obj_get_child(o, i);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
    not_clickable(c);
  }
}

static void update(lv_obj_t* scroller) {
  if (g_busy || !g_list) return;
  g_busy = true;
  lv_area_t v; lv_obj_get_coords(scroller, &v);
  const lv_coord_t h = lv_area_get_height(&v);
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(g_list); i++) {
    lv_obj_t* r = lv_obj_get_child(g_list, i);
    int id = (int)(intptr_t)lv_obj_get_user_data(r) - 1;
    if (id < 0) continue;   // not one of ours
    lv_area_t a; lv_obj_get_coords(r, &a);
    lv_coord_t away = a.y1 > v.y2 ? a.y1 - v.y2 : v.y1 > a.y2 ? v.y1 - a.y2 : 0;
    bool filled = lv_obj_get_child_cnt(r) > 0;
    if (!filled && away <= h / 2) { g_fill(r, id); not_clickable(r); }
    else if (filled && away > h) lv_obj_clean(r);
  }
  g_busy = false;
}

void lazy_end(lv_obj_t* scroller) {
  lv_obj_add_event_cb(scroller, [](lv_event_t* e) { if (lv_event_get_target(e) == lv_event_get_current_target(e)) update(lv_event_get_target(e)); },
                      LV_EVENT_SCROLL, nullptr);
  lv_obj_add_event_cb(scroller, [](lv_event_t* e) { if (lv_event_get_target(e) == lv_event_get_current_target(e)) g_list = nullptr; },
                      LV_EVENT_DELETE, nullptr);
  lv_obj_update_layout(scroller);
  update(scroller);
}
