// MeshSyd core: a sensor node's settings and readings, for any MeshCore sensor firmware.
// Settings: the SensorManager's custom vars over the CLI (USB console, or a mesh login): "sensor list [start]"
// -> "N vars\nkey=value\n...[... next:i]" (160-byte pages), "sensor set <key> <value>" -> "ok".
// Readings: telemetry (Cayenne LPP). Over the mesh the usual request (no login needed if it shares it); on USB
// the optional CLI command "telemetry" -> "> <LPP hex>" (a convention of ours: stock firmware lacks it).
#include "meshsyd_ui.h"
#include "core.h"

bool UITask::rptSensor() const {
#ifdef MESHSYD_HOST
  return rptMode() && the_mesh.rptRole() == "sensor";
#else
  return false;
#endif
}

void UITask::sensorOpen() {
  const uint8_t* who = rptMode() ? the_mesh.selfPubKey() : _detail_pub;
  if (memcmp(_sen.pub, who, 6) != 0) { memset(&_sen, 0, sizeof(_sen)); memcpy(_sen.pub, who, 6); }
  if (!rptMode() && !isAdminFor(_detail_pub)) { adminOpen(CydScreen::Sensor); return; }   // login first: then here
  show(CydScreen::Sensor);
  if (!_sen_pending) sensorRefresh();
}

void UITask::sensorRefresh() {
  if (!rptMode()) sensorRead();   // the telemetry request runs beside the CLI (it has a tag of its own)
  _sen_fresh = true;   // (the old list stays on screen until the new one comes)
  sensorSend(1, "sensor list");
}

void UITask::sensorRead() {
  if (rptMode()) { if (!_sen.no_usb_telem) sensorSend(3, "telemetry"); return; }
  if (_tm_state != 1) requestTelemetry();
}

void UITask::sensorSet(const char* key, const char* value) {
  char cmd[80];
  snprintf(cmd, sizeof(cmd), "sensor set %s %s", key, value);
  sensorSend(2, cmd);
}

void UITask::sensorSend(uint8_t kind, const char* cmd) {
#ifdef MESHSYD_HOST
  if (rptMode()) {   // its console: the answer comes back at once
    busy(kind == 2 ? "Saving\xE2\x80\xA6" : "Asking\xE2\x80\xA6");
    std::string r;
    bool ok = the_mesh.console().run(cmd, &r, 4000);
    consoleAppend("> ", cmd);   // (the Console screen's log)
    consoleAppend("", !ok ? "(no answer)" : r.empty() ? "(done)" : r.c_str());
    _sen_pending = kind;
    sensorReply(ok ? r.c_str() : nullptr);
    return;
  }
#endif
  if (noLink()) return;
  if (stillWaiting(_sen_pending || _cli_pending, "the last reply")) return;   // CLI replies carry no tag
  uint32_t timeout = 0;
  if (the_mesh.uiSendCli(_admin_pub, cmd, timeout) == MSG_SEND_FAILED) { toast("Couldn't send it"); return; }
  _sen_pending = kind;
  _sen_deadline = millis() + (timeout ? timeout : 10000) + 4000;
  _dirty = true;
}

static bool hex_byte(const char* p, uint8_t* out) {
  auto h = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  int a = h(p[0]), b = a >= 0 ? h(p[1]) : -1;
  if (b < 0) return false;
  *out = uint8_t(a << 4 | b);
  return true;
}

void UITask::sensorReply(const char* text) {
  uint8_t kind = _sen_pending;
  _sen_pending = 0;
  _dirty = true;
  if (!kind) return;
  if (!text) { toast("No answer"); return; }
  if (kind == 1) {   // "N vars\nk=v\n...", maybe "... next:i"; "no custom var"; other firmware: an error
    if (!strncmp(text, "> ", 2)) text += 2;
    if (_sen_fresh) { _sen_fresh = false; _sen.nvar = 0; }
    _sen.listed = true;
    _sen.total = uint8_t(atoi(text) > 255 ? 255 : atoi(text));
    const char* p = strchr(text, '\n');
    if (!strstr(text, " vars") || !p) { if (rptMode()) sensorRead(); return; }   // none (or no such command)
    int next = -1;
    for (p++; *p; ) {
      const char* e = strchr(p, '\n'); if (!e) e = p + strlen(p);
      const char* eq = (const char*)memchr(p, '=', e - p);
      if (!strncmp(p, "... next:", 9)) next = atoi(p + 9);
      else if (eq && eq > p && _sen.nvar < CYD_SENSOR_VARS) {
        CydSensorVar& v = _sen.var[_sen.nvar++];
        snprintf(v.k, sizeof(v.k), "%.*s", (int)(eq - p), p);
        snprintf(v.v, sizeof(v.v), "%.*s", (int)(e - eq - 1), eq + 1);
      }
      p = *e ? e + 1 : e;
    }
    if (next > 0 && _sen.nvar < CYD_SENSOR_VARS) {
      char cmd[24]; snprintf(cmd, sizeof(cmd), "sensor list %d", next);
      sensorSend(1, cmd);
      return;
    }
    if (rptMode()) sensorRead();   // USB: the readings after the settings (one command at a time)
    return;
  }
  if (kind == 2) {   // "ok" or "can't find custom var"
    if (!strncmp(text, "ok", 2) || !strncmp(text, "OK", 2)) { toast("Saved"); _sen_fresh = true; sensorSend(1, "sensor list"); }
    else toast(text);
    return;
  }
  // kind 3, USB telemetry: "> 0174017302..." (LPP hex); "Unknown command" etc.: this firmware has none
  const char* h = !strncmp(text, "> ", 2) ? text + 2 : text;
  int n = 0;
  while (n < (int)sizeof(_tm_data) && hex_byte(h + 2 * n, &_tm_data[n])) n++;
  if (!n || h[2 * n] != 0) { _sen.no_usb_telem = true; return; }
  _tm_len = n;
  memcpy(_tm_pub, _sen.pub, 6);
  _tm_state = 2; _tm_rtt = 0; _tm_has_snr = false;
}
