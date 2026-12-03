// TCP transport: MeshCore WiFi companions (SerialWifiInterface, port 5000) use the same '<'/'>' framing
// as USB serial. Also how the Android emulator reaches host/tools/fake_node.py --tcp (10.0.2.2:5000).
#pragma once
#include <string>
#include "../../companion/Client.h"

namespace meshsyd {

class TcpSocket : public Transport {
public:
  ~TcpSocket() override { close(); }
  bool open(const std::string& host, int port, std::string* err = nullptr, int timeout_ms = 5000);
  void close();
  bool isOpen() const { return _fd >= 0; }
  bool write(const uint8_t* data, size_t len) override;
  int read(uint8_t* buf, size_t cap, int timeout_ms) override;
private:
  int _fd = -1;
};

// "tcp:host:port", "host:port" → true + host/port; a device path (/dev/...) → false.
bool parseTcpTarget(const std::string& s, std::string& host, int& port);

// Opens either transport by name; the returned object is owned by the caller.
Transport* openTransport(const std::string& target, std::string* err);

}  // namespace meshsyd
