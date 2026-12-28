#pragma once
#include <stdint.h>
#include <stddef.h>

// #1021: the per-board TX power map.
//
// Every client and the CLI offer `tx` as 0 to 22, and that does not change: a
// stock client knows nothing about what is under the hood. On a board whose
// radio feeds a fixed-gain amplifier, sending that number straight to the chip
// wastes the dial. Measured on the Photon-1W (E22-900M30S): drive 10 to 22 spans
// 1 dB, because the amplifier saturates near drive 16, while 21 dB of real
// control sits below drive 10.
//
// So a board may carry a table: 23 raw chip drives, one per user setting 0..22.
// The lookup happens at apply time, in RadioLibWrapper::setTxPower(), which is
// the one place every role reaches the radio through. The saved pref keeps the
// value the user asked for, so `get tx` and the app read back what was set, and
// a later firmware with a better table improves existing configs.
//
// A board without a table behaves exactly as before: the requested value goes
// to the chip unchanged.
//
// Pure and Arduino-free: unit-tested natively in test/test_tx_power_map.

namespace offband {
namespace txmap {

// The user-facing range every surface offers.
constexpr int kUserMin = 0;
constexpr int kUserMax = 22;
constexpr size_t kEntries = kUserMax - kUserMin + 1;   // 23

// The raw drive range SX126x setOutputPower() accepts on the high-power PA.
constexpr int kRawMin = -9;
constexpr int kRawMax = 22;

// A table is usable only if every entry is a drive the chip accepts. Checked at
// compile time on every shipped table, and natively against bad tables.
constexpr bool isValidTable(const int8_t (&table)[kEntries], size_t i = 0) {
  return i >= kEntries ? true
       : (table[i] >= kRawMin && table[i] <= kRawMax && isValidTable(table, i + 1));
}

// The raw drive for a requested setting. `table` is null on a board without a
// map, and the request passes through unchanged.
//
// With a map, a request below 0 uses the bottom entry and one above 22 uses the
// top. The companion path accepts -9..22 and the repeater CLI does not range-check
// at all, so both ends are reachable; neither may index outside the table.
inline int8_t mapTxPower(int8_t requested, const int8_t* table) {
  if (table == nullptr) return requested;
  int idx = (int)requested - kUserMin;
  if (idx < 0) idx = 0;
  if (idx > (int)kEntries - 1) idx = (int)kEntries - 1;
  return table[idx];
}

}  // namespace txmap
}  // namespace offband
