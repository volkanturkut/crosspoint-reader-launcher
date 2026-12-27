// Android NetworkClient (WiFiClient): a POSIX TCP socket with shared state so
// copies (NetworkClient client = server->client()) refer to the same connection.
// Used by the firmware's WebServer implementation and SecureNet's transport.
#pragma once

#include <Arduino.h>
#include <Client.h>
#include <WiFi.h>

#include <cstdint>
#include <memory>

struct WiFiClientState;

class WiFiClient : public Client {
 public:
  WiFiClient();
  // Takes ownership of an accepted/connected socket descriptor.
  static WiFiClient fromSocket(int fd);
  WiFiClient(const WiFiClient&) = default;
  WiFiClient& operator=(const WiFiClient&) = default;
  ~WiFiClient() override = default;

  int connect(IPAddress ip, uint16_t port) override;
  int connect(const char* host, uint16_t port) override;
  void stop() override;
  uint8_t connected() override;
  operator bool() override { return connected() != 0; }
  int available() override;
  int read() override;
  int read(uint8_t* buf, size_t size) override;
  int peek() override;
  void flush() override {}
  size_t write(uint8_t b) override;
  size_t write(const uint8_t* buf, size_t size) override;
  size_t write(const char* s) { return s ? write(reinterpret_cast<const uint8_t*>(s), std::strlen(s)) : 0; }
  void clear();
  void setInsecure() {}
  void setCACert(const char*) {}
  void setTimeout(unsigned long timeoutMs) override;
  void setConnectionTimeout(unsigned long timeoutMs) { _connectTimeoutMs = timeoutMs; }
  void setHandshakeTimeout(unsigned long) {}
  void setCertificate(const char*) {}
  void setPrivateKey(const char*) {}
  void setNoDelay(bool) {}

  // Raw descriptor for the server implementation (-1 when closed).
  int fd() const;

 private:
  std::shared_ptr<WiFiClientState> st_;
  unsigned long _connectTimeoutMs = 10000;
};

// Arduino-ESP32 3.x names used by SecureNet and the WebServer code.
using NetworkClient = WiFiClient;
class NetworkClientSecure : public WiFiClient {};
