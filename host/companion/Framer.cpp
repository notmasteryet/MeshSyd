#include "Framer.h"

namespace meshsyd {

void FrameDecoder::feed(const uint8_t* data, size_t len) {
  for (size_t k = 0; k < len; k++) {
    uint8_t c = data[k];
    switch (_st) {
      case IDLE:
        if (c == proto::FRAME_FROM_NODE) _st = LEN1; else _dropped++;
        break;
      case LEN1: _need = c; _st = LEN2; break;
      case LEN2:
        _need |= size_t(c) << 8;
        if (_need == 0 || _need > proto::MAX_FRAME + 64) { _dropped += 3; _st = IDLE; break; }  // not a frame
        _buf.clear(); _st = BODY;
        break;
      case BODY:
        _buf.push_back(c);
        if (_buf.size() == _need) { _st = IDLE; _h(_buf.data(), _buf.size()); }
        break;
    }
  }
}

std::vector<uint8_t> encodeFrame(const uint8_t* payload, size_t len) {
  std::vector<uint8_t> out;
  out.reserve(len + 3);
  out.push_back(proto::FRAME_TO_NODE);
  out.push_back(uint8_t(len & 0xFF));
  out.push_back(uint8_t(len >> 8));
  out.insert(out.end(), payload, payload + len);
  return out;
}

}  // namespace meshsyd
