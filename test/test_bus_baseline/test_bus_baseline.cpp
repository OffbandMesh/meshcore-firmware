// #2674 A1 (#2713): the T-Deck Pro's baseline arithmetic. The bench numbers
// are only as good as this: a refresh split that counts data as BUSY, or a
// counter wrap read as thousands of lost packets, would put a wrong "before"
// under every claim Epics B and D make.

#include <gtest/gtest.h>

#include "helpers/diagnostics/BusBaseline.h"

using namespace offband::busbase;

// --- RefreshSplit -------------------------------------------------------------

// One hook call: entered at `at`, returns `len` later.
static void call(RefreshSplit& s, uint32_t at, uint32_t len) {
  s.busyEnter(at);
  s.busyExit(at + len);
}

TEST(RefreshSplit, OneWaitCountsEveryCallAndTheTinyGapsAsBusy) {
  RefreshSplit s;
  s.start(1000);
  // 10 ms of data, then BUSY for 700 ms: calls of 1 ms (the delay), each
  // followed by a 5 us pin check before the next.
  uint32_t t = 11000;
  while (t + 1000 <= 711000) {
    call(s, t, 1000);
    t += 1005;
  }
  const uint32_t end_busy = t - 5;   // the last call's exit
  EXPECT_EQ(s.busyUs(), end_busy - 11000);
  EXPECT_EQ(s.waits(), 1u);
  EXPECT_EQ(s.dataUs(end_busy + 10000), 10000u + 10000u);
}

TEST(RefreshSplit, ALongTouchReadInsideAWaitIsStillBusy) {
  // The reviewer's case: a hook call that takes longer than any gap rule.
  RefreshSplit s;
  s.start(0);
  call(s, 100, 1000);
  call(s, 1105, 8000);   // an 8 ms I2C read with clock stretching
  call(s, 9110, 1000);
  EXPECT_EQ(s.waits(), 1u);
  EXPECT_EQ(s.busyUs(), 10110u - 100u);
  EXPECT_EQ(s.dataUs(10110), 100u);
}

TEST(RefreshSplit, AGapOverTheLimitIsDataAndStartsASecondWait) {
  RefreshSplit s;
  s.start(0);
  call(s, 1000, 1000);
  call(s, 2005, 1000);              // +5 us: same wait
  call(s, 3005 + 40000, 1000);      // +40 ms: data between two waits
  call(s, 44010, 1000);             // +5 us
  EXPECT_EQ(s.busyUs(), 2005u + 2005u);
  EXPECT_EQ(s.waits(), 2u);
  EXPECT_EQ(s.calls(), 4u);
  EXPECT_EQ(s.dataUs(50000), 50000u - 4010u);
}

TEST(RefreshSplit, AGapExactlyAtTheLimitIsBusyOneMoreIsData) {
  RefreshSplit s;
  s.start(0);
  call(s, 0, 10);
  call(s, 10 + kBusyGapUs, 10);
  EXPECT_EQ(s.waits(), 1u);
  EXPECT_EQ(s.busyUs(), 10u + kBusyGapUs + 10u);
  call(s, 20 + kBusyGapUs + kBusyGapUs + 1, 10);
  EXPECT_EQ(s.waits(), 2u);
  EXPECT_EQ(s.busyUs(), 10u + kBusyGapUs + 10u + 10u);
}

TEST(RefreshSplit, NoHookCallsIsAllData) {
  RefreshSplit s;
  s.start(500);
  EXPECT_EQ(s.busyUs(), 0u);
  EXPECT_EQ(s.waits(), 0u);
  EXPECT_EQ(s.dataUs(70500), 70000u);
}

TEST(RefreshSplit, StartClearsTheLastRefresh) {
  RefreshSplit s;
  s.start(0);
  call(s, 10, 5);
  call(s, 20, 5);
  s.start(1000000);
  EXPECT_EQ(s.busyUs(), 0u);
  EXPECT_EQ(s.calls(), 0u);
  call(s, 1000100, 5);   // first call of the new refresh: a new wait
  EXPECT_EQ(s.busyUs(), 5u);
  EXPECT_EQ(s.waits(), 1u);
}

TEST(RefreshSplit, MicrosWrapInsideARefreshStillAddsUp) {
  RefreshSplit s;
  const uint32_t t0 = 0xFFFFFFFFu - 1500;   // micros() wraps every 71.6 min
  s.start(t0);
  call(s, t0 + 1000, 1000);   // across the wrap
  call(s, t0 + 2010, 1000);
  EXPECT_EQ(s.busyUs(), 2010u);
  EXPECT_EQ(s.totalUs(t0 + 4000), 4000u);
  EXPECT_EQ(s.waits(), 1u);
}

// --- RxWaitStats ------------------------------------------------------------

TEST(RxWaitStats, CountsOnlyWaitsOverTheLimit) {
  RxWaitStats w;
  w.note(3, false);
  w.note(kRxWaitLogMs, true);       // at the limit: not over
  w.note(kRxWaitLogMs + 1, false);
  w.note(650, true);
  EXPECT_EQ(w.count(), 4u);
  EXPECT_EQ(w.over(), 2u);
  EXPECT_EQ(w.overInRefresh(), 1u);
  EXPECT_EQ(w.maxMs(), 650u);
}

TEST(RxWaitStats, ResetStartsAFreshWindow) {
  RxWaitStats w;
  w.note(900, true);
  w.reset();
  EXPECT_EQ(w.count(), 0u);
  EXPECT_EQ(w.over(), 0u);
  EXPECT_EQ(w.maxMs(), 0u);
}

TEST(WaitedThroughRefresh, RunningAtTheInterruptOrStartedSince) {
  EXPECT_TRUE(waitedThroughRefresh(true, 7, 7));
  EXPECT_TRUE(waitedThroughRefresh(false, 7, 8));
  EXPECT_FALSE(waitedThroughRefresh(false, 7, 7));
  EXPECT_TRUE(waitedThroughRefresh(false, 0xFFFFFFFFu, 0));   // the sequence wrapped
}

// --- RxWindow ---------------------------------------------------------------

static RxCounts counts(uint16_t rx, uint16_t crc, uint16_t hdr, uint32_t ok, uint32_t err) {
  RxCounts c;
  c.chip_rx = rx;
  c.chip_crc = crc;
  c.chip_hdr = hdr;
  c.fw_ok = ok;
  c.fw_err = err;
  return c;
}

TEST(RxWindow, EveryPacketReadIsNoneUnread) {
  RxWindow w = rxWindow(counts(10, 1, 0, 9, 1), counts(25, 2, 3, 23, 2));
  EXPECT_EQ(w.chip_rx, 15u);
  EXPECT_EQ(w.chip_crc, 1u);
  EXPECT_EQ(w.chip_hdr, 3u);
  EXPECT_EQ(w.fw_ok, 14u);
  EXPECT_EQ(w.fw_err, 1u);
  EXPECT_EQ(w.unread, 0);
  EXPECT_FALSE(w.chip_reset);
}

TEST(RxWindow, PacketsTheFirmwareNeverReadArePositive) {
  RxWindow w = rxWindow(counts(100, 0, 0, 100, 0), counts(112, 0, 0, 109, 0));
  EXPECT_EQ(w.unread, 3);
}

TEST(RxWindow, MoreReadsThanTheChipCountedIsNegativeNotHidden) {
  // Would mean the chip's count excludes something the firmware reads: logged
  // as it is, so the bench sees it rather than a clamp to zero.
  RxWindow w = rxWindow(counts(5, 0, 0, 5, 0), counts(5, 0, 0, 7, 0));
  EXPECT_EQ(w.unread, -2);
}

TEST(RxWindow, AChipCounterThatWentBackwardsWasReset) {
  // 9000 -> 4 would be 56,540 packets across the wrap in one window: a reset.
  RxWindow w = rxWindow(counts(9000, 40, 5, 1000, 3), counts(4, 0, 0, 1004, 3));
  EXPECT_TRUE(w.chip_reset);
  EXPECT_EQ(w.chip_rx, 4u);
  EXPECT_EQ(w.chip_crc, 0u);
  EXPECT_EQ(w.unread, 0);
}

TEST(RxWindow, AChipCounterThatWrappedIsGrowthNotAReset) {
  // The reviewer's case: 65530 -> 14 is 20 packets across the 16-bit wrap.
  RxWindow w = rxWindow(counts(65530, 0, 0, 500, 0), counts(14, 0, 0, 520, 0));
  EXPECT_FALSE(w.chip_reset);
  EXPECT_EQ(w.chip_rx, 20u);
  EXPECT_EQ(w.unread, 0);
}

TEST(RxWindow, GrowthAtTheLimitIsGrowthOneMoreIsAReset) {
  RxWindow at = rxWindow(counts(100, 0, 0, 0, 0), counts(uint16_t(100 + kMaxChipGrowth), 0, 0, kMaxChipGrowth, 0));
  EXPECT_FALSE(at.chip_reset);
  EXPECT_EQ(at.chip_rx, kMaxChipGrowth);
  RxWindow over = rxWindow(counts(100, 0, 0, 0, 0), counts(uint16_t(100 + kMaxChipGrowth + 1), 0, 0, 0, 0));
  EXPECT_TRUE(over.chip_reset);
}

TEST(RxWindow, OnlyTheCrcCounterReset) {
  RxWindow w = rxWindow(counts(10, 9000, 0, 10, 0), counts(12, 1, 0, 12, 0));
  EXPECT_TRUE(w.chip_reset);
  EXPECT_EQ(w.chip_rx, 2u);
  EXPECT_EQ(w.chip_crc, 1u);
}

TEST(RxWindow, FirmwareCountersWrapAt32Bits) {
  RxWindow w = rxWindow(counts(0, 0, 0, 0xFFFFFFFEu, 0), counts(3, 0, 0, 1, 0));
  EXPECT_EQ(w.fw_ok, 3u);
  EXPECT_EQ(w.unread, 0);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
