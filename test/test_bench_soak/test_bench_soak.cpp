// #2674 E1: the T-Deck Pro's unattended soak: when each part runs, how often the
// screen is redrawn, and whether a wrong block read back from the card is noticed.

#include <gtest/gtest.h>

#include "helpers/diagnostics/BenchSoak.h"

using namespace offband::soak;

TEST(SoakPhase, RunsInOrderByUptime) {
  EXPECT_EQ(phaseAt(0), Phase::Settle);
  EXPECT_EQ(phaseAt(kSettleMs - 1), Phase::Settle);
  EXPECT_EQ(phaseAt(kSettleMs), Phase::Screen);
  EXPECT_EQ(phaseAt(kSettleMs + kScreenMs - 1), Phase::Screen);
  EXPECT_EQ(phaseAt(kSettleMs + kScreenMs), Phase::AllThree);
  EXPECT_EQ(phaseAt(kSettleMs + kScreenMs + kAllThreeMs - 1), Phase::AllThree);
}

TEST(SoakPhase, EndsAndStaysEnded) {
  EXPECT_EQ(phaseAt(kSettleMs + kScreenMs + kAllThreeMs), Phase::Done);
  EXPECT_EQ(phaseAt(0xFFFFFFFFu), Phase::Done);
}

TEST(SoakPhase, TheSoakIsAtLeastTheOwnersTwoHours) { EXPECT_GE(kAllThreeMs, 2u * 60 * 60 * 1000); }

TEST(SoakPhase, NothingRunsUntilTheGuiStartsIt) { EXPECT_EQ(g_phase, Phase::Done); }

TEST(SoakEvery, FiresAtOnceThenOncePerPeriod) {
  Every e(kRedrawMs);
  EXPECT_TRUE(e.due(100));
  EXPECT_FALSE(e.due(100));
  EXPECT_FALSE(e.due(100 + kRedrawMs - 1));
  EXPECT_TRUE(e.due(100 + kRedrawMs));
}

TEST(SoakEvery, ALateCallDoesNotFireTwice) {
  Every e(2000);
  EXPECT_TRUE(e.due(0));
  EXPECT_TRUE(e.due(9000));
  EXPECT_FALSE(e.due(9001));
}

TEST(SoakEvery, SurvivesTheClockWrapping) {
  Every e(2000);
  EXPECT_TRUE(e.due(0xFFFFFF00u));
  EXPECT_FALSE(e.due(0x00000100u));
  EXPECT_TRUE(e.due(0xFFFFFF00u + 2000));
}

class SoakBlock : public ::testing::Test {
protected:
  uint32_t b[kBlockBytes / 4];
};

TEST_F(SoakBlock, ABlockReadBackWholeMatches) {
  fillBlock(b, sizeof b, 7);
  EXPECT_TRUE(blockMatches(b, sizeof b, 7));
}

TEST_F(SoakBlock, OneWrongBitIsNoticed) {
  fillBlock(b, sizeof b, 7);
  b[kBlockBytes / 4 - 1] ^= 1u << 31;
  EXPECT_FALSE(blockMatches(b, sizeof b, 7));
}

TEST_F(SoakBlock, AnOlderWriteInTheSamePlaceIsNoticed) {
  ASSERT_EQ(blockOffset(7), blockOffset(7 + kBlocks));
  fillBlock(b, sizeof b, 7);
  EXPECT_FALSE(blockMatches(b, sizeof b, 7 + kBlocks));
}

TEST_F(SoakBlock, AnEmptyBlockIsNoticed) {
  for (uint32_t& w : b) w = 0;
  EXPECT_FALSE(blockMatches(b, sizeof b, 0));
  for (uint32_t& w : b) w = 0xFFFFFFFFu;
  EXPECT_FALSE(blockMatches(b, sizeof b, 0));
}

TEST_F(SoakBlock, BlocksStayInsideTheFileAndTheReadIsFarFromTheWrite) {
  for (uint32_t n = 0; n < 3 * kBlocks; n++) {
    ASSERT_LE(blockOffset(n) + kBlockBytes, kBlocks * kBlockBytes);
    ASSERT_NE(blockOffset(n), blockOffset(n + kReadBack));
  }
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
