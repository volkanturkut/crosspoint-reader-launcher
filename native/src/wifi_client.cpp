// POSIX socket backing for the Android WiFiClient / NetworkClient shim.
#include <WiFiClient.h>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <mutex>

struct WiFiClientState {
  int fd = -1;
  bool connected = false;
  std::mutex m;

  void closeLocked() {
    if (fd >= 0) {
      ::shutdown(fd, SHUT_RDWR);
      ::close(fd);
    }
    fd = -1;
    connected = false;
  }
  ~WiFiClientState() { closeLocked(); }
};

WiFiClient::WiFiClient() : st_(std::make_shared<WiFiClientState>()) {}

WiFiClient WiFiClient::fromSocket(int fd) {
  WiFiClient c;
  c.st_->fd = fd;
  c.st_->connected = fd >= 0;
  return c;
}

int WiFiClient::fd() const { return st_ ? st_->fd : -1; }

int WiFiClient::connect(IPAddress ip, uint16_t port) { return connect(ip.toString().c_str(), port); }

int WiFiClient::connect(const char* host, uint16_t port) {
  if (!host || !*host) return 0;
  stop();
  struct addrinfo hints {};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  char portStr[8];
  std::snprintf(portStr, sizeof(portStr), "%u", static_cast<unsigned>(port));
  struct addrinfo* res = nullptr;
  if (getaddrinfo(host, portStr, &hints, &res) != 0 || !res) return 0;
  int fd = -1;
  for (struct addrinfo* ai = res; ai; ai = ai->ai_next) {
    fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) continue;
    // Bounded blocking connect (10 s) so a dead peer cannot hang the caller.
    struct timeval tv {10, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    if (::connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
    ::close(fd);
    fd = -1;
  }
  freeaddrinfo(res);
  if (fd < 0) return 0;
  int one = 1;
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  {
    const unsigned long ms = _timeoutMs ? _timeoutMs : 10000;
    struct timeval tv {static_cast<time_t>(ms / 1000), static_cast<suseconds_t>((ms % 1000) * 1000)};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  }
  std::lock_guard<std::mutex> lock(st_->m);
  st_->fd = fd;
  st_->connected = true;
  return 1;
}

void WiFiClient::setTimeout(unsigned long timeoutMs) {
  _timeoutMs = timeoutMs;
  if (!st_) return;
  std::lock_guard<std::mutex> lock(st_->m);
  if (st_->fd >= 0) {
    struct timeval tv {static_cast<time_t>(timeoutMs / 1000), static_cast<suseconds_t>((timeoutMs % 1000) * 1000)};
    setsockopt(st_->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(st_->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  }
}

void WiFiClient::stop() {
  if (!st_) return;
  std::lock_guard<std::mutex> lock(st_->m);
  st_->closeLocked();
}

void WiFiClient::clear() {
  // Drops any buffered/unread bytes and closes the socket.
  stop();
  st_ = std::make_shared<WiFiClientState>();
}

uint8_t WiFiClient::connected() {
  if (!st_) return 0;
  std::lock_guard<std::mutex> lock(st_->m);
  if (!st_->connected || st_->fd < 0) return 0;
  // A peer that closed the connection shows up as POLLIN with a zero-length read.
  struct pollfd p {st_->fd, POLLIN, 0};
  const int r = ::poll(&p, 1, 0);
  if (r > 0 && (p.revents & (POLLHUP | POLLERR | POLLNVAL))) {
    st_->closeLocked();
    return 0;
  }
  return st_->connected ? 1 : 0;
}

int WiFiClient::available() {
  if (!st_) return 0;
  std::lock_guard<std::mutex> lock(st_->m);
  if (st_->fd < 0) return 0;
  struct pollfd p {st_->fd, POLLIN, 0};
  const int r = ::poll(&p, 1, 0);
  if (r <= 0) return 0;
  char c;
  const ssize_t n = ::recv(st_->fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
  return n > 0 ? static_cast<int>(n) : 0;
}

int WiFiClient::read() {
  uint8_t b;
  return read(&b, 1) == 1 ? b : -1;
}

int WiFiClient::read(uint8_t* buf, size_t size) {
  if (!st_ || !buf || size == 0) return 0;
  std::lock_guard<std::mutex> lock(st_->m);
  if (st_->fd < 0) return -1;
  const ssize_t n = ::recv(st_->fd, buf, size, 0);
  if (n <= 0) {
    if (n == 0) st_->closeLocked();
    return n < 0 ? -1 : 0;
  }
  return static_cast<int>(n);
}

int WiFiClient::peek() {
  if (!st_) return -1;
  std::lock_guard<std::mutex> lock(st_->m);
  if (st_->fd < 0) return -1;
  char c;
  const ssize_t n = ::recv(st_->fd, &c, 1, MSG_PEEK | MSG_DONTWAIT);
  return n > 0 ? static_cast<unsigned char>(c) : -1;
}

size_t WiFiClient::write(uint8_t b) { return write(&b, 1); }

size_t WiFiClient::write(const uint8_t* buf, size_t size) {
  if (!st_ || !buf || size == 0) return 0;
  std::lock_guard<std::mutex> lock(st_->m);
  if (st_->fd < 0) return 0;
  size_t sent = 0;
  while (sent < size) {
    const ssize_t n = ::send(st_->fd, buf + sent, size - sent, MSG_NOSIGNAL);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      st_->closeLocked();
      break;
    }
    sent += static_cast<size_t>(n);
  }
  return sent;
}
