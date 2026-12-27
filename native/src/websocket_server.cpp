// Minimal RFC 6455 WebSocket server for the firmware's fast binary upload
// path (CrossPointWebServer's /upload WebSocket on port HTTP+1). Implements the
// links2004/WebSockets server API subset the firmware calls: begin(), loop(),
// close(), onEvent(), sendTXT/sendBIN, clientIsConnected(), disconnect().
#include <WebSocketsServer.h>

#include <android/log.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#define WSLOG(...) __android_log_print(ANDROID_LOG_DEBUG, "CrossPointWS", __VA_ARGS__)
#define WSLOGW(...) __android_log_print(ANDROID_LOG_WARN, "CrossPointWS", __VA_ARGS__)

namespace {

std::string base64Encode(const uint8_t* data, size_t len) {
  static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t b0 = data[i];
    const uint32_t b1 = i + 1 < len ? data[i + 1] : 0;
    const uint32_t b2 = i + 2 < len ? data[i + 2] : 0;
    const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
    out.push_back(tbl[(triple >> 18) & 0x3F]);
    out.push_back(tbl[(triple >> 12) & 0x3F]);
    out.push_back(i + 1 < len ? tbl[(triple >> 6) & 0x3F] : '=');
    out.push_back(i + 2 < len ? tbl[triple & 0x3F] : '=');
  }
  return out;
}

// SHA-1 (only used for the Sec-WebSocket-Accept handshake value).
void sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
  auto rol = [](uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
  auto block = [&](const uint8_t b[64], uint32_t h[5]) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
      w[i] = (uint32_t(b[i * 4]) << 24) | (uint32_t(b[i * 4 + 1]) << 16) | (uint32_t(b[i * 4 + 2]) << 8) | b[i * 4 + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
      uint32_t f, k;
      if (i < 20) {
        f = (bb & c) | (~bb & d);
        k = 0x5A827999;
      } else if (i < 40) {
        f = bb ^ c ^ d;
        k = 0x6ED9EBA1;
      } else if (i < 60) {
        f = (bb & c) | (bb & d) | (c & d);
        k = 0x8F1BBCDC;
      } else {
        f = bb ^ c ^ d;
        k = 0xCA62C1D6;
      }
      const uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = rol(bb, 30);
      bb = a;
      a = t;
    }
    h[0] += a;
    h[1] += bb;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  };
  uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  std::vector<uint8_t> msg(data, data + len);
  const uint64_t bits = static_cast<uint64_t>(len) * 8;
  msg.push_back(0x80);
  while (msg.size() % 64 != 56) msg.push_back(0);
  for (int i = 7; i >= 0; i--) msg.push_back(static_cast<uint8_t>(bits >> (i * 8)));
  for (size_t off = 0; off < msg.size(); off += 64) block(msg.data() + off, h);
  for (int j = 0; j < 5; j++) {
    out[j * 4] = static_cast<uint8_t>(h[j] >> 24);
    out[j * 4 + 1] = static_cast<uint8_t>(h[j] >> 16);
    out[j * 4 + 2] = static_cast<uint8_t>(h[j] >> 8);
    out[j * 4 + 3] = static_cast<uint8_t>(h[j]);
  }
}

std::string lowerCopy(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trimCopy(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) b++;
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) e--;
  return s.substr(b, e - b);
}

struct Client {
  bool used = false;
  int fd = -1;
  bool handshaken = false;
  bool closeAfterFlush = false;
  std::string rx;
  std::string tx;
  // fragment reassembly
  bool inFragment = false;
  uint8_t fragmentOpcode = 0;
  std::vector<uint8_t> fragment;
};

bool sendAll(int fd, const char* data, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    const ssize_t n = ::send(fd, data + sent, len - sent, MSG_NOSIGNAL);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      return false;
    }
    sent += static_cast<size_t>(n);
  }
  return true;
}

std::string buildFrame(uint8_t opcode, const uint8_t* payload, size_t len) {
  std::string f;
  f.push_back(static_cast<char>(0x80 | (opcode & 0x0F)));
  if (len < 126) {
    f.push_back(static_cast<char>(len));
  } else if (len <= 0xFFFF) {
    f.push_back(126);
    f.push_back(static_cast<char>((len >> 8) & 0xFF));
    f.push_back(static_cast<char>(len & 0xFF));
  } else {
    f.push_back(127);
    for (int i = 7; i >= 0; i--) f.push_back(static_cast<char>((static_cast<uint64_t>(len) >> (i * 8)) & 0xFF));
  }
  if (payload && len) f.append(reinterpret_cast<const char*>(payload), len);
  return f;
}

}  // namespace

struct WebSocketsServer::Impl {
  int listenFd = -1;
  Client clients[WEBSOCKETS_SERVER_CLIENT_MAX];
  uint16_t port = 0;
};

WebSocketsServer::WebSocketsServer(uint16_t port, const String&, const String&) : _requestedPort(port) {}

WebSocketsServer::~WebSocketsServer() { close(); }

void WebSocketsServer::begin() {
  close();
  _impl = new Impl();
  auto tryBind = [](uint16_t p) -> int {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(p);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      WSLOGW("bind port %u failed: %s", static_cast<unsigned>(p), std::strerror(errno));
      ::close(fd);
      return -1;
    }
    if (::listen(fd, 4) != 0) {
      ::close(fd);
      return -1;
    }
    const int flags = ::fcntl(fd, F_GETFL, 0);
    ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
  };
  int fd = tryBind(_requestedPort);
  uint16_t bound = _requestedPort;
  if (fd < 0 && _requestedPort < 1024) {
    // Android apps cannot bind privileged ports: mirror the HTTP server's
    // fallback (80 -> 8080, so 81 -> 8081; the web UI uses HTTP_PORT + 1).
    const uint16_t alt = static_cast<uint16_t>(8000 + _requestedPort);
    fd = tryBind(alt);
    if (fd >= 0) {
      bound = alt;
      WSLOGW("port %u unavailable, WebSocket server listening on %u instead", static_cast<unsigned>(_requestedPort),
             static_cast<unsigned>(alt));
    }
  }
  _impl->listenFd = fd;
  _impl->port = bound;
  _boundPort = fd >= 0 ? bound : 0;
  if (fd < 0) WSLOGW("WebSocket server failed to start on port %u", static_cast<unsigned>(_requestedPort));
  else WSLOG("WebSocket server listening on port %u", static_cast<unsigned>(bound));
}

void WebSocketsServer::close() {
  if (!_impl) return;
  for (auto& c : _impl->clients) {
    if (c.used && c.fd >= 0) {
      ::close(c.fd);
      c.fd = -1;
      c.used = false;
    }
  }
  if (_impl->listenFd >= 0) ::close(_impl->listenFd);
  delete _impl;
  _impl = nullptr;
  _boundPort = 0;
}

bool WebSocketsServer::clientIsConnected(uint8_t num) const {
  return _impl && num < WEBSOCKETS_SERVER_CLIENT_MAX && _impl->clients[num].used &&
         _impl->clients[num].handshaken;
}

void WebSocketsServer::disconnect(uint8_t num) {
  if (!_impl || num >= WEBSOCKETS_SERVER_CLIENT_MAX) return;
  Client& c = _impl->clients[num];
  if (!c.used) return;
  c.closeAfterFlush = true;
}

void WebSocketsServer::sendTXT(uint8_t num, const char* payload) {
  if (!_impl || num >= WEBSOCKETS_SERVER_CLIENT_MAX || !payload) return;
  Client& c = _impl->clients[num];
  if (!c.used || !c.handshaken) return;
  const std::string f = buildFrame(0x1, reinterpret_cast<const uint8_t*>(payload), std::strlen(payload));
  if (!sendAll(c.fd, f.data(), f.size())) c.closeAfterFlush = true;
}

void WebSocketsServer::sendTXT(uint8_t num, const uint8_t* payload, size_t length) {
  if (!_impl || num >= WEBSOCKETS_SERVER_CLIENT_MAX) return;
  Client& c = _impl->clients[num];
  if (!c.used || !c.handshaken) return;
  const std::string f = buildFrame(0x1, payload, length);
  if (!sendAll(c.fd, f.data(), f.size())) c.closeAfterFlush = true;
}

void WebSocketsServer::sendBIN(uint8_t num, const uint8_t* payload, size_t length) {
  if (!_impl || num >= WEBSOCKETS_SERVER_CLIENT_MAX) return;
  Client& c = _impl->clients[num];
  if (!c.used || !c.handshaken) return;
  const std::string f = buildFrame(0x2, payload, length);
  if (!sendAll(c.fd, f.data(), f.size())) c.closeAfterFlush = true;
}

void WebSocketsServer::loop() {
  if (!_impl || _impl->listenFd < 0) return;

  // ---- accept new connections
  while (true) {
    sockaddr_in cli {};
    socklen_t cliLen = sizeof(cli);
    const int cfd = ::accept(_impl->listenFd, reinterpret_cast<sockaddr*>(&cli), &cliLen);
    if (cfd < 0) break;
    int slot = -1;
    for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++) {
      if (!_impl->clients[i].used) {
        slot = i;
        break;
      }
    }
    if (slot < 0) {
      ::close(cfd);
      continue;
    }
    int one = 1;
    setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    const int flags = ::fcntl(cfd, F_GETFL, 0);
    ::fcntl(cfd, F_SETFL, flags | O_NONBLOCK);
    Client& c = _impl->clients[slot];
    c = Client();
    c.used = true;
    c.fd = cfd;
    WSLOG("client %d accepted", slot);
  }

  // ---- service clients
  for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++) {
    Client& c = _impl->clients[i];
    if (!c.used) continue;
    const uint8_t num = static_cast<uint8_t>(i);

    // Read whatever is available.
    char buf[4096];
    while (true) {
      const ssize_t n = ::recv(c.fd, buf, sizeof(buf), 0);
      if (n > 0) {
        c.rx.append(buf, static_cast<size_t>(n));
        continue;
      }
      if (n == 0) {
        c.closeAfterFlush = true;
        break;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) break;
      if (errno == EINTR) continue;
      c.closeAfterFlush = true;
      break;
    }

    // Handshake.
    if (!c.handshaken) {
      const size_t end = c.rx.find("\r\n\r\n");
      if (end == std::string::npos) {
        if (c.closeAfterFlush || c.rx.size() > 8192) {
          ::close(c.fd);
          c.used = false;
          c.fd = -1;
        }
        continue;
      }
      const std::string head = c.rx.substr(0, end);
      c.rx.erase(0, end + 4);
      std::string key;
      size_t p = 0;
      const size_t lineEnd = head.find("\r\n");
      while (p < head.size()) {
        size_t next = head.find("\r\n", p);
        if (next == std::string::npos) next = head.size();
        const std::string line = head.substr(p, next - p);
        const size_t colon = line.find(':');
        if (colon != std::string::npos) {
          const std::string name = lowerCopy(trimCopy(line.substr(0, colon)));
          if (name == "sec-websocket-key") key = trimCopy(line.substr(colon + 1));
        }
        if (next >= head.size()) break;
        p = next + 2;
      }
      if (key.empty()) {
        const std::string resp = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n";
        sendAll(c.fd, resp.data(), resp.size());
        c.closeAfterFlush = true;
        continue;
      }
      const std::string magic = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
      uint8_t digest[20];
      sha1(reinterpret_cast<const uint8_t*>(magic.data()), magic.size(), digest);
      const std::string accept = base64Encode(digest, 20);
      const std::string resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                               "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
      if (!sendAll(c.fd, resp.data(), resp.size())) {
        c.closeAfterFlush = true;
        continue;
      }
      c.handshaken = true;
      WSLOG("client %u handshake done", num);
      if (_cb) _cb(num, WStype_CONNECTED, reinterpret_cast<uint8_t*>(const_cast<char*>("")), 0);
    }

    // Frames.
    while (c.handshaken && c.rx.size() >= 2) {
      const uint8_t* d = reinterpret_cast<const uint8_t*>(c.rx.data());
      const bool fin = (d[0] & 0x80) != 0;
      const uint8_t opcode = d[0] & 0x0F;
      const bool masked = (d[1] & 0x80) != 0;
      uint64_t plen = d[1] & 0x7F;
      size_t hdr = 2;
      if (plen == 126) {
        if (c.rx.size() < 4) break;
        plen = (static_cast<uint64_t>(d[2]) << 8) | d[3];
        hdr = 4;
      } else if (plen == 127) {
        if (c.rx.size() < 10) break;
        plen = 0;
        for (int k = 0; k < 8; k++) plen = (plen << 8) | d[2 + k];
        hdr = 10;
      }
      const size_t maskLen = masked ? 4 : 0;
      if (c.rx.size() < hdr + maskLen + plen) break;
      const uint8_t* mask = masked ? d + hdr : nullptr;
      std::vector<uint8_t> payload(static_cast<size_t>(plen));
      if (plen) std::memcpy(payload.data(), d + hdr + maskLen, static_cast<size_t>(plen));
      if (mask) {
        for (size_t k = 0; k < payload.size(); k++) payload[k] ^= mask[k & 3];
      }
      c.rx.erase(0, hdr + maskLen + static_cast<size_t>(plen));

      if (opcode == 0x8) {  // close
        const std::string f = buildFrame(0x8, nullptr, 0);
        sendAll(c.fd, f.data(), f.size());
        c.closeAfterFlush = true;
        break;
      }
      if (opcode == 0x9) {  // ping -> pong
        const std::string f = buildFrame(0xA, payload.data(), payload.size());
        sendAll(c.fd, f.data(), f.size());
        continue;
      }
      if (opcode == 0xA) continue;  // pong
      if (opcode == 0x1 || opcode == 0x2) {
        c.fragment.clear();
        c.fragmentOpcode = opcode;
        c.inFragment = !fin;
        if (fin) {
          if (_cb) {
            if (opcode == 0x1) {
              // Text payloads are NUL-terminated, as links2004/WebSockets does.
              std::vector<uint8_t> text = payload;
              text.push_back(0);
              _cb(num, WStype_TEXT, text.data(), payload.size());
            } else {
              _cb(num, WStype_BIN, payload.data(), payload.size());
            }
          }
        } else {
          c.fragment = payload;
        }
        continue;
      }
      if (opcode == 0x0 && c.inFragment) {
        c.fragment.insert(c.fragment.end(), payload.begin(), payload.end());
        if (fin) {
          c.inFragment = false;
          if (_cb) {
            if (c.fragmentOpcode == 0x1) {
              std::vector<uint8_t> text = c.fragment;
              text.push_back(0);
              _cb(num, WStype_TEXT, text.data(), c.fragment.size());
            } else {
              _cb(num, WStype_BIN, c.fragment.data(), c.fragment.size());
            }
          }
          c.fragment.clear();
        }
      }
    }

    if (c.closeAfterFlush) {
      WSLOG("client %u disconnected", num);
      ::close(c.fd);
      c.used = false;
      c.fd = -1;
      if (_cb) _cb(num, WStype_DISCONNECTED, reinterpret_cast<uint8_t*>(const_cast<char*>("")), 0);
    }
  }
}
