// Native tests for when a held introduction's sender is offered to the client, and for the
// paced drain that writes the offers (#2327 section 3c, Epic F #2490, task F1 #2493).
//
// The rule that matters most: a since-filtered contacts sync never re-offers. That sync is
// the Offband client's reconcile, and re-offering after it is the once-a-second loop of
// meshcore-client#1399.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include <helpers/IntroOffer.h>

using namespace offband::intro_dm;

namespace {

struct Key { uint8_t b[PUB_KEY_SIZE]; };
Key keyOf(uint8_t seed) { Key k; for (int i = 0; i < PUB_KEY_SIZE; i++) k.b[i] = (uint8_t)(seed + i); return k; }

Decoded dec(uint32_t ts, const char* text) { return Decoded{ts, 0, text, strlen(text)}; }

uint8_t seedOf(const uint8_t* key) { return key[0]; }

}  // namespace

// ---- The offer rule ------------------------------------------------------------------

TEST(IntroOfferRule, ANewPendingSenderIsOffered) {
  EXPECT_TRUE(offerOnIntro(NoteResult::New));
}

TEST(IntroOfferRule, ANewerIntroductionFromAPendingSenderIsNotOfferedAgain) {
  EXPECT_FALSE(offerOnIntro(NoteResult::Newer));
}

TEST(IntroOfferRule, StaleAndInvalidIntroductionsAreNotOffered) {
  EXPECT_FALSE(offerOnIntro(NoteResult::Stale));
  EXPECT_FALSE(offerOnIntro(NoteResult::Invalid));
}

TEST(IntroOfferRule, AFullSyncThatEndedNormallyReoffers) {
  EXPECT_TRUE(reofferAfterSync(0, SyncEnd::Normal));
}

TEST(IntroOfferRule, ASecondFullSyncReoffersAgain) {
  // No once-per-connection latch: a stock user's manual refresh is the recovery path for
  // a missed offer, and it must keep working.
  EXPECT_TRUE(reofferAfterSync(0, SyncEnd::Normal));
  EXPECT_TRUE(reofferAfterSync(0, SyncEnd::Normal));
}

TEST(IntroOfferRule, ASinceFilteredSyncNeverReoffers) {
  EXPECT_FALSE(reofferAfterSync(1, SyncEnd::Normal));
  EXPECT_FALSE(reofferAfterSync(0x6B16ADD2u, SyncEnd::Normal));   // the value in the #1399 log
  EXPECT_FALSE(reofferAfterSync(0xFFFFFFFFu, SyncEnd::Normal));
}

TEST(IntroOfferRule, AnAbortedOrTerminatedSyncDoesNotReoffer) {
  EXPECT_FALSE(reofferAfterSync(0, SyncEnd::Aborted));
  EXPECT_FALSE(reofferAfterSync(0, SyncEnd::Terminated));
}

// ---- The key queue -------------------------------------------------------------------

TEST(IntroKeyQueue, KeepsOrderAndRefusesDuplicates) {
  KeyQueue<4> q;
  Key a = keyOf(1), b = keyOf(2);
  EXPECT_TRUE(q.push(a.b));
  EXPECT_TRUE(q.push(b.b));
  EXPECT_TRUE(q.push(a.b));   // already queued: accepted, not added twice
  EXPECT_EQ(q.size(), 2u);
  EXPECT_EQ(seedOf(q.front()), 1);
  q.pop();
  EXPECT_EQ(seedOf(q.front()), 2);
  q.pop();
  EXPECT_TRUE(q.empty());
  EXPECT_EQ(q.front(), nullptr);
}

TEST(IntroKeyQueue, AFullQueueRefusesANewKey) {
  KeyQueue<2> q;
  Key a = keyOf(1), b = keyOf(2), c = keyOf(3);
  EXPECT_TRUE(q.push(a.b));
  EXPECT_TRUE(q.push(b.b));
  EXPECT_FALSE(q.push(c.b));
  EXPECT_FALSE(q.push(nullptr));
  EXPECT_EQ(q.size(), 2u);
}

// ---- The paced drain -----------------------------------------------------------------

namespace {

// Holds one message from each of `senders` distinct keys, plus a second message from the
// first sender so the sweep has a duplicate slot to skip.
template <typename Held>
void fill(Held& held, int senders) {
  for (int i = 0; i < senders; i++) {
    Key k = keyOf((uint8_t)(10 + i));
    ASSERT_EQ(held.hold(k.b, dec(100, "hi"), 1000u + i, nullptr, 0, 0, 1), HoldResult::Held);
  }
  Key first = keyOf(10);
  ASSERT_EQ(held.hold(first.b, dec(200, "again"), 5000u, nullptr, 0, 0, 2), HoldResult::Held);
}

}  // namespace

TEST(IntroOfferDrain, EveryHeldSenderIsOfferedThroughALinkThatRefusesEveryThirdWrite) {
  HeldIntros<32, 2> held;
  fill(held, 20);
  KeyQueue<8> q;
  SenderSweep sweep;
  sweep.start();

  std::vector<uint8_t> written;
  int attempts = 0, passes = 0;
  auto write = [&](const uint8_t* k) {
    if (++attempts % 3 == 0) return false;   // the link is busy
    written.push_back(seedOf(k));
    return true;
  };
  while (sweep.active() && passes < 100) { drainStep(q, sweep, held, write); passes++; }

  ASSERT_FALSE(sweep.active());
  ASSERT_EQ(written.size(), 20u);             // each sender once, the duplicate slot skipped
  for (int i = 0; i < 20; i++) EXPECT_EQ(written[i], 10 + i);
}

TEST(IntroOfferDrain, ARefusedQueuedKeyIsKeptForTheNextPass) {
  HeldIntros<32, 2> held;
  KeyQueue<8> q;
  SenderSweep sweep;
  Key a = keyOf(1);
  q.push(a.b);
  EXPECT_EQ(drainStep(q, sweep, held, [](const uint8_t*) { return false; }), 0u);
  EXPECT_EQ(q.size(), 1u);
  std::vector<uint8_t> written;
  EXPECT_EQ(drainStep(q, sweep, held, [&](const uint8_t* k) { written.push_back(seedOf(k)); return true; }), 1u);
  EXPECT_TRUE(q.empty());
  ASSERT_EQ(written.size(), 1u);
  EXPECT_EQ(written[0], 1);
}

TEST(IntroOfferDrain, QueuedKeysGoBeforeTheSweep) {
  HeldIntros<32, 2> held;
  fill(held, 2);
  KeyQueue<8> q;
  SenderSweep sweep;
  Key a = keyOf(1);
  q.push(a.b);
  sweep.start();
  std::vector<uint8_t> written;
  drainStep(q, sweep, held, [&](const uint8_t* k) { written.push_back(seedOf(k)); return true; });
  ASSERT_EQ(written.size(), 3u);
  EXPECT_EQ(written[0], 1);
  EXPECT_EQ(written[1], 10);
  EXPECT_EQ(written[2], 11);
}

TEST(IntroOfferDrain, AnIdleDrainWritesNothing) {
  HeldIntros<32, 2> held;
  fill(held, 3);
  KeyQueue<8> q;
  SenderSweep sweep;   // not started
  int calls = 0;
  EXPECT_EQ(drainStep(q, sweep, held, [&](const uint8_t*) { calls++; return true; }), 0u);
  EXPECT_EQ(calls, 0);
}

TEST(IntroOfferDrain, TheSweepEndsOnlyWhenFinishAccepts) {
  HeldIntros<32, 2> held;
  fill(held, 1);
  KeyQueue<8> q;
  SenderSweep sweep;
  sweep.start();
  int finishes = 0;
  auto ok = [](const uint8_t*) { return true; };
  drainStep(q, sweep, held, ok, [&] { finishes++; return false; });
  EXPECT_TRUE(sweep.active());   // the end marker was refused: still owed
  drainStep(q, sweep, held, ok, [&] { finishes++; return true; });
  EXPECT_FALSE(sweep.active());
  EXPECT_EQ(finishes, 2);
}

TEST(IntroOfferDrain, RestartingTheSweepBeginsAgainFromTheFirstSlot) {
  HeldIntros<32, 2> held;
  fill(held, 4);
  KeyQueue<8> q;
  SenderSweep sweep;
  sweep.start();
  std::vector<uint8_t> written;
  int budget = 2;
  auto write = [&](const uint8_t* k) {
    if (budget-- <= 0) return false;
    written.push_back(seedOf(k));
    return true;
  };
  drainStep(q, sweep, held, write);   // 10, 11, then refused at 12
  sweep.start();                       // a new full sync
  budget = 100;
  drainStep(q, sweep, held, write);
  std::vector<uint8_t> want = {10, 11, 10, 11, 12, 13};
  EXPECT_EQ(written, want);
}

TEST(IntroHeldSenderAt, OnlyTheFirstSlotOfEachSenderIsASender) {
  HeldIntros<4, 2> held;
  Key a = keyOf(1), b = keyOf(2);
  held.hold(a.b, dec(1, "x"), 1, nullptr, 0, 0, 1);
  held.hold(b.b, dec(1, "y"), 2, nullptr, 0, 0, 1);
  held.hold(a.b, dec(2, "z"), 3, nullptr, 0, 0, 1);
  EXPECT_EQ(seedOf(held.senderAt(0)), 1);
  EXPECT_EQ(seedOf(held.senderAt(1)), 2);
  EXPECT_EQ(held.senderAt(2), nullptr);   // a's second message
  EXPECT_EQ(held.senderAt(3), nullptr);   // empty
  EXPECT_EQ(held.senderAt(4), nullptr);   // past the end
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
