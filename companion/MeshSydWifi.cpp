// MeshSyd: this device's Wi-Fi, for the MQTT feed / observer and the clock (NTP). Client only: nothing listens on
// the network. Settings > Wi-Fi (ui/touch/Wifi.cpp); kept in /meshsyd_wifi.
#ifdef MESHSYD_WIFI
#include <Arduino.h>
#include <SPIFFS.h>
#include <WiFi.h>
#include <esp_sntp.h>
#include <atomic>
#include "MyMesh.h"
#include "UITask.h"

static bool g_loaded = false, g_on = false, g_scanning = false, g_scanned = false;
static char g_ssid[33] = "", g_pass[65] = "";
static std::atomic<bool> g_up{false}, g_ntp{false}, g_is_on{false};   // read by the MQTT threads
static std::atomic<uint8_t> g_reason{0};                              // why the last attempt failed
static uint32_t g_try_ms = 0, g_wait = 15000;

static void save() {
  File f = SPIFFS.open("/meshsyd_wifi", "w");
  if (!f) return;
  f.printf("on=%d\nssid=%s\npass=%s\n", g_on ? 1 : 0, g_ssid, g_pass);
  f.close();
}

static void load() {
  g_loaded = true;
  WiFi.persistent(false);   // the name and password are kept here only
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t i) { g_reason = i.wifi_sta_disconnected.reason; }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  sntp_set_time_sync_notification_cb([](struct timeval*) { g_ntp = true; });
  File f = SPIFFS.open("/meshsyd_wifi", "r");
  if (!f) return;
  while (f.available()) {
    String l = f.readStringUntil('\n');
    if (l.startsWith("on=")) g_on = l[3] == '1';
    else if (l.startsWith("ssid=")) snprintf(g_ssid, sizeof(g_ssid), "%s", l.c_str() + 5);
    else if (l.startsWith("pass=")) snprintf(g_pass, sizeof(g_pass), "%s", l.c_str() + 5);
  }
  f.close();
}

static void connect() {
  g_reason = 0;
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(true);           // required next to Bluetooth
  WiFi.setAutoReconnect(false);  // retried below, slower and slower
  WiFi.begin(g_ssid, g_pass[0] ? g_pass : nullptr);
  g_try_ms = millis();
}

static void apply() {   // the settings changed
  g_up = false; g_is_on = g_on; g_wait = 15000;
  if (g_scanning) return;       // when the scan ends
  if (g_on && g_ssid[0]) { WiFi.disconnect(); connect(); }
  else if (WiFi.getMode() != WIFI_OFF) { WiFi.disconnect(true); WiFi.mode(WIFI_OFF); }
}

bool meshsyd_wifi_on() { return g_is_on; }
bool meshsyd_wifi_up() { return g_up; }
bool meshsyd_wifi_clock() { return g_ntp || the_mesh.clock_trusted; }
const char* meshsyd_wifi_ssid() { return g_ssid; }
bool meshsyd_wifi_has_password() { return g_pass[0]; }
void meshsyd_wifi_enable(bool on) { g_on = on; save(); apply(); }
void meshsyd_wifi_set(const char* ssid, const char* password) {
  if (ssid) snprintf(g_ssid, sizeof(g_ssid), "%s", ssid);
  if (password) snprintf(g_pass, sizeof(g_pass), "%s", password);
  save(); apply();
}

void meshsyd_wifi_status(char* buf, size_t n, bool brief) {
  uint8_t r = g_reason;
  if (!g_on) snprintf(buf, n, "Off");
  else if (!g_ssid[0]) snprintf(buf, n, "Choose a network");
  else if (g_up && brief) snprintf(buf, n, "%s", g_ssid);
  else if (g_up) snprintf(buf, n, "Connected \xC2\xB7 %s \xC2\xB7 %d dBm", WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
  else if (r == WIFI_REASON_NO_AP_FOUND) snprintf(buf, n, "Network not found");
  else if (r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || r == WIFI_REASON_HANDSHAKE_TIMEOUT)
    snprintf(buf, n, "Wrong password?");
  else snprintf(buf, n, "Connecting");
}

void meshsyd_wifi_scan() {
  if (g_scanning) return;
  WiFi.mode(WIFI_STA);
  if (!g_up) WiFi.disconnect();   // an attempt in progress would refuse the scan
  WiFi.scanDelete();
  g_scanning = WiFi.scanNetworks(true) != WIFI_SCAN_FAILED;
  g_scanned = !g_scanning;
}

int meshsyd_wifi_nets(WifiNet* out, int max) {
  if (g_scanning) return -1;
  int found = g_scanned ? WiFi.scanComplete() : 0, n = 0;
  for (int i = 0; i < found && n < max; i++) {   // (sorted by signal)
    String s = WiFi.SSID(i);
    bool dup = !s.length();
    for (int k = 0; k < n && !dup; k++) dup = s == out[k].ssid;
    if (dup) continue;
    snprintf(out[n].ssid, sizeof(out[n].ssid), "%s", s.c_str());
    out[n].rssi = WiFi.RSSI(i); out[n].open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    n++;
  }
  return n;
}

void meshsyd_wifi_loop() {
  static uint32_t next = 0;
  uint32_t now = millis();
  if (now < next) return;
  next = now + 250;
  if (!g_loaded) { load(); apply(); return; }
  if (g_ntp && !the_mesh.clock_trusted) the_mesh.clock_trusted = true;   // NTP sets the system clock, which is the node's
  if (g_scanning) {
    if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;
    g_scanning = false; g_scanned = true;
    if (!g_up) apply();
    return;
  }
  if (!g_on || !g_ssid[0]) return;
  bool up = WiFi.status() == WL_CONNECTED;
  if (up != g_up) {
    g_up = up;
    if (up) { g_wait = 15000; configTime(0, 0, "pool.ntp.org", "time.google.com"); }
    else g_try_ms = now;
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: Wi-Fi %s, heap %u internal %u\n", up ? "up" : "lost", ESP.getFreeHeap(), heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
#endif
  }
  if (!up && now - g_try_ms > g_wait) {
#ifdef MESH_DEBUG
    Serial.printf("MeshSyd: Wi-Fi not connected (reason %u), again\n", (unsigned)g_reason);
#endif
    uint8_t r = g_reason;
    WiFi.disconnect();
    connect();
    g_reason = r;   // keep showing why until it works
    if (g_wait < 120000) g_wait *= 2;
  }
}
#endif
