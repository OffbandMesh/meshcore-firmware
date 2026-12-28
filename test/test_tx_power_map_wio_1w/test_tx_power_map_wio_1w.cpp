// #2598 (A2): native tests for the Wio Tracker L1 Pro 1W TX power table.
// Pure lookup -- no Arduino, no radio.

#include <gtest/gtest.h>
#include <utility>

// Selected the same way the 1W builds select it, so these tests read the exact
// array the firmware compiles.
#define OFFBAND_TX_MAP_WIO_L1_1W
#include "helpers/radiolib/TxPowerMaps.h"

using namespace offband::txmap;

// The agreed 1W table, copied from plan amendment 1 (#2760) and #2592 ruling 1:
// user -> raw drive -> measured dBm (median over the #2734 runs at that drive).
// The test holds its own copy on purpose, so an edit to the shipped table that
// does not also match the agreed table fails here.
struct Row { int user; int raw; double dbm; };
static const Row kAgreed[] = {
  { 0, -9,  6.40}, { 1, -7,  7.40}, { 2, -7,  7.40}, { 3, -6, 10.40},
  { 4, -6, 10.40}, { 5, -4, 12.40}, { 6, -3, 12.65}, { 7, -1, 14.40},
  { 8, -1, 14.40}, { 9,  0, 17.15}, {10,  1, 17.40}, {11,  2, 18.40},
  {12,  2, 18.40}, {13,  3, 20.40}, {14,  3, 20.40}, {15,  5, 22.40},
  {16,  7, 23.40}, {17,  8, 24.40}, {18,  6, 25.40}, {19,  4, 25.90},
  {20,  9, 26.40}, {21,  9, 26.40}, {22, 10, 28.90},
};
static_assert(sizeof(kAgreed) / sizeof(kAgreed[0]) == kEntries, "one row per user setting");

// The 1W's radio-class stop (variants/wio-tracker-l1-1w/platformio.ini).
constexpr int kWio1WDriveCeiling = 10;

TEST(TxPowerMapWio1W, TheWio1WBuildSelectsItsTable) {
  EXPECT_EQ(OFFBAND_HAS_TX_POWER_MAP, 1);
  EXPECT_EQ(OFFBAND_TX_POWER_MAP, kWIO_L1_1W);
}

TEST(TxPowerMapWio1W, ShippedTableMatchesTheAgreedTableRowByRow) {
  for (const Row& r : kAgreed) {
    EXPECT_EQ(mapTxPower((int8_t)r.user, OFFBAND_TX_POWER_MAP), (int8_t)r.raw)
        << "user " << r.user;
  }
}

TEST(TxPowerMapWio1W, TheEndsAreTheChipMinimumAndTheMeasuredPeak) {
  // User 0 is the chip's lowest drive (owner: "0 should start at -9"), and the
  // default and top, 22, is raw 10, the measured peak.
  EXPECT_EQ(mapTxPower(0, kWIO_L1_1W), -9);
  EXPECT_EQ(mapTxPower(22, kWIO_L1_1W), 10);
}

TEST(TxPowerMapWio1W, NoEntryGoesAboveTheDriveCeiling) {
  // The table never asks for more than the radio class allows, so the ceiling
  // is a backstop that never fires on a table value.
  for (size_t i = 0; i < kEntries; i++) {
    EXPECT_LE(kWIO_L1_1W[i], kWio1WDriveCeiling) << "user " << i;
  }
  EXPECT_EQ(kWIO_L1_1W[kEntries - 1], kWio1WDriveCeiling);
}

TEST(TxPowerMapWio1W, OutOfRangeRequestsNeverIndexOutsideTheTable) {
  for (int v = -128; v < 0; v++) {
    EXPECT_EQ(mapTxPower((int8_t)v, kWIO_L1_1W), -9) << "tx " << v;
  }
  for (int v = 23; v <= 127; v++) {
    EXPECT_EQ(mapTxPower((int8_t)v, kWIO_L1_1W), 10) << "tx " << v;
  }
}

TEST(TxPowerMapWio1W, MappedOutputNeverGoesBackwardAcrossTheDial) {
  // Raw order is NOT monotone on this board (raw 4 and 6 read above raw 7 and
  // 8), so this is checked on the measured output, not on the raw column.
  for (size_t i = 1; i < kEntries; i++) {
    EXPECT_GE(kAgreed[i].dbm, kAgreed[i - 1].dbm) << "user " << kAgreed[i].user;
  }
  EXPECT_LT(kAgreed[0].dbm, kAgreed[kEntries - 1].dbm);
}

TEST(TxPowerMapWio1W, ABackwardTableIsCaughtByTheSameCheck) {
  // Negative: the same check, run on the agreed table with raw 4 and raw 8
  // swapped back into raw order (user 17 <-> 19), must find a step down.
  Row swapped[kEntries];
  for (size_t i = 0; i < kEntries; i++) swapped[i] = kAgreed[i];
  std::swap(swapped[17].dbm, swapped[19].dbm);
  bool backward = false;
  for (size_t i = 1; i < kEntries; i++) {
    if (swapped[i].dbm < swapped[i - 1].dbm) backward = true;
  }
  EXPECT_TRUE(backward);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
