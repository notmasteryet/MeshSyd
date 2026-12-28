#include "TcpSocket.h"
#include <cstdlib>
#ifndef ESP_PLATFORM   // (the firmware's MQTT feed uses only the socket)
#include "SerialPort.h"
#endif
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#ifdef ESP_PLATFORM   // lwIP
#include <sys/poll.h>
#define gai_strerror(rc) "server not found"
#else
#include <poll.h>
#endif
#include <sys/socket.h>
#include <unistd.h>

namespace meshsyd {

bool TcpSocket::open(const std::string& host, int port, std::string* err, int timeout_ms) {
  close();
  addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  int rc = getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res);
  if (rc != 0) { if (err) *err = host + ": " + gai_strerror(rc); return false; }
  std::string last = "no address";
  for (addrinfo* a = res; a; a = a->ai_next) {
    int fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0) { last = strerror(errno); continue; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    int r = ::connect(fd, a->ai_addr, a->ai_addrlen);
    if (r < 0 && errno == EINPROGRESS) {
      pollfd p{ fd, POLLOUT, 0 };
      r = ::poll(&p, 1, timeout_ms) == 1 ? 0 : -1;
      int soerr = r == 0 ? 0 : ETIMEDOUT; socklen_t sl = sizeof(soerr);
      if (r == 0) getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
      if (soerr) { errno = soerr; r = -1; }
    }
    if (r == 0) {
      int one = 1;
      setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifdef SO_NOSIGPIPE
      setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
      _fd = fd;
      break;
    }
    last = strerror(errno);
    ::close(fd);
  }
  freeaddrinfo(res);
  if (_fd < 0 && err) *err = host + ":" + std::to_string(port) + ": " + last;
  return _fd >= 0;
}

void TcpSocket::close() {
  if (_fd >= 0) { ::close(_fd); _fd = -1; }
}

bool TcpSocket::write(const uint8_t* data, size_t len) {
  while (len > 0 && _fd >= 0) {
#ifdef MSG_NOSIGNAL
    ssize_t n = ::send(_fd, data, len, MSG_NOSIGNAL);
#else
    ssize_t n = ::send(_fd, data, len, 0);
#endif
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

int TcpSocket::read(uint8_t* buf, size_t cap, int timeout_ms) {
  if (_fd < 0) return -1;
  pollfd p{ _fd, POLLIN, 0 };
  int r = ::poll(&p, 1, timeout_ms);
  if (r < 0) return errno == EINTR ? 0 : -1;
  if (r == 0) return 0;
  ssize_t n = ::recv(_fd, buf, cap, 0);   // data first, even if the peer already hung up
  if (n < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
  if (n == 0) return -1;                  // closed
  return int(n);
}

#ifndef ESP_PLATFORM
bool parseTcpTarget(const std::string& s, std::string& host, int& port) {
  std::string t = s.rfind("tcp:", 0) == 0 ? s.substr(4) : s;
  if (t.empty() || t[0] == '/' || t.find(':') == std::string::npos) return false;
  size_t c = t.rfind(':');
  host = t.substr(0, c);
  port = atoi(t.c_str() + c + 1);
  return !host.empty() && port > 0 && port < 65536;
}

Transport* openTransport(const std::string& target, std::string* err) {
  std::string host; int port = 0;
  if (parseTcpTarget(target, host, port)) {
    auto* t = new TcpSocket();
    if (t->open(host, port, err)) return t;
    delete t;
    return nullptr;
  }
  auto* s = new SerialPort();
  if (s->open(target, 115200, err)) return s;
  delete s;
  return nullptr;
}
#endif

}  // namespace meshsyd
