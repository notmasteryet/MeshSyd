#include <Arduino.h>
#include "target.h"
#include "MyMesh.h"

#define GPS_BAUD_WAIT_MS 5000

static const uint32_t BAUDS[] = { GPS_BAUD_RATE, 9600 };   // u-blox M10 (T-Deck Plus), L76K and older u-blox

uint32_t TDeckSensors::sentences() {   // valid ones so far
  char d[160]; _gps.formatDiagnostics(d, sizeof(d));
  const char* p = strstr(d, " ok:");
  return p ? strtoul(p + 4, nullptr, 10) : 0;
}

void TDeckSensors::loop() {
  _gps.loop();
  if (!_gps.isGpsOn()) { _since = 0; _tries = 0; return; }
  if (clockSet() && !the_mesh.clock_trusted) {
    the_mesh.clock_trusted = true;
#ifdef MESH_DEBUG
    Serial.printf("T-Deck: clock set from GPS: %lu\n", (unsigned long)rtc_clock.getCurrentTime());
#endif
  }
  if (_found) return;
  uint32_t now = millis();
  if (!_since) { _since = now ? now : 1; return; }
  if (now - _since < GPS_BAUD_WAIT_MS || _tries >= 4) return;
  if (sentences()) {
    _found = true;
#ifdef MESH_DEBUG
    Serial.printf("T-Deck: GPS found at %lu baud\n", (unsigned long)BAUDS[_tries % 2]);
#endif
    return;
  }
  if (++_tries < 4) Serial1.updateBaudRate(BAUDS[_tries % 2]);
  _since = now;
#ifdef MESH_DEBUG
  if (_tries == 4) Serial.println("T-Deck: no GPS found");
#endif
}

bool TDeckSensors::setSettingValue(const char* name, const char* value) {
  if (strcmp(name, "gps") != 0) return false;
  bool on = value[0] == '1';
  if (on != _gps.isGpsOn()) { _found = false; _since = 0; _tries = 0; _gps.setGpsOn(on); }
  return true;
}

bool TDeckSensors::querySensors(uint8_t perm, CayenneLPP& telemetry) {
  if (!(perm & TELEM_PERM_LOCATION) || !_gps.isGpsOn()) return false;
  LocationProvider::LastFix f = _gps.getLastFix();
  if (!f.valid || _gps.getLastFixAge() > FIX_MAX_AGE_S) return false;
  telemetry.addGPS(TELEM_CHANNEL_SELF, f.latitude / 1000000.f, f.longitude / 1000000.f, f.altitude / 1000.f);
  return true;
}

void TDeckSensors::status(char* buf, size_t n) {
  long sats = _gps.satellitesCount();
  if (!_gps.isGpsOn()) snprintf(buf, n, "Off");
  else if (!_found) snprintf(buf, n, _tries >= 4 ? "No GPS found" : "Starting");
  else snprintf(buf, n, "%s \xC2\xB7 %ld satellite%s", _gps.isValid() ? "Fix" : "Searching", sats, sats == 1 ? "" : "s");
}

// Settings > GPS
void meshsyd_gps_status(char* buf, size_t n) { sensors.status(buf, n); }
int meshsyd_gps_state() { return sensors.state(); }
void meshsyd_gps_toggle() {
  bool on = !sensors.getLocationProvider()->isGpsOn();
  sensors.setSettingValue("gps", on ? "1" : "0");
  the_mesh.getNodePrefs()->gps_enabled = on;
  the_mesh.savePrefs();
}
