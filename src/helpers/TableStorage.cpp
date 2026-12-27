#include "TableStorage.h"

#include <stdlib.h>

#if defined(ESP32)
  #include <esp_heap_caps.h>
  #include <esp_system.h>
  #include <stdio.h>
#endif

namespace offband {

namespace {
// Zero-initialized static storage, so tableNote() works from any global
// constructor, whatever the order.
TableRecord s_records[kTableRecordsMax];
int s_count;
}  // namespace

void* tableAlloc(size_t bytes, TablePlace* place) {
#if defined(ESP32)
  void* p = heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (p) {
    *place = TablePlace::Psram;
    return p;
  }
  p = heap_caps_calloc(1, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
  void* p = calloc(1, bytes);
#endif
  *place = TablePlace::Internal;
  return p;
}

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
