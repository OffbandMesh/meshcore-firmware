// src/helpers/diagnostics/CrashLogStandard.cpp -- see CrashLogStandard.h (#472 / Epic #350)
#include "CrashLogStandard.h"
#include "CrashLog.h"          // board-agnostic core + OFFBAND_CRASHLOG_HOST selector
#include "ResetTrace.h"        // #2263: what each core was doing at the last reset
#include "PanicRecord.h"       // #2267: and where the last panic was
#include "ForcedCrash.h"       // #2268: the bench's on-purpose resets
#include "../StorageState.h"   // #2948: failed flash writes, #2949: unreadable storage
#include "../../MeshCore.h"    // MainBoard: getResetReason() / getResetReasonString()
#include "../../SafeBoot.h"    // #2310: how many sleeps a SafeBoot hold took

#if defined(OFFBAND_CRASHLOG_ESP32)
  #include <esp_system.h>      // esp_reset_reason(): tells a power-on apart
#endif

namespace offband {

#if !defined(OFFBAND_CRASHLOG_DISABLED) && !defined(OFFBAND_CRASHLOG_HOST)

// The board is held statically so the reset-reason hook can be a plain
// (non-capturing) function pointer -- CrashLog's ResetReasonHook is
// `const char* (*)()`. One board per node, set once in init.
namespace {
mesh::MainBoard* s_board = nullptr;
const char* resetReasonProvider() {
  if (!s_board) return "n/a";
  return s_board->getResetReasonString(s_board->getResetReason());
}
}  // namespace

void crashLogStandardInit(mesh::MainBoard& board, const char* role_tag) {
  s_board = &board;
  crashLogSetResetReasonHook(&resetReasonProvider);
  crashLogBegin();  // dumps a ring that survived the previous reset, if any
  // #2263: the first line of every boot says why the last one ended and what
  // each core was doing. Before this, a reset whose chip could not run code
  // (the R8 on 2026-11-23, #2165) left nothing at all.
#if defined(OFFBAND_CRASHLOG_ESP32)
  const bool power_on = esp_reset_reason() == ESP_RST_POWERON;
#else
  const bool power_on = false;   // the header check rejects power-up noise
#endif
  // #2310: after a SafeBoot hold, the board's reason is the reset that started the
  // hold, and the line says how many sleeps it was carried across.
  resetTraceBoot(bootCounterValue(), resetReasonProvider(), power_on, nullptr, 0, SafeBoot::heldSleeps());
  panicRecordReport();   // #2267: the [panic] PC and backtrace, if the last boot panicked
  crashLogf("[boot] %s up; reset=%s", role_tag ? role_tag : "node", resetReasonProvider());
}

void crashLogStandardTick(uint32_t now_ms) {
  // #2263: keeps the reset trace's uptime current. The battery is NOT read
  // here: a shared tick calling getBattMilliVolts() on every board would add a
  // periodic ADC read (and, on some boards, a divider switch) that no role
  // asked for (Gemini review, #2265). Roles that already read the battery feed
  // it with resetTraceSetBattery().
  resetTraceTick(now_ms);
  forcedCrashTick(now_ms);   // #2268: a no-op unless the bench build sets OFFBAND_DIAG_FORCED_CRASH
  crashLogTick(now_ms);
  // #1074 (F1): every role that ticks here keeps its uptime for the next boot.
  // Before this only the observer did (from heartbeatTick()), so every other
  // role's prev_boot_lasted read 0 by construction.
  crashLogUptimeTick(now_ms);
  storageLogTick(now_ms);
}

#else  // host build or explicit per-board opt-out -> no-ops

void crashLogStandardInit(mesh::MainBoard&, const char*) {}
// A board that opts out of CrashLog (RC52) still reports its storage.
void crashLogStandardTick(uint32_t now_ms) { storageLogTick(now_ms); }

#endif

}  // namespace offband
