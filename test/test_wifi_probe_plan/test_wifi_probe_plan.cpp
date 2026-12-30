// #1918: the Wi-Fi memory probe's script. Every bring-up must have its
// teardown, and the probe must end with Wi-Fi off, or the measurement leaves
// the radio in a state nobody chose.

#include <gtest/gtest.h>

#include <vector>

#include "helpers/WifiProbePlan.h"

using offband::WifiProbeAt;
using offband::WifiProbeStep;
using offband::wifiProbeStepAt;

namespace {

std::vector<WifiProbeAt> script(uint16_t cycles) {
  std::vector<WifiProbeAt> out;
  for (uint32_t i = 0; i < 1000; i++) {
    out.push_back(wifiProbeStepAt(i, cycles));
    if (out.back().step == WifiProbeStep::Done) break;
  }
  return out;
}

}  // namespace

TEST(WifiProbePlan, StartsWithABaselineAndEndsDone) {
  const auto s = script(3);
  EXPECT_EQ(WifiProbeStep::Baseline, s.front().step);
  EXPECT_EQ(WifiProbeStep::Done, s.back().step);
  EXPECT_EQ(WifiProbeStep::Deinit, s[s.size() - 2].step);   // Wi-Fi off last
}

TEST(WifiProbePlan, LengthIsBothPhasesAndTheirEnds) {
  // baseline + 3n (A) + init + 3n (B) + deinit + done
  EXPECT_EQ(1u + 9u + 1u + 9u + 1u + 1u, script(3).size());
}

TEST(WifiProbePlan, PhaseATearsDownEveryCycle) {
  int up = 0, off = 0;
  for (const auto& a : script(5)) {
    if (a.phase != 'A') continue;
    if (a.step == WifiProbeStep::Up) up++;
    if (a.step == WifiProbeStep::Off) { off++; EXPECT_EQ(up, off) << "an off before its up"; }
  }
  EXPECT_EQ(5, up);
  EXPECT_EQ(5, off);
}

TEST(WifiProbePlan, PhaseBInitializesOnceAndStopsEveryStart) {
  int init = 0, start = 0, stop = 0, deinit = 0;
  for (const auto& a : script(4)) {
    if (a.step == WifiProbeStep::Init) init++;
    if (a.step == WifiProbeStep::Start) start++;
    if (a.step == WifiProbeStep::Stop) { stop++; EXPECT_EQ(start, stop); }
    if (a.step == WifiProbeStep::Deinit) deinit++;
  }
  EXPECT_EQ(1, init);
  EXPECT_EQ(4, start);
  EXPECT_EQ(4, stop);
  EXPECT_EQ(1, deinit);
}

TEST(WifiProbePlan, CyclesAreNumberedFromOne) {
  const auto s = script(2);
  EXPECT_EQ(1, s[1].cycle);   // first A step
  EXPECT_EQ(2, s[4].cycle);
  EXPECT_EQ(WifiProbeStep::Init, s[7].step);   // after baseline and 3 x 2 A steps
  EXPECT_EQ('B', s[7].phase);
  EXPECT_EQ(0, s[7].cycle);
  EXPECT_EQ(1, s[8].cycle);
}

// Negative: a scan only ever happens while Wi-Fi is up.
TEST(WifiProbePlan, NoScanWhileWifiIsDown) {
  bool up = false;
  for (const auto& a : script(6)) {
    switch (a.step) {
      case WifiProbeStep::Up: case WifiProbeStep::Start: up = true; break;
      case WifiProbeStep::Off: case WifiProbeStep::Stop: case WifiProbeStep::Init:
      case WifiProbeStep::Deinit: up = false; break;
      case WifiProbeStep::Scan: EXPECT_TRUE(up); break;
      default: break;
    }
  }
  EXPECT_FALSE(up);
}

TEST(WifiProbePlan, ZeroCyclesStillEndsWithWifiOff) {
  const auto s = script(0);
  ASSERT_EQ(4u, s.size());   // baseline, init, deinit, done
  EXPECT_EQ(WifiProbeStep::Init, s[1].step);
  EXPECT_EQ(WifiProbeStep::Deinit, s[2].step);
}

TEST(WifiProbePlan, EveryStepHasAName) {
  for (const auto& a : script(1)) EXPECT_STRNE("?", offband::wifiProbeStepName(a.step));
}

using offband::kWifiFloorAssociate;
using offband::kWifiFloorDone;
using offband::kWifiFloorLevelsKb;
using offband::wifiFloorNextStage;

TEST(WifiFloorLadder, StartsWithoutBallastThenStepsDown) {
  EXPECT_EQ(0, kWifiFloorLevelsKb[0]);
  for (uint8_t i = 2; i < kWifiFloorAssociate; i++) {
    EXPECT_LT(kWifiFloorLevelsKb[i], kWifiFloorLevelsKb[i - 1]);
  }
}

TEST(WifiFloorLadder, ASuccessMovesToTheNextLevelAndAllLevelsPassReachAssociate) {
  uint8_t stage = 0;
  int boots = 0;
  while (stage != kWifiFloorAssociate) {
    stage = wifiFloorNextStage(stage, true);
    ASSERT_LE(++boots, kWifiFloorAssociate);
  }
  EXPECT_EQ(kWifiFloorAssociate, boots);
}

// Negative: past a failure a lower level proves nothing, and each try costs a boot.
TEST(WifiFloorLadder, AFailureSkipsTheLowerLevels) {
  EXPECT_EQ(kWifiFloorAssociate, wifiFloorNextStage(1, false));
  EXPECT_EQ(kWifiFloorAssociate, wifiFloorNextStage(0, false));
}

// Negative: the board must stop rebooting however its last stage went.
TEST(WifiFloorLadder, TheEndIsTerminal) {
  EXPECT_EQ(kWifiFloorDone, wifiFloorNextStage(kWifiFloorAssociate, true));
  EXPECT_EQ(kWifiFloorDone, wifiFloorNextStage(kWifiFloorAssociate, false));
  EXPECT_EQ(kWifiFloorDone, wifiFloorNextStage(kWifiFloorDone, true));
}

using offband::kWifiSessionCount;
using offband::wifiSessionHasNext;
using offband::wifiSessionInternalMaxB;

TEST(WifiSessionPasses, StartWithTheFrameworksSettingAndAlternateWithALowerOne) {
  ASSERT_EQ(4u, kWifiSessionCount);
  EXPECT_EQ(4096u, wifiSessionInternalMaxB(0));
  EXPECT_LT(wifiSessionInternalMaxB(1), 1436u);   // below one TCP segment, or nothing would move
  EXPECT_EQ(wifiSessionInternalMaxB(0), wifiSessionInternalMaxB(2));
  EXPECT_EQ(wifiSessionInternalMaxB(1), wifiSessionInternalMaxB(3));
}

TEST(WifiSessionPasses, EveryPassRunsOnceThenTheBoardStopsRebooting) {
  uint32_t pass = 0;
  uint32_t boots = 1;
  while (wifiSessionHasNext(pass)) {
    pass++;
    ASSERT_LE(++boots, kWifiSessionCount);
  }
  EXPECT_EQ(kWifiSessionCount, boots);
}

// Negative: a pass number lost to a power cycle must not read past the table or keep rebooting.
TEST(WifiSessionPasses, AGarbagePassUsesTheFrameworksSettingAndEnds) {
  EXPECT_EQ(4096u, wifiSessionInternalMaxB(kWifiSessionCount));
  EXPECT_EQ(4096u, wifiSessionInternalMaxB(0xFFFFFFFFu));
  EXPECT_FALSE(wifiSessionHasNext(kWifiSessionCount));
  EXPECT_FALSE(wifiSessionHasNext(0xFFFFFFFFu));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
