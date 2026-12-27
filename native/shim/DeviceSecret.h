#pragma once
#include <cstdint>

// Per-install 32-byte secret. On Android it lives in a file under the app's
// private storage (set up by the native host before the reader starts).
bool deviceSecret(uint8_t (&out)[32]);
