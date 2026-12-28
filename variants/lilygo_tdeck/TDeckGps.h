// The T-Deck's GPS (T-Deck Plus: built in; T-Deck: a module on the Grove UART): the clock's source, and this node's
// position in telemetry replies. The position goes nowhere else: node_lat / node_lon (adverts, the app's "my location")
// are never set from it, unlike MeshCore's EnvironmentSensorManager.
#pragma once
#include <Arduino.h>
#include <helpers/SensorManager.h>
#include <helpers/sensors/MicroNMEALocationProvider.h>

class TDeckSensors : public SensorManager {
  MicroNMEALocationProvider& _gps;
  uint32_t _since = 0;       // on since / this baud rate since
  uint8_t  _tries = 0;       // baud rates tried
  bool     _found = false;   // valid NMEA seen
  uint32_t sentences();
public:
  static constexpr uint32_t FIX_MAX_AGE_S = 15 * 60;   // an older position isn't "here" any more
  explicit TDeckSensors(MicroNMEALocationProvider& gps) : _gps(gps) { }
  void loop() override;
  // telemetry: only to contacts allowed the location (the app's telemetry settings)
  bool querySensors(uint8_t requester_permissions, CayenneLPP& telemetry) override;
  // "gps" 0 / 1: a custom variable in the apps; MyMesh keeps it
  int getNumSettings() const override { return 1; }
  const char* getSettingName(int i) const override { return i == 0 ? "gps" : nullptr; }
  const char* getSettingValue(int i) const override { return i == 0 ? (_gps.isGpsOn() ? "1" : "0") : nullptr; }
  bool setSettingValue(const char* name, const char* value) override;
  LocationProvider* getLocationProvider() override { return &_gps; }
  bool isGPSDetected() const override { return _found; }
  bool clockSet() { return !_gps.waitingTimeSync(); }   // from the GPS, since the start
  int  state() { return !_gps.isGpsOn() || _tries >= 4 ? 0 : _gps.isValid() ? 2 : 1; }   // meshsyd_gps_state()
  void status(char* buf, size_t n);                     // "Off", "No GPS found", "Searching · 3 satellites", "Fix · 8 satellites"
};
