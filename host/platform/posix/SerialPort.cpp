#include "SerialPort.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace meshsyd {

static speed_t toSpeed(int baud) {
  switch (baud) {
    case 9600: return B9600; case 19200: return B19200; case 38400: return B38400;
    case 57600: return B57600; case 230400: return B230400;
    default: return B115200;
  }
}

bool SerialPort::open(const std::string& path, int baud, std::string* err) {
  close();
  _fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
  if (_fd < 0) { if (err) *err = path + ": " + strerror(errno); return false; }
  // Drop DTR/RTS before anything else (and keep them low when the port closes: no HUPCL).
  int bits = TIOCM_DTR | TIOCM_RTS;
  ioctl(_fd, TIOCMBIC, &bits);
  termios tio{};
  if (tcgetattr(_fd, &tio) != 0) { if (err) *err = std::string("tcgetattr: ") + strerror(errno); close(); return false; }
  cfmakeraw(&tio);
  tio.c_cflag |= CLOCAL | CREAD;
  tio.c_cflag &= ~(CRTSCTS | HUPCL | CSTOPB | PARENB);
  tio.c_cc[VMIN] = 0;
  tio.c_cc[VTIME] = 0;
  cfsetispeed(&tio, toSpeed(baud));
  cfsetospeed(&tio, toSpeed(baud));
  if (tcsetattr(_fd, TCSANOW, &tio) != 0) { if (err) *err = std::string("tcsetattr: ") + strerror(errno); close(); return false; }
  ioctl(_fd, TIOCMBIC, &bits);
  tcflush(_fd, TCIOFLUSH);
  return true;
}

void SerialPort::close() {
  if (_fd >= 0) { ::close(_fd); _fd = -1; }
}

bool SerialPort::write(const uint8_t* data, size_t len) {
  while (len > 0 && _fd >= 0) {
    ssize_t n = ::write(_fd, data, len);
    if (n > 0) { data += n; len -= size_t(n); continue; }
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
      pollfd p{ _fd, POLLOUT, 0 };
      ::poll(&p, 1, 100);
      continue;
    }
    return false;
  }
  return len == 0;
}

bool SerialPort::setDtr(bool on) {   // DTR only: RTS stays low (with both, ESP32 auto-reset circuits reset)
  if (_fd < 0) return false;
  int bits = TIOCM_DTR;
  return ioctl(_fd, on ? TIOCMBIS : TIOCMBIC, &bits) == 0;
}

int SerialPort::read(uint8_t* buf, size_t cap, int timeout_ms) {
  if (_fd < 0) return -1;
  pollfd p{ _fd, POLLIN, 0 };
  int r = ::poll(&p, 1, timeout_ms);
  if (r < 0) return errno == EINTR ? 0 : -1;
  if (r == 0) return 0;
  if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) return -1;   // unplugged
  ssize_t n = ::read(_fd, buf, cap);
  if (n < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
  if (n == 0) return -1;   // EOF: device gone
  return int(n);
}

}  // namespace meshsyd
