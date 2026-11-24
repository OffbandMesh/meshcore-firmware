#pragma once

// Bench proof for the reset trace (#2268): a build that resets itself on
// purpose, once per kind of reset, and checks on the next boot that the reset
// it got is the one it asked for. Each path is then shown to work on real
// hardware instead of being assumed to.
//
// With -D OFFBAND_DIAG_FORCED_CRASH, a board 20 s after each boot:
//   1. reports the step the previous boot attempted, if any:
//        "[forced] step 1 interrupt watchdog: expected INT_WDT, got INT_WDT -> PASS"
//      A mismatch (a brown-out in the wait, a watchdog that isn't armed) is a
//      FAIL line, never a silent skip, and the sequence moves on.
//   2. attempts the next step:
//        step 1: interrupts off on this core, spin  -> interrupt watchdog
//        step 2: spin with interrupts on            -> task watchdog
//                (skipped, and said so, if the loop task isn't on the TWDT --
//                 otherwise it would hang forever instead of resetting)
//        step 3: write through a null pointer       -> panic
//   3. after step 3 is reported, prints "[forced] sequence complete" once.
// Each attempt runs inside ResetTraceScope(FORCED_CRASH, step), so the next
// boot's [reset] line must also name it. State lives in RTC memory: it
// survives the resets; a power cycle starts the sequence again.
//
// NEVER in a committed env: set it on the bench command line for one flash.
// The source refuses it without the diag boot beacon, and
// scripts/check_forced_crash_absent.py fails any platformio.ini or workflow
// that sets it.

#include <stdint.h>

namespace offband {

constexpr uint8_t kForcedCrashSteps = 3;
constexpr uint32_t kForcedCrashDelayMs = 20000;

// The reset this boot came out of, as far as the sequence cares.
enum class ForcedResetKind : uint8_t { Other, IntWdt, TaskWdt, Panic };

enum class ForcedCrashAction : uint8_t {
  Wait,      // not yet, or already acted this boot
  Report,    // report the attempted step's result, then decide again
  IntWdt,    // attempt step 1
  TaskWdt,   // attempt step 2
  Panic,     // attempt step 3
  Done,      // print completion
};

struct ForcedCrashState {
  uint8_t step;        // steps finished (0..3)
  uint8_t attempted;   // 1 = the previous boot attempted step `step + 1`
};

// Pure: what to do now. `state_valid` is false on power-on noise. Host-tested.
ForcedCrashAction forcedCrashDecide(bool state_valid, const ForcedCrashState& s, uint32_t now_ms, bool acted);

// The reset kind step n (1-based) is meant to produce.
ForcedResetKind forcedCrashExpected(uint8_t step_1based);
const char* forcedResetKindName(ForcedResetKind k);
const char* forcedCrashStepName(uint8_t step_1based);

// Call every loop pass. A no-op unless OFFBAND_DIAG_FORCED_CRASH is set.
void forcedCrashTick(uint32_t now_ms);

}  // namespace offband
