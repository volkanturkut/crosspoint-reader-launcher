// Android implementation of the Arduino-ESP32 3.x WebServer API on POSIX
// sockets. This is the HTTP server behind the CrossPoint firmware's
// file-transfer web UI, WebDAV, settings API, font upload and plugin endpoints.
#include <ESPmDNS.h>
#include <WebServer.h>
#include <WiFiClient.h>

#include <android/log.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#define WSLOG(...) __android_log_print(ANDROID_LOG_DEBUG, "CrossPointWeb", __VA_ARGS__)
#define WSLOGW(...) __android_log_print(ANDROID_LOG_WARN, "CrossPointWeb", __VA_ARGS__)

namespace {

std::string trimCopy(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) b++;
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) e--;
  return s.substr(b, e - b);
}

std::string lowerCopy(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool iequals(const std::string& a, const char* b) {
  const size_t n = std::strlen(b);
  if (a.size() != n) return false;
  for (size_t i = 0; i < n; i++)
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  return true;
}

bool parseMethod(const std::string& m, HTTPMethod& out) {
  static const struct {
    const char* name;
    HTTPMethod method;
  } kMethods[] = {
      {"GET", HTTP_GET},       {"HEAD", HTTP_HEAD},         {"POST", HTTP_POST},       {"PUT", HTTP_PUT},
      {"PATCH", HTTP_PATCH},   {"DELETE", HTTP_DELETE},     {"OPTIONS", HTTP_OPTIONS}, {"PROPFIND", HTTP_PROPFIND},
      {"PROPPATCH", HTTP_PROPPATCH}, {"MKCOL", HTTP_MKCOL}, {"COPY", HTTP_COPY},       {"MOVE", HTTP_MOVE},
      {"LOCK", HTTP_LOCK},     {"UNLOCK", HTTP_UNLOCK},     {"TRACE", HTTP_TRACE},     {"CONNECT", HTTP_CONNECT},
      {"NOTIFY", HTTP_NOTIFY}, {"SUBSCRIBE", HTTP_SUBSCRIBE}, {"UNSUBSCRIBE", HTTP_UNSUBSCRIBE},
  };
  for (const auto& e : kMethods) {
    if (m == e.name) {
      out = e.method;
      return true;
    }
  }
  return false;
}

std::string headerParam(const std::string& headerValue, const char* key) {
  // Looks for key="value" or key=value in a Content-Disposition-style header.
  const std::string k = std::string(key) + "=";
  size_t pos = 0;
  while ((pos = headerValue.find(k, pos)) != std::string::npos) {
    // Must be at start or after ';' or space (so "filename" does not match "name").
    if (pos > 0) {
      const char prev = headerValue[pos - 1];
      if (prev != ';' && prev != ' ' && prev != '\t') {
        pos += k.size();
        continue;
      }
    }
    size_t v = pos + k.size();
    if (v < headerValue.size() && headerValue[v] == '"') {
      const size_t end = headerValue.find('"', v + 1);
      if (end == std::string::npos) return "";
      return headerValue.substr(v + 1, end - v - 1);
    }
    const size_t end = headerValue.find(';', v);
    return trimCopy(headerValue.substr(v, end == std::string::npos ? std::string::npos : end - v));
  }
  return "";
}

std::string multipartBoundary(const std::string& contentType) {
  const size_t b = contentType.find("boundary=");
  if (b == std::string::npos) return "";
  std::string v = contentType.substr(b + 9);
  const size_t semi = v.find(';');
  if (semi != std::string::npos) v.resize(semi);
  v = trimCopy(v);
  if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
  return v;
}

class FunctionRequestHandler : public RequestHandler {
 public:
  FunctionRequestHandler(WebServer::THandlerFunction fn, WebServer::THandlerFunction ufn, const String& uri,
                         HTTPMethod method)
      : _fn(std::move(fn)), _ufn(std::move(ufn)), _uri(uri), _method(method) {}
  bool canHandle(WebServer&, HTTPMethod method, const String& uri) override {
    return method == _method && uri == _uri;
  }
  bool canUpload(WebServer&, const String& uri) override { return static_cast<bool>(_ufn) && uri == _uri; }
  bool handle(WebServer&, HTTPMethod, const String&) override {
    if (_fn) _fn();
    return true;
  }
  void upload(WebServer&, const String&, HTTPUpload&) override {
    if (_ufn) _ufn();
  }

 private:
  WebServer::THandlerFunction _fn;
  WebServer::THandlerFunction _ufn;
  String _uri;
  HTTPMethod _method;
};

}  // namespace

// ---------------------------------------------------------------- Middleware
MiddlewareChain::~MiddlewareChain() {
  while (_root) {
    Middleware* next = _root->_next;
    delete _root;
    _root = next;
  }
}

void MiddlewareChain::addMiddleware(Middleware::Function fn) {
  addMiddleware(new MiddlewareFunction(std::move(fn)));
}

void MiddlewareChain::addMiddleware(Middleware* middleware) {
  if (!middleware) return;
  middleware->_next = nullptr;
  if (!_root) {
    _root = middleware;
    return;
  }
  Middleware* t = _root;
  while (t->_next) t = t->_next;
  t->_next = middleware;
}

bool MiddlewareChain::removeMiddleware(Middleware* middleware) {
  Middleware** pp = &_root;
  while (*pp) {
    if (*pp == middleware) {
      Middleware* dead = *pp;
      *pp = dead->_next;
      delete dead;
      return true;
    }
    pp = &(*pp)->_next;
  }
  return false;
}

bool MiddlewareChain::runChain(WebServer& server, Middleware::Callback finalizer) {
  std::function<bool(Middleware*)> run = [&](Middleware* m) -> bool {
    if (!m) return finalizer ? finalizer() : false;
    return m->run(server, [&run, m]() { return run(m->_next); });
  };
  return run(_root);
}

// ---------------------------------------------------------------- RequestHandler
RequestHandler::~RequestHandler() = default;

bool RequestHandler::process(WebServer& server, HTTPMethod requestMethod, String requestUri) {
  if (!canHandle(server, requestMethod, requestUri)) return false;
  return handle(server, requestMethod, requestUri);
}

// ---------------------------------------------------------------- socket reader
struct WebServer::Impl {
  int listenFd = -1;
  uint16_t port = 80;
  std::string rx;  // buffered, unread bytes from the client socket
  size_t rxPos = 0;
  size_t contentRemaining = 0;  // fixed-length body bytes not yet consumed
  bool reqChunked = false;
  size_t chunkRemaining = 0;
  bool chunkDone = false;
  bool haveBody = false;

  // Pushes lookahead bytes back in front of the unread socket buffer (the
  // multipart parser reads past a part delimiter to detect it).
  void unread(const std::string& s) {
    if (s.empty()) return;
    if (rxPos == 0) {
      rx.insert(0, s);
    } else {
      rx.insert(rxPos, s);
    }
  }

  void reset() {
    rx.clear();
    rxPos = 0;
    contentRemaining = 0;
    reqChunked = false;
    chunkRemaining = 0;
    chunkDone = false;
    haveBody = false;
  }

  bool fill(WiFiClient& c, int timeoutMs, size_t minBytes) {
    const int fd = c.fd();
    if (fd < 0) return false;
    const uint32_t start = millis();
    while (rx.size() - rxPos < minBytes) {
      if (rxPos > 0) {
        rx.erase(0, rxPos);
        rxPos = 0;
      }
      const int elapsed = static_cast<int>(millis() - start);
      const int left = timeoutMs - elapsed;
      if (left <= 0) return false;
      struct pollfd p {fd, POLLIN, 0};
      const int r = ::poll(&p, 1, left);
      if (r <= 0) return false;
      char buf[4096];
      const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
      if (n <= 0) return false;
      rx.append(buf, static_cast<size_t>(n));
    }
    return true;
  }

  bool readLine(WiFiClient& c, std::string& out, int timeoutMs) {
    while (true) {
      const size_t nl = rx.find("\r\n", rxPos);
      if (nl != std::string::npos) {
        out.assign(rx, rxPos, nl - rxPos);
        rxPos = nl + 2;
        return true;
      }
      if (rx.size() - rxPos > 16384) return false;
      if (!fill(c, timeoutMs, rx.size() - rxPos + 1)) return false;
    }
  }

  bool readExact(WiFiClient& c, char* dst, size_t n, int timeoutMs) {
    size_t got = 0;
    while (got < n) {
      const size_t avail = rx.size() - rxPos;
      if (avail == 0) {
        if (!fill(c, timeoutMs, 1)) return false;
        continue;
      }
      const size_t take = std::min(avail, n - got);
      std::memcpy(dst + got, rx.data() + rxPos, take);
      rxPos += take;
      got += take;
    }
    return true;
  }

  size_t readSome(WiFiClient& c, std::string& out, size_t max, int timeoutMs) {
    if (max == 0) return 0;
    if (rx.size() - rxPos == 0) {
      if (!fill(c, timeoutMs, 1)) return 0;
    }
    const size_t avail = rx.size() - rxPos;
    const size_t take = std::min(avail, max);
    out.append(rx, rxPos, take);
    rxPos += take;
    return take;
  }

  // Returns bytes read (<= max), 0 at end of body, (size_t)-1 on error/timeout.
  size_t readBody(WiFiClient& c, char* out, size_t max, int timeoutMs) {
    if (max == 0) return 0;
    if (reqChunked) {
      while (true) {
        if (chunkRemaining == 0) {
          if (chunkDone) return 0;
          std::string line;
          if (!readLine(c, line, timeoutMs)) return static_cast<size_t>(-1);
          const size_t sc = line.find(';');
          if (sc != std::string::npos) line.resize(sc);
          unsigned long v = 0;
          if (std::sscanf(line.c_str(), "%lx", &v) != 1) return static_cast<size_t>(-1);
          if (v == 0) {
            std::string h;
            while (readLine(c, h, timeoutMs) && !h.empty()) {
            }
            chunkDone = true;
            return 0;
          }
          chunkRemaining = static_cast<size_t>(v);
        }
        const size_t want = std::min(max, chunkRemaining);
        std::string tmp;
        const size_t got = readSome(c, tmp, want, timeoutMs);
        if (got == 0) return static_cast<size_t>(-1);
        std::memcpy(out, tmp.data(), got);
        chunkRemaining -= got;
        if (chunkRemaining == 0) {
          char crlf[2];
          if (!readExact(c, crlf, 2, timeoutMs)) return static_cast<size_t>(-1);
        }
        return got;
      }
    }
    if (contentRemaining == 0) return 0;
    const size_t want = std::min(max, contentRemaining);
    std::string tmp;
    const size_t got = readSome(c, tmp, want, timeoutMs);
    if (got == 0) return static_cast<size_t>(-1);
    std::memcpy(out, tmp.data(), got);
    contentRemaining -= got;
    return got;
  }
};

// ---------------------------------------------------------------- WebServer
WebServer::WebServer(int port) : _impl(std::make_unique<Impl>()) {
  _impl->port = static_cast<uint16_t>(port);
  _chain = new MiddlewareChain();
}

WebServer::~WebServer() {
  close();
  RequestHandler* h = _firstHandler;
  while (h) {
    RequestHandler* next = h->next();
    delete h;
    h = next;
  }
  _firstHandler = _lastHandler = nullptr;
  _clearResponseHeaders();
  _clearRequestArgs();
  delete _chain;
  _chain = nullptr;
}

void WebServer::begin() { begin(_impl->port); }

void WebServer::begin(uint16_t port) {
  close();
  _impl->port = port;
  auto tryBind = [&](uint16_t p) -> int {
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
  int fd = tryBind(port);
  if (fd < 0 && port < 1024) {
    // Android apps cannot bind privileged ports without root: fall back to an
    // unprivileged port (80 -> 8080) so the firmware's web UI stays reachable.
    const uint16_t alt = static_cast<uint16_t>(8000 + port);
    fd = tryBind(alt);
    if (fd >= 0) {
      _impl->port = alt;
      WSLOGW("port %u unavailable, listening on %u instead (http://<ip>:%u/)", static_cast<unsigned>(port),
             static_cast<unsigned>(alt), static_cast<unsigned>(alt));
    }
  }
  _impl->listenFd = fd;
  if (fd < 0) WSLOGW("web server failed to start");
  else WSLOG("web server listening on port %u", static_cast<unsigned>(_impl->port));
  // Let the mDNS responder advertise the port actually bound (8080 on Android).
  MDNSResponder::setHttpPort(fd >= 0 ? _impl->port : 0);
}

uint16_t WebServer::port() const { return _impl ? _impl->port : 0; }

void WebServer::close() {
  if (_impl && _impl->listenFd >= 0) {
    ::close(_impl->listenFd);
    _impl->listenFd = -1;
    MDNSResponder::setHttpPort(0);
  }
  _currentClient.stop();
  _currentStatus = HC_NONE;
}

void WebServer::stop() { close(); }

void WebServer::addHandler(RequestHandler* handler) {
  if (!handler) return;
  handler->next(nullptr);
  if (!_firstHandler) {
    _firstHandler = _lastHandler = handler;
  } else {
    _lastHandler->next(handler);
    _lastHandler = handler;
  }
}

void WebServer::onNotFound(THandlerFunction fn) { _notFoundHandler = std::move(fn); }
void WebServer::onFileUpload(THandlerFunction ufn) { _fileUploadHandler = std::move(ufn); }

WebServer& WebServer::addMiddleware(Middleware::Function fn) {
  _chain->addMiddleware(std::move(fn));
  return *this;
}
WebServer& WebServer::addMiddleware(Middleware* middleware) {
  _chain->addMiddleware(middleware);
  return *this;
}

RequestHandler& WebServer::on(const char* uri, HTTPMethod method, THandlerFunction fn) {
  return on(String(uri ? uri : ""), method, std::move(fn));
}
RequestHandler& WebServer::on(const char* uri, HTTPMethod method, THandlerFunction fn, THandlerFunction ufn) {
  return on(String(uri ? uri : ""), method, std::move(fn), std::move(ufn));
}
RequestHandler& WebServer::on(const String& uri, HTTPMethod method, THandlerFunction fn) {
  auto* h = new FunctionRequestHandler(std::move(fn), nullptr, uri, method);
  addHandler(h);
  return *h;
}
RequestHandler& WebServer::on(const String& uri, HTTPMethod method, THandlerFunction fn, THandlerFunction ufn) {
  auto* h = new FunctionRequestHandler(std::move(fn), std::move(ufn), uri, method);
  addHandler(h);
  return *h;
}

// ---------------------------------------------------------------- request state helpers
void WebServer::_clearRequestArgs() {
  if (_currentArgs) {
    delete[] _currentArgs;
    _currentArgs = nullptr;
  }
  _currentArgCount = 0;
  if (_postArgs) {
    delete[] _postArgs;
    _postArgs = nullptr;
  }
  _postArgsLen = 0;
}

void WebServer::_clearResponseHeaders() {
  RequestArgument* h = _responseHeaders;
  while (h) {
    RequestArgument* next = h->next;
    delete h;
    h = next;
  }
  _responseHeaders = nullptr;
  _responseHeaderCount = 0;
}

void WebServer::_addArg(RequestArgument*& arr, int& count, const String& key, const String& value) {
  auto* next = new RequestArgument[count + 1];
  for (int i = 0; i < count; i++) next[i] = arr[i];
  next[count].key = key;
  next[count].value = value;
  next[count].next = nullptr;
  delete[] arr;
  arr = next;
  count++;
}

String WebServer::arg(const String& name) const {
  for (int i = 0; i < _currentArgCount; i++)
    if (_currentArgs[i].key == name) return _currentArgs[i].value;
  for (int i = 0; i < _postArgsLen; i++)
    if (_postArgs[i].key == name) return _postArgs[i].value;
  return String();
}

String WebServer::arg(int i) const {
  if (i < 0 || i >= _currentArgCount) return String();
  return _currentArgs[i].value;
}

String WebServer::argName(int i) const {
  if (i < 0 || i >= _currentArgCount) return String();
  return _currentArgs[i].key;
}

int WebServer::args() const { return _currentArgCount; }

bool WebServer::hasArg(const String& name) const {
  for (int i = 0; i < _currentArgCount; i++)
    if (_currentArgs[i].key == name) return true;
  for (int i = 0; i < _postArgsLen; i++)
    if (_postArgs[i].key == name) return true;
  return false;
}

void WebServer::collectHeaders(const char* headerKeys[], size_t headerKeysCount) {
  _collectedHeaderNames.clear();
  for (size_t i = 0; i < headerKeysCount && headerKeys; i++) {
    if (headerKeys[i]) _collectedHeaderNames.push_back(String(lowerCopy(headerKeys[i]).c_str()));
  }
}

void WebServer::collectAllHeaders() { _collectedHeaderNames.clear(); }

int WebServer::_findHeader(const String& name) const {
  const std::string key = lowerCopy(name.str());
  for (size_t i = 0; i < _requestHeaders.size(); i++)
    if (_requestHeaders[i].first.str() == key) return static_cast<int>(i);
  return -1;
}

String WebServer::header(const String& name) const {
  const int i = _findHeader(name);
  return i >= 0 ? _requestHeaders[static_cast<size_t>(i)].second : String();
}

String WebServer::header(int i) const {
  if (i < 0 || i >= static_cast<int>(_collectedHeaderNames.size())) return String();
  return header(_collectedHeaderNames[static_cast<size_t>(i)]);
}

String WebServer::headerName(int i) const {
  if (i < 0 || i >= static_cast<int>(_collectedHeaderNames.size())) return String();
  return _collectedHeaderNames[static_cast<size_t>(i)];
}

int WebServer::headers() const { return static_cast<int>(_collectedHeaderNames.size()); }

bool WebServer::hasHeader(const String& name) const { return _findHeader(name) >= 0; }

String WebServer::urlDecode(const String& text) {
  std::string out;
  const std::string& in = text.str();
  out.reserve(in.size());
  for (size_t i = 0; i < in.size(); i++) {
    const char c = in[i];
    if (c == '+') {
      out.push_back(' ');
    } else if (c == '%' && i + 2 < in.size() && std::isxdigit(static_cast<unsigned char>(in[i + 1])) &&
               std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
      const char hex[3] = {in[i + 1], in[i + 2], 0};
      out.push_back(static_cast<char>(std::strtol(hex, nullptr, 16)));
      i += 2;
    } else {
      out.push_back(c);
    }
  }
  return String(out);
}

// ---------------------------------------------------------------- request parsing
void WebServer::_parseQueryArgs(const String& query) {
  const std::string q = query.str();
  size_t pos = 0;
  while (pos <= q.size()) {
    size_t amp = q.find('&', pos);
    if (amp == std::string::npos) amp = q.size();
    const std::string pair = q.substr(pos, amp - pos);
    if (!pair.empty()) {
      const size_t eq = pair.find('=');
      const String key = urlDecode(String(pair.substr(0, eq).c_str()));
      const String value = eq == std::string::npos ? String("") : urlDecode(String(pair.substr(eq + 1).c_str()));
      _addArg(_currentArgs, _currentArgCount, key, value);
    }
    pos = amp + 1;
  }
}

void WebServer::_parseUrlEncoded(const String& body, bool asPost) {
  const std::string q = body.str();
  size_t pos = 0;
  while (pos <= q.size()) {
    size_t amp = q.find('&', pos);
    if (amp == std::string::npos) amp = q.size();
    const std::string pair = q.substr(pos, amp - pos);
    if (!pair.empty()) {
      const size_t eq = pair.find('=');
      const String key = urlDecode(String(pair.substr(0, eq).c_str()));
      const String value = eq == std::string::npos ? String("") : urlDecode(String(pair.substr(eq + 1).c_str()));
      if (asPost)
        _addArg(_postArgs, _postArgsLen, key, value);
      else
        _addArg(_currentArgs, _currentArgCount, key, value);
    }
    pos = amp + 1;
  }
}

bool WebServer::_parseRequestHeader() {
  std::string line;
  if (!_impl->readLine(_currentClient, line, HTTP_MAX_DATA_WAIT)) return false;
  const size_t sp1 = line.find(' ');
  const size_t sp2 = line.rfind(' ');
  if (sp1 == std::string::npos || sp2 == std::string::npos || sp2 <= sp1) return false;
  const std::string methodStr = line.substr(0, sp1);
  const std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
  const std::string version = line.substr(sp2 + 1);
  HTTPMethod method = HTTP_ANY;
  if (!parseMethod(methodStr, method)) return false;
  _currentMethod = method;
  _currentVersion = (version == "HTTP/1.1") ? 1 : 0;
  const size_t q = target.find('?');
  const std::string path = q == std::string::npos ? target : target.substr(0, q);
  const std::string query = q == std::string::npos ? "" : target.substr(q + 1);
  _currentUri = urlDecode(String(path.c_str()));
  if (!query.empty()) _parseQueryArgs(String(query.c_str()));

  _requestHeaders.clear();
  while (true) {
    if (!_impl->readLine(_currentClient, line, HTTP_MAX_DATA_WAIT)) return false;
    if (line.empty()) break;
    const size_t colon = line.find(':');
    if (colon == std::string::npos) continue;
    const std::string name = lowerCopy(trimCopy(line.substr(0, colon)));
    const std::string value = trimCopy(line.substr(colon + 1));
    _requestHeaders.emplace_back(String(name.c_str()), String(value.c_str()));
    if (iequals(name, "Content-Length")) {
      _clientContentLength = std::atoi(value.c_str());
    } else if (iequals(name, "Content-Type")) {
      _contentType = String(value.c_str());
    } else if (iequals(name, "Host")) {
      _hostHeader = String(value.c_str());
    } else if (iequals(name, "Transfer-Encoding") && lowerCopy(value).find("chunked") != std::string::npos) {
      _impl->reqChunked = true;
    }
  }
  _impl->contentRemaining = _clientContentLength > 0 ? static_cast<size_t>(_clientContentLength) : 0;
  _impl->haveBody = _impl->reqChunked || _impl->contentRemaining > 0;
  if (_impl->haveBody) {
    // RFC 9110: clients that send "Expect: 100-continue" wait up to a second
    // for the interim response before transmitting the body (curl, some WebDAV
    // clients do this on larger uploads). Answer immediately.
    for (const auto& h : _requestHeaders) {
      if (iequals(h.first.str(), "Expect") && lowerCopy(h.second.str()).find("100-continue") != std::string::npos) {
        static const char kContinue[] = "HTTP/1.1 100 Continue\r\n\r\n";
        _currentClient.write(reinterpret_cast<const uint8_t*>(kContinue), sizeof(kContinue) - 1);
        break;
      }
    }
  }
  return true;
}

void WebServer::_parseMultipart(const String& boundaryStr) {
  const std::string boundary = boundaryStr.str();
  if (boundary.empty()) return;
  const std::string delim = "--" + boundary;
  const std::string bodyDelim = "\r\n--" + boundary;

  // Find the first boundary line (skip any preamble).
  std::string line;
  bool foundFirst = false;
  for (int i = 0; i < 64; i++) {
    if (!_impl->readLine(_currentClient, line, HTTP_MAX_POST_WAIT)) return;
    if (line == delim || line == delim + "--") {
      foundFirst = true;
      break;
    }
  }
  if (!foundFirst) return;

  while (true) {
    // ---- part headers
    std::string name, filename, type;
    bool headersDone = false;
    while (_impl->readLine(_currentClient, line, HTTP_MAX_POST_WAIT)) {
      if (line.empty()) {
        headersDone = true;
        break;
      }
      const size_t colon = line.find(':');
      if (colon == std::string::npos) continue;
      const std::string hn = lowerCopy(trimCopy(line.substr(0, colon)));
      const std::string hv = trimCopy(line.substr(colon + 1));
      if (hn == "content-disposition") {
        name = headerParam(hv, "name");
        filename = headerParam(hv, "filename");
      } else if (hn == "content-type") {
        type = hv;
      }
    }
    if (!headersDone) return;

    // ---- part data up to "\r\n--boundary"
    // `leftover` receives whatever was read past the delimiter (the tail
    // "\r\n" / "--" and the next part's headers); it must be pushed back into
    // the socket reader, otherwise the next part (e.g. the file part after the
    // "family" text field of /api/fonts/upload) starts misaligned.
    auto readDataUntilDelim = [&](const std::function<bool(const char*, size_t)>& sink,
                                  std::string& leftover) -> bool {
      leftover.clear();
      std::string pending;
      while (true) {
        // Keep enough lookahead that a delimiter split across reads is found.
        while (pending.size() < bodyDelim.size() + 1) {
          if (_impl->readSome(_currentClient, pending, 4096, HTTP_MAX_POST_WAIT) == 0) return false;
        }
        const size_t pos = pending.find(bodyDelim);
        if (pos == std::string::npos) {
          const size_t safe = pending.size() - bodyDelim.size();
          if (safe > 0) {
            if (!sink(pending.data(), safe)) return false;
            pending.erase(0, safe);
          }
          continue;
        }
        if (pos > 0 && !sink(pending.data(), pos)) return false;
        pending.erase(0, pos + bodyDelim.size());
        leftover.swap(pending);
        return true;
      }
    };

    if (!filename.empty()) {
      // A file part: deliver it through the HTTPUpload callbacks.
      if (!_currentUpload) _currentUpload = std::make_unique<HTTPUpload>();
      HTTPUpload& up = *_currentUpload;
      up.status = UPLOAD_FILE_START;
      up.name = String(name.c_str());
      up.filename = String(filename.c_str());
      up.type = String(type.c_str());
      up.totalSize = static_cast<size_t>(_clientContentLength);
      up.currentSize = 0;
      if (_currentHandler) _currentHandler->upload(*this, _currentUri, up);
      size_t carry = 0;
      bool aborted = false;
      auto sink = [&](const char* data, size_t len) -> bool {
        while (len > 0) {
          const size_t space = HTTP_UPLOAD_BUFLEN - carry;
          const size_t take = std::min(space, len);
          std::memcpy(up.buf + carry, data, take);
          carry += take;
          data += take;
          len -= take;
          if (carry == HTTP_UPLOAD_BUFLEN) {
            up.currentSize = carry;
            up.status = UPLOAD_FILE_WRITE;
            if (_currentHandler) _currentHandler->upload(*this, _currentUri, up);
            carry = 0;
          }
        }
        return true;
      };
      std::string leftover;
      if (!readDataUntilDelim(sink, leftover)) {
        aborted = true;
      } else {
        _impl->unread(leftover);
      }
      if (!aborted && carry > 0) {
        up.currentSize = carry;
        up.status = UPLOAD_FILE_WRITE;
        if (_currentHandler) _currentHandler->upload(*this, _currentUri, up);
      }
      up.currentSize = 0;
      up.status = aborted ? UPLOAD_FILE_ABORTED : UPLOAD_FILE_END;
      if (_currentHandler) _currentHandler->upload(*this, _currentUri, up);
      if (aborted) return;
    } else {
      // A regular form field.
      std::string value;
      auto sink = [&](const char* data, size_t len) -> bool {
        if (value.size() < 65536) value.append(data, len);
        return true;
      };
      std::string leftover;
      if (!readDataUntilDelim(sink, leftover)) return;
      _impl->unread(leftover);
      _addArg(_currentArgs, _currentArgCount, String(name.c_str()), String(value.c_str()));
    }

    // ---- after the delimiter: "--" ends the body, "\r\n" starts the next part
    char tail[2];
    if (!_impl->readExact(_currentClient, tail, 2, HTTP_MAX_POST_WAIT)) return;
    if (tail[0] == '-' && tail[1] == '-') return;
  }
}

void WebServer::_handleBody() {
  if (!_impl->haveBody || !_currentHandler) return;
  const bool multipart = _contentType.indexOf("multipart/form-data") >= 0;
  if (multipart && _currentHandler->canUpload(*this, _currentUri)) {
    const std::string boundary = multipartBoundary(_contentType.str());
    if (!boundary.empty()) _parseMultipart(String(boundary.c_str()));
    return;
  }
  if (_currentHandler->canRaw(*this, _currentUri)) {
    _currentRaw = std::make_unique<HTTPRaw>();
    HTTPRaw& raw = *_currentRaw;
    raw.totalSize = static_cast<size_t>(_clientContentLength);
    raw.currentSize = 0;
    raw.status = RAW_START;
    _currentHandler->raw(*this, _currentUri, raw);
    bool aborted = false;
    while (true) {
      const size_t n = _impl->readBody(_currentClient, reinterpret_cast<char*>(raw.buf), HTTP_RAW_BUFLEN, HTTP_MAX_POST_WAIT);
      if (n == static_cast<size_t>(-1)) {
        aborted = true;
        break;
      }
      if (n == 0) break;
      raw.currentSize = n;
      raw.status = RAW_WRITE;
      _currentHandler->raw(*this, _currentUri, raw);
    }
    raw.currentSize = 0;
    raw.status = aborted ? RAW_ABORTED : RAW_END;
    _currentHandler->raw(*this, _currentUri, raw);
    return;
  }
  // Plain body (JSON, urlencoded form, ...) read into request arguments.
  std::string body;
  char buf[4096];
  while (true) {
    const size_t n = _impl->readBody(_currentClient, buf, sizeof(buf), HTTP_MAX_POST_WAIT);
    if (n == static_cast<size_t>(-1) || n == 0) break;
    body.append(buf, n);
    if (body.size() > 2 * 1024 * 1024) break;
  }
  if (_contentType.indexOf("application/x-www-form-urlencoded") >= 0) {
    _parseUrlEncoded(String(body.c_str()), true);
  }
  if (!body.empty()) _addArg(_currentArgs, _currentArgCount, String("plain"), String(body.c_str()));
}

bool WebServer::_handleRequest() {
  // Pick the first handler that claims this request.
  RequestHandler* h = nullptr;
  for (RequestHandler* it = _firstHandler; it; it = it->next()) {
    if (it->canHandle(*this, _currentMethod, _currentUri)) {
      h = it;
      break;
    }
  }
  if (!h) {
    // Legacy 2-argument canHandle implementations.
    for (RequestHandler* it = _firstHandler; it; it = it->next()) {
      if (it->canHandle(_currentMethod, _currentUri)) {
        h = it;
        break;
      }
    }
  }
  _currentHandler = h;
  bool handled = false;
  if (h) {
    _handleBody();
    handled = h->handle(*this, _currentMethod, _currentUri);
  } else if (_fileUploadHandler && _currentMethod == HTTP_POST && _contentType.indexOf("multipart/form-data") >= 0) {
    // No route, but a global upload callback was installed.
    _currentHandler = nullptr;
    if (!_currentUpload) _currentUpload = std::make_unique<HTTPUpload>();
    _impl->haveBody = true;
  }
  if (!handled) {
    if (_notFoundHandler) {
      _notFoundHandler();
      handled = true;
    } else {
      send(404, "text/html", String("Not found: ") + _currentUri);
      handled = true;
    }
  }
  return handled;
}

void WebServer::handleClient() {
  if (!_impl || _impl->listenFd < 0) return;
  sockaddr_in cli {};
  socklen_t cliLen = sizeof(cli);
  const int cfd = ::accept(_impl->listenFd, reinterpret_cast<sockaddr*>(&cli), &cliLen);
  if (cfd < 0) return;

  struct timeval tv {10, 0};
  setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  int one = 1;
  setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

  _currentClient = WiFiClient::fromSocket(cfd);
  _impl->reset();
  _currentStatus = HC_WAIT_READ;
  _currentMethod = HTTP_ANY;
  _currentUri = "";
  _currentVersion = 0;
  _contentType = "";
  _requestHeaders.clear();
  _clientContentLength = 0;
  _hostHeader = "";
  _clearRequestArgs();
  _clearResponseHeaders();
  _contentLength = CONTENT_LENGTH_NOT_SET;
  _responseCode = 0;
  _chunked = false;
  _currentHandler = nullptr;
  _currentUpload.reset();
  _currentRaw.reset();

  if (_parseRequestHeader()) {
    auto finalizer = [this]() { return _handleRequest(); };
    if (_chain) {
      _chain->runChain(*this, finalizer);
    } else {
      finalizer();
    }
    _finalizeResponse();
  }

  _clearRequestArgs();
  _clearResponseHeaders();
  _currentClient.stop();
  _currentStatus = HC_NONE;
  _currentUpload.reset();
  _currentRaw.reset();
  _currentHandler = nullptr;
}

// ---------------------------------------------------------------- response
size_t WebServer::_currentClientWrite(const char* b, size_t l) {
  return _currentClient.write(reinterpret_cast<const uint8_t*>(b), l);
}
size_t WebServer::_currentClientWrite_P(PGM_P b, size_t l) { return _currentClientWrite(b, l); }

void WebServer::sendHeader(const String& name, const String& value, bool first) {
  if (name.indexOf('\r') != -1 || name.indexOf('\n') != -1) return;
  if (value.indexOf('\r') != -1 || value.indexOf('\n') != -1) return;
  auto* h = new RequestArgument();
  h->key = name;
  h->value = value;
  h->next = nullptr;
  if (!_responseHeaders || first) {
    h->next = _responseHeaders;
    _responseHeaders = h;
  } else {
    RequestArgument* last = _responseHeaders;
    while (last->next) last = last->next;
    last->next = h;
  }
  _responseHeaderCount++;
}

void WebServer::_prepareHeader(String& response, int code, const char* content_type, size_t contentLength) {
  _responseCode = code;
  _chunked = false;
  response = "HTTP/1.1 ";
  response += String(code);
  response += " ";
  response += responseCodeToString(code);
  response += "\r\n";
  if (!content_type) content_type = "text/html";
  sendHeader("Content-Type", String(content_type), true);
  if (_contentLength == CONTENT_LENGTH_NOT_SET) {
    sendHeader("Content-Length", String(contentLength));
  } else if (_contentLength != CONTENT_LENGTH_UNKNOWN) {
    sendHeader("Content-Length", String(_contentLength));
  } else if (_currentVersion) {  // HTTP/1.1 or above: chunked transfer
    _chunked = true;
    sendHeader("Accept-Ranges", "none");
    sendHeader("Transfer-Encoding", "chunked");
  }
  if (_corsEnabled) {
    sendHeader("Access-Control-Allow-Origin", "*");
    sendHeader("Access-Control-Allow-Methods", "*");
    sendHeader("Access-Control-Allow-Headers", "*");
  }
  sendHeader("Connection", "close");
  for (RequestArgument* h = _responseHeaders; h; h = h->next) {
    response += h->key;
    response += ": ";
    response += h->value;
    response += "\r\n";
  }
  response += "\r\n";
  // The header list is consumed by this response.
  _clearResponseHeaders();
}

void WebServer::send(int code, const char* content_type, const String& content) {
  String header;
  _prepareHeader(header, code, content_type, content.length());
  _currentClientWrite(header.c_str(), header.length());
  if (content.length()) sendContent(content);
}

void WebServer::send(int code, const char* content_type, const char* content) {
  send(code, content_type, String(content ? content : ""));
}

void WebServer::send(int code, const String& content_type, const String& content) {
  send(code, content_type.c_str(), content);
}

void WebServer::send_P(int code, PGM_P content_type, PGM_P content, size_t contentLength) {
  String header;
  _prepareHeader(header, code, content_type, contentLength);
  _currentClientWrite(header.c_str(), header.length());
  if (contentLength) _currentClientWrite_P(content, contentLength);
}

void WebServer::send_P(int code, PGM_P content_type, PGM_P content) {
  send_P(code, content_type, content, std::strlen(content));
}

void WebServer::sendContent(const String& content) { sendContent(content.c_str(), content.length()); }

void WebServer::sendContent(const char* content, size_t contentLength) {
  if (_chunked) {
    char chunkSize[16];
    std::snprintf(chunkSize, sizeof(chunkSize), "%x\r\n", static_cast<unsigned>(contentLength));
    _currentClientWrite(chunkSize, std::strlen(chunkSize));
  }
  if (contentLength) _currentClientWrite(content, contentLength);
  if (_chunked) {
    _currentClientWrite("\r\n", 2);
    if (contentLength == 0) _chunked = false;
  }
}

void WebServer::sendContent_P(PGM_P content, size_t size) {
  if (_chunked) {
    char chunkSize[16];
    std::snprintf(chunkSize, sizeof(chunkSize), "%x\r\n", static_cast<unsigned>(size));
    _currentClientWrite(chunkSize, std::strlen(chunkSize));
  }
  if (size) _currentClientWrite_P(content, size);
  if (_chunked) {
    _currentClientWrite("\r\n", 2);
    if (size == 0) _chunked = false;
  }
}

void WebServer::_finalizeResponse() {
  if (_chunked) sendContent("");
}

String WebServer::responseCodeToString(int code) {
  switch (code) {
    case 100: return "Continue";
    case 101: return "Switching Protocols";
    case 200: return "OK";
    case 201: return "Created";
    case 202: return "Accepted";
    case 203: return "Non-Authoritative Information";
    case 204: return "No Content";
    case 205: return "Reset Content";
    case 206: return "Partial Content";
    case 300: return "Multiple Choices";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 303: return "See Other";
    case 304: return "Not Modified";
    case 305: return "Use Proxy";
    case 307: return "Temporary Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 402: return "Payment Required";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 406: return "Not Acceptable";
    case 407: return "Proxy Authentication Required";
    case 408: return "Request Time-out";
    case 409: return "Conflict";
    case 410: return "Gone";
    case 411: return "Length Required";
    case 412: return "Precondition Failed";
    case 413: return "Request Entity Too Large";
    case 414: return "Request-URI Too Large";
    case 415: return "Unsupported Media Type";
    case 416: return "Requested range not satisfiable";
    case 417: return "Expectation Failed";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Time-out";
    case 505: return "HTTP Version not supported";
    default: return "";
  }
}
