#pragma once
// #1924, #2925 (Epic W #1891): whether there's enough internal RAM to start Wi-Fi. A
// start that runs out fails and can lose memory until reboot, so the caller refuses
// before trying, and says so, rather than finding out afterward.
//
// Measured on the Heltec V4 R8 GUI build, Arduino 3.3.11, BLE advertising, no phone:
// - With kWifiMallocInternalMaxB set, a whole session sending to one TCP client at
//   11 KB/s took 50,040 B at its peak. Without it, 75,064 B and 79,668 B.
// - About 18,250 B of that stays allocated when Wi-Fi goes off, and later starts in the
//   same boot use it again. So a later session needs about 31,800 B (worked out from
//   those two readings, not measured).
// - A contact save takes up to 4,652 B, and a BLE connection about 2 KB on an older image.
// - A first start worked with a largest block of 31,732 B, the smallest tried, and a
//   later one with 24,564 B.
// Each free limit covers its session, the save and the connection, with 8 KB or more over.

#include <stdint.h>

namespace offband {

// While Wi-Fi is on, plain malloc() puts anything larger than this in PSRAM first. The
// network stack's send buffers use malloc(), and the framework's own 4,096 B limit keeps
// them all in internal RAM.
constexpr uint32_t kWifiMallocInternalMaxB = 512;

// The first start since boot.
constexpr uint32_t kWifiFirstStartMinFreeB = 65536;
constexpr uint32_t kWifiFirstStartMinLargestB = 31732;
// Any start after one that worked.
constexpr uint32_t kWifiLaterStartMinFreeB = 49152;
constexpr uint32_t kWifiLaterStartMinLargestB = 24564;

// Both limits, because held memory lowered free RAM and the largest block together
// in every reading, so the readings can't say which of the two a start depends on.
constexpr bool wifiStartHasMemory(uint32_t internal_free, uint32_t internal_largest, bool started_before) {
  return internal_free >= (started_before ? kWifiLaterStartMinFreeB : kWifiFirstStartMinFreeB) &&
         internal_largest >= (started_before ? kWifiLaterStartMinLargestB : kWifiFirstStartMinLargestB);
}

}  // namespace offband
