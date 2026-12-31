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

// Measured on the Heltec V4 R8 GUI build, Arduino 3.3.11:
// - A start took 63,440 to 63,704 B of internal RAM at its lowest point, with Wi-Fi off
//   and on, and the phone app's connection and a contact save need about 7 KB after it.
//   The free limit covers those with about 11 KB over.
// - With Wi-Fi on, off left 103,912 B free in blocks of up to 26,612 B, which Bluetooth
//   had just come out of. The largest-block limit has to allow that.
// - The largest single request in a start was 8,836 B, with Wi-Fi off and on. The
//   largest-block limit is a little under twice that. Plain malloc isn't in that figure,
//   but on these boards it takes anything over 4,096 B from PSRAM.
constexpr uint32_t kBleStartMinFreeB = 81920;
constexpr uint32_t kBleStartMinLargestB = 16384;

constexpr bool bleStartHasMemory(uint32_t internal_free, uint32_t internal_largest) {
  return internal_free >= kBleStartMinFreeB && internal_largest >= kBleStartMinLargestB;
}

constexpr const char* bleOffReasonName(BleOffReason r) {
  return r == BleOffReason::None ? "none" : r == BleOffReason::NoMemory ? "no-memory" : "start-failed";
}

}  // namespace offband
