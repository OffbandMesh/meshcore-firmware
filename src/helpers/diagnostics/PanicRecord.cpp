#include "PanicRecord.h"

#include "ResetTrace.h"   // #2267: the panic marks the reset trace

#if defined(ESP32) && defined(OFFBAND_PANIC_RECORD) && defined(__XTENSA__)

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <esp_arduino_version.h>
#include <esp_attr.h>
#include <esp_debug_helpers.h>
#include <esp_private/panic_internal.h>
#include <xtensa/xtensa_context.h>
#include <xtensa/corebits.h>
#if __has_include(<esp_memory_utils.h>)
#include <esp_memory_utils.h>          // ESP-IDF 5: esp_stack_ptr_is_sane, esp_ptr_executable
#else
#include <soc/soc_memory_types.h>      // ESP-IDF 4.4
#endif

#if ESP_ARDUINO_VERSION_MAJOR >= 3
  #include <esp32-hal.h>   // set_arduino_panic_handler(), arduino_panic_info_t
#endif

#include "CrashLog.h"

namespace {

constexpr uint32_t kMagic = 0x50414E44;   // "PAND": the layout changed, an older record is not read as one
constexpr int kFrames = 16;

struct Record {
  uint32_t magic;
  int32_t core;
  uint32_t pc, cause, vaddr;
  uint32_t sp;          // the faulting frame's a1, the first thing a corrupt stack shows
  uint32_t corrupt;     // 1: the walk stopped at a frame it could not trust
  uint32_t frames;
  uint32_t bt[kFrames];
  char reason[40];
};

// RTC memory: kept through the panic's reset, lost on power-off.
RTC_NOINIT_ATTR Record s_rec;

// Plain DRAM: a boot clears it. Set on the first entry so a fault inside the
// walk below re-enters the handler without overwriting the record of the
// crash that started it (#2263: a nested fault in this walk once replaced
// the original with the walk's own address).
bool s_entered = false;

char s_line[kFrames * 11 + 160] = "";

// What this boot's report printed, for the forced-crash check.
bool s_reported = false;
uint32_t s_reported_pc = 0;
bool s_reported_corrupt = false;
bool s_reported_reason = false;

// The stack pointer the WR8's walk faulted on, 2026-11-29 (#2355). Used
// only by the bench build's injection, referenced (as dead code) by every build.
constexpr uint32_t kBadSp = 0x80382D1C;
#ifdef OFFBAND_DIAG_FORCED_CRASH
volatile uint8_t s_inject = 0;
#endif

// A return address carries the call's window in its top bits.
inline uint32_t codeAddr(uint32_t pc) { return (pc & 0x3FFFFFFF) | 0x40000000; }

// Called last, once the record is complete with its magic set. The reason is
// often a string in flash, and a panic with the flash bus wedged faults on
// reading it; the record then keeps everything but the reason.
inline void IRAM_ATTR copyReason(const char* reason) {
  if (!reason) return;
  size_t i = 0;
  for (; i + 1 < sizeof s_rec.reason && reason[i]; i++) s_rec.reason[i] = reason[i];
  s_rec.reason[i] = 0;
}

// The first panic's reason, held until it is copied. A walk that faults never
// returns to copy it, so the re-entry it causes copies it instead (#2355: the
// WR8 bench, 2026-12-02, showed step 5 with an empty reason). Taken before
// copying, so a copy that itself faults re-enters with nothing left to copy.
const char* s_pending_reason = nullptr;

inline void IRAM_ATTR takeReason() {
  const char* r = s_pending_reason;
  s_pending_reason = nullptr;
  copyReason(r);
}

}  // namespace

#if ESP_ARDUINO_VERSION_MAJOR >= 3

// #2293: Arduino 3 defines __wrap_esp_panic_handler itself, so a second one is a
// link error. Our -Wl,--wrap=esp_panic_handler is what switches the core's
// wrapper on (nothing in the framework passes it), and the wrapper calls the
// handler registered here, inside the panic and before ESP-IDF's own handler
// prints and resets, with the backtrace already walked.
//
// The core's struct carries no exception frame, so the cause and address come
// from the EXCCAUSE and EXCVADDR special registers, which the fault set and the
// panic path does not overwrite. As with the frame before, they mean something
// only for a CPU exception; an abort or a watchdog leaves stale values there,
// and its reason string says which it was.
static void IRAM_ATTR recordPanic(arduino_panic_info_t* info, void*) {
  offband::resetTraceSetFlagFromIsr(offband::kResetTraceFlagPanic);   // #2267
  if (!info) return;
  s_rec.core = info->core;
  s_rec.pc = uint32_t(info->pc);
  uint32_t cause = 0, vaddr = 0;
  __asm__ volatile("rsr.exccause %0" : "=a"(cause));
  __asm__ volatile("rsr.excvaddr %0" : "=a"(vaddr));
  s_rec.cause = cause;
  s_rec.vaddr = vaddr;
  s_rec.reason[0] = 0;
  s_rec.frames = 0;
  for (unsigned i = 0; i < info->backtrace_len && s_rec.frames < uint32_t(kFrames); i++) {
    s_rec.bt[s_rec.frames++] = info->backtrace[i];
  }
  if (s_rec.frames == 0) s_rec.bt[s_rec.frames++] = s_rec.pc;   // no frame: the fault address alone
  s_rec.sp = 0;   // the core's struct carries no frame, so no stack pointer to keep
  // #2355: the core makes the same sanity test before its walk and says when it
  // stopped at a frame it could not trust.
  s_rec.corrupt = info->backtrace_corrupt ? 1 : 0;
  s_rec.magic = kMagic;
  copyReason(info->reason);
}

// Registered before setup() runs, so a crash during boot is recorded as the
// linker wrap records it on Arduino 2. The slot holds one handler; nothing
// else in the firmware sets it.
__attribute__((constructor)) static void registerPanicRecord() {
  set_arduino_panic_handler(recordPanic, nullptr);
}

#else  // Arduino 2: no wrapper in the core, so the wrap is ours.

extern "C" void __real_esp_panic_handler(panic_info_t* info);

// Runs inside the panic, before ESP-IDF's handler prints and resets. Only
// plain stores and the stack walk the handler itself uses; nothing that
// allocates, locks or logs.
extern "C" void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t* info) {
  // #2267: the handler got this far, so the reset trace can say "the panic
  // path ran" -- and its absence after an interrupt watchdog says it didn't
  // (the #2165 case: panic code in flash, flash bus wedged).
  offband::resetTraceSetFlagFromIsr(offband::kResetTraceFlagPanic);
  // Test-and-set, so two cores panicking together can't both write the record.
  if (info && !__atomic_test_and_set(&s_entered, __ATOMIC_ACQUIRE)) {
    s_rec.core = info->core;
    s_rec.pc = uint32_t(info->addr);
    s_rec.cause = 0;
    s_rec.vaddr = 0;
    s_rec.sp = 0;
    s_rec.corrupt = 0;
    s_rec.reason[0] = 0;
    // The fault address alone, and the record complete, before any walk: if
    // the walk faults, this is what the next boot reports.
    s_rec.bt[0] = s_rec.pc;
    s_rec.frames = 1;
    const XtExcFrame* f = static_cast<const XtExcFrame*>(info->frame);
#ifdef OFFBAND_DIAG_FORCED_CRASH
    const uint8_t inject = s_inject;
#else
    constexpr uint8_t inject = 0;
#endif
    const uint32_t sp = f ? (inject ? kBadSp : uint32_t(f->a1)) : 0;
    if (f) {
      s_rec.cause = uint32_t(f->exccause);
      s_rec.vaddr = uint32_t(f->excvaddr);
      s_rec.sp = sp;
      s_rec.bt[0] = uint32_t(f->pc);
      // Corrupt until the walk finishes: a fault inside the walk never comes
      // back to clear it, and the next boot still says the stack was bad.
      s_rec.corrupt = 1;
    }
    s_rec.magic = kMagic;
    s_pending_reason = info->reason;
    if (f) {
      esp_backtrace_frame_t bt = {};
      bt.pc = uint32_t(f->pc);
      bt.sp = sp;
      bt.next_pc = uint32_t(f->a0);
      bt.exc_frame = f;
      // The same test ESP-IDF's printer makes before its first step: the
      // step reads below sp, so a wild sp faults inside this handler.
      // (inject 2: bypassed on the bench, to prove the re-entry guard.)
      bool sane = inject == 2 ||
                  (esp_stack_ptr_is_sane(bt.sp) &&
                   (esp_ptr_executable(reinterpret_cast<void*>(codeAddr(bt.pc))) ||
                    s_rec.cause == EXCCAUSE_INSTR_PROHIBITED));
      while (sane && s_rec.frames < uint32_t(kFrames) && bt.next_pc) {
        sane = esp_backtrace_get_next_frame(&bt);
        s_rec.bt[s_rec.frames++] = bt.pc;
      }
      s_rec.corrupt = sane ? 0 : 1;
    }
    takeReason();
  } else {
    // A fault inside the walk above lands here: the record stands, and the
    // reason the walk never got back to copy is copied now.
    takeReason();
  }
  __real_esp_panic_handler(info);
}

#endif  // ESP_ARDUINO_VERSION_MAJOR

namespace offband {

void panicRecordReport() {
  const bool plausible = s_rec.magic == kMagic && (s_rec.core == 0 || s_rec.core == 1) &&
                         s_rec.frames >= 1 && s_rec.frames <= uint32_t(kFrames);
  s_rec.magic = 0;   // once: a clean reboot after this reports nothing
  // RTC memory holds whatever it powered up with; a record that can't be
  // one isn't reported as a crash.
  if (!plausible) return;
  s_reported = true;
  s_reported_pc = s_rec.pc;
  s_reported_corrupt = s_rec.corrupt != 0;
  char bt[kFrames * 11 + 1];
  size_t o = 0;
  const uint32_t n = s_rec.frames <= uint32_t(kFrames) ? s_rec.frames : uint32_t(kFrames);
  for (uint32_t i = 0; i < n && o + 12 < sizeof bt; i++) {
    // Put the code region's bits back, as ESP-IDF's backtrace printer does.
    const uint32_t pc = codeAddr(s_rec.bt[i]);
    static const char kHex[] = "0123456789abcdef";
    bt[o++] = ' ';
    bt[o++] = '0';
    bt[o++] = 'x';
    for (int s = 28; s >= 0; s -= 4) bt[o++] = kHex[(pc >> s) & 0xF];
  }
  bt[o] = 0;
  s_rec.reason[sizeof s_rec.reason - 1] = 0;
  s_reported_reason = s_rec.reason[0] != 0;
  snprintf(s_line, sizeof s_line, "[panic] core=%d reason=%s pc=0x%08lx cause=%lu vaddr=0x%08lx sp=0x%08lx bt:%s%s",
           int(s_rec.core), s_rec.reason, (unsigned long)s_rec.pc, (unsigned long)s_rec.cause,
           (unsigned long)s_rec.vaddr, (unsigned long)s_rec.sp, bt, s_rec.corrupt ? " |<-CORRUPTED" : "");
  // #2267: through CrashLog, so it reaches the UART mirror, the retained ring
  // and the TF-card record from the shared boot path on every role. The GUI
  // re-logs panicRecordLine() into MeshLog once capture is on.
  crashLogf("%s", s_line);
}

const char* panicRecordLine() { return s_line; }

// On Arduino 3 the core walks before calling us, so the bench's bad-stack
// injection cannot reach that walk: the steps that rely on it are skipped.
bool panicRecordWalks() { return ESP_ARDUINO_VERSION_MAJOR < 3; }

bool panicRecordKept() { return true; }

bool panicRecordReported(uint32_t* pc, bool* corrupt, bool* has_reason) {
  if (pc) *pc = s_reported_pc;
  if (corrupt) *corrupt = s_reported_corrupt;
  if (has_reason) *has_reason = s_reported_reason;
  return s_reported;
}

void panicRecordInjectBadSp(uint8_t mode) {
#ifdef OFFBAND_DIAG_FORCED_CRASH
  s_inject = mode;
#else
  (void)mode;
#endif
}

}  // namespace offband

#elif defined(ESP32) && defined(OFFBAND_PANIC_RECORD)

// #2267: RISC-V ESP32 (C3/C6). The build links --wrap=esp_panic_handler for
// every ESP32 env, so the wrapper must exist here too. There is no Xtensa
// frame to walk, so this records only that the panic path ran.
#include <esp_arduino_version.h>
#include <esp_attr.h>
#include <esp_private/panic_internal.h>

#if ESP_ARDUINO_VERSION_MAJOR >= 3
// The C6 envs build on Arduino 3, whose core defines __wrap_esp_panic_handler
// itself (as #2293 found on Xtensa), so a second one is a link error. The
// core's wrapper calls a registered handler instead.
#include <esp32-hal.h>   // set_arduino_panic_handler()

static void IRAM_ATTR markPanic(arduino_panic_info_t*, void*) {
  offband::resetTraceSetFlagFromIsr(offband::kResetTraceFlagPanic);
}

__attribute__((constructor)) static void registerPanicMark() {
  set_arduino_panic_handler(markPanic, nullptr);
}
#else
extern "C" void __real_esp_panic_handler(panic_info_t* info);

extern "C" void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t* info) {
  offband::resetTraceSetFlagFromIsr(offband::kResetTraceFlagPanic);
  __real_esp_panic_handler(info);
}
#endif

namespace offband {
void panicRecordReport() {}
const char* panicRecordLine() { return ""; }
bool panicRecordWalks() { return false; }
bool panicRecordKept() { return false; }
bool panicRecordReported(uint32_t*, bool*, bool*) { return false; }
void panicRecordInjectBadSp(uint8_t) {}
}  // namespace offband

#else

namespace offband {
void panicRecordReport() {}
const char* panicRecordLine() { return ""; }
bool panicRecordWalks() { return false; }
bool panicRecordKept() { return false; }
bool panicRecordReported(uint32_t*, bool*, bool*) { return false; }
void panicRecordInjectBadSp(uint8_t) {}
}  // namespace offband

#endif
