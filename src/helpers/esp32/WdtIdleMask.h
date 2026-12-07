#pragma once

// Which cores' idle tasks the ESP32 task watchdog watches (#2480).
//
// Pure, so host tests can walk every case (test/test_wdt_idle_mask). ESP32Board.h
// feeds it the core count and the loop task's core.
//
// WHY THIS EXISTS. On IDF 5, startWatchdog() reconfigures the TWDT with a full config,
// and its idle-core mask replaces the framework's. It was "every core", which on a
// dual-core chip subscribed core 1's idle task. The Arduino loop runs on core 1 and
// rarely blocks, so that idle task starved and the watchdog reset a healthy board every
// 30 to 90 s (IDLE1 in the panic, #2480).
//
// THE RULE. Every core's idle task, except the core the loop runs on when there is more
// than one. The loop task is subscribed to the watchdog directly, so a hung loop still
// trips it; its own core's idle task adds no coverage, only false trips. On esp32 and
// esp32s3 that leaves core 0, which is what the framework itself watches. A single-core
// chip (esp32c6) keeps watching its one idle task, exactly as before this fix: there the
// loop must yield for anything else to run at all.
//
// `loop_core` is the loop task's PINNED core, or -1 when it is not pinned. An unpinned
// loop can run on any core, so any idle task could be the starved one: on a multi-core
// chip the mask is then empty. The loop task itself is still watched.

#include <stdint.h>

namespace offband {
namespace esp32 {

constexpr uint32_t wdtIdleCoreMask(int num_cores, int loop_core) {
  const uint32_t all = (num_cores >= 1 && num_cores <= 31) ? ((1u << num_cores) - 1u) : 1u;
  if (num_cores <= 1) return all;
  if (loop_core < 0 || loop_core >= num_cores) return 0u;   // not pinned: watch no idle task
  return all & ~(1u << loop_core);
}

}  // namespace esp32
}  // namespace offband
