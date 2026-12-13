// See ForcedCrash.h (#2268).
#include "ForcedCrash.h"

#include "CrashLog.h"
#include "PanicRecord.h"
#include "ResetTrace.h"

#if defined(OFFBAND_DIAG_FORCED_CRASH) && !defined(OFFBAND_BOOT_BEACON) && !defined(OFFBAND_CRASHLOG_HOST)
#error "OFFBAND_DIAG_FORCED_CRASH resets the board on purpose: diag builds only (needs OFFBAND_BOOT_BEACON)"
#endif

#if defined(OFFBAND_DIAG_FORCED_CRASH) && defined(OFFBAND_CRASHLOG_ESP32)
  #include <Arduino.h>
  #include <esp_system.h>
  #include <esp_task_wdt.h>
  #include <freertos/FreeRTOS.h>
  #include <freertos/task.h>
#endif

namespace offband {

ForcedCrashAction forcedCrashDecide(bool state_valid, const ForcedCrashState& s, uint32_t now_ms, bool acted) {
  if (acted) return ForcedCrashAction::Wait;
  if (now_ms < kForcedCrashDelayMs) return ForcedCrashAction::Wait;
  const uint8_t step = state_valid ? s.step : 0;
  const bool attempted = state_valid && s.attempted;
  if (attempted && step < kForcedCrashSteps) return ForcedCrashAction::Report;
  if (step >= kForcedCrashSteps) return ForcedCrashAction::Done;
  switch (step) {
    case 0: return ForcedCrashAction::IntWdt;
    case 1: return ForcedCrashAction::TaskWdt;
    case 2: return ForcedCrashAction::Panic;
    case 3: return ForcedCrashAction::BadSp;
    default: return ForcedCrashAction::BadSpNested;
  }
}

ForcedCrashAction forcedCrashSkip(ForcedCrashState& st, uint32_t now_ms, bool walks, bool twdt_on,
                                  uint8_t* skipped) {
  for (;;) {
    const ForcedCrashAction a = forcedCrashDecide(true, st, now_ms, false);
    const bool skip = (a == ForcedCrashAction::TaskWdt && !twdt_on) ||
                      ((a == ForcedCrashAction::BadSp || a == ForcedCrashAction::BadSpNested) && !walks);
    if (!skip) return a;
    st.step = uint8_t(st.step + 1);
    st.attempted = 0;
    if (skipped) *skipped = uint8_t(*skipped | (1u << (st.step - 1)));
  }
}

bool forcedCrashChecksRecord(uint8_t n, bool record_kept) {
  return record_kept && forcedCrashExpected(n) == ForcedResetKind::Panic;
}

ForcedResetKind forcedCrashExpected(uint8_t n) {
  switch (n) {
    case 1: return ForcedResetKind::IntWdt;
    case 2: return ForcedResetKind::TaskWdt;
    case 3:
    case 4:
    case 5: return ForcedResetKind::Panic;
    default: return ForcedResetKind::Other;
  }
}

bool forcedCrashRecordOk(uint8_t n, bool have, bool corrupt, bool pc_ok, bool has_reason) {
  switch (n) {
    case 3: return have && pc_ok && has_reason && !corrupt;   // a clean stack walks to the end
    case 4: return have && pc_ok && has_reason && corrupt;    // the bad sp is refused, and said so
    case 5: return have && pc_ok && has_reason && corrupt;    // the walk faulted; the first record stands, marked
    default: return true;
  }
}

const char* forcedResetKindName(ForcedResetKind k) {
  switch (k) {
    case ForcedResetKind::IntWdt: return "INT_WDT";
    case ForcedResetKind::TaskWdt: return "TASK_WDT";
    case ForcedResetKind::Panic: return "PANIC";
    default: return "OTHER";
  }
}

const char* forcedCrashStepName(uint8_t n) {
  switch (n) {
    case 1: return "interrupt watchdog";
    case 2: return "task watchdog";
    case 3: return "panic";
    case 4: return "panic, bad stack pointer";
    case 5: return "panic, walk faults in the handler";
    default: return "?";
  }
}

#if defined(OFFBAND_DIAG_FORCED_CRASH) && defined(OFFBAND_CRASHLOG_ESP32)

namespace {
constexpr uint32_t kMagic = 0x46435253;   // "FCRS"
struct State {
  uint32_t magic;
  ForcedCrashState s;
};
OFFBAND_RETAINED State s_state;
bool s_acted = false;

ForcedResetKind thisBootKind() {
  switch (esp_reset_reason()) {
    case ESP_RST_INT_WDT: return ForcedResetKind::IntWdt;
    case ESP_RST_TASK_WDT: return ForcedResetKind::TaskWdt;
    case ESP_RST_PANIC: return ForcedResetKind::Panic;
    default: return ForcedResetKind::Other;
  }
}

void store(uint8_t step, uint8_t attempted) {
  s_state.s.step = step;
  s_state.s.attempted = attempted;
  __sync_synchronize();
  s_state.magic = kMagic;
  __sync_synchronize();
}

// The deliberate fault, in a function of its own so the next boot can tell
// "the record names the fault" from "the record names the recorder".
[[noreturn]] __attribute__((noinline)) void faultHere() {
  *reinterpret_cast<volatile uint32_t*>(0) = 0xDEAD;
  for (;;) {}
}
constexpr uint32_t kFaultSpan = 64;   // faultHere is a few instructions; the store is near its start

bool pcInFault(uint32_t pc) {
  const uint32_t f = uint32_t(reinterpret_cast<uintptr_t>(&faultHere));
  return pc >= f && pc < f + kFaultSpan;
}
}  // namespace

void forcedCrashTick(uint32_t now_ms) {
  const bool valid = s_state.magic == kMagic && s_state.s.step <= kForcedCrashSteps && s_state.s.attempted <= 1;
  ForcedCrashState st = valid ? s_state.s : ForcedCrashState{0, 0};
  ForcedCrashAction a = forcedCrashDecide(valid, st, now_ms, s_acted);
  if (a == ForcedCrashAction::Wait) return;

  if (a == ForcedCrashAction::Report) {
    const uint8_t n = uint8_t(st.step + 1);
    const ForcedResetKind want = forcedCrashExpected(n);
    const ForcedResetKind got = thisBootKind();
    bool ok = want == got;
    if (forcedCrashChecksRecord(n, panicRecordKept())) {
      uint32_t pc = 0;
      bool corrupt = false;
      bool has_reason = false;
      const bool have = panicRecordReported(&pc, &corrupt, &has_reason);
      const bool rec_ok = forcedCrashRecordOk(n, have, corrupt, pcInFault(pc), has_reason);
      crashLogf("[forced] step %u record: %s pc=0x%08lx in_fault=%d corrupt=%d reason=%d -> %s",
                unsigned(n), have ? "present" : "MISSING", (unsigned long)pc, int(pcInFault(pc)),
                int(corrupt), int(has_reason), rec_ok ? "PASS" : "FAIL");
      ok = ok && rec_ok;
    }
    crashLogf("[forced] step %u %s: expected %s, got %s -> %s", unsigned(n), forcedCrashStepName(n),
              forcedResetKindName(want), forcedResetKindName(got), ok ? "PASS" : "FAIL");
    st.step = n;   // moves on either way: a FAIL is reported, never retried forever
    st.attempted = 0;
    store(st.step, st.attempted);
  }

  s_acted = true;
  // Skip, and say so, the steps this build cannot run, then go straight on to
  // the next one this boot. The loop task off the task watchdog would make
  // step 2 hang forever instead of resetting; a record that doesn't walk the
  // frames itself (Arduino 3, RISC-V) has no walk for steps 4-5 to corrupt.
  uint8_t skipped = 0;
  a = forcedCrashSkip(st, now_ms, panicRecordWalks(), esp_task_wdt_status(nullptr) == ESP_OK, &skipped);
  for (uint8_t i = 1; i <= kForcedCrashSteps; i++) {
    if (!(skipped & (1u << (i - 1)))) continue;
    crashLogf("[forced] step %u %s: SKIPPED, %s", unsigned(i), forcedCrashStepName(i),
              forcedCrashExpected(i) == ForcedResetKind::TaskWdt
                  ? "the loop task is not on the task watchdog"
                  : "this build's panic record does not walk the frames itself");
  }
  if (skipped) store(st.step, 0);
  if (a == ForcedCrashAction::Done) {
    crashLogf("[forced] sequence complete (power-cycle to repeat)");
    return;
  }

  const uint8_t n = uint8_t(st.step + 1);
  store(st.step, 1);   // attempted: the next boot checks what reset it got
  crashLogf("[forced] step %u of %u: %s in 1 s", unsigned(n), unsigned(kForcedCrashSteps), forcedCrashStepName(n));
  delay(1000);   // let the line reach the UART mirror
  ResetTraceScope rt(Activity::ForcedCrash, n);
  switch (a) {
    case ForcedCrashAction::IntWdt:
      portDISABLE_INTERRUPTS();
      for (;;) {}
    case ForcedCrashAction::TaskWdt:
      for (;;) {}   // interrupts on: the tick runs, the loop task never yields
    case ForcedCrashAction::BadSp:
      panicRecordInjectBadSp(1);
      faultHere();
    case ForcedCrashAction::BadSpNested:
      panicRecordInjectBadSp(2);
      faultHere();
    case ForcedCrashAction::Panic:
    default:
      faultHere();
  }
}

#else

void forcedCrashTick(uint32_t) {}

#endif

}  // namespace offband
