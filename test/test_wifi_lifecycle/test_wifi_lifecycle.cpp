// #1942: Wi-Fi on and off on a running GUI board. The tests drive the machine the way
// the driver does, with a clock that only moves forward and a phase timer reset only
// when the machine says so, so a timeout has to come from a real transition.

#include <gtest/gtest.h>

#include "helpers/WifiJob.h"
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
  WifiStep last_step;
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
    last_step = s;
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
    ASSERT_EQ(tick(), WifiAction::Connected);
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
  s.in.internal_largest = kWifiStartMinLargestB;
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
  s.in.internal_largest = kWifiStartMinLargestB - 1;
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

// #1891: the saved network refused the password. It ends like a timeout, and says so.
TEST(WifiLifecycle, ARefusedPasswordIsItsOwnReasonAndRetriesLikeATimeout) {
  Sim s;
  s.in.wanted = true;
  s.tick();
  s.in.join_refused = true;
  s.in.password_refused = true;
  s.advance(kWifiAssociateTimeoutMs - 20);
  EXPECT_EQ(s.life.state, WifiState::Associating) << "one refusal can be a passing one";
  s.advance(30);
  EXPECT_EQ(s.life.state, WifiState::Draining);
  EXPECT_EQ(s.life.reason, WifiOffReason::BadPassword);
  EXPECT_STREQ(wifiOffReasonName(s.life.reason), "bad-password");
  s.in.join_refused = s.in.password_refused = false;
  s.advance(kWifiShutdownPauseMs + 10);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.starts, 1) << "it didn't wait before trying again";
  s.advance(kWifiRetryMs + 10);
  EXPECT_EQ(s.starts, 2);
}

// Negative: any other refusal isn't the password's.
TEST(WifiLifecycle, NegativeAnotherRefusalIsStillATimeout) {
  Sim s;
  s.in.wanted = true;
  s.tick();
  s.in.join_refused = true;
  s.advance(kWifiAssociateTimeoutMs + 10);
  EXPECT_EQ(s.life.reason, WifiOffReason::AssociateTimeout);
}

// Negative: one that goes through after a refusal keeps no reason.
TEST(WifiLifecycle, NegativeAPasswordTakenOnTheSecondGoIsNotAFault) {
  Sim s;
  s.in.wanted = true;
  s.tick();
  s.in.join_refused = s.in.password_refused = true;
  s.advance(1000);
  s.in.associated = true;
  EXPECT_EQ(s.tick(), WifiAction::Connected);
  EXPECT_EQ(s.life.reason, WifiOffReason::None);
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

TEST(WifiLifecycle, WantedByTheSwitchOrAJob) {
  EXPECT_FALSE(wifiWanted(WifiMode::Off, false));
  EXPECT_TRUE(wifiWanted(WifiMode::AlwaysOn, false));
  EXPECT_TRUE(wifiWanted(WifiMode::Off, true));
  EXPECT_TRUE(wifiWanted(WifiMode::AlwaysOn, true));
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

// ---------------------------------------------------------------- the network list
//
// Pick drives the machine as WifiLink does: a refusal drops what was asked for, a join
// that comes up makes the picked network the saved one, and a give-up reports it failed.
struct Pick : Sim {
  int joins = 0, leaves = 0, listens = 0, refusals = 0;
  bool failed = false, joined = false;

  WifiAction step() {
    const WifiAction a = tick();
    if ((a == WifiAction::Start && life.state == WifiState::Associating) || a == WifiAction::Join) {
      if (a == WifiAction::Start || !in.on_other || in.joins == 0) in.joins = 0;
      in.on_other = in.trying;
      in.join_refused = false;
      in.joins++;
      joins++;
    }
    if (a == WifiAction::Refuse) {
      refusals++;
      if (in.trying) failed = true;
      in.trying = in.scan_busy = false;
    }
    if (a == WifiAction::Leave || a == WifiAction::GiveUp || a == WifiAction::BeginDrain) {
      in.associated = false;
      in.on_other = false;
      in.joins = 0;
    }
    if (a == WifiAction::Leave) leaves++;
    if (a == WifiAction::GiveUp) {
      failed = true;
      in.trying = false;
    }
    if (a == WifiAction::Connected) {
      listens++;
      if (in.on_other) {
        joined = true;
        in.trying = in.on_other = false;
        in.wanted = in.has_credentials = true;
      }
    }
    return a;
  }
  void run(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      now += 10;
      step();
    }
  }
  void openList() {
    in.looking = in.scan_busy = true;
    step();
  }
  void pick() {
    in.trying = true;
    failed = joined = false;
  }
};

TEST(WifiNetworkList, LooksWithNoNetworkSetAndWifiOff) {
  Pick p;
  p.in.has_credentials = false;
  p.openList();
  EXPECT_EQ(p.last, WifiAction::Start);
  EXPECT_EQ(p.life.state, WifiState::Ready);
  p.in.scan_busy = false;
  p.run(60000);
  EXPECT_EQ(p.life.state, WifiState::Ready);
  EXPECT_EQ(p.joins, 0);   // never joins anything on its own
}

TEST(WifiNetworkList, LeavingWithoutJoiningTurnsWifiBackOff) {
  Pick p;
  p.in.has_credentials = false;
  p.openList();
  p.in.looking = p.in.scan_busy = false;
  EXPECT_EQ(p.step(), WifiAction::BeginDrain);
  p.run(kWifiShutdownPauseMs + 10);
  EXPECT_EQ(p.life.state, WifiState::Off);
  EXPECT_EQ(p.life.reason, WifiOffReason::None);
  EXPECT_EQ(p.shutdowns, 1);
}

TEST(WifiNetworkList, LookingStillGoesThroughTheMemoryRule) {
  Pick p;
  p.in.internal_free = kWifiFirstStartMinFreeB - 1;
  p.openList();
  EXPECT_EQ(p.last, WifiAction::Refuse);
  EXPECT_EQ(p.life.reason, WifiOffReason::NoMemory);
  p.run(5 * kWifiRetryMs);
  EXPECT_EQ(p.starts, 0);
  EXPECT_EQ(p.refusals, 1);   // with Wi-Fi off, only Look again asks again
  p.in.internal_free = kPlenty;
  p.in.scan_busy = true;      // Look again: no retry pause
  EXPECT_EQ(p.step(), WifiAction::Start);
}

TEST(WifiNetworkList, APickedNetworkIsJoinedAndKept) {
  Pick p;
  p.in.has_credentials = false;
  p.openList();
  p.in.scan_busy = false;
  p.run(1000);
  p.pick();
  EXPECT_EQ(p.step(), WifiAction::Join);
  p.in.associated = true;
  EXPECT_EQ(p.step(), WifiAction::Connected);
  EXPECT_TRUE(p.joined);
  p.in.looking = false;
  p.run(60000);
  EXPECT_EQ(p.life.state, WifiState::Up);   // closing the list doesn't take it down
  EXPECT_EQ(p.starts, 1);                   // the radio never went off and on
}

TEST(WifiNetworkList, APickWaitsForAScanToFinish) {
  Pick p;
  p.openList();
  p.pick();
  p.run(3000);
  EXPECT_EQ(p.joins, 0);
  p.in.scan_busy = false;
  EXPECT_EQ(p.step(), WifiAction::Join);
}

TEST(WifiNetworkList, ARefusedPickIsTriedThreeTimesThenFails) {
  Pick p;
  p.openList();
  p.in.scan_busy = false;
  p.run(1000);
  p.pick();
  p.step();
  for (int i = 0; i < kWifiTryJoins; i++) {
    EXPECT_FALSE(p.failed) << "after " << i;
    p.in.join_refused = true;
    p.step();
  }
  EXPECT_TRUE(p.failed);
  EXPECT_EQ(p.joins, kWifiTryJoins);
  EXPECT_EQ(p.life.state, WifiState::Ready);   // still on, so another try is quick
}

TEST(WifiNetworkList, ASilentPickFailsAtTheTimeoutAcrossItsRetries) {
  Pick p;
  p.openList();
  p.in.scan_busy = false;
  p.run(1000);
  p.pick();
  p.step();
  p.run(kWifiAssociateTimeoutMs / 2);
  p.in.join_refused = true;
  p.run(kWifiAssociateTimeoutMs / 2 - 20);
  EXPECT_FALSE(p.failed);
  p.run(40);
  EXPECT_TRUE(p.failed);   // the retry didn't restart the clock
}

TEST(WifiNetworkList, AFailedPickGoesBackToTheSavedNetwork) {
  Pick p;
  p.in.wanted = true;
  p.step();
  p.in.associated = true;
  p.step();
  ASSERT_EQ(p.life.state, WifiState::Up);
  p.in.looking = true;
  p.pick();
  EXPECT_EQ(p.step(), WifiAction::Leave);
  p.run(kWifiLeavePauseMs + 10);
  EXPECT_EQ(p.life.state, WifiState::Associating);
  EXPECT_TRUE(p.in.on_other);
  for (int i = 0; i < kWifiTryJoins; i++) {
    p.in.join_refused = true;
    p.step();
  }
  ASSERT_TRUE(p.failed);
  p.run(kWifiLeavePauseMs + 10);
  EXPECT_EQ(p.life.state, WifiState::Associating);
  EXPECT_FALSE(p.in.on_other);   // the saved one this time
  EXPECT_EQ(p.starts, 1);
}

TEST(WifiNetworkList, OpeningTheListWhileConnectedKeepsTheConnection) {
  Pick p;
  p.in.wanted = true;
  p.step();
  p.in.associated = true;
  p.step();
  p.openList();
  p.run(5000);
  EXPECT_EQ(p.life.state, WifiState::Up);
  EXPECT_EQ(p.leaves, 0);
  p.in.looking = p.in.scan_busy = false;
  p.run(5000);
  EXPECT_EQ(p.life.state, WifiState::Up);
}

TEST(WifiNetworkList, LooksFirstWhenTheSavedNetworkIsStillBeingJoined) {
  Pick p;
  p.in.wanted = true;
  p.step();
  ASSERT_EQ(p.life.state, WifiState::Associating);
  p.openList();
  EXPECT_EQ(p.last, WifiAction::Leave);
  p.run(3000);
  EXPECT_EQ(p.life.state, WifiState::Ready);
  p.in.scan_busy = false;
  EXPECT_EQ(p.step(), WifiAction::Join);   // then the saved one again
}

TEST(WifiNetworkList, AStaleConnectionIsNeverMistakenForThePickedNetwork) {
  Pick p;
  p.in.wanted = true;
  p.step();
  p.in.associated = true;
  p.step();
  p.in.looking = true;
  p.pick();
  p.step();
  p.in.associated = true;   // the driver hasn't noticed the leave yet
  p.run(2000);
  EXPECT_EQ(p.life.state, WifiState::Ready);
  EXPECT_FALSE(p.joined);
  p.in.associated = false;
  EXPECT_EQ(p.step(), WifiAction::Join);
}

TEST(WifiNetworkList, CancelingAPickLeavesItAndKeepsLooking) {
  Pick p;
  p.openList();
  p.in.scan_busy = false;
  p.run(1000);
  p.pick();
  p.step();
  p.in.trying = false;
  EXPECT_EQ(p.step(), WifiAction::Leave);
  p.in.associated = false;
  p.run(5000);
  EXPECT_EQ(p.life.state, WifiState::Ready);
  EXPECT_FALSE(p.joined);
}

TEST(WifiNetworkList, ForgettingTheNetworkWithTheListOpenLeavesIt) {
  Pick p;
  p.in.wanted = true;
  p.step();
  p.in.associated = true;
  p.step();
  p.in.looking = true;
  p.in.wanted = p.in.has_credentials = false;
  EXPECT_EQ(p.step(), WifiAction::Leave);
  p.run(60000);
  EXPECT_EQ(p.life.state, WifiState::Ready);
  EXPECT_EQ(p.joins, 1);
}

TEST(WifiNetworkList, SavingAnotherNetworkLeavesTheOldOneAndJoinsTheNew) {
  Pick p;
  p.in.wanted = true;
  p.step();
  p.in.associated = true;
  p.step();
  ASSERT_EQ(p.life.state, WifiState::Up);
  p.in.on_other = true;   // Save anyway: what it's on is no longer the saved one
  EXPECT_EQ(p.step(), WifiAction::Leave);
  p.run(kWifiLeavePauseMs + 10);
  EXPECT_EQ(p.life.state, WifiState::Associating);
  EXPECT_EQ(p.joins, 2);
  EXPECT_FALSE(p.in.on_other);
}

TEST(WifiNetworkList, AFailedStartIsReportedToThePickAndNotRepeated) {
  Pick p;
  p.openList();
  p.in.start_failed = true;
  EXPECT_EQ(p.step(), WifiAction::Shutdown);
  EXPECT_EQ(p.life.reason, WifiOffReason::StartFailed);
  p.in.start_failed = false;
  p.in.scan_busy = false;
  p.pick();
  EXPECT_EQ(p.step(), WifiAction::Refuse);
  EXPECT_TRUE(p.failed);
  p.run(60000);
  EXPECT_EQ(p.starts, 1);
}

TEST(WifiNetworkList, ClosingItWithWifiOnAndNoNetworkDoesNotIdleTheRadio) {
  Pick p;
  p.in.has_credentials = false;
  p.in.wanted = true;
  p.openList();
  ASSERT_EQ(p.life.state, WifiState::Ready);
  p.in.looking = p.in.scan_busy = false;
  EXPECT_EQ(p.step(), WifiAction::BeginDrain);
  p.run(60000);
  EXPECT_EQ(p.life.state, WifiState::Off);
  EXPECT_EQ(p.life.reason, WifiOffReason::NoCredentials);
  EXPECT_EQ(p.starts, 1);
}

TEST(WifiNetworkList, ABenchScanRequestAloneChangesNothing) {
  // The on/off test asks for a scan with the list closed: Wi-Fi joins first, as before.
  Pick p;
  p.in.scan_busy = true;
  p.step();
  EXPECT_EQ(p.starts, 0);
  p.in.wanted = true;
  EXPECT_EQ(p.step(), WifiAction::Start);
  EXPECT_EQ(p.life.state, WifiState::Associating);
}

// ---------------------------------------------------------------- on demand (#2955)
//
// JobSim passes the switch and the job in, and the step back to the job, as
// WifiLink::tick() does. An access point answers in 500 ms unless `ap` is off.
struct JobSim : Pick {
  WifiMode mode = WifiMode::Off;
  WifiJob job;
  bool ap = true;
  uint8_t refusal = 0;

  void pass() {
    in.wanted = wifiWanted(mode, job.wants());
    in.job_asking = job.asking();
    if (life.state == WifiState::Associating && ap && now - phase_start >= 500) in.associated = true;
    step();
    if (joined) mode = WifiMode::AlwaysOn;   // a picked network turns the switch on
    job.follow(last_step, refusal);
  }
  void go(uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += 10) {
      now += 10;
      pass();
    }
  }
  void switchOff() {
    mode = WifiMode::Off;
    job.stop(WifiJoinFail::SwitchedOff);
  }
  void drop() {
    ap = false;
    in.associated = false;
  }
};

TEST(WifiJob, BringsWifiUpWithTheSwitchOffAndShutsItDownAfter) {
  JobSim s;
  s.go(1000);
  EXPECT_EQ(s.starts, 0);
  ASSERT_TRUE(s.job.begin());
  EXPECT_EQ(s.job.state, WifiJobState::Waiting);
  s.go(2000);
  EXPECT_EQ(s.job.state, WifiJobState::Ready);
  EXPECT_EQ(s.life.state, WifiState::Up);
  s.go(60000);
  EXPECT_EQ(s.life.state, WifiState::Up);
  s.job.end();
  s.go(kWifiShutdownPauseMs + 100);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.life.reason, WifiOffReason::None);
  s.go(5 * kWifiRetryMs);
  EXPECT_EQ(s.starts, 1);
  EXPECT_EQ(s.shutdowns, 1);
  EXPECT_EQ(s.mode, WifiMode::Off);
}

TEST(WifiJob, WithTheSwitchOnItUsesTheConnectionAndLeavesItAlone) {
  JobSim s;
  s.mode = WifiMode::AlwaysOn;
  s.go(2000);
  ASSERT_EQ(s.life.state, WifiState::Up);
  ASSERT_TRUE(s.job.begin());
  s.pass();
  EXPECT_EQ(s.job.state, WifiJobState::Ready);
  s.job.end();
  s.go(60000);
  EXPECT_EQ(s.life.state, WifiState::Up);
  EXPECT_EQ(s.starts, 1);
  EXPECT_EQ(s.leaves, 0);
  EXPECT_EQ(s.shutdowns, 0);
}

TEST(WifiJob, TheSwitchTurnedOnDuringAJobKeepsWifiUpAfterIt) {
  JobSim s;
  s.job.begin();
  s.go(2000);
  s.mode = WifiMode::AlwaysOn;
  s.go(100);
  s.job.end();
  s.go(60000);
  EXPECT_EQ(s.life.state, WifiState::Up);
  EXPECT_EQ(s.starts, 1);
  EXPECT_EQ(s.shutdowns, 0);
}

TEST(WifiJob, TurningTheSwitchOffStopsIt) {
  JobSim s;
  s.mode = WifiMode::AlwaysOn;
  s.job.begin();
  s.go(2000);
  ASSERT_EQ(s.job.state, WifiJobState::Ready);
  s.switchOff();
  s.go(kWifiShutdownPauseMs + 100);
  EXPECT_EQ(s.job.state, WifiJobState::Failed);
  EXPECT_EQ(s.job.fail, WifiJoinFail::SwitchedOff);
  EXPECT_EQ(s.life.state, WifiState::Off);
  s.go(5 * kWifiRetryMs);
  EXPECT_EQ(s.starts, 1);
}

TEST(WifiJob, OnlyOneAtATime) {
  JobSim s;
  ASSERT_TRUE(s.job.begin());
  EXPECT_FALSE(s.job.begin());
  s.go(2000);
  EXPECT_FALSE(s.job.begin());
  EXPECT_EQ(s.job.state, WifiJobState::Ready) << "a refused begin() disturbed the job";
  s.switchOff();
  EXPECT_FALSE(s.job.begin()) << "a failed job is its owner's until it ends it";
  s.job.end();
  EXPECT_TRUE(s.job.begin());
  EXPECT_EQ(s.job.fail, WifiJoinFail::None);
}

TEST(WifiJob, NoSavedNetworkFailsOnceAndStartsNothing) {
  JobSim s;
  s.in.has_credentials = false;
  s.job.begin();
  s.go(5 * kWifiRetryMs);
  EXPECT_EQ(s.job.state, WifiJobState::Failed);
  EXPECT_EQ(s.job.fail, WifiJoinFail::NoNetwork);
  EXPECT_EQ(s.starts, 0);
  EXPECT_EQ(s.refusals, 1);
}

TEST(WifiJob, HearsThereIsNoNetworkEvenIfTheSwitchAlreadyDid) {
  JobSim s;
  s.mode = WifiMode::AlwaysOn;
  s.in.has_credentials = false;
  s.go(1000);
  ASSERT_EQ(s.refusals, 1);
  s.job.begin();
  s.go(1000);
  EXPECT_EQ(s.job.fail, WifiJoinFail::NoNetwork);
  EXPECT_EQ(s.refusals, 2);
}

TEST(WifiJob, NoMemoryFailsOnceAndIsNotTriedAgainLater) {
  JobSim s;
  s.in.internal_free = kWifiFirstStartMinFreeB - 1;
  s.job.begin();
  s.pass();
  EXPECT_EQ(s.job.state, WifiJobState::Failed);
  EXPECT_EQ(s.job.fail, WifiJoinFail::NoMemory);
  s.in.internal_free = kPlenty;
  s.go(5 * kWifiRetryMs);
  EXPECT_EQ(s.starts, 0);
  EXPECT_EQ(s.refusals, 1);
}

TEST(WifiJob, ANetworkThatDoesntAnswerFailsOnceWithTheDriversReason) {
  struct Case {
    uint8_t refusal;
    WifiJoinFail fail;
  } cases[] = {{201, WifiJoinFail::NotFound}, {15, WifiJoinFail::Password}, {0, WifiJoinFail::Other}};
  for (const Case& c : cases) {
    JobSim s;
    s.ap = false;
    s.refusal = c.refusal;
    s.job.begin();
    s.go(kWifiAssociateTimeoutMs - 100);
    EXPECT_EQ(s.job.state, WifiJobState::Waiting);
    s.go(5 * kWifiRetryMs);
    EXPECT_EQ(s.job.state, WifiJobState::Failed);
    EXPECT_EQ(s.job.fail, c.fail);
    EXPECT_EQ(s.starts, 1);
    EXPECT_EQ(s.life.state, WifiState::Off);
  }
}

TEST(WifiJob, ARefusedPasswordFailsItOnce) {
  JobSim s;
  s.ap = false;
  s.refusal = 15;
  s.in.password_refused = true;
  s.job.begin();
  s.go(kWifiAssociateTimeoutMs + 5 * kWifiRetryMs);
  EXPECT_EQ(s.job.state, WifiJobState::Failed);
  EXPECT_EQ(s.job.fail, WifiJoinFail::Password);
  EXPECT_EQ(s.starts, 1);
}

TEST(WifiJob, WithTheSwitchOnItsFailureLeavesTheSwitchRetrying) {
  JobSim s;
  s.mode = WifiMode::AlwaysOn;
  s.ap = false;
  s.job.begin();
  s.go(kWifiAssociateTimeoutMs + 100);
  ASSERT_EQ(s.job.state, WifiJobState::Failed);
  s.ap = true;
  s.go(kWifiRetryMs + 5000);
  EXPECT_EQ(s.life.state, WifiState::Up);
  EXPECT_EQ(s.job.state, WifiJobState::Failed) << "a job that was told it failed came back by itself";
}

TEST(WifiJob, IsTriedAtOnceWhileTheSwitchWaitsToRetry) {
  JobSim s;
  s.mode = WifiMode::AlwaysOn;
  s.in.internal_free = kWifiFirstStartMinFreeB - 1;
  s.go(1000);
  ASSERT_EQ(s.life.reason, WifiOffReason::NoMemory);
  s.in.internal_free = kPlenty;
  s.go(100);
  ASSERT_EQ(s.starts, 0) << "the switch's own retry waits";
  s.job.begin();
  s.go(2000);
  EXPECT_EQ(s.job.state, WifiJobState::Ready);
}

TEST(WifiJob, AFailedStartFailsIt) {
  JobSim s;
  s.ap = false;
  s.job.begin();
  s.pass();
  ASSERT_EQ(s.starts, 1);
  s.in.start_failed = true;
  s.pass();
  EXPECT_EQ(s.job.fail, WifiJoinFail::StartFailed);
  s.in.start_failed = false;
  s.go(5 * kWifiRetryMs);
  EXPECT_EQ(s.starts, 1);
}

TEST(WifiJob, AfterAFailedStartWithTheSwitchOnItFailsWithoutAnother) {
  JobSim s;
  s.ap = false;
  s.mode = WifiMode::AlwaysOn;
  s.pass();
  s.in.start_failed = true;
  s.pass();
  s.in.start_failed = false;
  s.go(1000);
  s.job.begin();
  s.go(1000);
  EXPECT_EQ(s.job.fail, WifiJoinFail::StartFailed);
  EXPECT_EQ(s.starts, 1);
}

TEST(WifiJob, ADropIsReportedAndRetriedUntilItIsBack) {
  JobSim s;
  s.job.begin();
  s.go(2000);
  ASSERT_EQ(s.job.state, WifiJobState::Ready);
  s.drop();
  s.pass();
  EXPECT_EQ(s.job.state, WifiJobState::Waiting);
  // Two tries time out, and one is refused for memory. None of them ends the job.
  s.go(2 * (kWifiRetryMs + kWifiAssociateTimeoutMs) + 5000);
  EXPECT_GE(s.starts, 3);
  EXPECT_EQ(s.job.state, WifiJobState::Waiting);
  s.in.internal_free = 1000;
  s.go(2 * (kWifiRetryMs + kWifiAssociateTimeoutMs));
  EXPECT_GE(s.refusals, 1);
  EXPECT_EQ(s.job.state, WifiJobState::Waiting);
  s.in.internal_free = kPlenty;
  s.ap = true;
  s.go(kWifiRetryMs + 5000);
  EXPECT_EQ(s.job.state, WifiJobState::Ready);
}

TEST(WifiJob, CancelledWhileConnectingShutsDown) {
  JobSim s;
  s.ap = false;
  s.job.begin();
  s.go(1000);
  s.job.end();
  s.go(kWifiShutdownPauseMs + 100);
  EXPECT_EQ(s.life.state, WifiState::Off);
  EXPECT_EQ(s.job.state, WifiJobState::None);
  EXPECT_EQ(s.shutdowns, 1);
}

TEST(WifiJob, BegunDuringTheLastOnesShutdownIsntBlamedForIt) {
  JobSim s;
  s.ap = false;
  s.job.begin();
  while (s.job.state == WifiJobState::Waiting && s.now < 100000) s.go(10);
  ASSERT_EQ(s.life.state, WifiState::Draining);
  ASSERT_EQ(s.life.reason, WifiOffReason::AssociateTimeout);
  s.job.end();
  s.ap = true;
  s.job.begin();
  s.go(kWifiShutdownPauseMs + 2000);
  EXPECT_EQ(s.job.state, WifiJobState::Ready);
  EXPECT_EQ(s.shutdowns, 1);   // the shutdown finished first, then a clean start
  EXPECT_EQ(s.starts, 2);
}

TEST(WifiJob, ANetworkPickedDuringItMovesItOver) {
  JobSim s;
  s.job.begin();
  s.go(2000);
  s.pick();
  s.go(50);
  EXPECT_EQ(s.job.state, WifiJobState::Waiting);
  s.go(3000);
  EXPECT_TRUE(s.joined);
  EXPECT_EQ(s.job.state, WifiJobState::Ready);
  s.job.end();
  s.go(5000);
  EXPECT_EQ(s.life.state, WifiState::Up) << "the picked network turned the switch on";
}

TEST(WifiJob, AppsConnectOnlyWithTheSwitchOn) {
  EXPECT_TRUE(wifiServesApps(WifiMode::AlwaysOn, WifiState::Up));
  EXPECT_FALSE(wifiServesApps(WifiMode::Off, WifiState::Up)) << "a job alone opened the port";
  for (WifiState s : {WifiState::Off, WifiState::Associating, WifiState::Draining, WifiState::Ready})
    EXPECT_FALSE(wifiServesApps(WifiMode::AlwaysOn, s));
}

TEST(WifiJob, AHundredJobsEachEndOffWithOneShutdownPerStart) {
  JobSim s;
  for (int i = 0; i < 100; i++) {
    ASSERT_TRUE(s.job.begin());
    s.go(1000);
    ASSERT_EQ(s.job.state, WifiJobState::Ready);
    s.job.end();
    s.go(kWifiShutdownPauseMs + 100);
    ASSERT_EQ(s.life.state, WifiState::Off);
  }
  EXPECT_EQ(s.starts, 100);
  EXPECT_EQ(s.shutdowns, 100);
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
