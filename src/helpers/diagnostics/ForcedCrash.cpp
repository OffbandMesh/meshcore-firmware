// See ForcedCrash.h (#2268).
#include "ForcedCrash.h"

#include "CrashLog.h"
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
    default: return ForcedCrashAction::Panic;
  }
}

ForcedResetKind forcedCrashExpected(uint8_t n) {
  switch (n) {
    case 1: return ForcedResetKind::IntWdt;
    case 2: return ForcedResetKind::TaskWdt;
    case 3: return ForcedResetKind::Panic;
    default: return ForcedResetKind::Other;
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
    crashLogf("[forced] step %u %s: expected %s, got %s -> %s", unsigned(n), forcedCrashStepName(n),
              forcedResetKindName(want), forcedResetKindName(got), want == got ? "PASS" : "FAIL");
    st.step = n;   // moves on either way: a FAIL is reported, never retried forever
    st.attempted = 0;
    store(st.step, st.attempted);
    a = forcedCrashDecide(true, st, now_ms, false);
  }

  s_acted = true;
  if (a == ForcedCrashAction::Done) {
    crashLogf("[forced] sequence complete (power-cycle to repeat)");
    return;
  }

  const uint8_t n = uint8_t(st.step + 1);
  if (a == ForcedCrashAction::TaskWdt && esp_task_wdt_status(nullptr) != ESP_OK) {
    // Not subscribed: spinning would hang the loop forever instead of resetting.
    crashLogf("[forced] step %u %s: SKIPPED, the loop task is not on the task watchdog", unsigned(n),
              forcedCrashStepName(n));
    store(n, 0);
    return;
  }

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
    case ForcedCrashAction::Panic:
    default:
      *reinterpret_cast<volatile uint32_t*>(0) = 0xDEAD;
      for (;;) {}
  }
}

#else

void forcedCrashTick(uint32_t) {}

#endif

}  // namespace offband
