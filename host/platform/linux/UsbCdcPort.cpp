// USB CDC-ACM in userspace over usbdevfs (see UsbCdcPort.h). Reads: a pool of bulk-IN URBs, reaped when
// the device fd polls writable (usbdevfs signals completed URBs that way). Writes: synchronous bulk-OUT.
#include "UsbCdcPort.h"
#ifdef __linux__
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/usbdevice_fs.h>

namespace meshsyd {

namespace {
const int kUrbLen = 512;
int g_trace = 40;   // log the first USB transfers' sizes (run.log): enough to see a link that never talks.
                    // Sizes only: frames carry messages and login passwords.
void trace(const char* dir, const uint8_t*, int n) {
  if (g_trace <= 0) return;
  g_trace--;
  fprintf(stderr, "usb %s %d bytes\n", dir, n);
}
struct Urb { usbdevfs_urb u; unsigned char buf[kUrbLen]; };

std::string readTrim(const std::string& path) {
  FILE* f = fopen(path.c_str(), "r");
  if (!f) return "";
  char b[64] = "";
  if (!fgets(b, sizeof(b), f)) b[0] = 0;
  fclose(f);
  std::string s = b;
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
  return s;
}
}  // namespace

bool UsbCdcPort::open(std::string* label, std::string* err) {
  close();
  const std::string base = "/sys/bus/usb/devices";
  DIR* d = opendir(base.c_str());
  if (!d) { if (err) *err = "no /sys/bus/usb"; return false; }
  std::string seen;
  while (dirent* e = readdir(d)) {
    std::string n = e->d_name;
    if (n[0] == '.' || n.find(':') != std::string::npos) continue;   // interfaces have a ':'
    std::string dir = base + "/" + n;
    std::string vid = readTrim(dir + "/idVendor"), pid = readTrim(dir + "/idProduct");
    if (vid.empty() || vid == "1d6b") continue;   // root hubs
    int bus = atoi(readTrim(dir + "/busnum").c_str()), dev = atoi(readTrim(dir + "/devnum").c_str());
    char path[64]; snprintf(path, sizeof(path), "/dev/bus/usb/%03d/%03d", bus, dev);
    int fd = ::open(path, O_RDWR);
    if (fd < 0) continue;
    unsigned char desc[2048];
    int len = int(::read(fd, desc, sizeof(desc)));   // device + configuration descriptors
    int cur_if = -1, cur_cls = -1, data_if = -1, comm_if = -1;
    unsigned char in = 0, out = 0;
    for (int i = 0; len > 0 && i + 2 <= len;) {
      int bl = desc[i], bt = desc[i + 1];
      if (bl < 2 || i + bl > len) break;
      if (bt == 0x04 && bl >= 9) {   // interface
        cur_if = desc[i + 2]; cur_cls = desc[i + 5];
        if (cur_cls == 0x02 && comm_if < 0) comm_if = cur_if;
      } else if (bt == 0x05 && bl >= 7 && cur_cls == 0x0A && (data_if < 0 || data_if == cur_if)) {   // CDC data: bulk endpoints
        unsigned char a = desc[i + 2];
        if ((desc[i + 3] & 3) == 2) { if (a & 0x80) in = a; else out = a; data_if = cur_if; }
      }
      i += bl;
    }
    seen += (seen.empty() ? "" : ", ") + vid + ":" + pid;
    if (!in || !out || data_if < 0) { ::close(fd); continue; }
    // no kernel driver should hold it on muOS; if one does, take the interfaces over
    for (int ifn : { comm_if, data_if }) {
      if (ifn < 0) continue;
      usbdevfs_ioctl dc{}; dc.ifno = ifn; dc.ioctl_code = USBDEVFS_DISCONNECT;
      ioctl(fd, USBDEVFS_IOCTL, &dc);
    }
    if (comm_if >= 0) { unsigned c = unsigned(comm_if); ioctl(fd, USBDEVFS_CLAIMINTERFACE, &c); }
    unsigned di = unsigned(data_if);
    if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &di) != 0) {
      if (err) *err = std::string("USB ") + vid + ":" + pid + ": cannot claim it (" + strerror(errno) + ")";
      ::close(fd); continue;
    }
    _fd = fd; _ep_in = in; _ep_out = out; _data_if = data_if; _comm_if = comm_if;
    // 115200 8N1 (ignored by native USB, needed by some bridges); DTR/RTS low, as the serial port does
    unsigned char lc[7] = { 0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08 };
    usbdevfs_ctrltransfer c{}; c.bRequestType = 0x21; c.bRequest = 0x20;
    c.wIndex = uint16_t(comm_if >= 0 ? comm_if : data_if); c.wLength = 7; c.timeout = 300; c.data = lc;
    ioctl(fd, USBDEVFS_CONTROL, &c);
    lineState(false);
    for (int k = 0; k < kUrbs; k++) {
      Urb* u = new Urb();
      memset(&u->u, 0, sizeof(u->u));
      u->u.type = USBDEVFS_URB_TYPE_BULK; u->u.endpoint = in; u->u.buffer = u->buf; u->u.buffer_length = kUrbLen;
      if (ioctl(fd, USBDEVFS_SUBMITURB, &u->u) < 0) { delete u; continue; }
      _urbs[_nurbs++] = u;
    }
    if (!_nurbs) { if (err) *err = "USB: cannot start reading"; close(); continue; }
    if (label) *label = "USB " + vid + ":" + pid;
    fprintf(stderr, "usb: %s:%s %s, comm if %d, data if %d, in %02x out %02x, %d reads queued\n",
            vid.c_str(), pid.c_str(), readTrim(dir + "/product").c_str(), comm_if, data_if, in, out, _nurbs);
    closedir(d);
    return true;
  }
  closedir(d);
  if (err && err->empty())
    *err = seen.empty() ? "no USB device: connect the node to the USB-C OTG port"
                        : "no USB serial (CDC-ACM) device among " + seen;
  return false;
}

void UsbCdcPort::close() {
  if (_fd < 0) return;
  for (int k = 0; k < _nurbs; k++) {
    Urb* u = static_cast<Urb*>(_urbs[k]);
    ioctl(_fd, USBDEVFS_DISCARDURB, &u->u);
  }
  for (int k = 0; k < _nurbs; k++) {   // discarded URBs still have to be reaped before freeing
    usbdevfs_urb* up = nullptr;
    if (ioctl(_fd, USBDEVFS_REAPURBNDELAY, &up) < 0) break;
  }
  for (int k = 0; k < _nurbs; k++) delete static_cast<Urb*>(_urbs[k]);
  _nurbs = 0;
  if (_data_if >= 0) { unsigned di = unsigned(_data_if); ioctl(_fd, USBDEVFS_RELEASEINTERFACE, &di); }
  if (_comm_if >= 0) { unsigned ci = unsigned(_comm_if); ioctl(_fd, USBDEVFS_RELEASEINTERFACE, &ci); }
  ::close(_fd);
  _fd = -1; _data_if = _comm_if = -1; _ep_in = _ep_out = 0;
  _pending.clear();
}

bool UsbCdcPort::lineState(bool dtr) {   // SET_CONTROL_LINE_STATE: DTR only, RTS low (ESP32 auto-reset)
  if (_fd < 0) return false;
  fprintf(stderr, "usb: DTR %s\n", dtr ? "on" : "off");
  usbdevfs_ctrltransfer c{}; c.bRequestType = 0x21; c.bRequest = 0x22; c.wValue = dtr ? 1 : 0;
  c.wIndex = uint16_t(_comm_if >= 0 ? _comm_if : _data_if); c.timeout = 300;
  return ioctl(_fd, USBDEVFS_CONTROL, &c) >= 0;
}

bool UsbCdcPort::setDtr(bool on) { return lineState(on); }

bool UsbCdcPort::write(const uint8_t* data, size_t len) {
  if (_fd < 0) return false;
  while (len > 0) {
    unsigned n = unsigned(len > 4096 ? 4096 : len);
    usbdevfs_bulktransfer bt{}; bt.ep = _ep_out; bt.len = n; bt.timeout = 1000; bt.data = const_cast<uint8_t*>(data);
    int r = ioctl(_fd, USBDEVFS_BULK, &bt);
    if (r < 0) fprintf(stderr, "usb write %u: %s\n", n, strerror(errno));
    else trace("out", data, r);
    if (r < 0) {
      if (errno == ENODEV || errno == ESHUTDOWN || errno == EPROTO || errno == EIO) close();
      return false;
    }
    data += r; len -= size_t(r);
  }
  return true;
}

int UsbCdcPort::read(uint8_t* buf, size_t cap, int timeout_ms) {
  if (_fd < 0) return -1;
  for (int pass = 0; pass < 2; pass++) {
    for (;;) {   // everything completed so far
      usbdevfs_urb* up = nullptr;
      if (ioctl(_fd, USBDEVFS_REAPURBNDELAY, &up) < 0) {
        if (errno == EAGAIN) break;
        close(); return -1;
      }
      Urb* u = reinterpret_cast<Urb*>(up);
      if (up->status != 0) fprintf(stderr, "usb read status %d\n", up->status);
      if (up->status == 0 && up->actual_length > 0) trace("in", u->buf, up->actual_length);
      if (up->status == 0 && up->actual_length > 0) _pending.append(reinterpret_cast<char*>(u->buf), size_t(up->actual_length));
      else if (up->status == -ENODEV || up->status == -ESHUTDOWN) { close(); return -1; }
      if (ioctl(_fd, USBDEVFS_SUBMITURB, &u->u) < 0 && errno == ENODEV) { close(); return -1; }
    }
    if (!_pending.empty() || pass == 1 || timeout_ms <= 0) break;
    pollfd p{ _fd, POLLOUT, 0 };
    if (poll(&p, 1, timeout_ms) < 0 && errno != EINTR) { close(); return -1; }
    if (p.revents & (POLLERR | POLLHUP)) { close(); return -1; }
  }
  size_t n = _pending.size() < cap ? _pending.size() : cap;
  memcpy(buf, _pending.data(), n);
  _pending.erase(0, n);
  return int(n);
}

}  // namespace meshsyd
#else   // not Linux: builds (desktop tests of the handheld UI), never finds a device
namespace meshsyd {
bool UsbCdcPort::open(std::string*, std::string* err) { if (err) *err = "USB: Linux only"; return false; }
void UsbCdcPort::close() {}
bool UsbCdcPort::lineState(bool) { return false; }
bool UsbCdcPort::setDtr(bool) { return false; }
bool UsbCdcPort::write(const uint8_t*, size_t) { return false; }
int UsbCdcPort::read(uint8_t*, size_t, int) { return -1; }
}  // namespace meshsyd
#endif
