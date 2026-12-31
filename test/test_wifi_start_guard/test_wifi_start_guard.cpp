// #1924, #2925: Wi-Fi must not be started without the memory a session was measured to
// need. The first start since boot needs more than later ones: about 18 KB of it stays
// allocated when Wi-Fi goes off. The readings are from the Heltec V4 R8, 2026-12-30.

#include <gtest/gtest.h>

#include "helpers/WifiStartGuard.h"

using namespace offband;

namespace {

constexpr bool kFirst = false;
constexpr bool kLater = true;

constexpr uint32_t kSessionPeakB = 50040;      // a first session, sending, with the malloc limit set
constexpr uint32_t kKeptB = 18240;             // of which this stays after Wi-Fi goes off
constexpr uint32_t kSaveAndPhoneB = 4652 + 2048;

TEST(WifiStartGuard, AllowsTheFirstStartOfANormalBoot) {
  EXPECT_TRUE(wifiStartHasMemory(83552, 42996, kFirst));
}

TEST(WifiStartGuard, AllowsALaterStartAfterASession) {
  EXPECT_TRUE(wifiStartHasMemory(65400, 30708, kLater));
}

TEST(WifiStartGuard, AllowsALaterStartWhileContactsAreBeingSaved) {
  EXPECT_TRUE(wifiStartHasMemory(60708, 24564, kLater));
}

// #2955: both read on a V4 R8 after a job, 2026-12-31. The old limit of 24,564 B refused
// a job at the first, for want of a block no start asks for, and would have at the second.
TEST(WifiStartGuard, AllowsAJobSoonAfterAnother) {
  EXPECT_TRUE(wifiStartHasMemory(66116, 23540, kLater));
  EXPECT_TRUE(wifiStartHasMemory(66232, 22516, kLater));
}

TEST(WifiStartGuard, AllowsExactlyTheMinimum) {
  EXPECT_TRUE(wifiStartHasMemory(kWifiFirstStartMinFreeB, kWifiStartMinLargestB, kFirst));
  EXPECT_TRUE(wifiStartHasMemory(kWifiLaterStartMinFreeB, kWifiStartMinLargestB, kLater));
}

TEST(WifiStartGuard, RefusesOneByteUnderEitherLimit) {
  EXPECT_FALSE(wifiStartHasMemory(kWifiFirstStartMinFreeB - 1, kWifiStartMinLargestB, kFirst));
  EXPECT_FALSE(wifiStartHasMemory(kWifiFirstStartMinFreeB, kWifiStartMinLargestB - 1, kFirst));
  EXPECT_FALSE(wifiStartHasMemory(kWifiLaterStartMinFreeB - 1, kWifiStartMinLargestB, kLater));
  EXPECT_FALSE(wifiStartHasMemory(kWifiLaterStartMinFreeB, kWifiStartMinLargestB - 1, kLater));
}

// A start's largest single request, measured, fits the limit with half as much again over.
TEST(WifiStartGuard, TheBlockLimitCoversTheLargestRequest) {
  constexpr uint32_t kLargestRequestB = 6656;
  EXPECT_GE(kWifiStartMinLargestB, kLargestRequestB + kLargestRequestB / 2);
}

// What is enough for a later start is not enough for the first one.
TEST(WifiStartGuard, RefusesAFirstStartOnALaterStartsMemory) {
  EXPECT_FALSE(wifiStartHasMemory(60708, 42996, kFirst));
}

TEST(WifiStartGuard, RefusesTheLevelThatFailedOnTheBoard) {
  EXPECT_FALSE(wifiStartHasMemory(44624, 31732, kFirst));
  EXPECT_FALSE(wifiStartHasMemory(44624, 31732, kLater));
}

// It started, and had 1,484 B left before it had even joined a network.
TEST(WifiStartGuard, RefusesTheLevelThatStartedWithAlmostNothingLeft) {
  EXPECT_FALSE(wifiStartHasMemory(50868, 31732, kFirst));
}

TEST(WifiStartGuard, RefusesPlentyOfFreeRamInSmallPieces) {
  EXPECT_FALSE(wifiStartHasMemory(146976, 7668, kFirst));
  EXPECT_FALSE(wifiStartHasMemory(146976, 7668, kLater));
}

TEST(WifiStartGuard, RefusesNoMemoryAtAll) {
  EXPECT_FALSE(wifiStartHasMemory(0, 0, kFirst));
  EXPECT_FALSE(wifiStartHasMemory(0, 0, kLater));
}

// The lowest start each limit allows still has 8 KB left with everything happening at once.
TEST(WifiStartGuard, TheLimitsLeaveEightKilobytesAtThePeak) {
  EXPECT_GE(kWifiFirstStartMinFreeB, kSessionPeakB + kSaveAndPhoneB + 8192);
  EXPECT_GE(kWifiLaterStartMinFreeB, kSessionPeakB - kKeptB + kSaveAndPhoneB + 8192);
}

}  // namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
