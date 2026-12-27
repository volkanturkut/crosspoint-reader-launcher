#pragma once
// Android HalSystem: no panic log partition; crash reporting is a no-op.
#include <cstdint>
#include <string>

namespace HalSystem {
void begin();
bool getEegoUid(uint32_t& uid);
void checkPanic();
void clearPanic();
std::string getPanicInfo(bool full = false);
bool isRebootFromPanic();
}  // namespace HalSystem
