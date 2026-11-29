// Native tests for the broker pool's link gate (#2232,
// src/helpers/wifi_observer/PoolLinkGate.h). Pure logic, no Arduino.

#include <gtest/gtest.h>
#include "helpers/wifi_observer/PoolLinkGate.h"
#include "helpers/wifi_telemetry/TelCoalesce.h"  // #2352: telPoolLinkUp

using namespace offband;

TEST(PoolLinkGate, LinkUpDrives) {
  EXPECT_EQ(LinkAction::Drive, linkAction(true, false));  // rising edge
  EXPECT_EQ(LinkAction::Drive, linkAction(true, true));
}

TEST(PoolLinkGate, NoLinkStartsNothing) {
  // The boot case behind the crash loop: the pool starts before WiFi, so the
  // first passes see a link that has never been up.
  EXPECT_EQ(LinkAction::Hold, linkAction(false, false));
}

TEST(PoolLinkGate, LosingTheLinkPausesEveryClientOnce) {
  EXPECT_EQ(LinkAction::PauseAll, linkAction(false, true));
  // The next pass, still down, only holds; the pause is not repeated.
  EXPECT_EQ(LinkAction::Hold, linkAction(false, false));
}

TEST(PoolLinkGate, BurstCycleSequence) {
  // A repeater's WiFi burst: down at boot, up, down, up again.
  const bool link[] = {false, false, true, true, false, false, true};
  const LinkAction want[] = {LinkAction::Hold, LinkAction::Hold, LinkAction::Drive,
                             LinkAction::Drive, LinkAction::PauseAll, LinkAction::Hold,
                             LinkAction::Drive};
  bool was = false;
  for (size_t i = 0; i < sizeof(link) / sizeof(link[0]); i++) {
    EXPECT_EQ(want[i], linkAction(link[i], was)) << "pass " << i;
    was = link[i];
  }
}

// #2352: the pool runs only with Wi-Fi up in persistent mode.
TEST(PoolLinkGate, PersistentWifiIsTheOnlyLinkUp) {
  EXPECT_TRUE(telPoolLinkUp(true, true));
}

TEST(PoolLinkGate, BurstSessionIsNotALinkForThePool) {
  // The R2-SAW crash B case: Wi-Fi is up for a burst, persistent mode is off.
  EXPECT_FALSE(telPoolLinkUp(true, false));
  EXPECT_FALSE(telPoolLinkUp(false, true));   // persistent grant, Wi-Fi not up yet
  EXPECT_FALSE(telPoolLinkUp(false, false));
}

TEST(PoolLinkGate, BurstCyclesNeverStartAClient) {
  // Ten burst sessions in burst mode: the worker must never Drive, so no
  // client is started and none is stopped mid-handshake.
  bool was = false;
  for (int cycle = 0; cycle < 10; cycle++) {
    for (bool wifi : {true, true, false}) {
      const bool up = telPoolLinkUp(wifi, false);
      EXPECT_NE(LinkAction::Drive, linkAction(up, was)) << "cycle " << cycle;
      EXPECT_NE(LinkAction::PauseAll, linkAction(up, was)) << "cycle " << cycle;
      was = up;
    }
  }
}

TEST(PoolLinkGate, PersistentGrantExpiringPausesOnce) {
  // Persistent on: Drive. The grant expires while Wi-Fi is still up: one
  // PauseAll, then Hold through the following bursts.
  bool was = false;
  EXPECT_EQ(LinkAction::Drive, linkAction(telPoolLinkUp(true, true), was));
  was = true;
  EXPECT_EQ(LinkAction::PauseAll, linkAction(telPoolLinkUp(true, false), was));
  was = false;
  EXPECT_EQ(LinkAction::Hold, linkAction(telPoolLinkUp(true, false), was));
  EXPECT_EQ(LinkAction::Hold, linkAction(telPoolLinkUp(false, false), was));
}

TEST(PoolLinkGate, PoolCausedDisconnectIsNotAFailure) {
  EXPECT_FALSE(disconnectCountsAsFailure(true));
  EXPECT_TRUE(disconnectCountsAsFailure(false));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
