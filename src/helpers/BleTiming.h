#pragma once
// #3010: when the ESP32 Bluetooth interface may send its next frame, and when it starts
// advertising again after a disconnect.
//
// millis() goes back to 0 after 49.7 days. These compare the time that has passed, never
// two clock readings. `now < last + interval` stays true after the rollover until the
// counter is back to where it was, which is weeks.

#include <stdint.h>

namespace offband {

constexpr uint32_t kBleWriteMinIntervalMs = 60;
constexpr uint32_t kBleAdvRestartDelayMs = 1000;

// Still too soon after the last send to start another?
constexpr bool bleWriteTooSoon(uint32_t now_ms, uint32_t last_write_ms) {
  return uint32_t(now_ms - last_write_ms) < kBleWriteMinIntervalMs;
}

// When to start advertising again after a disconnect now. Never 0, which means that no
// restart is waiting.
constexpr uint32_t bleAdvRestartAt(uint32_t now_ms) {
  return uint32_t(now_ms + kBleAdvRestartDelayMs) != 0 ? uint32_t(now_ms + kBleAdvRestartDelayMs) : 1;
}

constexpr bool bleAdvRestartDue(uint32_t now_ms, uint32_t restart_at_ms) {
  return restart_at_ms != 0 && int32_t(now_ms - restart_at_ms) >= 0;
}

}  // namespace offband
