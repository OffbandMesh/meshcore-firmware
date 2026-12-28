#pragma once

#include <stdint.h>

#include <helpers/SafeBootVbat.h>

// Battery sense on the Seeed SenseCAP MeshTracker X1 (#2769): a 1:2 divider into P0.02/AIN0,
// switched on by PIN_BAT_ADC_EN in initVariant(), read at the nRF52 AR_INTERNAL_3_0 reference
// (3.0 V full scale), 12-bit. The board's reading and SafeBoot's go through the same
// conversion (helpers/SafeBootVbat.h), so they cannot disagree at the 3400 mV line.
// MeshTrackerX1Board.h static_asserts that variant.h's ADC_MULTIPLIER, AREF_VOLTAGE and
// VBAT_AR_INTERNAL match these.
namespace x1 {

constexpr float kDividerRatio = 2.0f;
constexpr float kArefVolts = 3.0f;   // AR_INTERNAL_3_0: 0.6 V reference at gain 1/5
constexpr int kAdcBits = 12;

// The board's battery reading from an averaged 12-bit count: SafeBoot's own conversion.
inline uint16_t battMilliVolts(uint32_t raw) {
  return offband::safeBootClampMv(offband::safeBootNrf52Vbat(kDividerRatio, kArefVolts, kAdcBits, raw));
}

}  // namespace x1
