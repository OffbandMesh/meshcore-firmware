#pragma once
#include "TxPowerMap.h"

// #1021: the shipped TX power tables, one per radio module.
//
// A build selects at most one with a single flag named for the module, not the
// MCU, so every board carrying that module can opt in. No flag means no table,
// and the requested `tx` goes to the chip unchanged.
//
// OFFBAND_TX_POWER_MAP is defined to the selected table, or to nullptr, and
// OFFBAND_HAS_TX_POWER_MAP to 1 or 0.
//
// To add a board: measure it on the canonical method (scripts/rf_sweep.py), get
// the table agreed by the owner, add a flag block below and add the flag to the
// count. The table must give output that never goes backward across user 0..22.

// One `+ defined(...)` term per flag. A new table adds its term here, and lists
// itself in scripts/check_tx_power_maps.py's EVIDENCE, or config-lint fails it.
// scripts/check_tx_power_maps.py also proves this line fires on two flags.
#if (defined(OFFBAND_TX_MAP_E22_900M30S) + defined(OFFBAND_TX_MAP_WIO_L1_1W)) > 1
  #error "TxPowerMaps.h: more than one TX power map flag is defined; a build carries one table at most"
#endif

#if defined(OFFBAND_TX_MAP_E22_900M30S)
// EBYTE E22-900M30S (SX1262 + fixed-gain PA), as on the MeshSmith Photon-1W.
// Agreed by the owner 2026-12-11, #1021 issue body ("Photon map"). Measured
// conducted output at 910.525 MHz on Offband 1.7.1-1.17.0, one unit, from the
// sweeps under docs/measurements/photon-1w-canonical-2026120{7,11}.jsonl.
//
//   user:  0    1    2    3    4    5    6    7    8    9   10   11
//   dBm: 11.3 11.8 13.3 13.3 14.8 15.3 15.3 18.3 18.3 18.3 19.3 20.3
//   user: 12   13   14   15   16   17   18   19   20   21   22
//   dBm: 20.3 22.3 22.3 24.3 24.3 25.3 25.3 26.8 28.3 28.3 29.3
//
// Raw 5 and 7 read below a lower raw number, which rules them out as steps on a
// raw dial but not as entries here: output stays monotone across user 0..22 in
// all five curves on file. Raw 4 and 8 are deliberately unused.
namespace offband { namespace txmap {
constexpr int8_t kE22_900M30S[kEntries] = {
  -5, -6, -4, -4, -1,  0,  0,  1,  1,  1,  2,  3,
   3,  5,  5,  7,  7,  6,  6,  9, 10, 10, 16,
};
static_assert(isValidTable(kE22_900M30S), "kE22_900M30S has a drive the SX1262 rejects");
}}
#define OFFBAND_TX_POWER_MAP (offband::txmap::kE22_900M30S)
#define OFFBAND_HAS_TX_POWER_MAP 1

#elif defined(OFFBAND_TX_MAP_WIO_L1_1W)
// Seeed Wio Tracker L1 Pro 1W (SX1262 + SKY66122 PA). Agreed by the owner
// 2026-12-28, #2592 ruling 1, plan amendment 1 (#2760). Measured conducted
// output on one tester's unit, 2026-12-27, from the sweep in
// docs/measurements/2734-wio-l1pro-1w-sweep-20261227.jsonl. Each run there
// measures a single drive; the dBm below is the median over every run of it.
//
//   user:  0    1    2    3    4    5    6    7    8    9   10   11
//   dBm:  6.4  7.4  7.4 10.4 10.4 12.4 12.7 14.4 14.4 17.2 17.4 18.4
//   user: 12   13   14   15   16   17   18   19   20   21   22
//   dBm: 18.4 20.4 20.4 22.4 23.4 24.4 25.4 25.9 26.4 26.4 28.9
//
// Raw 4 reads +25.9 and raw 6 +25.4, both above raw 7 and 8, so they sit at
// user 18 and 19 rather than in raw order. Raw 10 is the top: the board's
// drive ceiling (WIO_1W_DRIVE_CEILING) still stops anything higher.
namespace offband { namespace txmap {
constexpr int8_t kWIO_L1_1W[kEntries] = {
  -9, -7, -7, -6, -6, -4, -3, -1, -1,  0,  1,  2,
   2,  3,  3,  5,  7,  8,  6,  4,  9,  9, 10,
};
static_assert(isValidTable(kWIO_L1_1W), "kWIO_L1_1W has a drive the SX1262 rejects");
}}
#define OFFBAND_TX_POWER_MAP (offband::txmap::kWIO_L1_1W)
#define OFFBAND_HAS_TX_POWER_MAP 1

#else
#define OFFBAND_TX_POWER_MAP (static_cast<const int8_t*>(nullptr))
#define OFFBAND_HAS_TX_POWER_MAP 0
#endif
