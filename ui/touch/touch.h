#pragma once
// MeshSyd touch view (ui/touch/*.cpp): state and builders shared between its screens.
#include "meshsyd_ui.h"

extern lv_obj_t* g_ta;
extern lv_obj_t* g_count;
extern lv_obj_t* g_modal;
extern void (*g_disconnect_cb)();
extern char g_key_hex[132];
void close_modal();
extern lv_coord_t g_conv_w;
static inline lv_coord_t bubble_text_w() { return LV_MIN((g_conv_w ? g_conv_w : SW()) * 172 / 240, 420); }
static inline bool split_view() { return landscape() && SW() >= 560; }
static inline lv_coord_t kb_height() { return landscape() ? LV_MIN(176, SH() / 2) : 176; }
extern uint8_t g_route;
extern bool g_shift;
extern bool g_nums;
extern bool g_syms;
void contact_link(char* out, int cap, const char* name, const uint8_t* pub, uint8_t type);
void channel_link(char* out, int cap, const char* name, const uint8_t* secret);
bool url_param(const char* url, const char* key, char* out, int cap);
lv_obj_t* qr_code(lv_obj_t* p, const char* text, lv_coord_t size);
lv_obj_t* screen_root();
void nav_cb(lv_event_t* e);
void click_target(lv_obj_t* o);
void tab_bar(lv_obj_t* root, SydScreen active, int unread);
lv_obj_t* title_bar(lv_obj_t* root, const char* title);
lv_obj_t* icon_btn(lv_obj_t* p, const char* icon, lv_coord_t w, lv_coord_t h, uint32_t bg, uint32_t fg,
                          lv_event_cb_t cb, void* ud, lv_coord_t radius = 8);
void pressable(lv_obj_t* o, uint32_t pressed_bg);
extern lv_obj_t* g_noise_lbl;
extern lv_obj_t* g_rx_lbl;
extern int g_rx_shown;
extern lv_obj_t* g_feed_lbl;
extern lv_obj_t* g_feed_sec[2];
extern lv_obj_t* g_feed_chip;
extern lv_obj_t* g_gps_lbl;
extern lv_obj_t* g_gps_icon;
extern lv_obj_t* g_spark[2];
void radio_refresh_labels(float bw);
void conv_click_cb(lv_event_t* e);
void chat_menu(int k);
lv_obj_t* split_panes(lv_obj_t* root, lv_obj_t** left);
void update_count();
void submit_text();
bool enter_newline();   // the open text field takes Enter as a new line (notes)
int telemetry_card(lv_obj_t* body, const uint8_t* data, int len, const char* first_k = nullptr, const char* first_v = nullptr);   // Admin.cpp
extern bool g_dev_kb;
extern bool g_hw_kb;
extern bool g_kb_request;
void input_screen(const char* title, const char* initial, int max_len, bool password, int mode,
                         SydScreen back, const char* hint);
lv_obj_t* action_btn(lv_obj_t* p, const char* icon, const char* text, uint32_t bg, uint32_t fg, lv_event_cb_t cb);
lv_obj_t* sub_header(lv_obj_t* root, const char* title, SydScreen back);
void neighbor_menu(int i);
void fmt_dur(uint32_t s, char* b, size_t n);
lv_obj_t* chip(lv_obj_t* p, const char* text, uint32_t bg, uint32_t fg);
// "Logging in…  [Cancel]": what we're waiting for, and a button that stops waiting (UITask::cancelWait)
lv_obj_t* wait_line(lv_obj_t* p, const char* text, UITask::Wait w);
void choice_modal(const char* title, const char* note, const char* const* names, int n, lv_event_cb_t cb,
                         int accent = 0);
void picture_modal(const uint8_t* key4);
void route_modal();
void advert_modal();
void share_me_modal();
lv_obj_t* confirm_modal(const char* title, const char* note, const char* action, lv_event_cb_t cb, void* ud,
                               bool danger = true);
void msg_menu(int slot);
void clear_chat_modal();
lv_obj_t* settings_row(lv_obj_t* group, const char* icon, uint32_t icon_bg, const char* text, const char* value,
                              bool last, lv_event_cb_t cb, bool chevron = true);
lv_obj_t* group_box(lv_obj_t* p);
void perms_modal();
#ifdef MESHSYD_HOST
#endif
extern lv_obj_t* g_time_lbl;
extern lv_obj_t* g_tz_lbl;
uint32_t rpt_now(const SydRpt& t);
long rpt_clock_off(uint32_t rn, char* out, size_t n);
extern lv_obj_t* g_rpt_clk_lbl;
void time_refresh_label();
#ifdef MESHSYD_WIFI
void wifi_submit(int mode, const char* text);   // Wifi.cpp: input modes 19, 20, 21 / 22 (speech servers)
#ifdef MESHSYD_BOARD_SPEECH
void speech_modal();          // Settings.cpp: Settings > Speech, Clock, Notifications
void time_modal();
void notify_modal();
void speech_server_input(bool typing);   // Wifi.cpp
void speech_test(const char* text);
void speech_loop();
void dictate_loop();          // Dictate.cpp
#endif
bool wifi_screen_changed();
#endif
#ifdef MESHSYD_HOST
void map_url_submit(const char* text);   // Map.cpp: input mode 17
#endif
