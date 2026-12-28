// Native tests for the MeshTracker X1 battery reading (#2769).
//
// SafeBoot decides at boot whether the cell is fit to start, and the running cutoff decides
// when to stop. Both read the same divider. If the board's reading and SafeBoot's disagree,
// the two halves of one low-voltage policy disagree, and the board either refuses to boot
// on a cell it reports as fine or boots on one SafeBoot should have refused.

#include <gtest/gtest.h>

#include <cstdint>

#include "../../variants/meshtracker_x1/X1Battery.h"

namespace {

// What SafeBoot computes, given the reference full scale it actually reads at.
uint16_t safeBootMv(float aref_volts, uint32_t raw) {
  return offband::safeBootClampMv(offband::safeBootNrf52Vbat(x1::kDividerRatio, aref_volts, x1::kAdcBits, raw));
}

// The count a cell of `mv` produces at a reference with this full scale.
uint32_t countFor(uint16_t mv, float full_scale_volts) {
  return (uint32_t)((float)mv / x1::kDividerRatio / (full_scale_volts * 1000.0f) * 4096.0f);
}

}  // namespace

TEST(X1Battery, BoardAndSafeBootAgreeOnEveryCount) {
  // The positive: every 12-bit count reads the same millivolts both ways.
  for (uint32_t raw = 0; raw < 4096; raw++) {
    ASSERT_EQ(x1::battMilliVolts(raw), safeBootMv(x1::kArefVolts, raw)) << raw;
  }
}

TEST(X1Battery, TheConstantsAreTheVariantsOwn) {
  // variant.h's ADC_MULTIPLIER 2.0 and AREF_VOLTAGE 3.0. MeshTrackerX1Board.h static_asserts
  // the same pair on device builds; this pins the values the header carries.
  EXPECT_FLOAT_EQ(2.0f, x1::kDividerRatio);
  EXPECT_FLOAT_EQ(3.0f, x1::kArefVolts);
  EXPECT_EQ(12, x1::kAdcBits);
}

TEST(X1Battery, AChargedCellReadsChargedAtTheRightReference) {
  // 4000 mV -> 2000 mV at the pin -> 2730.7 counts at 3.0 V full scale; the ADC reports 2730.
  const uint32_t raw = countFor(4000, 3.0f);
  EXPECT_EQ(2730u, raw);
  EXPECT_NEAR(4000, x1::battMilliVolts(raw), 2);
  EXPECT_GT(x1::battMilliVolts(raw), 3400);   // above SafeBoot's sleep line: it boots
}

TEST(X1Battery, TheWrongReferenceSleepsAChargedCell) {
  // The negative, and the reason VBAT_AR_INTERNAL exists: SafeBoot left at AR_INTERNAL reads
  // the pin at 3.6 V full scale, but its math still says 3.0. A charged 4.0 V cell then reads
  // about 3333 mV, below the 3400 mV sleep line, and the board goes back to sleep at boot.
  const uint32_t raw_at_3v6 = countFor(4000, 3.6f);
  const uint16_t misread = safeBootMv(x1::kArefVolts, raw_at_3v6);
  EXPECT_NEAR(3333, misread, 2);
  EXPECT_LT(misread, 3400);
}

TEST(X1Battery, TheSleepLineLandsWhereExpected) {
  // 3400 mV -> 1700 mV at the pin -> 2321 counts; one count is 1.46 mV.
  const uint32_t raw = countFor(3400, 3.0f);
  EXPECT_EQ(2321u, raw);
  EXPECT_NEAR(3400, x1::battMilliVolts(raw), 2);
}

TEST(X1Battery, ZeroAndFullScaleClampCleanly) {
  EXPECT_EQ(0, x1::battMilliVolts(0));
  // 4095 counts = 5998.5 mV, truncated as SafeBoot always has.
  EXPECT_EQ(5998, x1::battMilliVolts(4095));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
