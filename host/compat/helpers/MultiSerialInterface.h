// Host: "connected" = the companion link to the node is up. No Bluetooth on this side.
#pragma once
class MultiSerialInterface {
public:
  bool connected = false;
  bool isConnected() const { return connected; }
  bool isBluetoothEnabled() const { return false; }
  void enableBluetooth() {}
  void disableBluetooth() {}
};
