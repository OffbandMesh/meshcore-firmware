// #2669: the one on-screen battery voltage form, "N.NN V", for every Offband screen.
#include <gtest/gtest.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "helpers/ui/VoltsText.h"

using offband::formatVolts;
using offband::formatVoltsF;
using offband::kVoltsTextLen;

static std::string volts(uint32_t mv) {
  char b[kVoltsTextLen];
  formatVolts(mv, b, sizeof b);
  return b;
}

static std::string voltsF(float v) {
  char b[kVoltsTextLen];
  formatVoltsF(v, b, sizeof b);
  return b;
}

// ---- positive: the form and its rounding --------------------------------------------

TEST(VoltsText, TwoDecimalsASpaceAndV) {
  EXPECT_EQ("4.02 V", volts(4020));
  EXPECT_EQ("3.70 V", volts(3700));
}

TEST(VoltsText, RoundsHalfUpAtXxx5) {
  EXPECT_EQ("4.03 V", volts(4025));
  EXPECT_EQ("3.94 V", volts(3935));   // a float %.2f of 3.935f draws "3.93"
  EXPECT_EQ("4.02 V", volts(4024));
  EXPECT_EQ("4.03 V", volts(4029));
}

TEST(VoltsText, RoundingCarriesIntoTheVoltsDigit) {
  EXPECT_EQ("5.00 V", volts(4995));
  EXPECT_EQ("4.99 V", volts(4994));
  EXPECT_EQ("10.00 V", volts(9995));
  EXPECT_EQ("9.99 V", volts(9994));
}

TEST(VoltsText, TheSmallestReadings) {
  EXPECT_EQ("0.00 V", volts(0));
  EXPECT_EQ("0.00 V", volts(4));
  EXPECT_EQ("0.01 V", volts(5));
  EXPECT_EQ("0.01 V", volts(10));
}

TEST(VoltsText, TheWidestReadingFitsTheBufferWithoutOverflow) {
  char b[kVoltsTextLen];
  const size_t k = formatVolts(UINT32_MAX, b, sizeof b);
  EXPECT_STREQ("4294967.30 V", b);   // 4294967295 mV, rounded half up
  EXPECT_EQ(strlen(b), k);
  EXPECT_LT(k, kVoltsTextLen);
  EXPECT_EQ("65.54 V", volts(UINT16_MAX));   // the widest a uint16_t board reading can be
}

TEST(VoltsText, ReturnsTheLengthWritten) {
  char b[kVoltsTextLen];
  EXPECT_EQ(6u, formatVolts(4020, b, sizeof b));
  EXPECT_EQ(7u, formatVolts(12340, b, sizeof b));
}

// The GUI's Home, Settings and repeater-status rows formatted with (mv + 5) / 10 before this
// formatter existed. Every reading a board can report must come out the same, so those three
// screens do not move.
TEST(VoltsText, MatchesTheGuisOldIntegerFormForEveryBoardReading) {
  char old_form[kVoltsTextLen];
  for (uint32_t mv = 0; mv <= UINT16_MAX; mv++) {
    const unsigned cv = (unsigned(mv) + 5) / 10;
    snprintf(old_form, sizeof old_form, "%u.%02u V", cv / 100, cv % 100);
    ASSERT_EQ(std::string(old_form), volts(mv)) << mv;
  }
}

// ---- negative: buffers that cannot hold it ------------------------------------------

TEST(VoltsText, AShortBufferTruncatesStaysTerminatedAndNeverOverruns) {
  char b[8];
  memset(b, 'x', sizeof b);
  const size_t k = formatVolts(4020, b, 5);
  EXPECT_STREQ("4.02", b);
  EXPECT_EQ(4u, k);
  EXPECT_EQ('x', b[5]);   // nothing written past n
}

TEST(VoltsText, AOneByteBufferHoldsOnlyTheTerminator) {
  char b[4] = {'x', 'x', 'x', 'x'};
  EXPECT_EQ(0u, formatVolts(4020, b, 1));
  EXPECT_EQ('\0', b[0]);
  EXPECT_EQ('x', b[1]);
}

TEST(VoltsText, AZeroLengthBufferIsNotTouched) {
  char b[4] = {'x', 'x', 'x', 'x'};
  EXPECT_EQ(0u, formatVolts(4020, b, 0));
  EXPECT_EQ('x', b[0]);
}

TEST(VoltsText, ANullBufferWritesNothing) {
  EXPECT_EQ(0u, formatVolts(4020, nullptr, 16));
  EXPECT_EQ(0u, formatVoltsF(4.02f, nullptr, 16));
}

// ---- the float bridge, for LPP sensor rows ------------------------------------------

TEST(VoltsTextFloat, FormatsAsTheIntegerPathDoes) {
  EXPECT_EQ("4.02 V", voltsF(4.02f));
  EXPECT_EQ("0.00 V", voltsF(0.0f));
  EXPECT_EQ("0.00 V", voltsF(-0.0f));
  EXPECT_EQ("12.34 V", voltsF(12.34f));
}

// The LPP voltage is an unsigned 16-bit count of 0.01 V, and both decoders divide it by
// 100.0f. Every value on that wire must draw what the integer path draws for it.
TEST(VoltsTextFloat, EveryLppVoltageMatchesTheIntegerPath) {
  for (uint32_t c = 0; c <= UINT16_MAX; c++) {
    ASSERT_EQ(volts(c * 10), voltsF(c / 100.0f)) << c;
  }
}

// It rounds once, to hundredths. Rounding to whole millivolts first would turn 4.9 mV into
// 5 mV and then into "0.01 V".
TEST(VoltsTextFloat, RoundsOnceStraightToHundredths) {
  EXPECT_EQ("0.00 V", voltsF(0.0049f));
  EXPECT_EQ("0.01 V", voltsF(0.0051f));
  EXPECT_EQ("4.02 V", voltsF(4.0249f));
  EXPECT_EQ("4.03 V", voltsF(4.0251f));
}

TEST(VoltsTextFloat, AValueThatIsNotAVoltageNeverDrawsANumber) {
  EXPECT_EQ("-.-- V", voltsF(NAN));
  EXPECT_EQ("-.-- V", voltsF(-0.01f));
  EXPECT_EQ("-.-- V", voltsF(-INFINITY));
  EXPECT_EQ("-.-- V", voltsF(INFINITY));
  EXPECT_EQ("-.-- V", voltsF(167773.0f));   // past where a float resolves hundredths
  EXPECT_EQ("-.-- V", voltsF(5.0e6f));
}

TEST(VoltsTextFloat, TheLargestValueInRangeStillFormats) {
  EXPECT_EQ("167772.00 V", voltsF(offband::kMaxFloatVolts));
}

TEST(VoltsTextFloat, AShortBufferTruncatesTheNotAVoltageTextToo) {
  char b[8];
  memset(b, 'x', sizeof b);
  EXPECT_EQ(3u, formatVoltsF(NAN, b, 4));
  EXPECT_STREQ("-.-", b);
  EXPECT_EQ('x', b[4]);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
