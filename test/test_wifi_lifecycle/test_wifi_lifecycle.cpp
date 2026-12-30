// #1942: Wi-Fi on and off on a running GUI board. The tests drive the machine the way
// the driver does, with a clock that only moves forward and a phase timer reset only
// when the machine says so, so a timeout has to come from a real transition.

#include <gtest/gtest.h>

#include "helpers/WifiLifecycle.h"

using namespace offband;

namespace {

constexpr uint32_t kPlenty = 146976;          // a normal boot, from #1924
constexpr uint32_t kPlentyLargest = 131060;

struct Sim {
  WifiLife life;
  uint32_t now = 1000;
  uint32_t phase_start = 1000;
  WifiInputs in;
  WifiAction last = WifiAction::None;
  int starts = 0;
  int shutdowns = 0;

  Sim() {
    in.has_credentials = true;
    in.internal_free = kPlenty;
    in.internal_largest = kPlentyLargest;
  }

  WifiAction tick() {
    in.phase_elapsed_ms = now - phase_start;
    const WifiStep s = wifiLifecycleTick(life, in);
    life = s.next;
    if (s.phase_changed) phase_start = now;
    if (s.action == WifiAction::Start) starts++;
    if (s.action == WifiAction::Shutdown) shutdowns++;
    last = s.action;
    return s.action;
  }

  void advance(uint32_t ms) {
    // Ticks every 10 ms, as the main loop would, so nothing is skipped over.
    for (uint32_t t = 0; t < ms; t += 10) {
      now += 10;
      tick();
    }
  }

  void bringUp() {
    in.wanted = true;
    ASSERT_EQ(tick(), WifiAction::Start);
    in.associated = true;
    ASSERT_EQ(tick(), WifiAction::Listen);
    ASSERT_EQ(life.state, WifiState::Up);
  }
};

TEST(WifiLifecycle, StaysOffWhenNotWanted) {
  Sim s;
  s.advance(60000);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.starts, 0);
}

TEST(WifiLifecycle, StartsThenListensOnceAssociated) {
  Sim s;
  s.bringUp();
  EXPECT_EQ(s.life.reason, WifiOffReason::None);
}

TEST(WifiLifecycle, OffPausesBeforeTheShutdown) {
  Sim s;
  s.bringUp();
  s.in.wanted = false;
  EXPECT_EQ(s.tick(), WifiAction::BeginDrain);
  s.advance(kWifiShutdownPauseMs - 20);
  EXPECT_EQ(s.life.state, WifiState::Draining);
  EXPECT_EQ(s.shutdowns, 0);
  s.advance(30);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.shutdowns, 1);
  EXPECT_EQ(s.life.reason, WifiOffReason::None);
}

TEST(WifiLifecycle, RefusesWithoutTheMemoryAndNeverStarts) {
  Sim s;
  s.in.internal_free = kWifiFirstStartMinFreeB - 1;
  s.in.wanted = true;
  EXPECT_EQ(s.tick(), WifiAction::Refuse);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.life.reason, WifiOffReason::NoMemory);
  s.advance(5 * kWifiRetryMs);
  EXPECT_EQ(s.starts, 0);
}

TEST(WifiLifecycle, ALaterStartIsAllowedOnMemoryThatRefusesTheFirst) {
  Sim s;
  s.in.internal_free = kWifiLaterStartMinFreeB;
  s.in.internal_largest = kWifiLaterStartMinLargestB;
  s.in.wanted = true;
  EXPECT_EQ(s.tick(), WifiAction::Refuse);
  s.in.started_before = true;
  s.advance(kWifiRetryMs + 10);
  EXPECT_EQ(s.starts, 1);
}

TEST(WifiLifecycle, ALaterStartIsStillRefusedBelowItsOwnLimit) {
  Sim s;
  s.in.started_before = true;
  s.in.internal_free = kWifiLaterStartMinFreeB - 1;
  s.in.wanted = true;
  EXPECT_EQ(s.tick(), WifiAction::Refuse);
  EXPECT_EQ(s.life.reason, WifiOffReason::NoMemory);
  EXPECT_EQ(s.starts, 0);
}

TEST(WifiLifecycle, RefusalRetriesOnlyAfterTheWait) {
  Sim s;
  s.in.internal_largest = kWifiFirstStartMinLargestB - 1;
  s.in.wanted = true;
  s.tick();
  s.in.internal_largest = kPlentyLargest;
  s.advance(kWifiRetryMs - 20);
  EXPECT_EQ(s.starts, 0);
  s.advance(30);
  EXPECT_EQ(s.starts, 1);
  EXPECT_EQ(s.life.state, WifiState::Associating);
}

TEST(WifiLifecycle, RefusalReportsOncePerWaitNotEveryTick) {
  Sim s;
  s.in.internal_free = 0;
  s.in.wanted = true;
  int refusals = 0;
  for (int i = 0; i < 1000; i++) {
    s.now += 10;
    if (s.tick() == WifiAction::Refuse) refusals++;
  }
  EXPECT_EQ(refusals, 1);
}

TEST(WifiLifecycle, FailedStartShutsDownAndDoesNotRetry) {
  Sim s;
  s.in.wanted = true;
  s.tick();
  s.in.start_failed = true;
  EXPECT_EQ(s.tick(), WifiAction::Shutdown);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.life.reason, WifiOffReason::StartFailed);
  s.in.start_failed = false;
  s.advance(10 * kWifiRetryMs);
  EXPECT_EQ(s.starts, 1);
}

TEST(WifiLifecycle, FailedStartIsReArmedByTurningWifiOffAndOn) {
  Sim s;
  s.in.wanted = true;
  s.tick();
  s.in.start_failed = true;
  s.tick();
  s.in.start_failed = false;
  s.in.wanted = false;
  s.tick();
  EXPECT_EQ(s.life.reason, WifiOffReason::None);
  s.in.wanted = true;
  EXPECT_EQ(s.tick(), WifiAction::Start);
}

TEST(WifiLifecycle, AssociateTimeoutTearsDownThenRetries) {
  Sim s;
  s.in.wanted = true;
  s.tick();
  s.advance(kWifiAssociateTimeoutMs - 20);
  EXPECT_EQ(s.life.state, WifiState::Associating);
  s.advance(30);
  EXPECT_EQ(s.life.state, WifiState::Draining);
  EXPECT_EQ(s.life.reason, WifiOffReason::AssociateTimeout);
  s.advance(kWifiShutdownPauseMs + 10);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.starts, 1);
  s.advance(kWifiRetryMs + 10);
  EXPECT_EQ(s.starts, 2);
}

TEST(WifiLifecycle, DropIsAFullTeardown) {
  Sim s;
  s.bringUp();
  s.in.associated = false;
  EXPECT_EQ(s.tick(), WifiAction::BeginDrain);
  EXPECT_EQ(s.life.reason, WifiOffReason::Dropped);
  s.advance(kWifiShutdownPauseMs + 10);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.shutdowns, 1);
}

TEST(WifiLifecycle, NoCredentialsRefusesQuietlyAndStartsWhenTheyArrive) {
  Sim s;
  s.in.has_credentials = false;
  s.in.wanted = true;
  EXPECT_EQ(s.tick(), WifiAction::Refuse);
  EXPECT_EQ(s.life.reason, WifiOffReason::NoCredentials);
  s.advance(1000);
  EXPECT_EQ(s.last, WifiAction::None);
  s.in.has_credentials = true;
  EXPECT_EQ(s.tick(), WifiAction::Start);
}

TEST(WifiLifecycle, TurnedOffWhileAssociatingStillPauses) {
  Sim s;
  s.in.wanted = true;
  s.tick();
  s.in.wanted = false;
  EXPECT_EQ(s.tick(), WifiAction::BeginDrain);
  EXPECT_EQ(s.life.reason, WifiOffReason::None);
}

TEST(WifiLifecycle, TurnedBackOnWhileDrainingFinishesTheShutdownFirst) {
  Sim s;
  s.bringUp();
  s.in.wanted = false;
  s.tick();
  s.in.wanted = true;
  s.in.associated = false;
  s.advance(kWifiShutdownPauseMs + 20);
  EXPECT_EQ(s.shutdowns, 1);
  EXPECT_EQ(s.starts, 2);   // off, then a clean start
}

TEST(WifiLifecycle, AHundredCyclesEachEndOffWithOneShutdownPerStart) {
  Sim s;
  for (int i = 0; i < 100; i++) {
    s.bringUp();
    s.in.wanted = false;
    s.in.associated = false;
    s.advance(kWifiShutdownPauseMs + 10);
    ASSERT_EQ(s.life.state, WifiState::Off);
  }
  EXPECT_EQ(s.starts, 100);
  EXPECT_EQ(s.shutdowns, 100);
}

TEST(WifiLifecycle, WantedFollowsTheMode) {
  EXPECT_FALSE(wifiWanted(WifiMode::Off, 3));
  EXPECT_TRUE(wifiWanted(WifiMode::AlwaysOn, 0));
  EXPECT_FALSE(wifiWanted(WifiMode::OnDemand, 0));
  EXPECT_TRUE(wifiWanted(WifiMode::OnDemand, 1));
}

TEST(WifiLifecycle, HeapIsReadOnlyWhenAStartIsBeingConsidered) {
  WifiInputs in;
  in.wanted = true;
  in.has_credentials = true;
  EXPECT_TRUE(wifiNeedsMemoryReading({WifiState::Off, WifiOffReason::None}, in));
  EXPECT_FALSE(wifiNeedsMemoryReading({WifiState::Up, WifiOffReason::None}, in));
  EXPECT_FALSE(wifiNeedsMemoryReading({WifiState::Off, WifiOffReason::StartFailed}, in));
  in.phase_elapsed_ms = kWifiRetryMs - 1;
  EXPECT_FALSE(wifiNeedsMemoryReading({WifiState::Off, WifiOffReason::NoMemory}, in));
  in.phase_elapsed_ms = kWifiRetryMs;
  EXPECT_TRUE(wifiNeedsMemoryReading({WifiState::Off, WifiOffReason::NoMemory}, in));
  in.wanted = false;
  EXPECT_FALSE(wifiNeedsMemoryReading({WifiState::Off, WifiOffReason::None}, in));
  in.wanted = true;
  in.has_credentials = false;
  EXPECT_FALSE(wifiNeedsMemoryReading({WifiState::Off, WifiOffReason::None}, in));
}

// The driver reads the heap only when wifiNeedsMemoryReading() says so and passes
// zeros otherwise. Zeros must never be what a start is decided on.
TEST(WifiLifecycle, ADecisionNeverRunsOnAHeapThatWasNotRead) {
  Sim s;
  s.in.wanted = true;
  s.in.internal_free = 0;
  s.in.internal_largest = 0;
  for (int i = 0; i < 20000; i++) {
    s.now += 10;
    const bool read = wifiNeedsMemoryReading(s.life, WifiInputs{true, true, 0, 0, false, false, s.now - s.phase_start});
    s.in.internal_free = read ? kPlenty : 0;
    s.in.internal_largest = read ? kPlentyLargest : 0;
    s.tick();
    ASSERT_NE(s.life.reason, WifiOffReason::NoMemory) << "decided on an unread heap at tick " << i;
    if (s.life.state == WifiState::Associating) s.in.associated = true;
    if (i % 5000 == 4999) s.in.associated = false;   // a drop, so the next start is decided again
  }
  EXPECT_GE(s.starts, 4);
}

TEST(TcpSendCursor, ASlowClientIsSentToAPieceAtATime) {
  TcpSendCursor c{100, 0, 0};
  EXPECT_TRUE(tcpSendAdvance(c, 40, false, 10));
  EXPECT_FALSE(tcpSendDone(c));
  EXPECT_TRUE(tcpSendAdvance(c, -1, true, 20));   // buffer full: wait
  EXPECT_TRUE(tcpSendAdvance(c, 60, false, 30));
  EXPECT_TRUE(tcpSendDone(c));
}

TEST(TcpSendCursor, NeverCountsMoreThanTheFrame) {
  TcpSendCursor c{10, 8, 0};
  EXPECT_TRUE(tcpSendAdvance(c, 50, false, 1));
  EXPECT_EQ(c.sent, 10u);
}

TEST(TcpSendCursor, AStalledClientIsDropped) {
  TcpSendCursor c{100, 0, 1000};
  EXPECT_TRUE(tcpSendAdvance(c, -1, true, 1000 + kWifiClientStallMs - 1));
  EXPECT_FALSE(tcpSendAdvance(c, -1, true, 1000 + kWifiClientStallMs));
  EXPECT_FALSE(tcpSendAdvance(c, 0, false, 1000 + kWifiClientStallMs));
}

TEST(TcpSendCursor, ASocketErrorDropsTheClientAtOnce) {
  TcpSendCursor c{100, 0, 1000};
  EXPECT_FALSE(tcpSendAdvance(c, -1, false, 1001));
}

TEST(TcpSendCursor, StallTimingSurvivesMillisWrapping) {
  TcpSendCursor c{100, 0, 0xFFFFFF00u};
  EXPECT_TRUE(tcpSendAdvance(c, -1, true, 0x00000100u));   // 512 ms later
}

}  // namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
