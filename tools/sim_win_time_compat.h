#pragma once
// Windows/ucrt local build shim for the simulator: the firmware's new
// ReadingSessionLog.cpp uses POSIX localtime_r/gmtime_r, which MinGW-w64's CRT
// does not declare (it has the MSVC-style *_s forms).
#ifdef _WIN32
#include <time.h>
#if defined(__cplusplus)
inline struct tm* localtime_r(const time_t* t, struct tm* out) { return ::localtime_s(out, t) == 0 ? out : nullptr; }
inline struct tm* gmtime_r(const time_t* t, struct tm* out) { return ::gmtime_s(out, t) == 0 ? out : nullptr; }
#endif
#endif
