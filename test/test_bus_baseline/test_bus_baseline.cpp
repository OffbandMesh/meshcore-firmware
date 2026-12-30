// #2674 A1 (#2713): the T-Deck Pro's baseline arithmetic. The bench numbers
// are only as good as this: a refresh split that counts data as BUSY, or a
// counter wrap read as thousands of lost packets, would put a wrong "before"
// under every claim Epics B and D make.

#include <gtest/gtest.h>

#include "helpers/diagnostics/BusBaseline.h"

using namespace offband::busbase;

// --- RefreshMeter -------------------------------------------------------------

TEST(RefreshMeter, TimeInTheDriverIsDataAndTheRestIsThePanels) {
  RefreshMeter m;
  m.start(1000);
  m.pass(1000, 13000);     // 12 ms sending the image
  m.pass(14000, 14010);    // a BUSY check
  m.pass(700000, 706000);  // 6 ms writing it back afterwards
  EXPECT_EQ(m.dataUs(), 18010u);
  EXPECT_EQ(m.totalUs(706000), 705000u);
  EXPECT_EQ(m.busyUs(706000), 705000u - 18010u);
  EXPECT_EQ(m.passes(), 3u);
}

TEST(RefreshMeter, TheLongestGapIsTheLongestTheCallerWasAway) {
  RefreshMeter m;
  m.start(0);
  m.pass(0, 100);
  m.pass(1100, 1110);
  m.pass(41110, 41120);   // a 40 ms loop pass
  m.pass(42120, 42130);
  EXPECT_EQ(m.longestGapUs(), 40000u);
}

TEST(RefreshMeter, OnePassIsAllData) {
  RefreshMeter m;
  m.start(500);
  m.pass(500, 70500);
  EXPECT_EQ(m.dataUs(), 70000u);
  EXPECT_EQ(m.busyUs(70500), 0u);
  EXPECT_EQ(m.longestGapUs(), 0u);
}

TEST(RefreshMeter, StartClearsTheLastRefresh) {
  RefreshMeter m;
  m.start(0);
  m.pass(0, 5000);
  m.pass(90000, 91000);
  m.start(1000000);
  EXPECT_EQ(m.dataUs(), 0u);
  EXPECT_EQ(m.passes(), 0u);
  EXPECT_EQ(m.longestGapUs(), 0u);
  m.pass(1000000, 1000005);
  EXPECT_EQ(m.dataUs(), 5u);
}

TEST(RefreshMeter, MicrosWrapInsideARefreshStillAddsUp) {
  RefreshMeter m;
  const uint32_t t0 = 0xFFFFFFFFu - 1500;   // micros() wraps every 71.6 min
  m.start(t0);
  m.pass(t0, t0 + 1000);
  m.pass(t0 + 2000, t0 + 2500);   // past the wrap
  EXPECT_EQ(m.dataUs(), 1500u);
  EXPECT_EQ(m.longestGapUs(), 1000u);
  EXPECT_EQ(m.totalUs(t0 + 4000), 4000u);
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
