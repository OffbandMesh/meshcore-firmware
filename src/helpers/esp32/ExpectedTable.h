#pragma once

// The partition table a build expects to run on, for the boards that changed table.
// An OTA writes only the app, so a unit updated over the air keeps the table it was
// last USB-flashed with. A build that knows its table can say so at boot (#2297).
//
// * #2297: OFFBAND_4MB_TABLE, the 4 MB boards that moved to offband_4MB.csv (#2295).
// * #2900: OFFBAND_16MB_TABLE, the 16 MB boards (Station G2, Station G3, T-Beam 1W)
//   that moved from the core's 4 MB default.csv to default_16MB.csv.
//
// A board that never changed table sets neither and expects nothing. These numbers
// must match the tables: scripts/check_4mb_partitions.py compares the 4 MB set with
// offband_4MB.csv, and scripts/check_flash_partitions.py compares the 16 MB set with
// default_16MB.csv's layout, so neither can drift silently.

#include "../PartitionFit.h"

#if defined(OFFBAND_4MB_TABLE) && defined(OFFBAND_16MB_TABLE)
#  error "OFFBAND_4MB_TABLE and OFFBAND_16MB_TABLE are both set: a build expects one table"
#endif

namespace partition_fit {

constexpr uint32_t kOffband4MBAppSize = 0x1B0000;
constexpr uint32_t kOffband4MBSpiffsOffset = 0x370000;
constexpr uint32_t kOffband4MBSpiffsSize = 0x80000;

constexpr uint32_t kDefault16MBAppSize = 0x640000;
constexpr uint32_t kDefault16MBSpiffsOffset = 0xC90000;
constexpr uint32_t kDefault16MBSpiffsSize = 0x360000;

enum class Table : uint8_t { None, Offband4MB, Default16MB };

inline Layout layoutOf(Table t) {
  switch (t) {
    case Table::Offband4MB:
      return Layout{kOffband4MBAppSize, kOffband4MBSpiffsOffset, kOffband4MBSpiffsSize};
    case Table::Default16MB:
      return Layout{kDefault16MBAppSize, kDefault16MBSpiffsOffset, kDefault16MBSpiffsSize};
    default:
      return Layout{0, 0, 0};  // no expectation: never "old"
  }
}

// The name the boot warning and the CLI print. "offband_4MB" is the text the 4 MB
// boards have printed since #2297, kept as it was.
inline const char* nameOf(Table t) {
  switch (t) {
    case Table::Offband4MB: return "offband_4MB";
    case Table::Default16MB: return "default_16MB";
    default: return "none";
  }
}

inline Table expectedTable() {
#if defined(OFFBAND_4MB_TABLE)
  return Table::Offband4MB;
#elif defined(OFFBAND_16MB_TABLE)
  return Table::Default16MB;
#else
  return Table::None;
#endif
}

// The layout this build expects. {0,0,0} means no expectation.
inline Layout expectedLayout() { return layoutOf(expectedTable()); }

}  // namespace partition_fit
