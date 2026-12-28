#include "TableStorage.h"

#include <stdlib.h>

#if defined(ESP32)
  #include <sdkconfig.h>   // CONFIG_SPIRAM, CONFIG_SPIRAM_BOOT_INIT
  #include <esp_heap_caps.h>
  #include <esp_system.h>
  #include <stdio.h>
  #if defined(CONFIG_SPIRAM) && !defined(CONFIG_SPIRAM_BOOT_INIT)
    #include <esp_psram.h>
    #include <esp32-hal-psram.h>
  #endif
#endif

namespace offband {

namespace {
// Zero-initialized static storage, so tableNote() works from any global
// constructor, whatever the order.
TableRecord s_records[kTableRecordsMax];
int s_count;
}  // namespace

void* tableAllocWith(const TableHeap& heap, size_t bytes, TablePlace* place) {
  // #2747: PSRAM that is up but not yet on the heap goes on it first, so a table
  // built during global construction can use it.
  if (heap.psram_up && heap.psram_in_heap && heap.add_psram && heap.psram_up() &&
      !heap.psram_in_heap()) {
    heap.add_psram();
  }
  void* p = heap.alloc_psram ? heap.alloc_psram(bytes) : nullptr;
  if (p) {
    *place = TablePlace::Psram;
    return p;
  }
  *place = TablePlace::Internal;
  return heap.alloc_internal ? heap.alloc_internal(bytes) : nullptr;
}

#if defined(ESP32) && defined(CONFIG_SPIRAM) && !defined(CONFIG_SPIRAM_BOOT_INIT)
// #2747: the quad-PSRAM add-to-heap step, under a fixed unmangled name on purpose.
// scripts/ram_gate.py looks for this symbol in every quad-PSRAM build that puts
// its tables in PSRAM, so a build where this path is compiled out fails instead
// of silently putting the tables back in internal RAM.
extern "C" __attribute__((noinline, used)) bool offband_table_psram_hook() { return psramAddToHeap(); }
#endif

namespace {
#if defined(ESP32)
void* psramCalloc(size_t bytes) { return heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void* internalCalloc(size_t bytes) { return heap_caps_calloc(1, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
#if defined(CONFIG_SPIRAM) && !defined(CONFIG_SPIRAM_BOOT_INIT)
// Quad-PSRAM builds. Arduino's core init function has already run esp_psram_init()
// by the time constructors run; psramAddToHeap() is the call initArduino() makes
// later. Its second call, from initArduino(), finds the region already registered:
// the heap refuses an overlapping region, and Arduino logs "PSRAM could not be
// added to the heap!" once at boot. That line is expected on these boards.
bool psramUp() { return esp_psram_is_initialized(); }
bool psramInHeap() { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0; }
constexpr TableHeap kHeap = {psramUp, psramInHeap, offband_table_psram_hook, psramCalloc, internalCalloc};
#else
// Octal builds (CONFIG_SPIRAM_BOOT_INIT): PSRAM is on the heap before constructors.
// Builds without PSRAM: the PSRAM attempt simply fails.
constexpr TableHeap kHeap = {nullptr, nullptr, nullptr, psramCalloc, internalCalloc};
#endif
#else
void* hostCalloc(size_t bytes) { return calloc(1, bytes); }
constexpr TableHeap kHeap = {nullptr, nullptr, nullptr, nullptr, hostCalloc};
#endif
}  // namespace

void* tableAlloc(size_t bytes, TablePlace* place) { return tableAllocWith(kHeap, bytes, place); }

void tableFree(void* p) {
#if defined(ESP32)
  heap_caps_free(p);
#else
  free(p);
#endif
}

void tableNote(const char* name, size_t bytes, TablePlace place) {
  if (s_count >= kTableRecordsMax) return;
  s_records[s_count++] = {name, (uint32_t)bytes, place};
}

int tableRecords(const TableRecord** out) {
  *out = s_records;
  return s_count;
}

uint32_t tableBytes(TablePlace place) {
  uint32_t total = 0;
  for (int i = 0; i < s_count; i++) {
    if (s_records[i].place == place) total += s_records[i].bytes;
  }
  return total;
}

const char* tablePlaceName(TablePlace place) {
  switch (place) {
    case TablePlace::Static: return "static";
    case TablePlace::Psram: return "psram";
    case TablePlace::Internal: return "internal";
  }
  return "?";
}

void tableFatal(const char* name, size_t bytes) {
#if defined(ESP32)
  // MeshLog may not exist yet (static init); the abort reason reaches the
  // panic record and the next boot's banner.
  static char msg[96];
  snprintf(msg, sizeof msg, "offband table '%s' (%u B) fits neither PSRAM nor internal RAM", name,
           (unsigned)bytes);
  esp_system_abort(msg);
#else
  (void)name;
  (void)bytes;
  abort();
#endif
}

}  // namespace offband
