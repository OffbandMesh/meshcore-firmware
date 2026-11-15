#include "SdBootRecord.h"

#if defined(PIN_SD_CS) && defined(OFFBAND_SD_BOOT_RECORD)

#include <stdio.h>
#include <sys/stat.h>

#include <esp_heap_caps.h>

#include <helpers/diagnostics/CrashLog.h>

// The build's git identity, so a block names the image that wrote it.
#if defined(OFFBAND_GIT_SHA)
  #define OB_BOOTREC_SHA OFFBAND_GIT_SHA
#else
  #define OB_BOOTREC_SHA "unknown"
#endif

namespace {
constexpr const char* kLog = "/sd/offband-boot.log";
constexpr const char* kOld = "/sd/offband-boot.old.log";
constexpr long kMaxBytes = 4L * 1024 * 1024;
constexpr uint32_t kEveryMs = 60UL * 1000;
// Static, not stack: the loop task's stack is not the place for 4 KB.
char s_ring[4096];

FILE* openLog() {
  struct stat st;
  if (stat(kLog, &st) == 0 && st.st_size > kMaxBytes) {
    remove(kOld);
    rename(kLog, kOld);
  }
  return fopen(kLog, "a");
}

// The ring holds NUL padding; leave it out, as the serial dump does.
void writeRing(FILE* f, const char* p, size_t n) {
  size_t i = 0;
  while (i < n) {
    size_t j = i;
    while (j < n && p[j] != '\0') j++;
    if (j > i) fwrite(p + i, 1, j - i, f);
    i = j + 1;
  }
}
}  // namespace

void SdBootRecord::tick(uint32_t now_ms) {
  if (!_boot_written) {
    FILE* f = openLog();
    if (!f) return;   // try again next pass
    _boot_written = true;
    _last = now_ms;
    char reason[72];
    const int code = offband::crashLogResetCode();
    offband::resetReasonInto(code, reason, sizeof reason);
    fprintf(f, "\n===== boot %u, card at %lu ms, build %s =====\n", (unsigned)offband::bootCounterValue(),
            (unsigned long)now_ms, OB_BOOTREC_SHA);
    fprintf(f, "reset_reason=%d (%s)\n", code, reason);
    const char* prev = nullptr;
    const size_t prev_n = offband::crashLogPreviousBoot(&prev);
    if (prev_n && prev) {
      fprintf(f, "----- previous boot's crash log (%u bytes) -----\n", (unsigned)prev_n);
      writeRing(f, prev, prev_n);
      fprintf(f, "\n----- end previous boot -----\n");
    } else {
      fprintf(f, "previous boot's crash log: none survived (power loss, brown-out or cold start)\n");
    }
    const size_t cur_n = offband::crashLogReadCurrent(s_ring, sizeof s_ring);
    fprintf(f, "----- this boot so far -----\n");
    writeRing(f, s_ring, cur_n);
    fprintf(f, "\n----- end this boot so far -----\n");
    fclose(f);
    return;
  }
  if (now_ms - _last < kEveryMs) return;
  _last = now_ms;
  FILE* f = openLog();
  if (!f) return;
  fprintf(f, "[min] up=%lus batt=%umV int free=%u min=%u psram free=%u\n", (unsigned long)(now_ms / 1000),
          (unsigned)_batt_mv, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
          (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  fclose(f);
}

#else

void SdBootRecord::tick(uint32_t now_ms) { (void)now_ms; }

#endif
