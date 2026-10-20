// #1653: tests for the client-repeat policy rule lifted out of companion_radio/MyMesh.cpp.
//
// THE INVARIANTS UNDER TEST
//   1. The frequency predicate accepts exactly the allowed list and nothing else.
//   2. The table and the predicate agree -- every range the device reports to the
//      client via CMD_GET_ALLOWED_REPEAT_FREQ is a frequency the enable-check accepts.
//   3. A frequency stored as float MHz converts back to the correct integer kHz.
//
// Invariant 3 is the one with teeth. Prefs keep frequency as a float in MHz while the
// policy works in integer kHz, and the round trip is lossy in a value-dependent
// DIRECTION -- so a truncating conversion is right for some allowed frequencies and
// wrong for others. 869.495 MHz, which is on the allowed list, stores as a float whose
// exact value is 869494.995117, and a cast turns a permitted frequency into a refused
// one. The shipped default 910.525 stores just ABOVE its integer and survives a cast by
// luck, so testing only the default would pass on the broken conversion.
//
// Invariant 1 is what #1519 needed and did not have: the shipped default moved to
// 910.525 (#1481) with nothing asserting it was still enableable. That specific
// assertion lives in config-lint (#1656), because it compares build config rather than
// runtime logic; what belongs here is the predicate the config check relies on.

#include <gtest/gtest.h>

#include "helpers/ClientRepeatPolicy.h"

using namespace client_repeat;

namespace {

// The default list, mirrored locally so a change to the header has to be deliberate
// rather than silently agreed with by the test.
constexpr uint32_t kAllowed[] = {433000, 869495, 918000};

// Frequencies that must NOT permit repeat. 910525 is the shipped default (#1481) and
// is deliberately in this list: as of this commit it is NOT on the allowed list, which
// is the whole of #1519. If a later change adds it, this expectation is the thing that
// should fail and force the decision to be explicit.
constexpr uint32_t kRefused[] = {
  0, 1, 432999, 433001, 869494, 869496, 869618, 906875, 910525, 915000, 917999,
  918001, 1000000, 0xFFFFFFFFu,
};

}  // namespace

// --- invariant 1: the predicate matches the list ---------------------------------

TEST(ClientRepeatPolicy, AllowsExactlyTheAllowedFrequencies) {
  for (uint32_t f : kAllowed) {
    EXPECT_TRUE(isValidFreq(f)) << "allowed frequency " << f << " kHz must permit repeat";
  }
}

TEST(ClientRepeatPolicy, RefusesEverythingElse) {
  for (uint32_t f : kRefused) {
    EXPECT_FALSE(isValidFreq(f)) << f << " kHz must NOT permit repeat";
  }
}

// The boundaries are inclusive, and the default entries are single points, so one kHz
// either side must fail. This is what catches an off-by-one if the ranges ever widen.
TEST(ClientRepeatPolicy, BoundariesAreInclusiveAndTight) {
  size_t count = 0;
  const FreqRange* ranges = allowedRanges(&count);
  ASSERT_GT(count, 0u);
  for (size_t i = 0; i < count; i++) {
    EXPECT_TRUE(isValidFreq(ranges[i].lower_freq)) << "lower bound is inclusive";
    EXPECT_TRUE(isValidFreq(ranges[i].upper_freq)) << "upper bound is inclusive";
    if (ranges[i].lower_freq > 0) {
      EXPECT_FALSE(isValidFreq(ranges[i].lower_freq - 1)) << "just below is refused";
    }
    EXPECT_FALSE(isValidFreq(ranges[i].upper_freq + 1)) << "just above is refused";
  }
}

// --- invariant 2: table and predicate cannot disagree ----------------------------

// CMD_GET_ALLOWED_REPEAT_FREQ streams this table to the client so the app can tell the
// user which frequencies qualify. If the table said one thing and the enable-check
// another, the app would offer a frequency the device then refuses.
TEST(ClientRepeatPolicy, EveryReportedRangeIsAcceptedByThePredicate) {
  size_t count = 0;
  const FreqRange* ranges = allowedRanges(&count);
  ASSERT_EQ(count, sizeof(kAllowed) / sizeof(kAllowed[0]))
      << "the default table is three single-point ranges; update the test deliberately";
  for (size_t i = 0; i < count; i++) {
    EXPECT_LE(ranges[i].lower_freq, ranges[i].upper_freq) << "range must not be inverted";
    EXPECT_TRUE(isValidFreq(ranges[i].lower_freq));
    EXPECT_TRUE(isValidFreq(ranges[i].upper_freq));
  }
}

TEST(ClientRepeatPolicy, TableIsStableAcrossCalls) {
  size_t a = 0, b = 0;
  const FreqRange* first = allowedRanges(&a);
  const FreqRange* second = allowedRanges(&b);
  EXPECT_EQ(first, second) << "one definition, not one per call site";
  EXPECT_EQ(a, b);
}

TEST(ClientRepeatPolicy, CountPointerIsOptional) {
  EXPECT_NE(allowedRanges(nullptr), nullptr) << "callers that only want the table";
}

// --- invariant 3: the float MHz round trip -------------------------------------------

// The regression this function exists to prevent. Each of these is an allowed frequency
// stored the way prefs store it, and each must come back as the same integer kHz.
TEST(ClientRepeatPolicy, AllowedFrequenciesSurviveTheFloatRoundTrip) {
  for (uint32_t khz : kAllowed) {
    const float stored = (float)khz / 1000.0f;   // how _prefs.freq is assigned
    EXPECT_EQ(freqMhzToKhz(stored), khz)
        << khz << " kHz stored as " << stored << " MHz must convert back exactly";
    EXPECT_TRUE(isValidFreq(freqMhzToKhz(stored)))
        << "an allowed frequency must still permit repeat after a round trip";
  }
}

// 869.495 is the case a truncating conversion gets WRONG, and it is on the allowed
// list -- so the bug refuses a permitted frequency. Measured exact float value:
// 869494.995117. This test fails on `(uint32_t)(mhz * 1000.0)` and passes on rounding.
TEST(ClientRepeatPolicy, RegressionOneSixFiveThree_TruncationRefusesAnAllowedFrequency) {
  const float stored = 869.495f;
  EXPECT_EQ(freqMhzToKhz(stored), 869495u)
      << "869.495 MHz stores just BELOW 869495 kHz; truncating yields 869494";
  EXPECT_TRUE(isValidFreq(freqMhzToKhz(stored)));

  // Prove the broken form is actually broken, so this test keeps its teeth.
  const uint32_t truncated = (uint32_t)((double)stored * 1000.0);
  EXPECT_EQ(truncated, 869494u) << "if this stops truncating, the test has lost its point";
  EXPECT_FALSE(isValidFreq(truncated)) << "which is how a permitted frequency gets refused";
}

// The shipped default is the misleading case: it stores just ABOVE its integer, so a
// cast happens to work. Recorded so nobody 'simplifies' the rounding away after testing
// only this value.
TEST(ClientRepeatPolicy, ShippedDefaultSurvivesTruncationByLuckNotByDesign) {
  const float stored = 910.525f;
  EXPECT_EQ(freqMhzToKhz(stored), 910525u);
  EXPECT_EQ((uint32_t)((double)stored * 1000.0), 910525u)
      << "910.525 stores as 910525.024414 -- a cast survives it, which is why testing "
         "only the default would pass on the broken conversion";
}

TEST(ClientRepeatPolicy, NonPositiveFrequencyYieldsZeroAndIsRefused) {
  EXPECT_EQ(freqMhzToKhz(0.0f), 0u);
  EXPECT_EQ(freqMhzToKhz(-1.0f), 0u);
  EXPECT_FALSE(isValidFreq(freqMhzToKhz(0.0f)))
      << "unreadable or absent frequency must not license repeat";
}

// NaN must not reach the cast: converting NaN to an unsigned integer is undefined
// behaviour. Every comparison with NaN is false, so a `mhz <= 0` guard would let it
// through -- the guard is `!(mhz > 0)` for exactly this. (Gemini review, #1653.)
TEST(ClientRepeatPolicy, NotANumberIsRefusedRatherThanCast) {
  const float nan_value = (float)(0.0 / 0.0);
  ASSERT_NE(nan_value, nan_value) << "precondition: this really is NaN";
  EXPECT_EQ(freqMhzToKhz(nan_value), 0u) << "NaN must be rejected, not cast";
  EXPECT_FALSE(isValidFreq(freqMhzToKhz(nan_value)));

  const float inf_value = (float)(1.0 / 0.0);
  EXPECT_FALSE(isValidFreq(freqMhzToKhz(inf_value)))
      << "an infinite frequency is not on any allowed range";
}

// The load path constrains frequency to 150..2500 MHz before anything reads it, so the
// conversion has to be exact across that whole band.
//
// Stepping EVERY kHz, not every MHz. An earlier revision stepped by 1000, which tested
// only whole-MHz values -- and whole MHz are the safe case, because they are exactly
// representable. The values at risk are the fractional ones, which is the entire point:
// 869.495, the frequency a truncating conversion gets wrong, is fractional and a
// whole-MHz sweep would have sailed past it. (Gemini review, #1653.)
TEST(ClientRepeatPolicy, RoundTripIsExactAtEveryKilohertzInTheConstrainedBand) {
  for (uint32_t khz = 150000; khz <= 2500000; khz++) {
    const float stored = (float)khz / 1000.0f;
    ASSERT_EQ(freqMhzToKhz(stored), khz) << "round trip must be exact at " << khz << " kHz";
  }
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
