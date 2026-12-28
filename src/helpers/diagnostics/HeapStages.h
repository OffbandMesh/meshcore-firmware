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
#include <esp_memory_utils.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

extern "C" int _heap_start;  // linker: where the internal heap begins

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

// #2740: every task's stack, where it sits, and its cost. A heap-allocated
// stack is one heap block, so its allocated size is what it really takes; a
// static stack (the idle tasks) lives in .bss below _heap_start and is
// already counted in the image, so it is only named. The TaskStatus_t array
// is borrowed from PSRAM so the report does not take the RAM it measures.
// DMA-capable free RAM is printed too: the SD driver's buffers need it.
inline void heapTasksReport() {
  mesh_log_line(MLOG_BOOT, "[heap] now int free=%u largest=%u dma free=%u largest=%u\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
  const UBaseType_t cap = uxTaskGetNumberOfTasks() + 4;
  TaskStatus_t* tasks = static_cast<TaskStatus_t*>(
      heap_caps_malloc(cap * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM));
  if (!tasks) {
    mesh_log_line(MLOG_BOOT, "[heap] task list: no PSRAM for the table\n");
    return;
  }
  const UBaseType_t n = uxTaskGetSystemState(tasks, cap, nullptr);
  uint32_t int_heap_stacks = 0;
  for (UBaseType_t i = 0; i < n; i++) {
    const TaskStatus_t& t = tasks[i];
    void* base = t.pxStackBase;
    const bool psram = esp_ptr_external_ram(base);
    const bool int_heap = esp_ptr_internal(base) && uintptr_t(base) >= uintptr_t(&_heap_start);
    const unsigned size = (psram || int_heap) ? unsigned(heap_caps_get_allocated_size(base)) : 0;
    if (int_heap) int_heap_stacks += size;
    mesh_log_line(MLOG_BOOT, "[heap] task %-16s stack=%u %s unused_min=%u prio=%u\n", t.pcTaskName, size,
                  psram ? "psram" : (int_heap ? "int" : "static"),
                  unsigned(t.usStackHighWaterMark * sizeof(StackType_t)), unsigned(t.uxCurrentPriority));
  }
  mesh_log_line(MLOG_BOOT, "[heap] tasks=%u stacks on the internal heap=%u\n", unsigned(n),
                unsigned(int_heap_stacks));
  heap_caps_free(tasks);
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
  heapTasksReport();
}

}  // namespace offband

#define OFFBAND_HEAP_STAGE(name) offband::heapStage(name)
#define OFFBAND_HEAP_STAGES_REPORT() offband::heapStagesReport()
#else
#define OFFBAND_HEAP_STAGE(name) ((void)0)
#define OFFBAND_HEAP_STAGES_REPORT() ((void)0)
#endif
