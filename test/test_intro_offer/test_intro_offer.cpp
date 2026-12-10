// Native tests for when a held introduction's sender is offered to the client, and for the
// paced drain that writes the offers (#2327 section 3c, Epic F #2490, task F1 #2493).
//
// The rule that matters most: a since-filtered contacts sync never re-offers. That sync is
// the Offband client's reconcile, and re-offering after it is the once-a-second loop of
// meshcore-client#1399.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>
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

// ---- INTRO_INBOUND (task F2 #2494) ---------------------------------------------------

namespace {

constexpr uint8_t kCode = 0xC5, kSub = 0x23;

// One decoded notice, as a client would read it.
struct Notice {
  uint8_t seed;   // key[0]; 0 for the end marker
  bool end;
  uint8_t held;
  std::string name;
  bool resync = false;   // the 0x1F signal=1 frame written before an overflow sweep
};

Notice parse(const uint8_t* f, size_t n) {
  Notice x{};
  EXPECT_GE(n, kInboundHeaderLen);
  EXPECT_EQ(f[0], kCode);
  EXPECT_EQ(f[1], kSub);
  bool zero = true;
  for (int i = 0; i < PUB_KEY_SIZE; i++) zero = zero && f[2 + i] == 0;
  x.end = zero;
  x.seed = f[2];
  x.held = f[2 + PUB_KEY_SIZE];
  const uint8_t nl = f[3 + PUB_KEY_SIZE];
  EXPECT_EQ(n, kInboundHeaderLen + nl);
  x.name.assign((const char*)&f[kInboundHeaderLen], nl);
  return x;
}

// Drains `notices` the way MyMesh does: the count is read at write time.
// `one_per_pass` models MyMesh's pacing: at most one frame per idle pass.
template <typename Held>
std::vector<Notice> drainAll(InboundNotices<8>& notices, const Held& held, int refuse_every = 0,
                             bool one_per_pass = false) {
  std::vector<Notice> out;
  int attempts = 0;
  bool sent = false;
  auto refused = [&] {
    if (one_per_pass && sent) return true;
    const bool r = refuse_every > 0 && ++attempts % refuse_every == 0;
    if (!r) sent = true;
    return r;
  };
  auto head = [&] {
    if (refused()) return false;
    Notice x{};
    x.resync = true;
    out.push_back(x);
    return true;
  };
  auto write = [&](const uint8_t* key) {
    if (refused()) return false;
    uint8_t f[kInboundMaxLen];
    const size_t n = encodeInbound(f, sizeof(f), kCode, kSub, key, held.countFrom(key), "Alice", 5);
    EXPECT_GT(n, 0u);
    out.push_back(parse(f, n));
    return true;
  };
  auto end = [&] {
    if (refused()) return false;
    uint8_t f[kInboundMaxLen];
    const size_t n = encodeInboundEnd(f, sizeof(f), kCode, kSub);
    out.push_back(parse(f, n));
    return true;
  };
  for (int pass = 0; pass < 200 && notices.pending(); pass++) {
    sent = false;
    notices.drain(held, head, write, end);
  }
  EXPECT_FALSE(notices.pending());
  return out;
}

}  // namespace

TEST(IntroInboundFrame, LayoutIsByteForByte) {
  Key k = keyOf(0x40);
  uint8_t f[kInboundMaxLen + 4];
  memset(f, 0xEE, sizeof(f));
  const size_t n = encodeInbound(f, sizeof(f), kCode, kSub, k.b, 2, "Alice", 5);
  ASSERT_EQ(n, 2u + 32u + 1u + 1u + 5u);
  EXPECT_EQ(f[0], 0xC5);
  EXPECT_EQ(f[1], 0x23);
  EXPECT_EQ(memcmp(&f[2], k.b, PUB_KEY_SIZE), 0);
  EXPECT_EQ(f[34], 2);
  EXPECT_EQ(f[35], 5);
  EXPECT_EQ(memcmp(&f[36], "Alice", 5), 0);
  EXPECT_EQ(f[41], 0xEE) << "nothing written past the frame, and no NUL";
}

TEST(IntroInboundFrame, ACountOfZeroCarriesNoName) {
  Key k = keyOf(0x40);
  uint8_t f[kInboundMaxLen];
  const size_t n = encodeInbound(f, sizeof(f), kCode, kSub, k.b, 0, "Alice", 5);
  ASSERT_EQ(n, kInboundHeaderLen);
  EXPECT_EQ(f[34], 0);
  EXPECT_EQ(f[35], 0);
}

TEST(IntroInboundFrame, AThirtyOneByteNameFitsInSixtySevenBytes) {
  Key k = keyOf(1);
  const std::string name(31, 'n');
  uint8_t f[kInboundMaxLen];
  EXPECT_EQ(encodeInbound(f, sizeof(f), kCode, kSub, k.b, 1, name.data(), name.size()), 67u);
}

TEST(IntroInboundFrame, TheEndMarkerIsAnAllZeroKeyWithNothingHeld) {
  uint8_t f[kInboundMaxLen];
  memset(f, 0xEE, sizeof(f));
  ASSERT_EQ(encodeInboundEnd(f, sizeof(f), kCode, kSub), kInboundHeaderLen);
  Notice x = parse(f, kInboundHeaderLen);
  EXPECT_TRUE(x.end);
  EXPECT_EQ(x.held, 0);
  EXPECT_TRUE(x.name.empty());
}

TEST(IntroInboundFrame, RefusesAnOversizeNameAMissingNameAndNoRoom) {
  Key k = keyOf(1);
  const std::string name(32, 'n');
  uint8_t f[kInboundMaxLen + 8];
  EXPECT_EQ(encodeInbound(f, sizeof(f), kCode, kSub, k.b, 1, name.data(), name.size()), 0u);
  EXPECT_EQ(encodeInbound(f, sizeof(f), kCode, kSub, k.b, 1, nullptr, 0), 0u);
  EXPECT_EQ(encodeInbound(f, sizeof(f), kCode, kSub, k.b, 1, "", 0), 0u);
  EXPECT_EQ(encodeInbound(f, sizeof(f), kCode, kSub, nullptr, 1, "A", 1), 0u);
  EXPECT_EQ(encodeInbound(f, kInboundHeaderLen + 4, kCode, kSub, k.b, 1, "Alice", 5), 0u);
  EXPECT_EQ(encodeInboundEnd(f, kInboundHeaderLen - 1, kCode, kSub), 0u);
}

TEST(IntroInboundFrame, ACountAbove255IsCapped) {
  Key k = keyOf(1);
  uint8_t f[kInboundMaxLen];
  ASSERT_GT(encodeInbound(f, sizeof(f), kCode, kSub, k.b, 300, "A", 1), 0u);
  EXPECT_EQ(f[34], 255);
}

TEST(IntroInboundNotices, NothingIsSentWithoutTheOptIn) {
  HeldIntros<32, 2> held;
  fill(held, 3);
  InboundNotices<8> notices;
  Key k = keyOf(10);
  notices.changed(k.b);
  EXPECT_FALSE(notices.pending());
  int calls = 0;
  notices.drain(held, [&] { calls++; return true; }, [&](const uint8_t*) { calls++; return true; },
                [&] { calls++; return true; });
  EXPECT_EQ(calls, 0);
}

TEST(IntroInboundNotices, OptingInSweepsEveryHeldSenderThenTheEndMarker) {
  HeldIntros<32, 2> held;
  fill(held, 3);   // sender 10 has two messages
  InboundNotices<8> notices;
  notices.setSignal(true);
  std::vector<Notice> got = drainAll(notices, held);
  ASSERT_EQ(got.size(), 4u);
  EXPECT_EQ(got[0].seed, 10); EXPECT_EQ(got[0].held, 2); EXPECT_EQ(got[0].name, "Alice");
  EXPECT_EQ(got[1].seed, 11); EXPECT_EQ(got[1].held, 1);
  EXPECT_EQ(got[2].seed, 12); EXPECT_EQ(got[2].held, 1);
  EXPECT_TRUE(got[3].end);
}

TEST(IntroInboundNotices, OptingInWithNothingHeldSendsOnlyTheEndMarker) {
  HeldIntros<32, 2> held;
  InboundNotices<8> notices;
  notices.setSignal(true);
  std::vector<Notice> got = drainAll(notices, held);
  ASSERT_EQ(got.size(), 1u);
  EXPECT_TRUE(got[0].end);
}

TEST(IntroInboundNotices, EverySetWithSignalOneSweepsAgain) {
  HeldIntros<32, 2> held;
  fill(held, 1);
  InboundNotices<8> notices;
  notices.setSignal(true);
  drainAll(notices, held);
  notices.setSignal(true);   // the client set signal=1 again: it expects a fresh list
  std::vector<Notice> got = drainAll(notices, held);
  ASSERT_EQ(got.size(), 2u);
  EXPECT_TRUE(got[1].end);
}

TEST(IntroInboundNotices, ASweepSurvivesALinkThatRefusesEveryThirdWrite) {
  HeldIntros<32, 2> held;
  fill(held, 20);
  InboundNotices<8> notices;
  notices.setSignal(true);
  std::vector<Notice> got = drainAll(notices, held, 3);
  ASSERT_EQ(got.size(), 21u);
  for (int i = 0; i < 20; i++) EXPECT_EQ(got[i].seed, 10 + i);
  EXPECT_TRUE(got[20].end);
}

TEST(IntroInboundNotices, SignalOffClearsWhatWasQueued) {
  HeldIntros<32, 2> held;
  fill(held, 2);
  InboundNotices<8> notices;
  notices.setSignal(true);
  Key k = keyOf(10);
  notices.changed(k.b);
  notices.setSignal(false);   // CMD_APP_START: a new connection, maybe a stock client
  EXPECT_FALSE(notices.pending());
}

TEST(IntroInboundNotices, AFullQueueFallsBackToASweep) {
  HeldIntros<32, 2> held;
  fill(held, 12);
  InboundNotices<8> notices;
  notices.setSignal(true);
  drainAll(notices, held);   // the opt-in sweep, out of the way
  for (int i = 0; i < 12; i++) { Key k = keyOf((uint8_t)(10 + i)); notices.changed(k.b); }
  std::vector<Notice> got = drainAll(notices, held);
  ASSERT_FALSE(got.empty());
  EXPECT_TRUE(got.front().resync) << "the client is told to mark everything unconfirmed first";
  EXPECT_TRUE(got.back().end) << "the overflow became a sweep, closed by the end marker";
  std::vector<int> seen(256, 0);
  for (const Notice& x : got) if (!x.end && !x.resync) seen[x.seed]++;
  for (int i = 0; i < 12; i++) EXPECT_GE(seen[10 + i], 1) << "sender " << 10 + i;
}

TEST(IntroInboundNotices, AnOverflowStillClearsASenderWhoseCountWentToZero) {
  // Review finding 3: 12 senders all expire in one pass. Notices for senders 18-21 overflow
  // the 8-slot queue. Without the resync frame, the sweep that follows lists only senders
  // still holding something (none), so the client never learns senders 18-21 went to 0.
  HeldIntros<32, 2> held;
  for (int i = 0; i < 12; i++) {
    Key k = keyOf((uint8_t)(10 + i));
    ASSERT_EQ(held.hold(k.b, dec(1, "a"), (uint32_t)(i + 1), nullptr, 0, 0, 0), HoldResult::Held);
  }
  InboundNotices<8> notices;
  notices.setSignal(true);
  drainAll(notices, held);
  held.expire(100, 50, [&](const HeldIntro& h) { notices.changed(h.pub_key); });
  std::vector<Notice> got = drainAll(notices, held);
  // The 9th notice overflowed: the queue was cleared and the resync owed. The last three were
  // queued again after that and say 0; the sweep lists no one, since nothing is held.
  ASSERT_EQ(got.size(), 5u) << "resync, three notices queued after the overflow, end";
  EXPECT_TRUE(got.front().resync) << "written before anything else";
  for (size_t i = 1; i + 1 < got.size(); i++) EXPECT_EQ(got[i].held, 0);
  EXPECT_TRUE(got.back().end) << "at the end marker the client drops all 12, unconfirmed since the resync";
}

TEST(IntroInboundNotices, AClientInitiatedSweepOwesNoResyncFrame) {
  HeldIntros<32, 2> held;
  fill(held, 2);
  InboundNotices<8> notices;
  notices.setSignal(true);   // MyMesh writes the echo itself
  for (const Notice& x : drainAll(notices, held)) EXPECT_FALSE(x.resync);
}

TEST(IntroInboundNotices, OneFramePerPassStillDeliversEverything) {
  // Review finding 2: ESP32 BLE can't refuse until its send queue is full, so MyMesh writes
  // at most one frame per pass. Every notice and the end marker still arrive, in order.
  HeldIntros<32, 2> held;
  fill(held, 20);
  InboundNotices<8> notices;
  notices.setSignal(true);
  std::vector<Notice> got = drainAll(notices, held, 0, true);
  ASSERT_EQ(got.size(), 21u);
  for (int i = 0; i < 20; i++) EXPECT_EQ(got[i].seed, 10 + i);
  EXPECT_TRUE(got[20].end);
}

TEST(IntroInboundNotices, SignalOffMidResyncSendsNothing) {
  HeldIntros<32, 2> held;
  fill(held, 2);
  InboundNotices<8> notices;
  notices.setSignal(true);
  drainAll(notices, held);
  for (int i = 0; i < 12; i++) { Key k = keyOf((uint8_t)(40 + i)); notices.changed(k.b); }
  EXPECT_TRUE(notices.pending());
  notices.setSignal(false);   // the link dropped, or a new client's APP_START
  EXPECT_FALSE(notices.pending()) << "no resync, sweep or notice goes to the next client";
}

namespace {

// Opt in, drain the sweep, then apply `op` and drain again: the notices `op` produced.
template <typename Op>
std::vector<Notice> afterOp(HeldIntros<32, 2>& held, Op&& op) {
  InboundNotices<8> notices;
  notices.setSignal(true);
  drainAll(notices, held);
  op(notices);
  return drainAll(notices, held);
}

void expectCleared(const std::vector<Notice>& got, uint8_t seed) {
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0].seed, seed);
  EXPECT_EQ(got[0].held, 0);
  EXPECT_TRUE(got[0].name.empty());
  EXPECT_FALSE(got[0].end);
}

}  // namespace

TEST(IntroInboundCount, ReleaseReachesZero) {
  HeldIntros<32, 2> held;
  fill(held, 2);
  Key k = keyOf(10);
  auto got = afterOp(held, [&](InboundNotices<8>& n) {
    if (held.release(k.b, [](const HeldIntro&) {}) > 0) n.changed(k.b);
  });
  expectCleared(got, 10);
}

TEST(IntroInboundCount, DeclineOrBlockReachesZero) {
  HeldIntros<32, 2> held;
  fill(held, 2);
  Key k = keyOf(11);
  auto got = afterOp(held, [&](InboundNotices<8>& n) {
    if (held.drop(k.b, [](const HeldIntro&) {}) > 0) n.changed(k.b);
  });
  expectCleared(got, 11);
}

TEST(IntroInboundCount, ExpiryReachesZeroEvenWhenMarkedInsideTheCallback) {
  HeldIntros<32, 2> held;
  Key k = keyOf(10);
  ASSERT_EQ(held.hold(k.b, dec(1, "a"), 1, nullptr, 0, 0, 0), HoldResult::Held);
  // Marked inside the callback, before the slot is freed: the count is read at write time,
  // so the notice still says 0, not the 1 a read inside the callback would see.
  auto got = afterOp(held, [&](InboundNotices<8>& n) {
    held.expire(100, 50, [&](const HeldIntro& h) { n.changed(h.pub_key); });
  });
  expectCleared(got, 10);
}

TEST(IntroInboundCount, IntroductionsOffReachesZeroForEverySender) {
  HeldIntros<32, 2> held;
  fill(held, 3);
  auto got = afterOp(held, [&](InboundNotices<8>& n) {
    held.dropAll([&](const HeldIntro& h) { n.changed(h.pub_key); });
  });
  ASSERT_EQ(got.size(), 3u);   // sender 10's two messages: one notice
  for (const Notice& x : got) EXPECT_EQ(x.held, 0);
}

TEST(IntroInboundCount, AReplacedSenderReachesZeroAndTheNewOneOne) {
  HeldIntros<2, 2> small;
  Key a = keyOf(1), b = keyOf(2), c = keyOf(3);
  ASSERT_EQ(small.hold(a.b, dec(1, "a"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(small.hold(b.b, dec(1, "b"), 2, nullptr, 0, 0, 2), HoldResult::Held);
  InboundNotices<8> notices;
  notices.setSignal(true);
  std::vector<Notice> got;
  auto write = [&](const uint8_t* key) {
    uint8_t f[kInboundMaxLen];
    got.push_back(parse(f, encodeInbound(f, sizeof(f), kCode, kSub, key, small.countFrom(key), "X", 1)));
    return true;
  };
  auto end = [&] { return true; };
  auto head = [&] { return true; };
  while (notices.pending()) notices.drain(small, head, write, end);
  got.clear();
  HeldIntro replaced;
  const HoldResult r = small.hold(c.b, dec(1, "c"), 3, nullptr, 0, 0, 3, &replaced);
  ASSERT_EQ(r, HoldResult::HeldReplaced);
  notices.changed(replaced.pub_key);
  if (holdChangesCount(r)) notices.changed(c.b);
  while (notices.pending()) notices.drain(small, head, write, end);
  ASSERT_EQ(got.size(), 2u);
  EXPECT_EQ(got[0].seed, 1); EXPECT_EQ(got[0].held, 0);
  EXPECT_EQ(got[1].seed, 3); EXPECT_EQ(got[1].held, 1);
}

TEST(IntroInboundCount, OnlyANewMessageChangesTheCount) {
  EXPECT_TRUE(holdChangesCount(HoldResult::Held));
  EXPECT_TRUE(holdChangesCount(HoldResult::HeldReplaced));
  EXPECT_FALSE(holdChangesCount(HoldResult::Duplicate));
  EXPECT_FALSE(holdChangesCount(HoldResult::RefusedFull));
  EXPECT_FALSE(holdChangesCount(HoldResult::Replay));
  EXPECT_FALSE(holdChangesCount(HoldResult::Invalid));
}

TEST(IntroInboundCount, ADuplicateRetryHoldsNothingNew) {
  HeldIntros<32, 2> held;
  Key k = keyOf(10);
  ASSERT_EQ(held.hold(k.b, dec(5, "hi"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  EXPECT_EQ(held.hold(k.b, dec(5, "hi"), 2, nullptr, 0, 0, 2), HoldResult::Duplicate);
  EXPECT_EQ(held.countFrom(k.b), 1u);
}

TEST(IntroInboundCount, ReleasingNothingReportsNothing) {
  HeldIntros<32, 2> held;
  Key k = keyOf(10);
  EXPECT_EQ(held.release(k.b, [](const HeldIntro&) {}), 0u)
      << "releaseHeldIntros sends a notice only when this is above 0";
}

// ---- On-device alert (task F3 #2495) -------------------------------------------------

TEST(IntroAlert, TheFirstMessageWaitingFromASenderAlerts) {
  EXPECT_TRUE(introAlertDue(HoldResult::Held, 0, 1));
  EXPECT_TRUE(introAlertDue(HoldResult::HeldReplaced, 0, 1));   // the newcomer that replaced someone
}

TEST(IntroAlert, ASecondMessageFromSomeoneAlreadyWaitingIsSilent) {
  EXPECT_FALSE(introAlertDue(HoldResult::Held, 1, 2));
}

TEST(IntroAlert, NothingThatHoldsNothingNewAlerts) {
  EXPECT_FALSE(introAlertDue(HoldResult::Duplicate, 0, 1));
  EXPECT_FALSE(introAlertDue(HoldResult::RefusedFull, 0, 0));
  EXPECT_FALSE(introAlertDue(HoldResult::Replay, 0, 1));
  EXPECT_FALSE(introAlertDue(HoldResult::Invalid, 0, 0));
}

TEST(IntroAlert, ASenderWhoseCountWentBackToZeroAlertsAgainOnItsNextMessage) {
  HeldIntros<32, 2> held;
  Key k = keyOf(10);
  size_t before = held.countFrom(k.b);
  HoldResult r = held.hold(k.b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  EXPECT_TRUE(introAlertDue(r, before, held.countFrom(k.b)));
  before = held.countFrom(k.b);
  r = held.hold(k.b, dec(2, "b"), 2, nullptr, 0, 0, 2);
  EXPECT_FALSE(introAlertDue(r, before, held.countFrom(k.b))) << "1 -> 2";
  held.drop(k.b, [](const HeldIntro&) {});                  // declined: 2 -> 0, silent
  before = held.countFrom(k.b);
  r = held.hold(k.b, dec(3, "c"), 3, nullptr, 0, 0, 3);
  EXPECT_TRUE(introAlertDue(r, before, held.countFrom(k.b))) << "0 -> 1 again";
}

TEST(IntroAlert, ReplacingTheSendersOwnOldestMessageDoesNotAlertAgain) {
  // Review finding 5: queue full, and this sender's one held message is the oldest. Its next
  // message replaces it (HeldReplaced), so the count stays 1 -> 1: no second alert.
  HeldIntros<2, 2> small;
  Key x = keyOf(1), y = keyOf(2);
  ASSERT_EQ(small.hold(x.b, dec(1, "x1"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(small.hold(y.b, dec(1, "y1"), 2, nullptr, 0, 0, 2), HoldResult::Held);
  const size_t before = small.countFrom(x.b);
  HeldIntro replaced;
  const HoldResult r = small.hold(x.b, dec(2, "x2"), 3, nullptr, 0, 0, 3, &replaced);
  ASSERT_EQ(r, HoldResult::HeldReplaced);
  ASSERT_EQ(memcmp(replaced.pub_key, x.b, PUB_KEY_SIZE), 0) << "it replaced its own message";
  EXPECT_FALSE(introAlertDue(r, before, small.countFrom(x.b)));
}

// ---- The popup text (task F3 #2495, review finding 7) ----------------------------------

namespace {
int sixPx(const char* s) { return (int)strlen(s) * 6; }   // a size-1 font: 6 px a character
}  // namespace

TEST(IntroAlertText, AWideScreenShowsTheFullLabelAndName) {
  char out[80];
  fitAlertText(out, sizeof(out), "Alice", 300, sixPx);
  EXPECT_STREQ(out, "Message request: Alice");
}

TEST(IntroAlertText, ALongNameIsCutWithDots) {
  char out[80];
  fitAlertText(out, sizeof(out), "Bartholomew-the-Third", 180, sixPx);   // 30 characters fit
  EXPECT_STREQ(out, "Message request: Bartholomew..");
  EXPECT_LE(sixPx(out), 180);
}

TEST(IntroAlertText, A128PixelScreenFallsBackToTheShortLabel) {
  char out[80];
  // A 128x64 OLED: 128 - 4*2 = 120 px, 20 characters. The long label leaves 3 for the name.
  fitAlertText(out, sizeof(out), "Bartholomew", 120, sixPx);
  EXPECT_STREQ(out, "Request: Bartholomew");
  EXPECT_LE(sixPx(out), 120);
}

TEST(IntroAlertText, AShortNameKeepsTheLongLabelWhenItFits) {
  char out[80];
  fitAlertText(out, sizeof(out), "Bo", 120, sixPx);   // "Message request: Bo" is 19
  EXPECT_STREQ(out, "Message request: Bo");
}

TEST(IntroAlertText, NothingFitsLeavesTheShortestFormForTheDisplayToClip) {
  char out[80];
  fitAlertText(out, sizeof(out), "Alice", 10, sixPx);
  EXPECT_STREQ(out, "Request: A..");
}

TEST(IntroAlertText, NoNameAndATinyBufferAreSafe) {
  char out[80];
  fitAlertText(out, sizeof(out), nullptr, 300, sixPx);
  EXPECT_STREQ(out, "Message request: ");
  char tiny[8];
  fitAlertText(tiny, sizeof(tiny), "Alice", 300, sixPx);
  EXPECT_EQ(strlen(tiny), 7u) << "snprintf truncates; never overflows";
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
