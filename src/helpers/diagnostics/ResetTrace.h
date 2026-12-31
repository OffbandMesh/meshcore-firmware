#pragma once

// What each core was doing when the chip reset, kept across the reset (#2263).
//
// WHY IT IS WRITTEN AHEAD OF TIME. On 2026-11-23 the R8 GUI board reset on an
// interrupt watchdog with the flash/PSRAM bus wedged: the panic handler lives
// in flash, the CPU could not fetch it, and nothing printed (#2165). A record
// that has to be written at the moment of failure is lost exactly then. So
// this one is written as work happens -- each marked step stores its name on
// entry -- and at any instant it already says what each core is doing. The
// reset only has to leave it alone.
//
// WHERE IT LIVES. RTC_NOINIT memory on ESP32. Measured on the ESP32-S3 (R8,
// 2026-11-23 capture): it survived 5/5 interrupt-watchdog resets and 3/3
// brown-outs; a power-on reset clears it. Other chips are unmeasured, and the
// report never claims more than it found. On host builds it is plain static
// storage so the tests exercise the same code.
//
// The next boot prints one "[reset]" line through crashLogf, so it reaches the
// UART log mirror, CrashLog's retained ring, the TF-card boot record and
// Settings > Debug. Every role, every build.

#include <stddef.h>
#include <stdint.h>

#include "CrashLog.h"   // platform selector (OFFBAND_CRASHLOG_*) and OFFBAND_RETAINED

namespace offband {

// What a core is doing. Values are stored in retained memory and compared
// across boots: append only, never renumber.
enum class Activity : uint8_t {
  Idle = 0,     // no marked step open: printed UNMARKED, not idle -- the core
                // may well be running unmarked code (Gemini review, #2266)
  Boot,         // setup() before the main loop runs
  LoopMesh,     // the_mesh.loop()
  LoopUi,       // ui_task.loop()
  LoopWifi,     // Wi-Fi / TCP servicing in the loop
  LoopSensors,  // sensors.loop()
  LoopSerial,   // the companion interface (BLE/USB/TCP frames)
  FlashWrite,   // a file write on the internal filesystem; arg = ResetTraceFile
  NvsWrite,     // an NVS commit; arg = ResetTraceFile
  SdMount,      // TF card mount or probe
  SdWrite,      // TF card write
  LoraTx,       // radio transmit, start to TX-done
  BleNotify,    // a BLE notification out to the client
  ForcedCrash,  // the diag-only `crash` command
  BleStack,     // the whole Bluetooth stack stopping (arg 0) or starting (arg 1), #2944
  kCount       // not an activity: one past the last
};

// For FlashWrite / NvsWrite: which file. Append only.
enum ResetTraceFile : uint16_t {
  kRtFileNone = 0,
  kRtFilePrefs,
  kRtFileContacts,
  kRtFileChannels,
  kRtFileBootCount,
  kRtFileOther,
  kRtFileCount
};

constexpr uint32_t kResetTraceMagic = 0x43525452;   // "RTRC"
constexpr uint8_t kResetTraceMaxCores = 2;
constexpr uint8_t kResetTraceMaxDepth = 8;

// activity, depth and arg share one aligned 32-bit word so a marker updates
// them with a single store: a reset can never land between them and pair an
// activity with another one's argument (Gemini review, #2265).
struct ResetTraceCore {
  union {
    struct {
      uint8_t activity;
      uint8_t depth;
      uint16_t arg;
    };
    uint32_t word;
  };
  uint32_t since_ms;   // millis() when the activity started
};
static_assert(sizeof(ResetTraceCore) == 8, "one 32-bit word plus the start time");

struct ResetTraceRecord {
  uint32_t magic;
  uint32_t boot;       // boot count of the boot that wrote it
  uint32_t check;      // ~magic ^ boot
  uint32_t last_ms;    // millis() at the last tick: the uptime it reached
  uint16_t vbat_mv;    // last battery reading, 0 = none yet
  uint8_t flags;       // kResetTraceFlag*
  uint8_t cores;       // core slots in use
  // Work that spans loop passes, so it outlives every scope. Each is its own
  // byte, written with a single store: a read-modify-write on a shared flags
  // byte would race between cores and can drop the other bit (Gemini review,
  // #2266), and RTC memory has no atomic instructions to fix that with.
  uint8_t tx_on;          // 1 while the radio is transmitting (start to TX-done)
  uint8_t contacts_open;  // 1 while a sliced contacts save has its temp file open
  uint16_t reserved;
  uint32_t tx_since_ms;   // with tx_on: when the transmit started
  ResetTraceCore core[kResetTraceMaxCores];
};

constexpr uint8_t kResetTraceFlagTaskWdt = 1 << 0;
// The panic handler reached esp_panic_handler (PanicRecord's wrapper set it).
// After an interrupt watchdog, its ABSENCE is the evidence: the panic path
// never ran, which is what a wedged flash/PSRAM bus looks like (#2165).
constexpr uint8_t kResetTraceFlagPanic = 1 << 1;
constexpr uint8_t kResetTraceFlagsKnown = kResetTraceFlagTaskWdt | kResetTraceFlagPanic;

// ---- Pure codec (host-tested) ------------------------------------------------

enum class ResetTraceVerdict : uint8_t {
  PowerOn,   // power was off: retained memory holds nothing of ours
  NoRecord,  // header absent: never written, or overwritten
  Corrupt,   // header present, a field out of range
  Older,     // written by an earlier boot than the one just before this
  Valid,     // written by the boot just before this one
};

// Judges a record left by an earlier boot. `this_boot` is the current boot
// count; a valid record was written by this_boot - 1. `power_on` short-cuts to
// PowerOn without reading the record (its contents are power-up noise).
ResetTraceVerdict resetTraceJudge(const ResetTraceRecord& r, uint32_t this_boot, bool power_on);

const char* resetTraceActivityName(uint8_t activity);   // "?" when out of range
const char* resetTraceFileName(uint16_t file);           // "?" when out of range

// Formats the "[reset] ..." line (no trailing newline). Returns its length.
// `safeboot_sleeps` (#2310): how many SafeBoot sleeps came between the reset and
// this boot. Non-zero adds " safeboot_sleeps=N", so a reader knows the reason
// was carried across a hold rather than read from this boot's chip state.
size_t resetTraceFormat(char* out, size_t cap, const ResetTraceRecord& r, ResetTraceVerdict v,
                        const char* reason, uint32_t this_boot, uint16_t safeboot_sleeps = 0);

// ---- Runtime ----------------------------------------------------------------

// Reads the record the previous boot left, formats the [reset] line into `out`
// (and logs it through crashLogf), then starts this boot's record. Call once,
// right after crashLogBegin(). Returns the line length.
size_t resetTraceBoot(uint32_t this_boot, const char* reason, bool power_on, char* out, size_t cap,
                      uint16_t safeboot_sleeps = 0);

// Keeps last_ms current. Cheap; call every loop.
void resetTraceTick(uint32_t now_ms);
void resetTraceSetBattery(uint16_t mv);
void resetTraceSetFlag(uint8_t flag);
// The same, safe to call from a panic or watchdog ISR: IRAM-resident on
// ESP32 and a plain store, so it never fetches from flash (Gemini review,
// #2267). Like resetTraceSetFlag it does nothing before resetTraceBoot() has
// run, so a panic that early prints its [panic] line beside panic_ran=0.
void resetTraceSetFlagFromIsr(uint8_t flag);
// LoRa transmit start (true) and TX-done or abort (false). A transmit is the
// board's biggest current step, so a reset during one points at the supply.
void resetTraceLoraTx(bool on);
// The GUI's sliced contacts save: begin (true) and finish (false). A reset
// between slices is otherwise reported as whatever ran in between.
void resetTraceContactsSave(bool open);

// The [reset] line this boot printed, for Settings > Debug. "" before boot.
const char* resetTraceBootLine();

// Marks the current core as doing `a` until the matching exit, which restores
// whatever it was doing before. Use ResetTraceScope rather than calling these.
//
// Task context only, never from an ISR. No lock: two tasks preempting each
// other on one core can interleave scopes, and the depth count can then be
// off by one. Depth is a sanity bound, not part of the report, and the slot
// still holds what that core started last -- the thing the report needs. The
// host tests are single-threaded and do not exercise any of this.
struct ResetTraceSaved {
  uint8_t core;
  uint8_t activity;
  uint16_t arg;
  uint32_t since_ms;
};
ResetTraceSaved resetTraceEnter(Activity a, uint16_t arg);
void resetTraceExit(const ResetTraceSaved& saved);

class ResetTraceScope {
 public:
  explicit ResetTraceScope(Activity a, uint16_t arg = 0) : _saved(resetTraceEnter(a, arg)) {}
  ~ResetTraceScope() { resetTraceExit(_saved); }
  ResetTraceScope(const ResetTraceScope&) = delete;
  ResetTraceScope& operator=(const ResetTraceScope&) = delete;

 private:
  ResetTraceSaved _saved;
};

#ifdef OFFBAND_CRASHLOG_HOST
// Test-only: the live record, so tests can corrupt it or simulate a reset,
// and the clock the markers read.
ResetTraceRecord& resetTraceTestRecord();
void resetTraceTestSetClock(uint32_t now_ms);
#endif

}  // namespace offband
