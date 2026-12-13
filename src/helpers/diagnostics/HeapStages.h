#pragma once

// Internal-RAM use by boot stage (#2515). Diag builds set OFFBAND_HEAP_STAGES;
// every other build compiles each call to nothing.
//
// heapStage() only records numbers, so it is safe before MeshLog is up.
// heapStagesReport() prints the table. It runs at the end of setup() and
// again from loop() once USB is up, because a native-USB board loses
// everything printed during boot.
//
// Single task only: every caller is setup() or code it calls (UITask::begin),
// so the table takes no lock. Never call it from a constructor, an ISR or
// another task.

#if defined(OFFBAND_HEAP_STAGES) && defined(ESP32)
#include <Arduino.h>
#include <MeshLog.h>
#include <esp_heap_caps.h>

namespace offband {

struct HeapStage {
  const char* name;
  uint32_t ms;
  uint32_t int_free;
  uint32_t int_largest;
  uint32_t psram_free;
};

constexpr int kHeapStagesMax = 32;

inline HeapStage* heapStageTable() {
  static HeapStage s_table[kHeapStagesMax];
  return s_table;
}

inline int& heapStageCount() {
  static int s_count = 0;
  return s_count;
}

inline void heapStage(const char* name) {
  int& n = heapStageCount();
  if (n >= kHeapStagesMax) return;
  heapStageTable()[n++] = {name, (uint32_t)millis(),
                           (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                           (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                           (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM)};
}

// Each row gives the internal RAM the stage took since the row before it.
inline void heapStagesReport() {
  const int n = heapStageCount();
  mesh_log_line(MLOG_BOOT, "[heap] stages=%d int total=%u\n", n,
                (unsigned)heap_caps_get_total_size(MALLOC_CAP_INTERNAL));
  for (int i = 0; i < n; i++) {
    const HeapStage& s = heapStageTable()[i];
    const long took = i ? long(heapStageTable()[i - 1].int_free) - long(s.int_free) : 0;
    mesh_log_line(MLOG_BOOT, "[heap] %2d %6lums int free=%u largest=%u took=%ld psram free=%u %s\n", i,
                  (unsigned long)s.ms, (unsigned)s.int_free, (unsigned)s.int_largest, took,
                  (unsigned)s.psram_free, s.name);
  }
}

}  // namespace offband

#define OFFBAND_HEAP_STAGE(name) offband::heapStage(name)
#define OFFBAND_HEAP_STAGES_REPORT() offband::heapStagesReport()
#else
#define OFFBAND_HEAP_STAGE(name) ((void)0)
#define OFFBAND_HEAP_STAGES_REPORT() ((void)0)
#endif
