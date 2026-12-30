#pragma once

// Fixed-capacity tables that can live in PSRAM (#2665).
//
// A plain member array of a global object sits in internal RAM, which on an
// ESP32-S3 is about 150 KB shared with BLE, DMA buffers and every task stack.
// On the color T-Deck the contact table (64 KB) and the offline queue (45 KB)
// alone took most of it, and the GUI's second draw buffer stopped fitting.
//
// TableStorage<T, N> holds the same N elements, read the same way (t[i],
// t.data()), but on variants that opt in (below) it takes them from PSRAM in
// begin().
//
// begin() is called once, from the owner's own begin(), and never from a
// constructor (#2862). Global constructors run before Arduino puts quad PSRAM on
// the heap (V4-R2, T-Deck Pro), so a table allocated there lands in internal RAM
// and leaves BLE short (#2747). setup() runs after it on every board. Until
// begin(), the PSRAM form has no elements: touching one is a null access, which
// panics rather than going unnoticed. scripts/check_psram_tables.py checks that
// every table has its begin() call, inside a begin().
//
// What doesn't change: capacity, element layout, element construction (each
// element is constructed in place exactly as a member array's would be, on
// zeroed memory, as a global's static storage is), and anything written to
// flash or sent on the air. Only where the bytes sit.
//
// Never DMA from a TableStorage, and never touch one from an ISR: PSRAM is
// reached through the cache, which flash writes turn off.
//
// Placement is reported, never assumed: tableRecords() lists each table and
// where it landed, and main.cpp prints it at boot and in every [mem] line. If
// neither PSRAM nor internal RAM can hold a table, tableFatal() stops the boot
// with the table's name, so the panic record says why.

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <new>
#include <type_traits>

// Opt-in per variant, never inferred from BOARD_HAS_PSRAM: about twenty board
// definitions set that, and on a unit whose PSRAM isn't found at run time the
// tables fall back to internal RAM, which nobody has tested on most of them.
// Variants turn it on (-D OFFBAND_TABLES_IN_PSRAM=1) once a unit of theirs has
// had its PSRAM confirmed. scripts/check_psram_tables.py holds the list.
#ifndef OFFBAND_TABLES_IN_PSRAM
  #define OFFBAND_TABLES_IN_PSRAM 0
#endif

namespace offband {

enum class TablePlace : uint8_t { Static, Psram, Internal };

struct TableRecord {
  const char* name;
  uint32_t bytes;
  TablePlace place;
};

constexpr int kTableRecordsMax = 8;

// Zeroed memory for a table: PSRAM first, internal RAM if PSRAM can't. nullptr
// if neither can. *place says which.
void* tableAlloc(size_t bytes, TablePlace* place);

// The two heaps tableAlloc() asks, so the choice is host-tested. Either may be null.
struct TableHeap {
  void* (*alloc_psram)(size_t);   // zeroed, or nullptr
  void* (*alloc_internal)(size_t);
};
void* tableAllocWith(const TableHeap& heap, size_t bytes, TablePlace* place);
void tableFree(void* p);
// Notes where a table landed, for tableRecords().
void tableNote(const char* name, size_t bytes, TablePlace place);
int tableRecords(const TableRecord** out);
// Bytes held by the noted tables in one place.
uint32_t tableBytes(TablePlace place);
const char* tablePlaceName(TablePlace place);
// Stops the boot, naming the table. Never returns.
[[noreturn]] void tableFatal(const char* name, size_t bytes);

template <typename T, size_t N, bool kHeap = (OFFBAND_TABLES_IN_PSRAM != 0)>
class TableStorage;

// A member array, as before, with the same initialization: zeroed as part of a
// static-storage object (every real use is a member of a global), but NOT
// zeroed in a stack or new'd instance, where the heap form below is. Code
// that needs zeroes in those places must not rely on this form.
template <typename T, size_t N>
class TableStorage<T, N, false> {
public:
  TableStorage() {}   // user-provided, so T needs no value-initialization
  TableStorage(const TableStorage&) = delete;
  TableStorage& operator=(const TableStorage&) = delete;

  // Nothing to allocate: lists the table in the placement report.
  void begin(const char* name) { tableNote(name, sizeof(_a), TablePlace::Static); }

  T* data() { return _a; }
  const T* data() const { return _a; }
  T& operator[](size_t i) { return _a[i]; }
  const T& operator[](size_t i) const { return _a[i]; }
  static constexpr size_t size() { return N; }
  TablePlace place() const { return TablePlace::Static; }

private:
  T _a[N];
};

// Taken from the heap in begin(): PSRAM where there is any.
template <typename T, size_t N>
class TableStorage<T, N, true> {
  static_assert(std::is_trivially_destructible<T>::value,
                "TableStorage frees its memory without running element destructors");

public:
  TableStorage() {}
  ~TableStorage() { tableFree(_p); }
  TableStorage(const TableStorage&) = delete;
  TableStorage& operator=(const TableStorage&) = delete;

  // A second call keeps the table and its contents.
  void begin(const char* name) {
    if (_p) return;
    T* p = static_cast<T*>(tableAlloc(sizeof(T) * N, &_place));
    if (!p) tableFatal(name, sizeof(T) * N);
    for (size_t i = 0; i < N; i++) new (&p[i]) T;   // default-init, as a member array is
    _p = p;
    tableNote(name, sizeof(T) * N, _place);
  }

  T* data() { return _p; }
  const T* data() const { return _p; }
  T& operator[](size_t i) { return _p[i]; }
  const T& operator[](size_t i) const { return _p[i]; }
  static constexpr size_t size() { return N; }
  TablePlace place() const { return _place; }

private:
  T* _p = nullptr;
  TablePlace _place = TablePlace::Internal;
};

}  // namespace offband
