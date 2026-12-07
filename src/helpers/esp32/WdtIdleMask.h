#pragma once

// Which cores' idle tasks the ESP32 task watchdog watches (#2480).
//
// Pure, so host tests can walk every case (test/test_wdt_idle_mask). ESP32Board.h
// feeds it the framework's own sdkconfig choices and the loop task's core.
//
// WHY THIS EXISTS. On IDF 5, startWatchdog() reconfigures the TWDT with a full config,
// and the idle-core mask in it replaces the framework's. It used to be "every core",
// which on a dual-core chip subscribed core 1's idle task. The Arduino loop runs on
// core 1 and rarely blocks, so that idle task starved and the watchdog reset a healthy
// board every 30 to 90 s (IDLE1 in the panic, #2480). The framework itself watches
// core 0 only on esp32 and esp32s3, and no idle task on esp32c6.
//
// THE RULE. Follow the framework's CHECK_IDLE_TASK_CPUn settings, and on a multi-core
// chip never watch the idle task of the core the loop runs on. The loop task is
// subscribed to the watchdog directly, so a hung loop still trips it; its own core's
// idle task adds no coverage, only false trips. A single-core chip keeps whatever the
// framework chose: there the loop must yield for anything else to run at all.

#include <stdint.h>

namespace offband {
namespace esp32 {

constexpr uint32_t wdtIdleCoreMask(bool check_cpu0, bool check_cpu1, int num_cores, int loop_core) {
  uint32_t mask = (check_cpu0 ? 1u : 0u) | ((check_cpu1 && num_cores > 1) ? 2u : 0u);
  if (num_cores > 1 && loop_core >= 0 && loop_core < num_cores) mask &= ~(1u << loop_core);
  return mask;
}

}  // namespace esp32
}  // namespace offband
