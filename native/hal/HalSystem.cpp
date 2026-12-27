#include <HalSystem.h>

namespace HalSystem {
void begin() {}
bool getEegoUid(uint32_t&) { return false; }
void checkPanic() {}
void clearPanic() {}
std::string getPanicInfo(bool) { return ""; }
bool isRebootFromPanic() { return false; }
}  // namespace HalSystem
