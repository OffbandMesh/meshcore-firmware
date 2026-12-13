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
//        step 4: the same, with the panic record's walk handed the bad
//                stack pointer the WR8 crashed with (#2355); the record must
//                keep the fault and say CORRUPTED
//        step 5: the same, with the walk's sanity test bypassed, so the walk
//                faults inside the handler as it did on the WR8; the record
//                must still be the first crash, not the walk's, and say
//                CORRUPTED
//      Steps 3-5 PASS only if the [panic] record names the deliberate fault,
//      not an address inside the recorder, wherever the build keeps a record.
//      Steps 4-5 are skipped, and said so, where the record does not walk the
//      frames itself (Arduino 3, where the core walks; RISC-V), and the
//      sequence goes straight on.
//   3. after step 5 is reported, prints "[forced] sequence complete" once.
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

constexpr uint8_t kForcedCrashSteps = 5;
constexpr uint32_t kForcedCrashDelayMs = 20000;

// The reset this boot came out of, as far as the sequence cares.
enum class ForcedResetKind : uint8_t { Other, IntWdt, TaskWdt, Panic };

enum class ForcedCrashAction : uint8_t {
  Wait,      // not yet, or already acted this boot
  Report,    // report the attempted step's result, then decide again
  IntWdt,    // attempt step 1
  TaskWdt,   // attempt step 2
  Panic,     // attempt step 3
  BadSp,     // attempt step 4: bad stack pointer, sanity test on
  BadSpNested,   // attempt step 5: bad stack pointer, walk faults inside the handler
  Done,      // print completion
};

struct ForcedCrashState {
  uint8_t step;        // steps finished (0..kForcedCrashSteps)
  uint8_t attempted;   // 1 = the previous boot attempted step `step + 1`
};

// Pure: what to do now. `state_valid` is false on power-on noise. Host-tested.
ForcedCrashAction forcedCrashDecide(bool state_valid, const ForcedCrashState& s, uint32_t now_ms, bool acted);

// Pure: the action for this boot once the steps this build cannot run are
// skipped. Starting from `st` (not attempted), each step that cannot run is
// counted as finished and the next one decided, until one can run or the
// sequence is Done. `walks` = the panic record walks frames itself (steps 4-5
// need it); `twdt_on` = the loop task is on the task watchdog (step 2 needs
// it). Each skipped step's bit (1 << (n - 1)) is set in *skipped, and `st`
// ends on the step to attempt. A skip must not end the boot's turn: before
// this, a skipped step returned with nothing left to run until a reset that
// never came, and the Arduino 3 bench stopped after step 3 (#2355, WR8
// 2026-12-13). Host-tested.
ForcedCrashAction forcedCrashSkip(ForcedCrashState& st, uint32_t now_ms, bool walks, bool twdt_on,
                                  uint8_t* skipped);

// Pure: whether step n's boot checks the [panic] record. Every panic step does
// wherever the build keeps a record, whether or not it walks the frames
// itself; on Arduino 3 the core walks them and the record must still name the
// fault (#2355, WR8 2026-12-13: step 3 passed on the reset kind alone).
bool forcedCrashChecksRecord(uint8_t step_1based, bool record_kept);

// The reset kind step n (1-based) is meant to produce.
ForcedResetKind forcedCrashExpected(uint8_t step_1based);
const char* forcedResetKindName(ForcedResetKind k);
const char* forcedCrashStepName(uint8_t step_1based);

// Pure: whether the [panic] record this boot reported is the one step n's
// deliberate fault should leave. `have` = a record was reported; `pc_ok` =
// its PC is in the fault function; `corrupt` = it carries the CORRUPTED
// marker; `has_reason` = it kept the panic's reason. Steps that are not
// panics always pass here (the reset kind is their whole check). Host-tested.
bool forcedCrashRecordOk(uint8_t step_1based, bool have, bool corrupt, bool pc_ok, bool has_reason);

// Call every loop pass. A no-op unless OFFBAND_DIAG_FORCED_CRASH is set.
void forcedCrashTick(uint32_t now_ms);

}  // namespace offband
