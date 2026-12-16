#pragma once
// MeshSyd: Bluetooth "stream mode", for a central that can't raise the MTU (Android 4.4 has no requestMtu: every
// notification is at most 20 bytes, and a companion frame is up to 176). The app opts in by writing the frame
// { 0xC2, 0x01 }; we answer { 0xC2, 0x01 } (stock firmware: an "unsupported command" error) and from then on, for
// this connection, both directions carry the USB serial stream ('<' / '>' len16 frame ...) in pieces of any size,
// 20 bytes here. Nothing changes for other apps: they never send 0xC2. See docs/PROTOCOL_EXTENSIONS.md.
// A wrapper around the board's BLE interface (no changes to MeshCore's).
#include <helpers/BaseSerialInterface.h>
#include <string.h>

#define MESHSYD_CMD_BLE_STREAM  0xC2
#define MESHSYD_BLE_PIECE       20     // ATT MTU 23 - 3

class MeshSydBleStream : public BaseSerialInterface {
  BaseSerialInterface& _in;
  bool _stream = false, _was_connected = false;
  uint8_t _out[640];  int _out_len = 0;                       // to send: '>' len16 frame ...
  uint8_t _inb[MAX_FRAME_SIZE + 3 + 64];  int _in_len = 0;    // received: '<' len16 frame ...

  void reset() { _stream = false; _out_len = _in_len = 0; }
  void pump() {   // hand pieces to the BLE interface while its queue takes them (it spaces the notifications)
    while (_out_len > 0) {
      int n = _out_len < MESHSYD_BLE_PIECE ? _out_len : MESHSYD_BLE_PIECE;
      if (_in.writeFrame(_out, n) == 0) break;
      memmove(_out, _out + n, _out_len - n);
      _out_len -= n;
    }
  }

public:
  explicit MeshSydBleStream(BaseSerialInterface& in) : _in(in) { }

  void enable() override { _in.enable(); }
  void disable() override { _in.disable(); reset(); }
  bool isEnabled() const override { return _in.isEnabled(); }
  bool isConnected() const override { return _in.isConnected(); }
  void loop() override { _in.loop(); }

  bool isWriteBusy() const override {
    return _stream ? _out_len > (int)sizeof(_out) - (MAX_FRAME_SIZE + 3) : _in.isWriteBusy();
  }

  size_t writeFrame(const uint8_t src[], size_t len) override {
    if (!_stream) return _in.writeFrame(src, len);
    if (len == 0 || len > MAX_FRAME_SIZE || _out_len + 3 + (int)len > (int)sizeof(_out)) return 0;
    _out[_out_len++] = '>';
    _out[_out_len++] = len & 0xFF;
    _out[_out_len++] = len >> 8;
    memcpy(_out + _out_len, src, len);
    _out_len += len;
    pump();
    return len;
  }

  size_t checkRecvFrame(uint8_t dest[]) override {
    bool c = _in.isConnected();
    if (_was_connected && !c) reset();   // a new connection starts in frame mode
    _was_connected = c;
    if (_stream) pump();

    uint8_t buf[MAX_FRAME_SIZE];
    size_t n = _in.checkRecvFrame(buf);   // (also sends the BLE interface's next queued notification)
    if (!_stream) {
      if (n == 2 && buf[0] == MESHSYD_CMD_BLE_STREAM && buf[1] == 0x01) {
        const uint8_t ack[2] = { MESHSYD_CMD_BLE_STREAM, 0x01 };
        _in.writeFrame(ack, 2);           // still a plain frame; everything after it is the stream
        _stream = true;
        _out_len = _in_len = 0;
        return 0;
      }
      if (n) memcpy(dest, buf, n);
      return n;
    }

    if (n) {
      if (_in_len + (int)n > (int)sizeof(_inb)) _in_len = 0;   // garbage: start over
      memcpy(_inb + _in_len, buf, n);
      _in_len += n;
    }
    // one frame out of the stream per call
    int i = 0;
    while (i < _in_len && _inb[i] != '<') i++;   // resync on the start byte
    if (i) { memmove(_inb, _inb + i, _in_len - i); _in_len -= i; }
    if (_in_len < 3) return 0;
    int len = _inb[1] | (_inb[2] << 8);
    if (len == 0 || len > MAX_FRAME_SIZE) { memmove(_inb, _inb + 1, --_in_len); return 0; }
    if (_in_len < 3 + len) return 0;
    memcpy(dest, _inb + 3, len);
    memmove(_inb, _inb + 3 + len, _in_len - 3 - len);
    _in_len -= 3 + len;
    return len;
  }
};
