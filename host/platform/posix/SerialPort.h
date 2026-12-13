// POSIX serial transport (Linux, macOS). Opens the port raw 8N1 and keeps DTR/RTS deasserted:
// on boards with a CH340/CP210x auto-reset circuit (the CYD) asserting them reboots the ESP32.
#pragma once
#include <string>
#include "../../companion/Client.h"

namespace meshsyd {

class SerialPort : public Transport {
public:
  ~SerialPort() override { close(); }
  bool open(const std::string& path, int baud = 115200, std::string* err = nullptr);
  void close();
  bool isOpen() const { return _fd >= 0; }
  bool write(const uint8_t* data, size_t len) override;
  int read(uint8_t* buf, size_t cap, int timeout_ms) override;
  bool setDtr(bool on) override;
private:
  int _fd = -1;
};

}  // namespace meshsyd
