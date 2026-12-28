#pragma once

#include <stdint.h>

// #2769: SafeBoot's battery conversion, counts to millivolts, as pure functions. SafeBoot.cpp
// uses them, and so can a board whose own reading must agree with SafeBoot's (the MeshTracker
// X1). Agreeing by construction beats agreeing by two formulas that round differently: a
// board and SafeBoot one millivolt apart at the threshold is a boot that refuses on a cell the
// board calls fine. test_x1_battery drives them.
//
// The reference is NOT in here. On nRF52, `aref_volts` must be the full scale of the
// reference the caller selected with analogReference() (AR_INTERNAL 3.6, AR_INTERNAL_3_0 3.0,
// and so on); scripts/check_safeboot_vbat_reference.py checks that SafeBoot's pair matches.
namespace offband {

// nRF52 SAADC: `raw` is an average of `bits`-bit reads, `multiplier` the divider ratio.
inline float safeBootNrf52Vbat(float multiplier, float aref_volts, int bits, uint32_t raw) {
  return multiplier * ((1000.0f * aref_volts) / (float)(1u << bits)) * (float)raw;
}

// SafeBoot's clamp onto a millivolt reading, truncating, as it always has.
inline uint16_t safeBootClampMv(float vbat) {
  if (vbat < 0.0f) return 0;
  if (vbat > 65535.0f) return 65535;
  return (uint16_t)vbat;
}

}  // namespace offband
