#pragma once
// #1924 (Epic W #1891): whether there's enough internal RAM to start Wi-Fi. A start
// that runs out fails with ESP_ERR_NO_MEM and keeps about 4 KB until reboot, so the
// caller refuses before trying, and says so, rather than finding out afterward.
//
// Measured on the Heltec V4 R8 GUI build, with BLE advertising:
// - A first start failed at 40,944 B free and worked at 46,064 B, leaving 8,260 B.
// - A whole session, serving one TCP client at 9 KB/s, took 56,124 B at its peak.
// - A contact save takes up to 4.6 KB, and a BLE connection about 2 KB on an older image.
// Those add up to about 63 KB. The minimum is the first level at or above that which
// was tested and passed: it left 33,780 B free after a first start and a scan, so
// about 16 KB once sending takes its 17 KB.

#include <stdint.h>

namespace offband {

constexpr uint32_t kWifiStartMinFreeB = 71664;
constexpr uint32_t kWifiStartMinLargestB = 63476;

// Both limits, because held memory lowered free RAM and the largest block together
// in every reading, so the readings can't say which of the two a start depends on.
constexpr bool wifiStartHasMemory(uint32_t internal_free, uint32_t internal_largest) {
  return internal_free >= kWifiStartMinFreeB && internal_largest >= kWifiStartMinLargestB;
}

}  // namespace offband
