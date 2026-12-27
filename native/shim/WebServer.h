// Arduino-ESP32 3.x compatible WebServer API, implemented on Android with
// POSIX sockets (native/src/webserver_impl.cpp). This is the HTTP server the
// CrossPoint firmware's file-transfer UI, WebDAV, settings API and plugin
// endpoints are written against.
#pragma once

#include <Arduino.h>
#include <HTTP_Method.h>
#include <Print.h>
#include <WiFiClient.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

enum HTTPUploadStatus { UPLOAD_FILE_START, UPLOAD_FILE_WRITE, UPLOAD_FILE_END, UPLOAD_FILE_ABORTED };
enum HTTPRawStatus { RAW_START, RAW_WRITE, RAW_END, RAW_ABORTED };
enum HTTPClientStatus { HC_NONE, HC_WAIT_READ, HC_WAIT_CLOSE };
enum HTTPAuthMethod { BASIC_AUTH, DIGEST_AUTH, OTHER_AUTH };

#define HTTP_DOWNLOAD_UNIT_SIZE 1436
#ifndef HTTP_UPLOAD_BUFLEN
#define HTTP_UPLOAD_BUFLEN 1436
#endif
#ifndef HTTP_RAW_BUFLEN
#define HTTP_RAW_BUFLEN 1436
#endif

#define HTTP_MAX_DATA_WAIT 5000
#define HTTP_MAX_POST_WAIT 5000
#define HTTP_MAX_SEND_WAIT 5000
#define HTTP_MAX_CLOSE_WAIT 5000
#define CONTENT_LENGTH_UNKNOWN ((size_t)-1)
#define CONTENT_LENGTH_NOT_SET ((size_t)-2)

class WebServer;

typedef struct {
  HTTPUploadStatus status;
  String filename;
  String name;
  String type;
  size_t totalSize;    // request body size
  size_t currentSize;  // size of data currently in buf
  uint8_t buf[HTTP_UPLOAD_BUFLEN];
} HTTPUpload;

typedef struct {
  HTTPRawStatus status;
  size_t totalSize;    // content size
  size_t currentSize;  // size of data currently in buf
  uint8_t buf[HTTP_RAW_BUFLEN];
  void* data;  // additional data
} HTTPRaw;

class Middleware {
 public:
  typedef std::function<bool(void)> Callback;
  typedef std::function<bool(WebServer& server, Callback next)> Function;
  virtual ~Middleware() = default;
  virtual bool run(WebServer& server, Callback next) { return next(); }
  Middleware* _next = nullptr;
};

class MiddlewareFunction : public Middleware {
 public:
  explicit MiddlewareFunction(Middleware::Function fn) : _fn(std::move(fn)) {}
  bool run(WebServer& server, Middleware::Callback next) override { return _fn(server, next); }

 private:
  Middleware::Function _fn;
};

class MiddlewareChain {
 public:
  ~MiddlewareChain();
  void addMiddleware(Middleware::Function fn);
  void addMiddleware(Middleware* middleware);
  bool removeMiddleware(Middleware* middleware);
  bool runChain(WebServer& server, Middleware::Callback finalizer);

 private:
  Middleware* _root = nullptr;
};

class RequestHandler {
 public:
  virtual ~RequestHandler();
  // Legacy (2.x) handler API, kept for source compatibility.
  virtual bool canHandle(HTTPMethod, const String&) { return false; }
  virtual bool canUpload(const String&) { return false; }
  virtual bool canRaw(const String&) { return false; }
  // 3.x handler API.
  virtual bool canHandle(WebServer&, HTTPMethod, const String&) { return false; }
  virtual bool canUpload(WebServer&, const String&) { return false; }
  virtual bool canRaw(WebServer&, const String&) { return false; }
  virtual bool handle(WebServer&, HTTPMethod, const String&) { return false; }
  virtual void upload(WebServer&, const String&, HTTPUpload&) {}
  virtual void raw(WebServer&, const String&, HTTPRaw&) {}

  RequestHandler* next() { return _next; }
  void next(RequestHandler* r) { _next = r; }
  bool process(WebServer& server, HTTPMethod requestMethod, String requestUri);

 private:
  RequestHandler* _next = nullptr;
};

class WiFiClient;

class WebServer {
 public:
  explicit WebServer(int port = 80);
  virtual ~WebServer();

  void begin();
  void begin(uint16_t port);
  // Port actually bound (may differ from the requested one when a privileged
  // port is unavailable, e.g. port 80 on Android).
  uint16_t port() const;
  void handleClient();
  void close();
  void stop();

  typedef std::function<void(void)> THandlerFunction;

  RequestHandler& on(const char* uri, HTTPMethod method, THandlerFunction fn);
  RequestHandler& on(const char* uri, HTTPMethod method, THandlerFunction fn, THandlerFunction ufn);
  RequestHandler& on(const String& uri, HTTPMethod method, THandlerFunction fn);
  RequestHandler& on(const String& uri, HTTPMethod method, THandlerFunction fn, THandlerFunction ufn);

  void addHandler(RequestHandler* handler);
  void onNotFound(THandlerFunction fn);
  void onFileUpload(THandlerFunction ufn);
  WebServer& addMiddleware(Middleware::Function fn);
  WebServer& addMiddleware(Middleware* middleware);

  String uri() const { return _currentUri; }
  HTTPMethod method() const { return _currentMethod; }
  WiFiClient& client() { return _currentClient; }
  HTTPUpload& upload() { return *_currentUpload; }
  HTTPRaw& raw() { return *_currentRaw; }

  String arg(const String& name) const;
  String arg(int i) const;
  String argName(int i) const;
  int args() const;
  bool hasArg(const String& name) const;
  String pathArg(unsigned int i) const { return String(); }

  void collectHeaders(const char* headerKeys[], size_t headerKeysCount);
  void collectAllHeaders();
  String header(const String& name) const;
  String header(int i) const;
  String headerName(int i) const;
  int headers() const;
  bool hasHeader(const String& name) const;

  int clientContentLength() const { return _clientContentLength; }
  String hostHeader() const { return _hostHeader; }

  void send(int code, const char* content_type = nullptr, const String& content = String(""));
  void send(int code, const char* content_type, const char* content);
  void send(int code, const String& content_type, const String& content);
  void send_P(int code, PGM_P content_type, PGM_P content, size_t contentLength);
  void send_P(int code, PGM_P content_type, PGM_P content);

  void enableCORS(boolean value = true) { _corsEnabled = value; }
  void enableDelay(boolean value) { _nullDelay = value; }

  void setContentLength(size_t contentLength) { _contentLength = contentLength; }
  void sendHeader(const String& name, const String& value, bool first = false);
  void sendContent(const String& content);
  void sendContent(const char* content, size_t contentLength);
  void sendContent_P(PGM_P content) { sendContent_P(content, strlen(content)); }
  void sendContent_P(PGM_P content, size_t size);

  static String urlDecode(const String& text);
  static String responseCodeToString(int code);

  // ---- internals shared with the implementation and subclasses
  struct RequestArgument {
    String key;
    String value;
    RequestArgument* next = nullptr;
  };

  size_t writeToClient(const char* buf, size_t len) { return _currentClientWrite(buf, len); }

 protected:
  virtual size_t _currentClientWrite(const char* b, size_t l);
  virtual size_t _currentClientWrite_P(PGM_P b, size_t l);

  bool _handleRequest();
  bool _parseRequestHeader();
  void _parseQueryArgs(const String& query);
  void _handleBody();
  void _parseMultipart(const String& boundary);
  void _parseUrlEncoded(const String& body, bool asPost);
  void _finalizeResponse();
  void _prepareHeader(String& response, int code, const char* content_type, size_t contentLength);
  void _clearResponseHeaders();
  void _clearRequestArgs();
  int _findHeader(const String& name) const;
  void _addArg(RequestArgument*& arr, int& count, const String& key, const String& value);

  WiFiClient _currentClient;

  HTTPMethod _currentMethod = HTTP_ANY;
  String _currentUri;
  uint8_t _currentVersion = 0;
  HTTPClientStatus _currentStatus = HC_NONE;
  boolean _nullDelay = true;
  boolean _corsEnabled = false;

  RequestHandler* _currentHandler = nullptr;
  RequestHandler* _firstHandler = nullptr;
  RequestHandler* _lastHandler = nullptr;
  THandlerFunction _notFoundHandler = nullptr;
  THandlerFunction _fileUploadHandler = nullptr;

  int _currentArgCount = 0;
  RequestArgument* _currentArgs = nullptr;
  int _postArgsLen = 0;
  RequestArgument* _postArgs = nullptr;

  std::unique_ptr<HTTPUpload> _currentUpload;
  std::unique_ptr<HTTPRaw> _currentRaw;

  size_t _contentLength = CONTENT_LENGTH_NOT_SET;
  int _clientContentLength = 0;
  RequestArgument* _responseHeaders = nullptr;
  int _responseHeaderCount = 0;
  int _responseCode = 0;
  String _hostHeader;
  bool _chunked = false;
  MiddlewareChain* _chain = nullptr;

 private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  // Request parsing state (private to the implementation).
  std::vector<std::pair<String, String>> _requestHeaders;
  std::vector<String> _collectedHeaderNames;
  String _contentType;
  std::string _pendingBody;  // bytes already read while parsing headers
  bool _handled = false;
  size_t _responseBodyExpected = 0;
};
