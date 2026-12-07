// Host tests for the ESP32 task-watchdog idle-core mask (#2480).
//
// The defect: on IDF 5 the mask was "every core", so a dual-core board watched core 1's
// idle task, which the Arduino loop starves, and reset every 30 to 90 s.

#include <gtest/gtest.h>
#include <helpers/esp32/WdtIdleMask.h>

using offband::esp32::wdtIdleCoreMask;

// --- positive ---

TEST(WdtIdleMask, S3AndClassicEsp32WatchCoreZeroOnly) {
  // Loop task pinned to core 1, as Arduino pins it. Matches the framework's own choice.
  EXPECT_EQ(0b01u, wdtIdleCoreMask(2, 1));
}

TEST(WdtIdleMask, SingleCoreC6StillWatchesItsOnlyIdleTask) {
  // Unchanged from before the fix: the loop must yield for anything to run.
  EXPECT_EQ(0b01u, wdtIdleCoreMask(1, 0));
}

TEST(WdtIdleMask, OtherCoreIsKeptWhenTheLoopIsPinnedToCoreZero) {
  EXPECT_EQ(0b10u, wdtIdleCoreMask(2, 0));
}

TEST(WdtIdleMask, MaskStaysInsideTheRangeEspIdfAccepts) {
  // esp_task_wdt_init/reconfigure reject idle_core_mask >= (1 << cores) with
  // ESP_ERR_INVALID_ARG and leave the watchdog unarmed (task_wdt.c).
  for (int cores = 1; cores <= 2; cores++) {
    for (int loop = -1; loop <= 2; loop++) {
      EXPECT_LT(wdtIdleCoreMask(cores, loop), 1u << cores) << "cores=" << cores << " loop=" << loop;
    }
  }
}

// --- negative ---

TEST(WdtIdleMask, RegressionTwoFourEightZero_LoopCoreIdleIsNeverWatched) {
  // The old mask was (1 << cores) - 1 = 0b11. Core 1 runs the loop: it must drop out.
  EXPECT_NE(0b11u, wdtIdleCoreMask(2, 1));
  EXPECT_EQ(0u, wdtIdleCoreMask(2, 1) & 0b10u);
  EXPECT_EQ(0u, wdtIdleCoreMask(2, 0) & 0b01u);
}

TEST(WdtIdleMask, UnpinnedLoopOnMultiCoreWatchesNoIdleTask) {
  // tskNO_AFFINITY arrives as -1: the loop may run on either core, so neither idle
  // task can be watched without false trips.
  EXPECT_EQ(0u, wdtIdleCoreMask(2, -1));
  EXPECT_EQ(0u, wdtIdleCoreMask(2, 2));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
