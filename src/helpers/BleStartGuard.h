#pragma once
// #2944 (Epic W #1891): whether there's enough internal RAM to start Bluetooth again
// after it was shut down. The NimBLE library ignores a failed start of its own and then
// waits forever for it, so a start without the memory has to be refused before it is
// tried.
//
// Only a start on a running radio asks this. The one at boot comes before anything else
// has taken memory.

#include <stdint.h>

namespace offband {

// Why Bluetooth is off, when that isn't simply because it was switched off.
enum class BleOffReason : uint8_t {
  None = 0,
  NoMemory,      // refused before trying
  StartFailed,   // tried, and the library reported a failure
};

// Provisional until measured on a unit (#2944). At boot on the Heltec V4 R8 GUI build,
// Bluetooth and the companion interface together took 64,460 B of internal RAM, so this
// covers that. The largest block Bluetooth needs hasn't been measured.
constexpr uint32_t kBleStartMinFreeB = 65536;
constexpr uint32_t kBleStartMinLargestB = 32768;

constexpr bool bleStartHasMemory(uint32_t internal_free, uint32_t internal_largest) {
  return internal_free >= kBleStartMinFreeB && internal_largest >= kBleStartMinLargestB;
}

constexpr const char* bleOffReasonName(BleOffReason r) {
  return r == BleOffReason::None ? "none" : r == BleOffReason::NoMemory ? "no-memory" : "start-failed";
}

}  // namespace offband
