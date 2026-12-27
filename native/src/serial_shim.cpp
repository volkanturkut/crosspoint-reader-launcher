// The logging wrapper from Logging.h. Kept in its own translation unit because
// Logging.h redefines the `Serial` macro.
#include <Arduino.h>
#include <Logging.h>

#include <cstdarg>
#include <cstdio>

MySerialImpl MySerialImpl::instance;

size_t MySerialImpl::printf(const char* format, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, format);
  int n = std::vsnprintf(buf, sizeof(buf), format, ap);
  va_end(ap);
  if (n <= 0) return 0;
  return write(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(n));
}
size_t MySerialImpl::write(uint8_t b) { return logSerial.write(b); }
size_t MySerialImpl::write(const uint8_t* buffer, size_t size) { return logSerial.write(buffer, size); }
void MySerialImpl::flush() { logSerial.flush(); }
