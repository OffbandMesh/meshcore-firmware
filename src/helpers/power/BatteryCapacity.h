#pragma once

// The battery-capacity setting (#2144, A2 #2312). The owner's ruling of
// 2026-12-12: a board with a fuel gauge takes the fitted cell's capacity from
// a setting, not from a value compiled in, because the cell can be swapped.
// An unset setting means the board's stock cell.
//
// Pure, so it is host-tested (test_bq27220). Nothing here touches a bus.

#include <stdint.h>

namespace offband {
namespace power {

// The range the setting accepts, in mAh, and the step the GUI moves it by.
// It covers a small 1S pouch up to the largest cells fitted on the bench so
// far (the QCC badge's 6000 mAh), with room above.
constexpr uint16_t kBattCapMinMah = 500;
constexpr uint16_t kBattCapMaxMah = 10000;
constexpr uint16_t kBattCapStepMah = 100;

inline bool batteryCapacityValid(uint16_t mah) { return mah >= kBattCapMinMah && mah <= kBattCapMaxMah; }

// The capacity the gauge should hold: the setting when it is set and in
// range, else the stock cell's. 0 means the setting is unset. A stored value
// outside the range (a hand-edited prefs file, say) falls back to stock
// rather than reaching the gauge.
inline uint16_t batteryCapacityTarget(uint16_t pref_mah, uint16_t stock_mah) {
  return batteryCapacityValid(pref_mah) ? pref_mah : stock_mah;
}

}  // namespace power
}  // namespace offband
