// Host tests for the ESP32 task-watchdog idle-core mask (#2480).
//
// The defect: on IDF 5 the mask was "every core", so a dual-core board watched core 1's
// idle task, which the Arduino loop starves, and reset every 30 to 90 s. The framework
// settings used below are read from pioarduino 55.03.311's sdkconfig.h: esp32 and
// esp32s3 set CHECK_IDLE_TASK_CPU0 only, esp32c6 sets neither.

#include <gtest/gtest.h>
#include <helpers/esp32/WdtIdleMask.h>

using offband::esp32::wdtIdleCoreMask;

// --- positive: the framework's own choices come through ---

TEST(WdtIdleMask, S3AndClassicEsp32WatchCoreZeroOnly) {
  // Loop task on core 1, as Arduino pins it.
  EXPECT_EQ(0b01u, wdtIdleCoreMask(true, false, 2, 1));
}

TEST(WdtIdleMask, C6WatchesNoIdleTaskBecauseTheFrameworkWatchesNone) {
  EXPECT_EQ(0u, wdtIdleCoreMask(false, false, 1, 0));
}

TEST(WdtIdleMask, SingleCoreKeepsItsOnlyIdleTaskWhenTheFrameworkAsks) {
  // Single core: the loop must yield for anything to run, so idle 0 is a fair watch.
  EXPECT_EQ(0b01u, wdtIdleCoreMask(true, false, 1, 0));
}

TEST(WdtIdleMask, OtherCoresIdleTaskIsKeptWhenTheLoopRunsOnCoreZero) {
  EXPECT_EQ(0b10u, wdtIdleCoreMask(true, true, 2, 0));
}

// --- negative: the loop's own core is never watched on a multi-core chip ---

TEST(WdtIdleMask, RegressionTwoFourEightZero_LoopCoreIdleIsNeverWatched) {
  // A config that asks for both idle tasks, which is what the old "every core" mask
  // amounted to. Core 1 runs the loop, so its idle task must drop out.
  EXPECT_EQ(0b01u, wdtIdleCoreMask(true, true, 2, 1));
  EXPECT_EQ(0u, wdtIdleCoreMask(true, true, 2, 1) & 0b10u);
}

TEST(WdtIdleMask, CpuOneSettingIsIgnoredOnASingleCoreChip) {
  EXPECT_EQ(0u, wdtIdleCoreMask(false, true, 1, 0));
}

TEST(WdtIdleMask, AnOutOfRangeLoopCoreRemovesNothing) {
  EXPECT_EQ(0b11u, wdtIdleCoreMask(true, true, 2, 5));
  EXPECT_EQ(0b11u, wdtIdleCoreMask(true, true, 2, -1));
}

TEST(WdtIdleMask, IsAConstantExpression) {
  static_assert(wdtIdleCoreMask(true, false, 2, 1) == 0b01u, "S3 mask");
  SUCCEED();
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
