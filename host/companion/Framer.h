// Companion serial framing. The decoder resyncs on garbage (ESP32 boot ROM text, a debug log line)
// by hunting for the next '>' and rejecting impossible lengths.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include "Protocol.h"

namespace meshsyd {

class FrameDecoder {
public:
  using Handler = std::function<void(const uint8_t* data, size_t len)>;
  explicit FrameDecoder(Handler h) : _h(std::move(h)) {}
  void feed(const uint8_t* data, size_t len);
  size_t droppedBytes() const { return _dropped; }
private:
  enum State { IDLE, LEN1, LEN2, BODY } _st = IDLE;
  size_t _need = 0, _dropped = 0;
  std::vector<uint8_t> _buf;
  Handler _h;
};

// Wraps one payload for sending to the node.
std::vector<uint8_t> encodeFrame(const uint8_t* payload, size_t len);

}  // namespace meshsyd
