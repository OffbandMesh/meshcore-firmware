// Native tests for the broker pool's link gate (#2232,
// src/helpers/wifi_observer/PoolLinkGate.h). Pure logic, no Arduino.

#include <gtest/gtest.h>
#include "helpers/wifi_observer/PoolLinkGate.h"
#include "helpers/wifi_telemetry/TelCoalesce.h"  // #2352: telPoolLinkUp
// #2377: the transport's link state machine in the SAME translation unit. Its
// offband::LinkAction and the pool's gate used to share that name; this include
// is the build-time check that they no longer collide.
#include "helpers/wifi_telemetry/LinkStateMachine.h"

#include <type_traits>

using namespace offband;

TEST(PoolLinkGate, PoolGateAndTransportStateMachineAreDistinctTypes) {
  static_assert(!std::is_same<PoolLinkAction, LinkAction>::value,
                "the pool's gate and the transport's state machine must not share a type");
  // Both are usable side by side: the transport's actions still exist...
  EXPECT_NE(static_cast<int>(LinkAction::StartWifi), static_cast<int>(LinkAction::Teardown));
  // ...and so do the pool's.
  EXPECT_EQ(PoolLinkAction::Drive, poolLinkAction(true, true));
}

TEST(PoolLinkGate, LinkUpDrives) {
  EXPECT_EQ(PoolLinkAction::Drive, poolLinkAction(true, false));  // rising edge
  EXPECT_EQ(PoolLinkAction::Drive, poolLinkAction(true, true));
}

TEST(PoolLinkGate, NoLinkStartsNothing) {
  // The boot case behind the crash loop: the pool starts before WiFi, so the
  // first passes see a link that has never been up.
  EXPECT_EQ(PoolLinkAction::Hold, poolLinkAction(false, false));
}

TEST(PoolLinkGate, LosingTheLinkPausesEveryClientOnce) {
  EXPECT_EQ(PoolLinkAction::PauseAll, poolLinkAction(false, true));
  // The next pass, still down, only holds; the pause is not repeated.
  EXPECT_EQ(PoolLinkAction::Hold, poolLinkAction(false, false));
}

TEST(PoolLinkGate, BurstCycleSequence) {
  // A repeater's WiFi burst: down at boot, up, down, up again.
  const bool link[] = {false, false, true, true, false, false, true};
  const PoolLinkAction want[] = {PoolLinkAction::Hold, PoolLinkAction::Hold, PoolLinkAction::Drive,
                             PoolLinkAction::Drive, PoolLinkAction::PauseAll, PoolLinkAction::Hold,
                             PoolLinkAction::Drive};
  bool was = false;
  for (size_t i = 0; i < sizeof(link) / sizeof(link[0]); i++) {
    EXPECT_EQ(want[i], poolLinkAction(link[i], was)) << "pass " << i;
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
      EXPECT_NE(PoolLinkAction::Drive, poolLinkAction(up, was)) << "cycle " << cycle;
      EXPECT_NE(PoolLinkAction::PauseAll, poolLinkAction(up, was)) << "cycle " << cycle;
      was = up;
    }
  }
}

TEST(PoolLinkGate, PersistentGrantExpiringPausesOnce) {
  // Persistent on: Drive. The grant expires while Wi-Fi is still up: one
  // PauseAll, then Hold through the following bursts.
  bool was = false;
  EXPECT_EQ(PoolLinkAction::Drive, poolLinkAction(telPoolLinkUp(true, true), was));
  was = true;
  EXPECT_EQ(PoolLinkAction::PauseAll, poolLinkAction(telPoolLinkUp(true, false), was));
  was = false;
  EXPECT_EQ(PoolLinkAction::Hold, poolLinkAction(telPoolLinkUp(true, false), was));
  EXPECT_EQ(PoolLinkAction::Hold, poolLinkAction(telPoolLinkUp(false, false), was));
}

TEST(PoolLinkGate, PoolCausedDisconnectIsNotAFailure) {
  EXPECT_FALSE(disconnectCountsAsFailure(true));
  EXPECT_TRUE(disconnectCountsAsFailure(false));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
