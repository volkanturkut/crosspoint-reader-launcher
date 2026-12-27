// Per-book wrapped content keys are only used by the DRM path, which this port
// does not include. Report "no usable key" for every book.
#include <BookKey.h>

namespace bookkey {
bool write(const std::string&, const uint8_t*, size_t, int64_t) { return false; }
size_t read(const std::string&, uint8_t (&)[MAX_KEY_LEN], int64_t*) { return 0; }
}  // namespace bookkey
