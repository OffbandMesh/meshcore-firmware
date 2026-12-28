// #1021: native tests for the per-board TX power map. Pure lookup -- no
// Arduino, no radio.

#include <gtest/gtest.h>

// The shipped E22-900M30S table is selected the same way a Photon build selects
// it, so these tests read the exact array the firmware compiles.
#define OFFBAND_TX_MAP_E22_900M30S
#include "helpers/radiolib/TxPowerMaps.h"

using namespace offband::txmap;

// The agreed Photon map, copied from the #1021 issue body ("Photon map (agreed
// 2026-12-11)"): user -> raw drive -> measured dBm. The test holds its own copy
// on purpose, so an edit to the shipped table that does not also match the
// agreed table fails here.
struct Row { int user; int raw; double dbm; };
static const Row kAgreed[] = {
  { 0, -5, 11.30}, { 1, -6, 11.80}, { 2, -4, 13.30}, { 3, -4, 13.30},
  { 4, -1, 14.80}, { 5,  0, 15.30}, { 6,  0, 15.30}, { 7,  1, 18.30},
  { 8,  1, 18.30}, { 9,  1, 18.30}, {10,  2, 19.30}, {11,  3, 20.30},
  {12,  3, 20.30}, {13,  5, 22.30}, {14,  5, 22.30}, {15,  7, 24.30},
  {16,  7, 24.30}, {17,  6, 25.30}, {18,  6, 25.30}, {19,  9, 26.80},
  {20, 10, 28.30}, {21, 10, 28.30}, {22, 16, 29.30},
};
static_assert(sizeof(kAgreed) / sizeof(kAgreed[0]) == kEntries, "one row per user setting");

TEST(TxPowerMap, NoMapPassesEveryRequestThroughUnchanged) {
  // Every board without a table must behave exactly as before #1021,
  // including the companion's negative range and the CLI's unchecked values.
  for (int v = -9; v <= 30; v++) {
    EXPECT_EQ(mapTxPower((int8_t)v, nullptr), (int8_t)v) << "tx " << v;
  }
}

TEST(TxPowerMap, ThePhotonBuildSelectsTheE22Table) {
  EXPECT_EQ(OFFBAND_HAS_TX_POWER_MAP, 1);
  EXPECT_EQ(OFFBAND_TX_POWER_MAP, kE22_900M30S);
}

TEST(TxPowerMap, ShippedE22TableMatchesTheAgreedTableRowByRow) {
  for (const Row& r : kAgreed) {
    EXPECT_EQ(mapTxPower((int8_t)r.user, OFFBAND_TX_POWER_MAP), (int8_t)r.raw)
        << "user " << r.user;
  }
}

TEST(TxPowerMap, TheEndsAreTheBottomAndTheTopOfTheMap) {
  // 0 is the bottom of the map (+11.30 dBm), not the chip's minimum, and 22 is
  // the module's maximum: raw 16, where the amplifier is saturated.
  EXPECT_EQ(mapTxPower(0, kE22_900M30S), -5);
  EXPECT_EQ(mapTxPower(22, kE22_900M30S), 16);
}

TEST(TxPowerMap, OutOfRangeRequestsNeverIndexOutsideTheTable) {
  // The companion accepts -9..22 and the repeater CLI does no range check, so
  // both ends are reachable from a real client.
  for (int v = -128; v < 0; v++) {
    EXPECT_EQ(mapTxPower((int8_t)v, kE22_900M30S), kE22_900M30S[0]) << "tx " << v;
  }
  for (int v = 23; v <= 127; v++) {
    EXPECT_EQ(mapTxPower((int8_t)v, kE22_900M30S), kE22_900M30S[kEntries - 1]) << "tx " << v;
  }
}

TEST(TxPowerMap, MappedOutputNeverGoesBackwardAcrossTheDial) {
  // The property the whole map exists for: asking for more never yields less.
  // Raw order is NOT monotone on this module (raw 5 and 7 read below lower
  // raws), so this is checked on the measured output, not on the raw column.
  for (size_t i = 1; i < kEntries; i++) {
    EXPECT_GE(kAgreed[i].dbm, kAgreed[i - 1].dbm) << "user " << kAgreed[i].user;
  }
  EXPECT_LT(kAgreed[0].dbm, kAgreed[kEntries - 1].dbm);   // and it actually spans a range
}

TEST(TxPowerMap, ValidationAcceptsTheShippedTableAndRejectsBadDrives) {
  EXPECT_TRUE(isValidTable(kE22_900M30S));

  int8_t low[kEntries] = {};
  low[7] = -10;   // below the SX1262 high-power PA's floor
  EXPECT_FALSE(isValidTable(low));

  int8_t high[kEntries] = {};
  high[kEntries - 1] = 23;   // above its ceiling
  EXPECT_FALSE(isValidTable(high));

  int8_t edges[kEntries] = {};
  edges[0] = kRawMin;
  edges[kEntries - 1] = kRawMax;
  EXPECT_TRUE(isValidTable(edges));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
