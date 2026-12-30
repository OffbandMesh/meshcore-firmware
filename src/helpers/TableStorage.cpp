#include "TableStorage.h"
#include "AllocPreferring.h"

#include <stdlib.h>

#if defined(ESP32)
  #include <esp_heap_caps.h>
  #include <esp_system.h>
  #include <stdio.h>
#endif

namespace offband {

namespace {
TableRecord s_records[kTableRecordsMax];
int s_count;

#if defined(ESP32)
// On a build without PSRAM the first of these simply fails.
void* psramCalloc(size_t bytes) { return heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
void* internalCalloc(size_t bytes) { return heap_caps_calloc(1, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
constexpr TableHeap kHeap = {psramCalloc, internalCalloc};
#else
void* hostCalloc(size_t bytes) { return calloc(1, bytes); }
constexpr TableHeap kHeap = {nullptr, hostCalloc};
#endif
}  // namespace

void* tableAllocWith(const TableHeap& heap, size_t bytes, TablePlace* place) {
  *place = TablePlace::Psram;
  return allocPreferring(
      bytes, [&](size_t n) -> void* { return heap.alloc_psram ? heap.alloc_psram(n) : nullptr; },
      [&](size_t n) -> void* {
        *place = TablePlace::Internal;
        return heap.alloc_internal ? heap.alloc_internal(n) : nullptr;
      });
}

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
  // The abort reason reaches the panic record and the next boot's banner.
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
