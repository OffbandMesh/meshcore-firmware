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
// #1519 is resolved -- 910.525 was added to the list in #1762 -- so the config check
// now passes on the invariant itself rather than on a recorded exception.

#include <gtest/gtest.h>

#include "helpers/ClientRepeatPolicy.h"

using namespace client_repeat;

namespace {

// The default list, mirrored locally so a change to the header has to be deliberate
// rather than silently agreed with by the test.
//
// 910525 joined the list in #1762, the owner's resolution of #1519. It used to sit in
// kRefused below with a comment saying that if a later change added it, this
// expectation was the thing that should fail and force the decision to be explicit.
// That is exactly what happened, so it moved here deliberately rather than quietly.
constexpr uint32_t kAllowed[] = {433000, 869495, 910525, 918000};

// Frequencies that must NOT permit repeat.
constexpr uint32_t kRefused[] = {
  0, 1, 432999, 433001, 869494, 869496, 869618, 906875, 910524, 910526, 915000,
  917999, 918001, 1000000, 0xFFFFFFFFu,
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

// The whole table has to fit the frame that reports it to the client. Nothing asserted
// this until #1762 added a fourth range and a reviewer (wrongly, as it happened, from a
// guessed frame size) called it an overflow. The claim was false, but the gap was real:
// the table could grow past the frame and the loop would silently truncate, telling the
// app about fewer frequencies than the device actually permits.
//
// Mirrors examples/companion_radio/MyMesh.cpp's CMD_GET_ALLOWED_REPEAT_FREQ handler:
// one response-code byte, then 8 bytes per range, bounded by `i + 8 < sizeof(out_frame)`
// where out_frame is `uint8_t[MAX_FRAME_SIZE + 1]`.
TEST(ClientRepeatPolicy, TheWholeTableFitsTheResponseFrame) {
  constexpr size_t kMaxFrameSize = 176;          // src/helpers/BaseSerialInterface.h:5
  constexpr size_t kOutFrameBytes = kMaxFrameSize + 1;  // companion_radio/MyMesh.h:510
  constexpr size_t kBytesPerRange = 8;           // two uint32_t, lower then upper

  size_t count = 0;
  allowedRanges(&count);

  // Replay the handler's own loop bound rather than asserting a total, so this fails
  // for the same reason the device would truncate.
  size_t i = 1;  // the response code byte
  size_t written = 0;
  while (written < count && i + kBytesPerRange < kOutFrameBytes) {
    i += kBytesPerRange;
    written++;
  }
  EXPECT_EQ(written, count)
      << "the frame truncated the table: " << written << " of " << count
      << " ranges would reach the client";

  // And state the headroom, so a future addition is a deliberate act rather than a
  // surprise. 21 ranges is where the frame runs out.
  EXPECT_LE(count, 21u) << "beyond 21 ranges the response frame cannot carry the table";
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

// --- the advert hop cap (#1654) ------------------------------------------------------

// THE INVARIANT: an advert stops being relayed at the cap, and NOTHING ELSE is capped.
//
// The second half is the one with teeth. The risk in adding this is not that the cap
// fails to fire -- it is that it fires too widely and quietly turns into a general
// flood cap, throttling ordinary mesh traffic a relaying node is supposed to carry.
// Every test below that asserts `false` is guarding that.

namespace {

// `advertHopCapReached` takes two adjacent bools, which reads as `(true, false, 12)` at
// a call site and says nothing. The predicate keeps that signature -- naming the
// arguments with an enum would mean building the value at the call site in
// companion_radio/MyMesh.cpp, which is the heaviest conflict file in a base update
// running in parallel with this work, and the firmware call site is already legible
// because its arguments are named expressions. So the readability is bought here
// instead, where the literals actually appear. (Gemini review, #1654.)
constexpr bool kFlood = true;    // packet->isRouteFlood()
constexpr bool kDirect = false;
constexpr bool kAdvert = true;   // payload type == PAYLOAD_TYPE_ADVERT
constexpr bool kData = false;

// The hop count is `path_len & 63`, so this is the largest value that can ever arrive.
constexpr uint8_t kMaxReachableHops = 63;

}  // namespace

TEST(AdvertHopCap, AdvertIsForwardedBelowTheCapAndRefusedAtIt) {
  for (uint8_t hops = 0; hops < ADVERT_HOP_CAP; hops++) {
    EXPECT_FALSE(advertHopCapReached(kFlood, kAdvert, hops))
        << "an advert at " << (int)hops << " hops is still below the cap";
  }
  for (uint8_t hops = ADVERT_HOP_CAP; hops <= kMaxReachableHops; hops++) {
    EXPECT_TRUE(advertHopCapReached(kFlood, kAdvert, hops))
        << "an advert at " << (int)hops << " hops is at or past the cap";
  }
}

// The boundary, stated on its own so an off-by-one is unmistakable. The count is read
// BEFORE this node appends its own hash, so `cap` means "already travelled 8 hops, do
// not add a 9th" -- the same meaning the repeater's identical expression has at the
// same point in the pipeline.
TEST(AdvertHopCap, TheBoundaryIsAtTheCapNotOneEitherSide) {
  EXPECT_FALSE(advertHopCapReached(kFlood, kAdvert, ADVERT_HOP_CAP - 1)) << "cap-1 forwards";
  EXPECT_TRUE(advertHopCapReached(kFlood, kAdvert, ADVERT_HOP_CAP)) << "cap itself is refused";
}

// The regression guard: this must not become a general flood cap. A non-advert flood
// packet at the same hop count -- and at every hop count the field can hold -- must
// still be forwarded.
TEST(AdvertHopCap, NonAdvertFloodIsNeverCapped) {
  for (uint8_t hops = 0; hops <= kMaxReachableHops; hops++) {
    EXPECT_FALSE(advertHopCapReached(kFlood, kData, hops))
        << "ordinary flood traffic at " << (int)hops
        << " hops must still be relayed -- this is not a general flood cap";
  }
}

// Direct-routed traffic follows a known path and is not a broadcast, so it is outside
// this rule entirely, advert or not. This matters because allowPacketForward also gates
// the DIRECT path and the TRACE path (src/Mesh.cpp:89 and :58), not just the flood path.
TEST(AdvertHopCap, NonFloodTrafficIsNeverCapped) {
  for (uint8_t hops = 0; hops <= kMaxReachableHops; hops++) {
    EXPECT_FALSE(advertHopCapReached(kDirect, kAdvert, hops)) << "direct advert is not capped";
    EXPECT_FALSE(advertHopCapReached(kDirect, kData, hops)) << "direct data is not capped";
  }
}

// The cap matches the repeater's flood_max_advert default. If someone changes one
// without the other, a relaying companion and a real repeater would disagree about how
// far an advert travels, which is the kind of divergence nobody notices until the mesh
// behaves differently depending on which node relayed.
TEST(AdvertHopCap, CapMatchesTheRepeaterDefault) {
  EXPECT_EQ(ADVERT_HOP_CAP, 8)
      << "mirrors flood_max_advert = 8 in examples/simple_repeater/MyMesh.cpp:913";
}

// The hop count is a six-bit field (path_len & 63), so 63 is the largest value that can
// ever arrive. Documented here because it is why the repeater's OTHER flood caps, which
// default to 64, can never fire -- and therefore why only the advert cap was worth
// copying.
TEST(AdvertHopCap, SixtyThreeIsTheHighestReachableHopCount) {
  EXPECT_TRUE(advertHopCapReached(kFlood, kAdvert, kMaxReachableHops))
      << "the maximum the field can hold";
  EXPECT_LT(ADVERT_HOP_CAP, 64)
      << "a cap of 64 or more would be unreachable: path_hash_count maxes at 63";
}

// --- the stale-flag load guard (#1655) -----------------------------------------------

// THE INVARIANT: a persisted repeat flag survives a reboot only while the frequency it
// was granted on is still allowed.
//
// The hole this closes: the frequency is validated when repeat is SET and never when a
// packet is forwarded, and both values persist -- so without this, a node enabled on an
// allowed frequency keeps relaying after a firmware update that narrowed the list.

namespace {
constexpr bool kRepeatOn = true;
constexpr bool kRepeatOff = false;
}  // namespace

// Repeat off is not something to clear. Must be a no-op at every frequency, including
// ones that would fail the check, so a disabled node never writes flash at boot.
TEST(StaleRepeatGuard, DisabledRepeatIsLeftAloneAtAnyFrequency) {
  const float frequencies[] = {0.0f, 150.0f, 433.0f, 869.495f, 910.525f, 918.0f, 2500.0f};
  for (float mhz : frequencies) {
    EXPECT_FALSE(shouldClearStaleRepeat(kRepeatOff, mhz))
        << "repeat is already off at " << mhz << " MHz; nothing to clear";
  }
}

// Enabled on a frequency that is still allowed: the grant is intact, leave it.
TEST(StaleRepeatGuard, EnabledOnAnAllowedFrequencyIsKept) {
  for (uint32_t khz : kAllowed) {
    const float stored = (float)khz / 1000.0f;
    EXPECT_FALSE(shouldClearStaleRepeat(kRepeatOn, stored))
        << khz << " kHz is allowed, so an enabled flag must survive the reboot";
  }
}

// Enabled on a frequency that is NOT allowed: the grant is stale, clear it. 869.618 is
// the previous shipped default, which was never on the list. 910.525 used to be here
// and moved out when #1762 added it to the list -- the guard must now LEAVE a node
// enabled on the shipped default alone, which is asserted in the allowed-list test
// above rather than here.
TEST(StaleRepeatGuard, EnabledOnADisallowedFrequencyIsCleared) {
  const float frequencies[] = {869.618f, 915.0f, 906.875f, 433.001f, 150.0f};
  for (float mhz : frequencies) {
    EXPECT_TRUE(shouldClearStaleRepeat(kRepeatOn, mhz))
        << mhz << " MHz is not an allowed repeat frequency; the flag must be cleared";
  }
}

// The guard must not be fooled by the lossy float round trip. 869.495 is allowed, and a
// truncating conversion would read it as 869494 and wrongly clear a VALID grant --
// turning a safety guard into the thing that breaks a working node.
TEST(StaleRepeatGuard, RegressionOneSixFiveFive_ARoundingErrorMustNotClearAValidGrant) {
  EXPECT_FALSE(shouldClearStaleRepeat(kRepeatOn, 869.495f))
      << "869.495 MHz is allowed; a truncating conversion would read 869494 and clear it";

  // Prove the broken conversion really would, so this test keeps its teeth.
  const uint32_t truncated = (uint32_t)((double)869.495f * 1000.0);
  EXPECT_EQ(truncated, 869494u);
  EXPECT_FALSE(isValidFreq(truncated))
      << "which is how rounding-by-truncation would have disabled a legitimate relay";
}

// An unreadable or absent frequency fails closed: converts to 0, which is on no allowed
// range, so the flag is cleared. A frequency we cannot confirm must not keep repeat alive.
TEST(StaleRepeatGuard, AnUnreadableFrequencyClearsTheFlag) {
  EXPECT_TRUE(shouldClearStaleRepeat(kRepeatOn, 0.0f)) << "zero is not an allowed range";
  EXPECT_TRUE(shouldClearStaleRepeat(kRepeatOn, -1.0f)) << "negative fails closed";
  const float nan_value = (float)(0.0 / 0.0);
  EXPECT_TRUE(shouldClearStaleRepeat(kRepeatOn, nan_value)) << "NaN fails closed";
}

// The whole point, stated as the scenario it defends against: a node legitimately
// enabled on 918.000, then given firmware whose allowed list no longer contains it.
// Simulated by checking a frequency outside the current list while enabled.
TEST(StaleRepeatGuard, TheNarrowedWhitelistScenario) {
  // Granted and still valid today.
  EXPECT_FALSE(shouldClearStaleRepeat(kRepeatOn, 918.0f));
  // The same node after an update whose list dropped it -- modelled by any frequency the
  // current list rejects. The flag does not survive.
  EXPECT_TRUE(shouldClearStaleRepeat(kRepeatOn, 917.999f));
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
