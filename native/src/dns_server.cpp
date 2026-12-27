// Captive-portal DNS responder (Arduino DNSServer API) on POSIX UDP sockets.
// Answers every A query with the AP's IP so connecting clients get the portal.
// On Android the bind to port 53 is refused for unprivileged apps, so the
// firmware's AP mode runs without captive portal detection (clients open the
// shown http://<ip>:8080/ URL directly).
#include <DNSServer.h>
#include <android/log.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <cstring>
#include <string>

#define DNSLOG(...) __android_log_print(ANDROID_LOG_DEBUG, "CrossPointDns", __VA_ARGS__)
#define DNSLOGW(...) __android_log_print(ANDROID_LOG_WARN, "CrossPointDns", __VA_ARGS__)

namespace {
std::string lowerCopy(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
}  // namespace

DNSServer::DNSServer() = default;
DNSServer::~DNSServer() { stop(); }

bool DNSServer::start(uint16_t port, const String& domainName, const IPAddress& resolvedIP) {
  stop();
  _port = port;
  _domainName = domainName;
  _resolvedIP = resolvedIP;
  const int fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) return false;
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in addr {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    DNSLOGW("bind UDP port %u failed: %s", static_cast<unsigned>(port), std::strerror(errno));
    ::close(fd);
    return false;
  }
  _sock = fd;
  DNSLOG("DNS server listening on UDP %u -> %s", static_cast<unsigned>(port), resolvedIP.toString().c_str());
  return true;
}

void DNSServer::stop() {
  if (_sock >= 0) {
    ::close(_sock);
    _sock = -1;
  }
}

void DNSServer::processNextRequest() {
  if (_sock < 0) return;
  for (int guard = 0; guard < 4; guard++) {
    struct pollfd pfd {_sock, POLLIN, 0};
    if (::poll(&pfd, 1, 0) <= 0) return;
    uint8_t buf[512];
    struct sockaddr_in from {};
    socklen_t fromLen = sizeof(from);
    const ssize_t n = ::recvfrom(_sock, buf, sizeof(buf), 0, reinterpret_cast<struct sockaddr*>(&from), &fromLen);
    if (n < 12) continue;

    // Find the end of the first question name.
    size_t off = 12;
    while (off < static_cast<size_t>(n) && buf[off] != 0) {
      if ((buf[off] & 0xC0) == 0xC0) {
        off += 2;
        break;
      }
      off += 1 + buf[off];
    }
    if (off >= static_cast<size_t>(n)) continue;
    if (buf[off] == 0) off += 1;
    if (off + 4 > static_cast<size_t>(n)) continue;
    const uint16_t qtype = static_cast<uint16_t>((buf[off] << 8) | buf[off + 1]);
    const size_t qEnd = off + 4;

    // Build the reply: echo the question, answer A (or NXDOMAIN for other types).
    uint8_t out[600];
    std::memcpy(out, buf, 12);
    out[2] = 0x81;  // QR + RD
    out[3] = (qtype == 1 || qtype == 255)
                 ? 0x80  // RA, NoError
                 : static_cast<uint8_t>(static_cast<uint8_t>(_errorReplyCode) & 0x0F);
    out[6] = 0;
    out[7] = 1;  // ANCOUNT = 1
    out[8] = out[9] = out[10] = out[11] = 0;
    std::memcpy(out + 12, buf + 12, qEnd - 12);
    size_t len = qEnd;
    if (qtype == 1 || qtype == 255) {
      out[len++] = 0xC0;
      out[len++] = 0x0C;  // pointer to question name
      out[len++] = 0x00;
      out[len++] = 0x01;  // A
      out[len++] = 0x00;
      out[len++] = 0x01;  // IN
      out[len++] = 0x00;
      out[len++] = 0x00;
      out[len++] = 0x00;
      out[len++] = 0x3C;  // TTL 60
      out[len++] = 0x00;
      out[len++] = 0x04;  // RDLENGTH
      out[len++] = _resolvedIP[0];
      out[len++] = _resolvedIP[1];
      out[len++] = _resolvedIP[2];
      out[len++] = _resolvedIP[3];
    }
    ::sendto(_sock, out, len, 0, reinterpret_cast<struct sockaddr*>(&from), fromLen);
  }
}
