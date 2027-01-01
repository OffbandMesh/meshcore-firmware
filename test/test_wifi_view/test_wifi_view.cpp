// #2117 (Epic W #1891): Settings › Connectivity's Wi-Fi rows and the status-bar
// icon. The boot rule, the hint words and the icon, each with the cases that must
// NOT happen as well as the ones that must.

#include <gtest/gtest.h>
#include <string.h>

#include "helpers/gui/WifiView.h"

using namespace offband;
using namespace offband::gui;

namespace {

const char* hint(bool on, WifiState s, WifiOffReason r, bool after, bool* warn) {
  return wifiHint(on, false, s, r, after, warn);
}

// A job has Wi-Fi with the switch off.
const char* jobHint(WifiState s, WifiOffReason r, bool after, bool* warn) {
  return wifiHint(false, true, s, r, after, warn);
}

}  // namespace

// ---------------------------------------------------------------- boot rule

TEST(WifiAtBoot, StoredOffStaysOff) {
  const WifiBoot b = wifiAtBoot(false, false);
  EXPECT_FALSE(b.on);
  EXPECT_FALSE(b.off_after_restart);
}

TEST(WifiAtBoot, StoredOnCleanResetComesBackOn) {
  const WifiBoot b = wifiAtBoot(true, false);
  EXPECT_TRUE(b.on);
  EXPECT_FALSE(b.off_after_restart);
}

TEST(WifiAtBoot, StoredOnUncleanResetComesBackOffAndSaysSo) {
  const WifiBoot b = wifiAtBoot(true, true);
  EXPECT_FALSE(b.on);
  EXPECT_TRUE(b.off_after_restart);
}

TEST(WifiAtBoot, UncleanResetWithItOffSaysNothing) {
  // Negative: Wi-Fi wasn't on, so it can't be blamed and nothing is turned off.
  const WifiBoot b = wifiAtBoot(false, true);
  EXPECT_FALSE(b.on);
  EXPECT_FALSE(b.off_after_restart);
}

// ---------------------------------------------------------------- hint

TEST(WifiHint, OffIsPlainOff) {
  bool warn = true;
  EXPECT_STREQ(hint(false, WifiState::Off, WifiOffReason::None, false, &warn), "Off");
  EXPECT_FALSE(warn);
}

TEST(WifiHint, OffAfterRestartIsAmber) {
  bool warn = false;
  EXPECT_STREQ(hint(false, WifiState::Off, WifiOffReason::None, true, &warn), "Off after a restart");
  EXPECT_TRUE(warn);
}

TEST(WifiHint, OffIgnoresAKeptReason) {
  // Negative: switched off, a stale reason from before must not show.
  bool warn = true;
  EXPECT_STREQ(hint(false, WifiState::Off, WifiOffReason::NoMemory, false, &warn), "Off");
  EXPECT_FALSE(warn);
}

TEST(WifiHint, FollowsTheRadioNotTheRequest) {
  bool warn = true;
  EXPECT_STREQ(hint(true, WifiState::Associating, WifiOffReason::None, false, &warn), "Connecting…");
  EXPECT_FALSE(warn);
  EXPECT_STREQ(hint(true, WifiState::Up, WifiOffReason::None, false, &warn), "Connected");
  EXPECT_FALSE(warn);
}

TEST(WifiHint, JustSwitchedOnIsNotAFault) {
  bool warn = true;
  EXPECT_STREQ(hint(true, WifiState::Off, WifiOffReason::None, false, &warn), "Connecting…");
  EXPECT_FALSE(warn);
}

TEST(WifiHint, EveryReasonIsAmberAndNamed) {
  struct Case {
    WifiOffReason r;
    const char* text;
  } cases[] = {
      {WifiOffReason::NoCredentials, "No network set"},
      {WifiOffReason::NoMemory, "Not enough memory"},
      {WifiOffReason::StartFailed, "Couldn't start, turn off and on"},
      {WifiOffReason::AssociateTimeout, "Network not found"},
      {WifiOffReason::BadPassword, "Couldn't join. Check the password."},
      {WifiOffReason::Dropped, "Network dropped"},
  };
  for (const Case& c : cases) {
    bool warn = false;
    EXPECT_STREQ(hint(true, WifiState::Off, c.r, false, &warn), c.text);
    EXPECT_TRUE(warn);
    warn = false;   // draining toward a restart says the same
    EXPECT_STREQ(hint(true, WifiState::Draining, c.r, false, &warn), c.text);
    EXPECT_TRUE(warn);
  }
}

// The radio is on and between networks: the list is open, or just closed.
TEST(WifiHint, BetweenNetworksSaysWhyOnlyIfThereIsAReason) {
  bool warn = true;
  EXPECT_STREQ(hint(true, WifiState::Ready, WifiOffReason::None, false, &warn), "Connecting…");
  EXPECT_FALSE(warn);
  EXPECT_STREQ(hint(true, WifiState::Ready, WifiOffReason::Dropped, false, &warn), "Network dropped");
  EXPECT_TRUE(warn);
  // Negative: the list has the radio on with the switch off, and the switch still reads off.
  EXPECT_STREQ(hint(false, WifiState::Ready, WifiOffReason::None, false, &warn), "Off");
  EXPECT_FALSE(warn);
}

TEST(WifiHint, OnClearsOffAfterRestart) {
  // Negative: once it's on again, the restart note must not linger.
  bool warn = true;
  EXPECT_STREQ(hint(true, WifiState::Up, WifiOffReason::None, true, &warn), "Connected");
  EXPECT_FALSE(warn);
}

TEST(WifiHint, AJobWithTheSwitchOffSaysWhyWifiIsOn) {   // #2955
  bool warn = true;
  EXPECT_STREQ(jobHint(WifiState::Associating, WifiOffReason::None, false, &warn), "Connecting…");
  EXPECT_FALSE(warn);
  EXPECT_STREQ(jobHint(WifiState::Up, WifiOffReason::None, false, &warn), "On for a download");
  EXPECT_FALSE(warn);
  EXPECT_STREQ(jobHint(WifiState::Off, WifiOffReason::Dropped, false, &warn), "Network dropped");
  EXPECT_TRUE(warn);
  // Negative: "Off after a restart" isn't true while it's on.
  EXPECT_STREQ(jobHint(WifiState::Up, WifiOffReason::None, true, &warn), "On for a download");
  EXPECT_FALSE(warn);
}

TEST(WifiHint, AJobWithTheSwitchOnChangesNothing) {
  bool warn = true;
  EXPECT_STREQ(wifiHint(true, true, WifiState::Up, WifiOffReason::None, false, &warn), "Connected");
  EXPECT_FALSE(warn);
}

TEST(WifiHint, NullWarnIsAllowed) {
  EXPECT_STREQ(hint(true, WifiState::Off, WifiOffReason::NoMemory, false, nullptr), "Not enough memory");
}

// ---------------------------------------------------------------- icon

TEST(WifiIcon, HiddenWhenOff) {
  EXPECT_EQ(wifiIcon(false, WifiState::Off), WifiIcon::Hidden);
  // Negative: a radio still up while switching off shows nothing.
  EXPECT_EQ(wifiIcon(false, WifiState::Up), WifiIcon::Hidden);
  EXPECT_EQ(wifiIcon(false, WifiState::Associating), WifiIcon::Hidden);
}

TEST(WifiIcon, ConnectingAndConnected) {
  EXPECT_EQ(wifiIcon(true, WifiState::Associating), WifiIcon::Connecting);
  EXPECT_EQ(wifiIcon(true, WifiState::Up), WifiIcon::Connected);
}

TEST(WifiIcon, OnButDownShowsNothing) {
  EXPECT_EQ(wifiIcon(true, WifiState::Off), WifiIcon::Hidden);
  EXPECT_EQ(wifiIcon(true, WifiState::Draining), WifiIcon::Hidden);
}

TEST(WifiIcon, LookingForNetworksIsNotAConnection) {
  EXPECT_EQ(wifiIcon(true, WifiState::Ready), WifiIcon::Hidden);
  EXPECT_EQ(wifiIcon(false, WifiState::Ready), WifiIcon::Hidden);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
