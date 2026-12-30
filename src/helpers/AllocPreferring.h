#pragma once
// The one "preferred heap first, the other only if that fails" policy (#1738,
// #2862). LVGL's allocator (gui/hw/LvAlloc.cpp) and the big tables
// (TableStorage.cpp) both ask PSRAM first through it. It is kept apart from the
// heaps it runs on, so the host tests can drive it.

#include <stddef.h>

namespace offband {

template <class Prefer, class Fallback>
void* allocPreferring(size_t size, Prefer prefer, Fallback fallback) {
  void* p = prefer(size);
  return p ? p : fallback(size);
}

// A realloc moves the block to the preferred heap when it can, and falls back
// in place. Size 0 frees the block, and no fallback is tried: a null return
// there is the answer, not a failure.
template <class Prefer, class Fallback>
void* reallocPreferring(void* p, size_t size, Prefer prefer, Fallback fallback) {
  void* q = prefer(p, size);
  if (q || size == 0) return q;
  return fallback(p, size);
}

}  // namespace offband
