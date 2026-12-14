// USB CDC-ACM serial in userspace (Linux usbdevfs), for systems with no USB-serial kernel driver
// (muOS on the Anbernic RG35XX handhelds). Finds the first USB device with a CDC data interface
// (ESP32-S3/C6 native USB, nRF52), claims it and streams its bulk endpoints. CH340/CP210x bridges
// (the CYD) are vendor class: not handled here.
#pragma once
#include <string>
#include "../../companion/Client.h"

namespace meshsyd {

class UsbCdcPort : public Transport {
public:
  ~UsbCdcPort() override { close(); }
  // Opens the first CDC-ACM device found. label: "usb 303a:1001" style; err: why not.
  bool open(std::string* label = nullptr, std::string* err = nullptr);
  void close();
  bool isOpen() const { return _fd >= 0; }
  bool write(const uint8_t* data, size_t len) override;
  int read(uint8_t* buf, size_t cap, int timeout_ms) override;
  bool setDtr(bool on) override;
private:
  bool lineState(bool dtr);
  int _fd = -1;
  unsigned char _ep_in = 0, _ep_out = 0;
  int _data_if = -1, _comm_if = -1;
  static const int kUrbs = 8;
  void* _urbs[kUrbs] = {};
  int _nurbs = 0;
  std::string _pending;   // bytes reaped but not yet read
};

}  // namespace meshsyd
