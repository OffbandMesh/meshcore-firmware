// See ResetTrace.h (#2263).
#include "ResetTrace.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if defined(OFFBAND_CRASHLOG_ESP32)
  #include <Arduino.h>
  #include <esp_idf_version.h>
  #include <freertos/FreeRTOS.h>
  #include <freertos/task.h>
#elif defined(OFFBAND_CRASHLOG_NRF52)
  #include <Arduino.h>
#endif

namespace offband {

namespace {

const char* const kActivityNames[] = {
    "UNMARKED",    "BOOT",     "LOOP_MESH", "LOOP_UI",  "LOOP_WIFI",  "LOOP_SENSORS", "LOOP_SERIAL",
    "FLASH_WRITE", "NVS_WRITE", "SD_MOUNT", "SD_WRITE", "LORA_TX",    "BLE_NOTIFY",   "FORCED_CRASH",
    "BLE_STACK",
};
static_assert(sizeof(kActivityNames) / sizeof(kActivityNames[0]) == size_t(Activity::kCount),
              "every Activity needs a name, in order");

const char* const kFileNames[] = {"none", "prefs", "contacts", "channels", "bootcount", "other"};
static_assert(sizeof(kFileNames) / sizeof(kFileNames[0]) == size_t(kRtFileCount),
              "every ResetTraceFile needs a name, in order");

bool takesFileArg(uint8_t a) {
  return a == uint8_t(Activity::FlashWrite) || a == uint8_t(Activity::NvsWrite);
}

// Appends with bounds; keeps `o` at most cap - 1 so out stays terminated.
void put(char* out, size_t cap, size_t& o, const char* fmt, ...) __attribute__((format(printf, 4, 5)));
void put(char* out, size_t cap, size_t& o, const char* fmt, ...) {
  if (o + 1 >= cap) return;
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(out + o, cap - o, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  o += size_t(n);
  if (o >= cap) o = cap - 1;
}

// ---- storage ----

OFFBAND_RETAINED ResetTraceRecord s_rec;
bool s_started = false;   // ordinary RAM: false until this boot's record is set up
bool s_left_boot = false;   // the first tick has moved idle cores off BOOT
char s_line[192] = "";

#ifdef OFFBAND_CRASHLOG_HOST
uint32_t s_test_clock = 0;
#endif

uint32_t nowMs() {
#ifdef OFFBAND_CRASHLOG_HOST
  return s_test_clock;
#else
  return millis();
#endif
}

// Orders the stores around it for the compiler AND the CPU (memw on Xtensa,
// dmb on ARM). The record is read after a reset, by a different boot, so
// "written in program order" has to be true in memory, not only in source.
inline void barrier() { __sync_synchronize(); }

// One store for activity + depth + arg (see ResetTraceCore).
inline void storeWord(ResetTraceCore& c, uint8_t activity, uint8_t depth, uint16_t arg) {
  ResetTraceCore t;
  t.activity = activity;
  t.depth = depth;
  t.arg = arg;
  *reinterpret_cast<volatile uint32_t*>(&c.word) = t.word;
}

uint8_t coreId() {
#if defined(OFFBAND_CRASHLOG_ESP32)
  const BaseType_t c = xPortGetCoreID();
  return c >= 0 && c < kResetTraceMaxCores ? uint8_t(c) : 0;
#else
  return 0;
#endif
}

uint8_t coreCount() {
#if defined(OFFBAND_CRASHLOG_ESP32)
  return portNUM_PROCESSORS < kResetTraceMaxCores ? uint8_t(portNUM_PROCESSORS) : kResetTraceMaxCores;
#else
  return 1;
#endif
}

}  // namespace

// ---- codec ----

const char* resetTraceActivityName(uint8_t a) {
  return a < uint8_t(Activity::kCount) ? kActivityNames[a] : "?";
}

const char* resetTraceFileName(uint16_t f) { return f < kRtFileCount ? kFileNames[f] : "?"; }

ResetTraceVerdict resetTraceJudge(const ResetTraceRecord& r, uint32_t this_boot, bool power_on) {
  if (power_on) return ResetTraceVerdict::PowerOn;
  if (r.magic != kResetTraceMagic || r.check != (~kResetTraceMagic ^ r.boot)) return ResetTraceVerdict::NoRecord;
  if (r.cores == 0 || r.cores > kResetTraceMaxCores || (r.flags & ~kResetTraceFlagsKnown) != 0 || r.tx_on > 1 ||
      r.contacts_open > 1) {
    return ResetTraceVerdict::Corrupt;
  }
  for (uint8_t i = 0; i < r.cores; i++) {
    const ResetTraceCore& c = r.core[i];
    if (c.activity >= uint8_t(Activity::kCount) || c.depth > kResetTraceMaxDepth) return ResetTraceVerdict::Corrupt;
    if (takesFileArg(c.activity) && c.arg >= kRtFileCount) return ResetTraceVerdict::Corrupt;
  }
  // A platform with no boot counter passes 0 (nRF52 today). The record is
  // rewritten every boot, so it can only be older when a boot died before
  // reaching resetTraceBoot(); without a counter that case can't be told
  // apart, and the line says boot=n/a rather than claiming an order.
  if (this_boot != 0 && r.boot != this_boot - 1) return ResetTraceVerdict::Older;
  return ResetTraceVerdict::Valid;
}

size_t resetTraceFormat(char* out, size_t cap, const ResetTraceRecord& r, ResetTraceVerdict v, const char* reason,
                        uint32_t this_boot, uint16_t safeboot_sleeps) {
  if (!out || cap == 0) return 0;
  out[0] = 0;
  size_t o = 0;
  put(out, cap, o, "[reset] reason=%s", reason && reason[0] ? reason : "?");
  if (this_boot) {
    put(out, cap, o, " boot=%lu", (unsigned long)this_boot);
  } else {
    put(out, cap, o, " boot=n/a");
  }
  // #2310: the reason came from before a SafeBoot hold, not from this boot's chip.
  if (safeboot_sleeps) put(out, cap, o, " safeboot_sleeps=%u", unsigned(safeboot_sleeps));
  switch (v) {
    case ResetTraceVerdict::PowerOn:
      put(out, cap, o, " no record (power was off)");
      return o;
    case ResetTraceVerdict::NoRecord:
      put(out, cap, o, " no record (retained memory held none)");
      return o;
    case ResetTraceVerdict::Corrupt:
      put(out, cap, o, " record corrupt (cores=%u flags=0x%02x c0=%u/%u)", unsigned(r.cores), unsigned(r.flags),
          unsigned(r.core[0].activity), unsigned(r.core[0].depth));
      return o;
    case ResetTraceVerdict::Older:
      put(out, cap, o, " record from an older boot (written by %lu, expected %lu):", (unsigned long)r.boot,
          (unsigned long)(this_boot ? this_boot - 1 : 0));
      break;
    case ResetTraceVerdict::Valid:
      break;
  }
  if (this_boot) put(out, cap, o, " prev_boot=%lu", (unsigned long)r.boot);
  put(out, cap, o, " up=%lus", (unsigned long)(r.last_ms / 1000));
  if (r.vbat_mv) {
    put(out, cap, o, " vbat=%umV", unsigned(r.vbat_mv));
  } else {
    put(out, cap, o, " vbat=n/a");
  }
  put(out, cap, o, " twdt=%u", (r.flags & kResetTraceFlagTaskWdt) ? 1u : 0u);
  put(out, cap, o, " panic_ran=%u", (r.flags & kResetTraceFlagPanic) ? 1u : 0u);
  if (r.contacts_open) put(out, cap, o, " open=contacts-save");
  if (r.tx_on) {
    const int32_t tx_age = int32_t(r.last_ms - r.tx_since_ms);
    if (tx_age >= 0) {
      put(out, cap, o, " tx=on+%ldms", (long)tx_age);
    } else {
      put(out, cap, o, " tx=on+<tick");
    }
  } else {
    put(out, cap, o, " tx=off");
  }
  for (uint8_t i = 0; i < r.cores && i < kResetTraceMaxCores; i++) {
    const ResetTraceCore& c = r.core[i];
    put(out, cap, o, " c%u=%s", unsigned(i), resetTraceActivityName(c.activity));
    if (takesFileArg(c.activity)) {
      put(out, cap, o, "(%s)", resetTraceFileName(c.arg));
    } else if (c.arg) {
      put(out, cap, o, "(%u)", unsigned(c.arg));
    }
    // How long it had been running when the record was last ticked. Signed
    // difference, so a millis() wrap between start and tick still gives the
    // right age; a start after the last tick reads "under a tick", never a
    // negative or wrapped age (Gemini review, #2265).
    const int32_t age = int32_t(r.last_ms - c.since_ms);
    if (age >= 0) {
      put(out, cap, o, "+%ldms", (long)age);
    } else {
      put(out, cap, o, "+<tick");
    }
  }
  if (this_boot == 0) put(out, cap, o, " (no boot counter: can't tell if an earlier boot died first)");
  return o;
}

// ---- runtime ----

size_t resetTraceBoot(uint32_t this_boot, const char* reason, bool power_on, char* out, size_t cap,
                      uint16_t safeboot_sleeps) {
  const ResetTraceVerdict v = resetTraceJudge(s_rec, this_boot, power_on);
  const size_t n = resetTraceFormat(s_line, sizeof s_line, s_rec, v, reason, this_boot, safeboot_sleeps);
  crashLogf("%s", s_line);
  size_t copied = 0;
  if (out && cap) {
    copied = n < cap - 1 ? n : cap - 1;
    memcpy(out, s_line, copied);
    out[copied] = 0;
  }

  // This boot's record. Header last, so a reset part-way through leaves a
  // record that fails the check rather than one that passes with stale cores.
  s_rec.magic = 0;
  barrier();
  const uint32_t now = nowMs();
  s_rec.boot = this_boot;
  s_rec.last_ms = now;
  s_rec.vbat_mv = 0;
  s_rec.flags = 0;
  s_rec.tx_on = 0;
  s_rec.contacts_open = 0;
  s_rec.reserved = 0;
  s_rec.tx_since_ms = 0;
  s_rec.cores = coreCount();
  for (uint8_t i = 0; i < kResetTraceMaxCores; i++) {
    s_rec.core[i].since_ms = now;
    storeWord(s_rec.core[i], uint8_t(Activity::Boot), 0, 0);
  }
  s_rec.check = ~kResetTraceMagic ^ this_boot;
  barrier();
  s_rec.magic = kResetTraceMagic;
  barrier();
  s_started = true;
  s_left_boot = false;
  return copied;
}

void resetTraceTick(uint32_t now_ms) {
  if (!s_started) return;
  s_rec.last_ms = now_ms;
  // The first tick comes from the main loop: setup() is over. A core still
  // showing BOOT with nothing open on it is idle from here on, so a later
  // reset between marked steps doesn't read as "died during setup".
  if (!s_left_boot) {
    s_left_boot = true;
    for (uint8_t i = 0; i < kResetTraceMaxCores; i++) {
      ResetTraceCore& c = s_rec.core[i];
      if (c.activity == uint8_t(Activity::Boot) && c.depth == 0) {
        c.since_ms = now_ms;
        barrier();
        storeWord(c, uint8_t(Activity::Idle), 0, 0);
      }
    }
  }
}

void resetTraceSetBattery(uint16_t mv) {
  if (s_started) s_rec.vbat_mv = mv;
}

void resetTraceSetFlag(uint8_t flag) {
  if (s_started) s_rec.flags |= flag;
}

#if defined(OFFBAND_CRASHLOG_ESP32)
  #define RT_IRAM IRAM_ATTR
#else
  #define RT_IRAM
#endif

void RT_IRAM resetTraceSetFlagFromIsr(uint8_t flag) {
  if (!s_started) return;
  volatile uint8_t* f = reinterpret_cast<volatile uint8_t*>(&s_rec.flags);
  *f = uint8_t(*f | flag);
}

void resetTraceLoraTx(bool on) {
  if (!s_started) return;
  if (on) {
    s_rec.tx_since_ms = nowMs();
    barrier();
  }
  *reinterpret_cast<volatile uint8_t*>(&s_rec.tx_on) = on ? 1 : 0;
}

void resetTraceContactsSave(bool open) {
  if (!s_started) return;
  *reinterpret_cast<volatile uint8_t*>(&s_rec.contacts_open) = open ? 1 : 0;
}

const char* resetTraceBootLine() { return s_line; }

ResetTraceSaved resetTraceEnter(Activity a, uint16_t arg) {
  ResetTraceSaved saved = {0xFF, 0, 0, 0};
  if (!s_started) return saved;   // before boot: nothing to restore on exit
  const uint8_t core = coreId();
  ResetTraceCore& c = s_rec.core[core];
  ResetTraceCore cur;
  cur.word = c.word;
  saved.core = core;
  saved.activity = cur.activity;
  saved.arg = cur.arg;
  saved.since_ms = c.since_ms;
  // Start time first, then the word: a reset between the two pairs the OLD
  // activity with a slightly wrong age, never a new activity with a stale one.
  c.since_ms = nowMs();
  barrier();
  storeWord(c, uint8_t(a), cur.depth < kResetTraceMaxDepth ? uint8_t(cur.depth + 1) : cur.depth, arg);
  return saved;
}

void resetTraceExit(const ResetTraceSaved& saved) {
  if (!s_started || saved.core >= kResetTraceMaxCores) return;
  ResetTraceCore& c = s_rec.core[saved.core];
  ResetTraceCore cur;
  cur.word = c.word;
  storeWord(c, saved.activity, cur.depth > 0 ? uint8_t(cur.depth - 1) : 0, saved.arg);
  barrier();
  c.since_ms = saved.since_ms;
}

#if defined(OFFBAND_CRASHLOG_ESP32) && defined(ESP_IDF_VERSION_MAJOR) && ESP_IDF_VERSION_MAJOR >= 5
}  // namespace offband
// #2267: IDF 5 calls this from the task watchdog's ISR before it panics, so
// the trace records which watchdog fired. IDF 4.4 has no such hook; there the
// reset reason (TASK_WDT) and the [panic] reason carry it.
extern "C" void IRAM_ATTR esp_task_wdt_isr_user_handler(void) {
  offband::resetTraceSetFlagFromIsr(offband::kResetTraceFlagTaskWdt);
}
namespace offband {
#endif

#ifdef OFFBAND_CRASHLOG_HOST
ResetTraceRecord& resetTraceTestRecord() { return s_rec; }
void resetTraceTestSetClock(uint32_t now_ms) { s_test_clock = now_ms; }
#endif

}  // namespace offband
