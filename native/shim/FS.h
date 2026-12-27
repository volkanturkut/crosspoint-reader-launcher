// Upstream FsHelpers.h uses SdFat's FsFile; on Android storage is POSIX-backed
// through HalStorage. This header stands in for the global FsFile type name
// where upstream code includes it transitively via Arduino.
#pragma once
#include <HalStorage.h>
