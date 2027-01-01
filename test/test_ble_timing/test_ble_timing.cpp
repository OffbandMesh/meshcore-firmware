// #3010: millis() goes back to 0 after 49.7 days. Bluetooth has to keep sending, and keep
// restarting its advertising, when it does.

#include <gtest/gtest.h>

#include "helpers/BleTiming.h"

using namespace offband;

namespace {

constexpr uint32_t kDayMs = 24u * 60u * 60u * 1000u;
constexpr uint32_t kLastMs = 0xFFFFFFFFu;   // the counter's last value before it goes back to 0

// How long after `now` a waiting frame goes out, or -1 if it hasn't within `limit_ms`.
int32_t sendsAfter(uint32_t now, uint32_t last_write, uint32_t limit_ms) {
  for (uint32_t i = 0; i <= limit_ms; i++) {
    if (!bleWriteTooSoon(now + i, last_write)) return int32_t(i);
  }
  return -1;
}

// The same for the advertising restart after a disconnect at `now`.
int32_t restartsAfter(uint32_t now, uint32_t limit_ms) {
  const uint32_t at = bleAdvRestartAt(now);
  for (uint32_t i = 0; i <= limit_ms; i++) {
    if (bleAdvRestartDue(now + i, at)) return int32_t(i);
  }
  return -1;
}

}  // namespace

// ------------------------------------------------------------------- sending

TEST(BleTiming, SendsAreSpacedApart) {
  EXPECT_TRUE(bleWriteTooSoon(5000, 5000));
  EXPECT_TRUE(bleWriteTooSoon(5000 + kBleWriteMinIntervalMs - 1, 5000));
  EXPECT_FALSE(bleWriteTooSoon(5000 + kBleWriteMinIntervalMs, 5000));
}

// The bug: the last send was before the rollover, and the next frame waited for the counter
// to climb all the way back to it.
TEST(BleTiming, AFrameAfterTheRolloverGoesOutAtOnce) {
  EXPECT_EQ(0, sendsAfter(0, kLastMs - 1000, 1000));
  EXPECT_EQ(0, sendsAfter(5000, kLastMs - 1000, 1000));
  EXPECT_EQ(0, sendsAfter(5000, 49 * kDayMs, 1000));
  EXPECT_EQ(0, sendsAfter(5000, 10 * kDayMs, 1000));
  EXPECT_EQ(0, sendsAfter(kDayMs, 30 * kDayMs, 1000));
}

// Sends just before the rollover are still spaced apart from the ones after it.
TEST(BleTiming, SendsStaySpacedAcrossTheRollover) {
  for (uint32_t before = 0; before < 2 * kBleWriteMinIntervalMs; before++) {
    const uint32_t last = kLastMs - before;
    EXPECT_EQ(int32_t(kBleWriteMinIntervalMs), sendsAfter(last, last, 1000)) << before << " ms before";
  }
}

// A stream that runs through the rollover neither stops nor speeds up.
TEST(BleTiming, AStreamRunsThroughTheRollover) {
  const uint32_t start = kLastMs - 3010;   // so that no send falls on the rollover itself
  uint32_t last = start, sent = 0;
  for (uint32_t i = 1; i <= 6000; i++) {
    const uint32_t now = start + i;
    if (bleWriteTooSoon(now, last)) continue;
    last = now;
    sent++;
  }
  EXPECT_EQ(6000 / kBleWriteMinIntervalMs, sent);
}

// ------------------------------------------------------------ advertising restart

TEST(BleTiming, AdvertisingRestartsAfterTheDelay) {
  EXPECT_EQ(int32_t(kBleAdvRestartDelayMs), restartsAfter(5000, 5000));
}

TEST(BleTiming, NoRestartIsDueWhenNoneIsWaiting) {
  EXPECT_FALSE(bleAdvRestartDue(0, 0));
  EXPECT_FALSE(bleAdvRestartDue(5000, 0));
  EXPECT_FALSE(bleAdvRestartDue(kLastMs, 0));
}

// Neither early nor lost, wherever the rollover falls in the delay.
TEST(BleTiming, AdvertisingRestartsOnTimeAcrossTheRollover) {
  for (uint32_t before = 0; before <= 2 * kBleAdvRestartDelayMs; before++) {
    const int32_t waited = restartsAfter(kLastMs - before, 5000);
    EXPECT_GE(waited, int32_t(kBleAdvRestartDelayMs)) << before << " ms before";
    EXPECT_LE(waited, int32_t(kBleAdvRestartDelayMs) + 1) << before << " ms before";
  }
}

// The one disconnect time whose restart works out to 0, which means "none waiting".
TEST(BleTiming, ARestartTimeOfZeroStillRestarts) {
  const uint32_t now = 0u - kBleAdvRestartDelayMs;
  EXPECT_NE(0u, bleAdvRestartAt(now));
  EXPECT_GT(restartsAfter(now, 5000), 0);
}

// The loop can be held up past the rollover. The restart is late then, not lost.
TEST(BleTiming, ARestartMissedJustBeforeTheRolloverStillHappens) {
  const uint32_t at = bleAdvRestartAt(kLastMs - 1500);   // due 500 ms before the rollover
  EXPECT_TRUE(bleAdvRestartDue(0, at));
  EXPECT_TRUE(bleAdvRestartDue(3000, at));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
