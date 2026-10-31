// #1924: Wi-Fi must not be started without the memory a session was measured to
// need. A start that runs out loses memory until reboot.

#include <gtest/gtest.h>

#include "helpers/WifiStartGuard.h"

using offband::kWifiStartMinFreeB;
using offband::kWifiStartMinLargestB;
using offband::wifiStartHasMemory;

TEST(WifiStartGuard, AllowsANormalBoot) {
  EXPECT_TRUE(wifiStartHasMemory(146976, 131060));
}

TEST(WifiStartGuard, AllowsARestartAfterASession) {
  EXPECT_TRUE(wifiStartHasMemory(130212, 98292));
}

TEST(WifiStartGuard, AllowsExactlyTheMinimum) {
  EXPECT_TRUE(wifiStartHasMemory(kWifiStartMinFreeB, kWifiStartMinLargestB));
}

TEST(WifiStartGuard, RefusesOneByteUnderEitherLimit) {
  EXPECT_FALSE(wifiStartHasMemory(kWifiStartMinFreeB - 1, kWifiStartMinLargestB));
  EXPECT_FALSE(wifiStartHasMemory(kWifiStartMinFreeB, kWifiStartMinLargestB - 1));
}

TEST(WifiStartGuard, RefusesTheLevelThatFailedOnTheBoard) {
  EXPECT_FALSE(wifiStartHasMemory(40944, 32756));
}

TEST(WifiStartGuard, RefusesTheLevelThatWorkedWithTooLittleLeft) {
  EXPECT_FALSE(wifiStartHasMemory(46064, 36852));
}

TEST(WifiStartGuard, RefusesPlentyOfFreeRamInSmallPieces) {
  EXPECT_FALSE(wifiStartHasMemory(146976, 7668));
}

TEST(WifiStartGuard, RefusesNoMemoryAtAll) {
  EXPECT_FALSE(wifiStartHasMemory(0, 0));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
