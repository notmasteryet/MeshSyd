// MeshSyd touch view: a sensor node — its readings (telemetry) and its settings (SensorManager custom vars),
// shown read-only (changes: its Console). Any MeshCore sensor firmware; the same screen for a sensor contact (after a login) and a sensor on USB.
#include "meshsyd_ui.h"
#include "touch.h"

static void hint(lv_obj_t* body, const char* t) {
  lv_obj_t* m = label(body, t, &F10, C_TXT2);
  lv_obj_set_style_text_font(m, &inter_10, 0);
  lv_label_set_long_mode(m, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(m, lv_pct(100));
  lv_obj_set_style_pad_left(m, DPS(4), 0);
}

static void section(lv_obj_t* body, const char* t) {
  lv_obj_t* l = label(body, t, &F12B, C_TXT2);
  lv_obj_set_style_pad_top(l, DPS(6), 0);
  lv_obj_set_style_pad_left(l, DPS(4), 0);
}

void UITask::buildSensor() {
  lv_obj_t* root = screen_root();
  const bool usb = rptMode();
  ContactInfo* ci = usb ? nullptr : the_mesh.lookupContactByPubKey(_detail_pub, 32);
  lv_obj_t* hd = usb ? title_bar(root, "Sensor") : sub_header(root, ci ? ci->name : "Sensor", CydScreen::ContactDetail);
  icon_btn(hd, I_SLIDERS, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) {   // its console: any other command
    if (g_ui->rptMode()) g_ui->show(CydScreen::Console); else g_ui->adminOpen(CydScreen::Console);
  }, nullptr);
  icon_btn(hd, I_SYNC, 30, 26, C_CARD2, C_ACCENT, [](lv_event_t* e) { g_ui->sensorRefresh(); }, nullptr);

  lv_obj_t* body = col(root, lv_pct(100), 1, 6);
  lv_obj_set_flex_grow(body, 1);
  lv_obj_set_style_pad_hor(body, DPS(8), 0);
  lv_obj_set_style_pad_bottom(body, DPS(8), 0);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(body, LV_DIR_VER);
  style_scrollbar(body);

  const CydSensor& s = _sen;
  // readings: its telemetry
  section(body, "Readings");
  if (sensorTelemFor(s.pub)) telemetry_card(body, _tm_data, _tm_len);
  else if (_tm_state == 1 && memcmp(_tm_pub, s.pub, 6) == 0) wait_line(body, "Asking for its readings\xE2\x80\xA6", Wait::Telemetry);
  else if (usb && s.no_usb_telem)
    hint(body, "Not over USB: this firmware has no \"telemetry\" command. Over the mesh, a contact's Telemetry shows them.");
  else if (!usb && _tm_state == 3 && memcmp(_tm_pub, s.pub, 6) == 0) hint(body, "No reply to the telemetry request.");
  else hint(body, "None yet. Tap refresh.");
  if (sensorTelemFor(s.pub) || !usb) {
    lv_obj_t* br = row(body, 34, 8);
    action_btn(br, I_SYNC, "Read now", C_ACCENT, C_ACC_INK, [](lv_event_t* e) { g_ui->sensorRead(); });
  }

  // settings: its custom vars
  section(body, "Settings");
  if (_sen_pending == 1) wait_line(body, "Reading its settings\xE2\x80\xA6", Wait::Sensor);
  if (s.nvar) {
    lv_obj_t* gb = group_box(body);
    for (int i = 0; i < s.nvar; i++) {
      settings_row(gb, I_SLIDERS, C_ACCENT, s.var[i].k, s.var[i].v, i == s.nvar - 1, nullptr);   // read-only
    }
    if (s.total > s.nvar) {
      char t[80]; snprintf(t, sizeof(t), "%d more: its Console, \"sensor list %d\".", s.total - s.nvar, s.nvar);
      hint(body, t);
    }
    hint(body, "To change one: its Console (top right), e.g. \"sensor set <name> <value>\" or the sensor's own command.");
  } else if (s.listed && !_sen_pending) hint(body, "It has no settings of its own (\"sensor list\"). Its Console takes any command.");
  else if (!_sen_pending) hint(body, "Not read yet. Tap refresh.");

  if (usb) tab_bar(root, CydScreen::Sensor, 0);
  else tab_bar(root, CydScreen::Contacts, totalUnread());
}
