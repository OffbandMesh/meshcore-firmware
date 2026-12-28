// Native tests for the LR2021 receive-state timeout (#2776).
//
// The mesh asks "is the channel busy" before it transmits. A packet in flight must stop
// counting as busy once it has had all the time it could need, or the node never transmits.

#include <gtest/gtest.h>

#include "helpers/radiolib/RxActivityTimeout.h"

namespace {
constexpr uint32_t kPre = 66;
constexpr uint32_t kPay = 3934;

offband::RxVerdict step(offband::RxActivity& s, bool pre, bool hdr, bool err, uint32_t now) {
  return offband::rxActivityStep(s, pre, hdr, err, now, kPre, kPay);
}
}  // namespace

TEST(Lr2021Rx, QuietIsNotReceiving) {
  offband::RxActivity s;
  auto v = step(s, false, false, false, 1000);
  EXPECT_FALSE(v.receiving);
  EXPECT_EQ(offband::RxClear::None, v.clear);
}

TEST(Lr2021Rx, APacketInFlightIsReceivingUntilItCompletes) {
  offband::RxActivity s;
  EXPECT_TRUE(step(s, true, false, false, 1000).receiving);         // preamble
  EXPECT_TRUE(step(s, true, false, false, 1000 + kPre).receiving);  // still within its window
  EXPECT_TRUE(step(s, true, true, false, 1050).receiving);          // header
  EXPECT_TRUE(step(s, true, true, false, 1050 + kPay).receiving);   // exactly at the deadline
  auto done = step(s, false, false, false, 2000);                   // receive-done cleared them
  EXPECT_FALSE(done.receiving);
  EXPECT_EQ(offband::RxClear::None, done.clear);
}

TEST(Lr2021Rx, AStuckPreambleStopsCountingAsBusy) {
  // The negative: before #2776 a preamble flag left set read "busy" forever.
  offband::RxActivity s;
  EXPECT_TRUE(step(s, true, false, false, 1000).receiving);
  auto v = step(s, true, false, false, 1000 + kPre + 1);
  EXPECT_FALSE(v.receiving);
  EXPECT_EQ(offband::RxClear::Preamble, v.clear);
}

TEST(Lr2021Rx, AStuckHeaderStopsCountingAsBusy) {
  offband::RxActivity s;
  step(s, true, false, false, 1000);
  EXPECT_TRUE(step(s, true, true, false, 1010).receiving);
  auto v = step(s, true, true, false, 1010 + kPay + 1);
  EXPECT_FALSE(v.receiving);
  EXPECT_EQ(offband::RxClear::All, v.clear);
}

TEST(Lr2021Rx, TheHeaderGetsItsOwnWindowNotThePreamblesRemainder) {
  // A header arriving late in the preamble window still gets the full payload window.
  offband::RxActivity s;
  step(s, true, false, false, 1000);
  step(s, true, true, false, 1000 + kPre);
  EXPECT_TRUE(step(s, true, true, false, 1000 + kPre + kPay).receiving);
}

TEST(Lr2021Rx, AHeaderCrcErrorEndsItAtOnce) {
  offband::RxActivity s;
  step(s, true, true, false, 1000);
  auto v = step(s, true, true, true, 1001);
  EXPECT_FALSE(v.receiving);
  EXPECT_EQ(offband::RxClear::All, v.clear);
  EXPECT_FALSE(s.header_seen);
}

TEST(Lr2021Rx, APreambleAtMillisZeroIsNotForgotten) {
  // The SX1262 copy uses since == 0 as "nothing seen" and so restarts the clock forever for
  // a preamble landing at millis() == 0. This one keeps a flag.
  offband::RxActivity s;
  EXPECT_TRUE(step(s, true, false, false, 0).receiving);
  EXPECT_FALSE(step(s, true, false, false, kPre + 1).receiving);
}

TEST(Lr2021Rx, TheDeadlineSurvivesAMillisRollover) {
  offband::RxActivity s;
  const uint32_t t0 = 0xFFFFFFF0u;
  EXPECT_TRUE(step(s, true, false, false, t0).receiving);
  EXPECT_TRUE(step(s, true, false, false, t0 + 20).receiving);   // wrapped, 20 ms in
  EXPECT_FALSE(step(s, true, false, false, t0 + kPre + 1).receiving);
}

TEST(Lr2021Rx, AClearedHeaderEndsThePacket) {
  offband::RxActivity s;
  step(s, true, true, false, 1000);
  auto v = step(s, true, false, false, 1100);   // header flag gone, preamble still up
  EXPECT_FALSE(v.receiving);
  EXPECT_EQ(offband::RxClear::None, v.clear);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
