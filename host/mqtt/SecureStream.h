// Secure MQTT transports for the feed (host builds): TLS (mbedTLS) over TCP, and an MQTT-over-WebSocket client
// (RFC 6455, subprotocol "mqtt") over TCP or TLS. Both are meshsyd::Transport (write / read with a timeout),
// so MqttFeed talks MQTT the same way over any of them.
#pragma once
#include <memory>
#include <string>
#include <vector>
#include "TcpSocket.h"

namespace meshsyd {

// TLS client over a connected TcpSocket. The certificate is checked against the system's trusted roots
// (macOS/Linux bundle files, Android's cacerts folder) plus the Let's Encrypt roots built in.
class TlsSocket : public Transport {
public:
  TlsSocket();
  ~TlsSocket() override;
  // host: for SNI and the certificate name check
  bool open(const std::string& host, int port, std::string* err, int timeout_ms);
  bool write(const uint8_t* data, size_t len) override;
  int read(uint8_t* buf, size_t cap, int timeout_ms) override;
private:
  struct Impl;
  std::unique_ptr<Impl> _p;
};

// WebSocket client: binary frames carry the MQTT bytes. 'under' is owned.
class WsStream : public Transport {
public:
  explicit WsStream(Transport* under) : _u(under) {}
  ~WsStream() override { delete _u; }
  bool handshake(const std::string& host, const std::string& path, std::string* err, int timeout_ms);
  bool write(const uint8_t* data, size_t len) override;
  int read(uint8_t* buf, size_t cap, int timeout_ms) override;
private:
  bool sendFrame(uint8_t opcode, const uint8_t* data, size_t len);
  Transport* _u;
  std::vector<uint8_t> _raw, _data;   // received, not yet parsed / payload not yet returned
  bool _closed = false;
};

// "wss://host[:port][/path]" (443, /mqtt), "ws://..." (80), "mqtts://host[:port]" (8883),
// "mqtt://host[:port]" or "host[:port]" (1883). Returns the connected transport, or nullptr + err.
Transport* openFeedTransport(const std::string& url, std::string* err, int timeout_ms);

}  // namespace meshsyd
