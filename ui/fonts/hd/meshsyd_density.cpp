// MeshSyd density (desktop/Android builds only, MESHSYD_DPI): picks the fonts for the screen density and
// holds the layout scale g_dp. The UI code is written in CYD pixels; meshsyd_ui.h maps inter_12 etc. to
// the pointers below and DP()/DPS() multiply sizes by g_dp. Firmware builds don't compile this file.
//
// Fonts in this folder: tools/mkfont.py at 2x / 3x the CYD sizes, same glyph ranges as ui/fonts/*.c.
//   Inter 4.1 (extras/ttf; reproduces ui/fonts/inter_12.c exactly at 12 px), Font Awesome 5.15.4 Free
//   Solid; Bluetooth (U+F294) is in FA Brands, so it is a separate font chained as the icons' fallback.
#include <lvgl.h>

#define FONT_SET(n) extern "C" const lv_font_t n, n##_x2, n##_x3;
FONT_SET(inter_10) FONT_SET(inter_12) FONT_SET(inter_12b) FONT_SET(inter_14) FONT_SET(inter_16b)
FONT_SET(inter_17b) FONT_SET(inter_46b) FONT_SET(icons_14) FONT_SET(icons_18)
extern "C" const lv_font_t icons_brands_14_x2, icons_brands_14_x3, icons_brands_18_x2, icons_brands_18_x3;

int g_dp = 1;
const lv_font_t *msf_inter_10 = &inter_10, *msf_inter_12 = &inter_12, *msf_inter_12b = &inter_12b,
                *msf_inter_14 = &inter_14, *msf_inter_16b = &inter_16b, *msf_inter_17b = &inter_17b,
                *msf_inter_46b = &inter_46b, *msf_icons_14 = &icons_14, *msf_icons_18 = &icons_18;

static lv_font_t icons14, icons18;   // copies of the picked icon fonts, with the Bluetooth fallback

// Call before UITask::begin(). d = 1, 2 or 3 (anything else is clamped).
void meshsyd_set_density(int d) {
  g_dp = d < 1 ? 1 : d > 3 ? 3 : d;
#define PICK(n) msf_##n = g_dp == 3 ? &n##_x3 : g_dp == 2 ? &n##_x2 : &n;
  PICK(inter_10) PICK(inter_12) PICK(inter_12b) PICK(inter_14) PICK(inter_16b) PICK(inter_17b) PICK(inter_46b)
#undef PICK
  if (g_dp == 1) { msf_icons_14 = &icons_14; msf_icons_18 = &icons_18; return; }   // 1x: merged font, has it
  icons14 = g_dp == 3 ? icons_14_x3 : icons_14_x2;
  icons18 = g_dp == 3 ? icons_18_x3 : icons_18_x2;
  icons14.fallback = g_dp == 3 ? &icons_brands_14_x3 : &icons_brands_14_x2;
  icons18.fallback = g_dp == 3 ? &icons_brands_18_x3 : &icons_brands_18_x2;
  msf_icons_14 = &icons14;
  msf_icons_18 = &icons18;
}
