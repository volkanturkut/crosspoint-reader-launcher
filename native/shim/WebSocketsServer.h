// links2004/WebSockets-compatible server API (the subset the CrossPoint
// firmware uses for its fast binary upload path), implemented on Android with
// POSIX sockets in native/src/websocket_server.cpp (RFC 6455).
#pragma once

#include <Arduino.h>

#include <cstddef>
#include <cstdint>
#include <functional>

typedef enum {
  WStype_ERROR,
  WStype_DISCONNECTED,
  WStype_CONNECTED,
  WStype_TEXT,
  WStype_BIN,
  WStype_FRAGMENT_TEXT_START,
  WStype_FRAGMENT_BIN_START,
  WStype_FRAGMENT,
  WStype_FRAGMENT_FIN,
} WStype_t;

#ifndef WEBSOCKETS_SERVER_CLIENT_MAX
#define WEBSOCKETS_SERVER_CLIENT_MAX 2
#endif

class WebSocketsServer {
 public:
  using EventCallback = std::function<void(uint8_t num, WStype_t type, uint8_t* payload, size_t length)>;

  explicit WebSocketsServer(uint16_t port = 81, const String& origin = "origin", const String& protocol = "^");
  ~WebSocketsServer();

  void begin();
  void loop();
  void close();
  void onEvent(EventCallback cb) { _cb = std::move(cb); }
  void disconnect(uint8_t num);
  bool clientIsConnected(uint8_t num) const;
  void sendTXT(uint8_t num, const char* payload);
  void sendTXT(uint8_t num, const String& payload) { sendTXT(num, payload.c_str()); }
  void sendTXT(uint8_t num, const uint8_t* payload, size_t length);
  void sendBIN(uint8_t num, const uint8_t* payload, size_t length);

  // Port actually bound (may differ from the requested one when a privileged
  // port is unavailable, e.g. 81 on Android -> 8081).
  uint16_t port() const { return _boundPort; }

 private:
  struct Impl;
  uint16_t _requestedPort;
  uint16_t _boundPort = 0;
  EventCallback _cb;
  Impl* _impl = nullptr;
};
