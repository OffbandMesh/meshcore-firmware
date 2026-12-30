// Native tests for the held-introduction queue (#2327 B2, Epic #2330).
//
// The rule under test that matters most: every way an entry leaves the queue other than
// delivery hands its ack back to be revoked, so a sender's "awaiting acceptance" never
// stands with nobody to end it (option (b), plan section 3a).

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <helpers/IntroHold.h>

using namespace offband::intro_dm;

namespace {

struct Key { uint8_t b[PUB_KEY_SIZE]; };
Key keyOf(uint8_t seed) { Key k; for (int i = 0; i < PUB_KEY_SIZE; i++) k.b[i] = (uint8_t)(seed + i); return k; }

Decoded dec(uint32_t ts, const char* text) {
  return Decoded{ts, 0, text, strlen(text)};
}

const uint8_t kPath[2] = {0xAB, 0xCD};

}  // namespace

TEST(IntroHold, HoldsAndReleasesOnAccept) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1);
  ASSERT_EQ(q.hold(a.b, dec(100, "hi"), 0x11111111u, kPath, 2, 2, 1000), HoldResult::Held);
  EXPECT_EQ(q.count(), 1u);
  std::vector<std::string> got;
  std::vector<uint32_t> acks;
  EXPECT_EQ(q.release(a.b, [&](const HeldIntro& h) {
    got.emplace_back(h.text, h.text_len); acks.push_back(h.ack);
    EXPECT_EQ(h.path_len, 2); EXPECT_EQ(h.path[0], 0xAB);
  }), 1u);
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0], "hi");
  EXPECT_EQ(acks[0], 0x11111111u);
  EXPECT_EQ(q.count(), 0u);
}

TEST(IntroHold, ReleaseDeliversOldestFirstAndOnlyThatSender) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1), b = keyOf(50);
  // Held in arrival order: an older timestamp after a newer one would be a replay.
  ASSERT_EQ(q.hold(a.b, dec(100, "first"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(q.hold(b.b, dec(150, "other"), 3, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(q.hold(a.b, dec(200, "second"), 2, nullptr, 0, 0, 1), HoldResult::Held);
  std::vector<std::string> got;
  q.release(a.b, [&](const HeldIntro& h) { got.emplace_back(h.text, h.text_len); });
  ASSERT_EQ(got.size(), 2u);
  EXPECT_EQ(got[0], "first");
  EXPECT_EQ(got[1], "second");
  EXPECT_EQ(q.count(), 1u) << "the other sender's message stays held";
}

TEST(IntroHold, ResendOfAHeldMessageIsADuplicateNotANewEntry) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1);
  q.hold(a.b, dec(100, "hi"), 7, nullptr, 0, 0, 1);
  q.hold(a.b, dec(101, "two"), 8, nullptr, 0, 0, 1);   // now at the per-sender cap
  EXPECT_EQ(q.hold(a.b, dec(100, "hi"), 7, nullptr, 0, 0, 2), HoldResult::Duplicate)
      << "a resend at the cap must re-send the held receipt, not be refused as full";
  EXPECT_EQ(q.count(), 2u);
}

TEST(IntroHold, PerSenderCapRefusesTheThird) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1);
  EXPECT_EQ(q.hold(a.b, dec(1, "a"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  EXPECT_EQ(q.hold(a.b, dec(2, "b"), 2, nullptr, 0, 0, 1), HoldResult::Held);
  EXPECT_EQ(q.hold(a.b, dec(3, "c"), 3, nullptr, 0, 0, 1), HoldResult::RefusedFull);
  EXPECT_EQ(q.countFrom(a.b), 2u);
}

TEST(IntroHold, FullQueueWithNobodyToTellRefusesTheNewest) {
  HeldIntros<2, 1> q;
  Key a = keyOf(1), b = keyOf(40), c = keyOf(80);
  q.hold(a.b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  q.hold(b.b, dec(1, "b"), 2, nullptr, 0, 0, 1);
  EXPECT_EQ(q.hold(c.b, dec(1, "c"), 3, nullptr, 0, 0, 1), HoldResult::RefusedFull)
      << "without an out-parameter a replaced sender could never be told, so nothing is replaced";
  EXPECT_EQ(q.countFrom(a.b), 1u);
  EXPECT_EQ(q.countFrom(b.b), 1u);
}

TEST(IntroHold, FullQueueReplacesTheOldestArrivalAndHandsItBack) {
  HeldIntros<3, 2> q;
  Key a = keyOf(1), b = keyOf(40), c = keyOf(80), d = keyOf(120);
  q.hold(b.b, dec(9, "b"), 2, nullptr, 0, 0, 20);
  q.hold(a.b, dec(1, "a"), 1, kPath, 2, 2, 10);   // arrived first, so the oldest
  q.hold(c.b, dec(5, "c"), 3, nullptr, 0, 0, 30);
  HeldIntro out;
  EXPECT_EQ(q.hold(d.b, dec(1, "d"), 4, nullptr, 0, 0, 40, &out), HoldResult::HeldReplaced);
  EXPECT_EQ(out.ack, 1u) << "the oldest by arrival, not by sender timestamp";
  EXPECT_EQ(out.path_len, 2) << "the replaced entry keeps its path so its revoke can be sent";
  EXPECT_EQ(q.countFrom(a.b), 0u);
  EXPECT_EQ(q.countFrom(d.b), 1u);
  EXPECT_EQ(q.count(), 3u);
}

TEST(IntroHold, ReplacingNeverHappensWhileThereIsRoom) {
  HeldIntros<3, 2> q;
  HeldIntro out;
  out.ack = 0xDEADBEEFu;
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, 1, &out);
  EXPECT_EQ(q.hold(keyOf(40).b, dec(1, "b"), 2, nullptr, 0, 0, 2, &out), HoldResult::Held);
  EXPECT_EQ(out.ack, 0xDEADBEEFu) << "the out-parameter is untouched when nothing is replaced";
}

TEST(IntroHold, PerSenderCapStillRefusesInAFullQueue) {
  HeldIntros<2, 1> q;
  Key a = keyOf(1), b = keyOf(40);
  q.hold(a.b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  q.hold(b.b, dec(1, "b"), 2, nullptr, 0, 0, 2);
  HeldIntro out;
  EXPECT_EQ(q.hold(b.b, dec(2, "b2"), 3, nullptr, 0, 0, 3, &out), HoldResult::RefusedFull)
      << "a sender at the cap can't push someone else out";
  EXPECT_EQ(q.countFrom(a.b), 1u);
}

TEST(IntroHold, AConferenceOfStrangersIsNeverTurnedAway) {
  HeldIntros<32, 2> q;
  int replaced = 0;
  for (int i = 0; i < 200; i++) {
    HeldIntro out;
    const HoldResult r = q.hold(keyOf((uint8_t)i).b, dec(1, "hi"), (uint32_t)(i + 1), nullptr, 0, 0,
                                (uint32_t)i, &out);
    ASSERT_TRUE(r == HoldResult::Held || r == HoldResult::HeldReplaced) << "stranger " << i;
    if (r == HoldResult::HeldReplaced) { EXPECT_EQ(out.ack, (uint32_t)(replaced + 1)); replaced++; }
  }
  EXPECT_EQ(q.count(), 32u);
  EXPECT_EQ(replaced, 200 - 32);
}

TEST(IntroHold, OlderTimestampFromTheSameSenderIsAReplay) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1);
  q.hold(a.b, dec(500, "new"), 1, nullptr, 0, 0, 1);
  EXPECT_EQ(q.hold(a.b, dec(400, "old"), 2, nullptr, 0, 0, 1), HoldResult::Replay);
  EXPECT_EQ(q.hold(a.b, dec(500, "same second, other text"), 3, nullptr, 0, 0, 1), HoldResult::Held)
      << "two messages in one second are not a replay";
}

TEST(IntroHold, DeclineDropsAndRevokesEveryHeldMessageFromThatSender) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1), b = keyOf(60);
  q.hold(a.b, dec(1, "a1"), 10, nullptr, 0, 0, 1);
  q.hold(a.b, dec(2, "a2"), 11, nullptr, 0, 0, 1);
  q.hold(b.b, dec(1, "b1"), 12, nullptr, 0, 0, 1);
  std::vector<uint32_t> revoked;
  EXPECT_EQ(q.drop(a.b, [&](const HeldIntro& h) { revoked.push_back(h.ack); }), 2u);
  EXPECT_EQ(revoked.size(), 2u);
  EXPECT_EQ(q.count(), 1u);
}

TEST(IntroHold, DropAllRevokesEverything) {
  HeldIntros<4, 2> q;
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  q.hold(keyOf(70).b, dec(1, "b"), 2, nullptr, 0, 0, 1);
  int n = 0;
  EXPECT_EQ(q.dropAll([&](const HeldIntro&) { n++; }), 2u);
  EXPECT_EQ(n, 2);
  EXPECT_EQ(q.count(), 0u);
}

TEST(IntroHold, ExpiresAtTheHoldTimeAndRevokes) {
  HeldIntros<4, 2> q;
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, 1000);
  int n = 0;
  EXPECT_EQ(q.expire(1000 + kDefaultHoldSecs - 1, kDefaultHoldSecs, [&](const HeldIntro&) { n++; }), 0u);
  EXPECT_EQ(q.expire(1000 + kDefaultHoldSecs, kDefaultHoldSecs, [&](const HeldIntro&) { n++; }), 1u);
  EXPECT_EQ(n, 1);
}

TEST(IntroHold, AClockThatWentBackwardsNeverExpiresTheQueue) {
  HeldIntros<4, 2> q;
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, 1795000000u);
  EXPECT_EQ(q.expire(1000u, kDefaultHoldSecs, [](const HeldIntro&) {}), 0u)
      << "an RTC correction after boot must not mass-revoke";
  EXPECT_EQ(q.count(), 1u);
}

TEST(IntroHold, RejectsBadArguments) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1);
  EXPECT_EQ(q.hold(nullptr, dec(1, "a"), 1, nullptr, 0, 0, 1), HoldResult::Invalid);
  EXPECT_EQ(q.hold(a.b, dec(1, "a"), 1, nullptr, 0, 2, 1), HoldResult::Invalid) << "path bytes with no path";
  EXPECT_EQ(q.hold(a.b, dec(1, "a"), 1, kPath, 0, MAX_PATH_SIZE + 1, 1), HoldResult::Invalid);
  const std::string over(kMaxHeldText + 1, 'x');
  Decoded big{1, 0, over.data(), over.size()};
  EXPECT_EQ(q.hold(a.b, big, 1, nullptr, 0, 0, 1), HoldResult::Invalid);
  EXPECT_EQ(q.count(), 0u);
}

// E1: a held message is now an ordinary TXT_MSG, so it holds the full MAX_TEXT_LEN.
TEST(IntroHold, HoldsAFullLengthMessage) {
  HeldIntros<4, 2> q;
  const std::string full(kMaxHeldText, 'y');
  Decoded d{7, 0, full.data(), full.size()};
  ASSERT_EQ(q.hold(keyOf(1).b, d, 1, nullptr, 0, 0, 1), HoldResult::Held);
  q.release(keyOf(1).b, [&](const HeldIntro& h) {
    EXPECT_EQ(std::string(h.text, h.text_len), full);
  });
}

TEST(IntroHold, ReleaseOfAnUnknownSenderDeliversNothing) {
  HeldIntros<4, 2> q;
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  EXPECT_EQ(q.release(keyOf(99).b, [](const HeldIntro&) { FAIL(); }), 0u);
  EXPECT_EQ(q.count(), 1u);
}

// A client that connects after a hold is offered each held sender once, not once per message.
TEST(IntroHold, ForEachSenderVisitsEachDistinctSenderOnce) {
  HeldIntros<4, 2> q;
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  q.hold(keyOf(1).b, dec(2, "b"), 2, nullptr, 0, 0, 1);
  q.hold(keyOf(2).b, dec(1, "c"), 3, nullptr, 0, 0, 1);
  std::vector<uint8_t> seen;
  EXPECT_EQ(q.forEachSender([&](const uint8_t* k) { seen.push_back(k[0]); }), 2u);
  ASSERT_EQ(seen.size(), 2u);
  EXPECT_EQ(seen[0], keyOf(1).b[0]);
  EXPECT_EQ(seen[1], keyOf(2).b[0]);
}

TEST(IntroHold, ForEachSenderOnAnEmptyQueueVisitsNothing) {
  HeldIntros<4, 2> q;
  EXPECT_EQ(q.forEachSender([](const uint8_t*) { FAIL(); }), 0u);
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  q.release(keyOf(1).b, [](const HeldIntro&) {});
  EXPECT_EQ(q.forEachSender([](const uint8_t*) { FAIL(); }), 0u) << "a released sender is not offered";
}

// The hold clock must not fall back to zero when the 32-bit millisecond counter wraps.
TEST(UptimeSecs, CountsOnAcrossTheMillisWrap) {
  UptimeSecs c;
  const uint32_t before = 0xFFFFFFFFu - 1500u;   // 1.5 s before the wrap
  const uint32_t start = c.update(before);
  const uint32_t after = c.update(2500u);         // 4.0 s later, after the wrap
  EXPECT_EQ(after - start, 4u);
  EXPECT_GT(after, start) << "a wrapped clock must not read as time going backwards";
}

TEST(UptimeSecs, KeepsTheSubSecondRemainder) {
  UptimeSecs c;
  EXPECT_EQ(c.update(0), 0u);
  EXPECT_EQ(c.update(600), 0u);
  EXPECT_EQ(c.update(1200), 1u) << "600 + 600 ms is a whole second";
  EXPECT_EQ(c.update(1200), 1u) << "no time, no change";
}

TEST(UptimeSecs, ExpiryAcrossTheWrapFiresOnTime) {
  HeldIntros<4, 2> q;
  UptimeSecs c;
  const uint32_t t0 = 0xFFFFFFFFu - 10000u;       // held 10 s before the wrap
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, c.update(t0));
  size_t revoked = 0;
  EXPECT_EQ(q.expire(c.update(t0 + 15000u), 20, [&](const HeldIntro&) { revoked++; }), 0u);
  EXPECT_EQ(q.expire(c.update(t0 + 25000u), 20, [&](const HeldIntro&) { revoked++; }), 1u);
  EXPECT_EQ(revoked, 1u);
}

// ---- E2 (#2483): a retry of a held message, and the verified pending senders --------

TEST(IntroHold, ALaterAttemptOfTheSameMessageIsHeldOnceWithItsNewAck) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1);
  ASSERT_EQ(q.hold(a.b, dec(100, "hi"), 0xAAAA0000u, nullptr, 0, 0, 1), HoldResult::Held);
  // Same timestamp and text, different ACK (the attempt bits are in the flags it covers).
  EXPECT_EQ(q.hold(a.b, dec(100, "hi"), 0xBBBB0000u, nullptr, 0, 0, 2), HoldResult::Duplicate);
  EXPECT_EQ(q.count(), 1u);
  q.release(a.b, [](const HeldIntro& h) { EXPECT_EQ(h.ack, 0xBBBB0000u) << "the newest attempt's ACK"; });
}

TEST(IntroHold, SameTimestampDifferentTextIsNotADuplicate) {
  HeldIntros<4, 2> q;
  Key a = keyOf(1);
  q.hold(a.b, dec(100, "hi"), 1, nullptr, 0, 0, 1);
  EXPECT_EQ(q.hold(a.b, dec(100, "ho"), 2, nullptr, 0, 0, 1), HoldResult::Held);
  EXPECT_EQ(q.count(), 2u);
}

TEST(PendingSenders, NoteNewerStaleAndName) {
  PendingSenders<4> p;
  Key a = keyOf(1);
  EXPECT_EQ(p.note(a.b, "Alice", 5, 100), NoteResult::New);
  EXPECT_EQ(p.note(a.b, "Alice", 5, 100), NoteResult::Stale) << "same tag: a replay";
  EXPECT_EQ(p.note(a.b, "Alice", 5, 99), NoteResult::Stale) << "older tag";
  EXPECT_EQ(p.note(a.b, "Alicia", 6, 101), NoteResult::Newer);
  ASSERT_NE(p.get(a.b), nullptr);
  EXPECT_STREQ(p.get(a.b)->name, "Alicia");
  EXPECT_EQ(p.count(), 1u);
}

TEST(PendingSenders, NameIsCutTo31AndTerminated) {
  PendingSenders<4> p;
  const std::string long_name(40, 'n');
  p.note(keyOf(1).b, long_name.data(), long_name.size(), 1);
  EXPECT_EQ(strlen(p.get(keyOf(1).b)->name), kMaxNameLen);
}

TEST(PendingSenders, AFullListForgetsOneAndKeepsTakingNewOnes) {
  PendingSenders<3> p;
  for (uint8_t i = 1; i <= 3; i++) EXPECT_EQ(p.note(keyOf(i).b, "x", 1, 1), NoteResult::New);
  EXPECT_EQ(p.note(keyOf(9).b, "x", 1, 1), NoteResult::New);
  EXPECT_EQ(p.count(), 3u);
  EXPECT_EQ(p.get(keyOf(1).b), nullptr) << "the first filled went first";
  EXPECT_NE(p.get(keyOf(9).b), nullptr);
}

TEST(PendingSenders, ReplyAtMostOncePerKeyPerMinute) {
  PendingSenders<4> p;
  Key a = keyOf(1), b = keyOf(2);
  p.note(a.b, "a", 1, 1);
  p.note(b.b, "b", 1, 1);
  EXPECT_TRUE(p.replyDue(a.b, 1000));
  EXPECT_FALSE(p.replyDue(a.b, 1000 + kReplyGapMs - 1));
  EXPECT_TRUE(p.replyDue(b.b, 1000)) << "per key";
  EXPECT_TRUE(p.replyDue(a.b, 1000 + kReplyGapMs));
  EXPECT_FALSE(p.replyDue(keyOf(7).b, 0)) << "never to a key that isn't pending";
}

TEST(PendingSenders, ReplyPacingSurvivesTheMillisWrap) {
  PendingSenders<4> p;
  Key a = keyOf(1);
  p.note(a.b, "a", 1, 1);
  EXPECT_TRUE(p.replyDue(a.b, 0xFFFFFF00u));
  EXPECT_FALSE(p.replyDue(a.b, 0x00000010u)) << "0x110 ms later, across the wrap";
}

TEST(PendingSenders, ForgetAndMatchByHash) {
  PendingSenders<4> p;
  Key a = keyOf(5), b = keyOf(6);
  p.note(a.b, "a", 1, 1);
  p.note(b.b, "b", 1, 1);
  int seen = 0;
  EXPECT_FALSE(p.forEachMatching(5, [&](const PendingSender& s) { seen++; EXPECT_EQ(s.pub_key[0], 5); return false; }));
  EXPECT_EQ(seen, 1);
  EXPECT_TRUE(p.forEachMatching(6, [](const PendingSender&) { return true; }));
  EXPECT_TRUE(p.forget(a.b));
  EXPECT_FALSE(p.forget(a.b));
  EXPECT_FALSE(p.forEachMatching(5, [](const PendingSender&) { return true; }));
}

TEST(PendingSenders, RejectsBadArguments) {
  PendingSenders<4> p;
  EXPECT_EQ(p.note(nullptr, "a", 1, 1), NoteResult::Invalid);
  EXPECT_EQ(p.note(keyOf(1).b, nullptr, 3, 1), NoteResult::Invalid);
  EXPECT_EQ(p.count(), 0u);
}

// ---- Holding turned off for a board: HeldIntros<0> (#2557) --------------------------
//
// Owner decision 2026-12-27: off on the Heltec V2 companions, where the 7,808-byte queue
// does not fit dram0_0_seg.
//
// Two things are under test here. The specialization stores nothing, carries no slot, and
// never accepts an introduction. And `kHoldingEnabled`, the compile-time flag the receive
// path reads, agrees with the configured size -- that flag is what makes such a board
// decline a stranger's introduction at the DMK1 gate, the way a node with `dm.intro off`
// already does, instead of answering every inbound packet on the radio.

TEST(IntroHoldOff, RefusesEveryIntroductionAndStoresNone) {
  HeldIntros<0, 2> q;
  Key a = keyOf(1);
  // Positive: a perfectly valid introduction is refused rather than accepted. On a board
  // built this way the receive path declines at the DMK1 gate and hold() is not reached
  // from the air, so this is the belt-and-braces answer for a caller that reaches it
  // anyway -- NOT a receipt the sender sees. The gate is why nothing is transmitted.
  EXPECT_EQ(q.hold(a.b, dec(100, "hi"), 0x11111111u, kPath, 2, 2, 1000), HoldResult::RefusedFull);
  // Never Held, and never stored under any result.
  EXPECT_NE(q.hold(a.b, dec(101, "hi"), 0x11111112u, kPath, 2, 2, 1001), HoldResult::Held);
  EXPECT_EQ(q.count(), 0u);
  EXPECT_EQ(q.countFrom(a.b), 0u);
}

TEST(IntroHoldOff, RefusalIsStableAndNeverReportsAReplacedSender) {
  HeldIntros<0, 2> q;
  Key a = keyOf(1), b = keyOf(2);
  HeldIntro replaced;
  memset(&replaced, 0xEE, sizeof(replaced));
  // Nothing was ever queued, so there is no older sender to revoke: `replaced` must be
  // left untouched. A caller that revoked a zeroed or garbage entry would send a revoke
  // to a bogus key.
  EXPECT_EQ(q.hold(a.b, dec(100, "one"), 0x1u, kPath, 2, 2, 1000, &replaced), HoldResult::RefusedFull);
  EXPECT_EQ(q.hold(b.b, dec(101, "two"), 0x2u, kPath, 2, 2, 1001, &replaced), HoldResult::RefusedFull);
  EXPECT_EQ(replaced.pub_key[0], 0xEE) << "hold() must not write *replaced when nothing was queued";
  EXPECT_NE(q.hold(a.b, dec(102, "three"), 0x3u, kPath, 2, 2, 1002), HoldResult::HeldReplaced);
}

TEST(IntroHoldOff, StillRejectsBadArgumentsRatherThanMaskingThemAsRefused) {
  HeldIntros<0, 2> q;
  Key a = keyOf(1);
  char too_long[kMaxHeldText + 2];
  memset(too_long, 'x', sizeof(too_long));
  too_long[sizeof(too_long) - 1] = '\0';
  // Negative: a caller bug must still surface as Invalid. If "off" answered RefusedFull to
  // everything, a malformed introduction would be revoked as though it were well-formed
  // and the bug would never show up.
  EXPECT_EQ(q.hold(nullptr, dec(100, "hi"), 0x1u, kPath, 2, 2, 1000), HoldResult::Invalid);
  EXPECT_EQ(q.hold(a.b, dec(100, too_long), 0x1u, kPath, 2, 2, 1000), HoldResult::Invalid);
  // The case that caught a real defect: the first version of this specialization dropped
  // the primary template's null-path check, so a non-zero path length with no path read as
  // RefusedFull. The primary template's own RejectsBadArguments covers this; the off path
  // did not, which is exactly why it slipped through. Keep both in step.
  EXPECT_EQ(q.hold(a.b, dec(100, "hi"), 0x1u, nullptr, 0, 2, 1000), HoldResult::Invalid)
      << "path bytes with no path";
  EXPECT_EQ(q.hold(a.b, dec(100, "hi"), 0x1u, kPath, 2, MAX_PATH_SIZE + 1, 1000), HoldResult::Invalid);
}

TEST(IntroHoldOff, EveryDrainingOperationIsANoOpAndRevokesNobody) {
  HeldIntros<0, 2> q;
  Key a = keyOf(1);
  int revoked = 0, delivered = 0, senders = 0;
  // None of these may invoke their callback: each callback is what sends a receipt, so a
  // spurious call would put a revoke or a delivery on the air for a message that never was.
  EXPECT_EQ(q.release(a.b, [&](const HeldIntro&) { delivered++; }), 0u);
  EXPECT_EQ(q.drop(a.b, [&](const HeldIntro&) { revoked++; }), 0u);
  EXPECT_EQ(q.dropAll([&](const HeldIntro&) { revoked++; }), 0u);
  EXPECT_EQ(q.expire(100000, kDefaultHoldSecs, [&](const HeldIntro&) { revoked++; }), 0u);
  EXPECT_EQ(q.forEachSender([&](const uint8_t*) { senders++; }), 0u);
  EXPECT_EQ(revoked, 0);
  EXPECT_EQ(delivered, 0);
  EXPECT_EQ(senders, 0);
  q.clear();   // must not crash on an empty specialization
  EXPECT_EQ(q.count(), 0u);
}

TEST(IntroHoldOff, CarriesNoSlot) {
  // The whole point of the specialization. A `_slots[N ? N : 1]` dummy would make this
  // 244 bytes and quietly give back 244 bytes less than the board needs. Not zero bytes --
  // C++ gives an empty class size 1 -- so assert "no slot", which is the claim that
  // matters, rather than a zero the language cannot deliver.
  EXPECT_LT(sizeof(HeldIntros<0, 2>), sizeof(HeldIntro))
      << "HeldIntros<0> must not carry a slot";
  EXPECT_LE(sizeof(HeldIntros<0, 2>), 4u);
  // And the on state is still the size the measurement on #2557 was taken against.
  EXPECT_EQ(sizeof(HeldIntros<32, 2>), 32u * sizeof(HeldIntro));
}

TEST(IntroHoldOff, TheGateFlagAgreesWithTheConfiguredSize) {
  // kHoldingEnabled is what MyMesh.cpp's receive path reads to decide whether to accept an
  // introduction at all. If it ever disagreed with OFFBAND_INTRO_HELD, a board would either
  // accept introductions it cannot hold or refuse ones it can. The native suite builds with
  // the default size, so holding is on here.
  EXPECT_EQ(kHoldingEnabled, OFFBAND_INTRO_HELD > 0);
  EXPECT_TRUE(kHoldingEnabled) << "the native suite builds with the default size";
}

TEST(IntroHoldOff, DefaultPerSenderInstantiates) {
  // Every other test here writes HeldIntros<0, 2> explicitly. A board writes
  // HeldIntros<0> and takes PerSender from OFFBAND_INTRO_PER_SENDER, so instantiate that
  // form too -- the static_assert in the specialization fires at instantiation, and this
  // is the only test that would catch it rejecting the real default.
  HeldIntros<0> q;
  Key a = keyOf(7);
  EXPECT_EQ(q.count(), 0u);
  EXPECT_EQ(q.hold(a.b, dec(100, "hi"), 0x1u, kPath, 2, 2, 1000), HoldResult::RefusedFull);
}

// ---- Epic Z (#2633), Z0 (#2722): requests on the recipient's own screen ----------------

TEST(IntroRequests, NameFallbackIsIntroAndTheKeysFirstThreeBytes) {
  const uint8_t key[PUB_KEY_SIZE] = {0x3F, 0xA9, 0x1C, 0x07};
  char out[kMaxNameLen + 1];
  introRequestName(out, sizeof out, key);
  EXPECT_STREQ(out, "intro-3FA91C");
  char small[7];
  introRequestName(small, sizeof small, key);
  EXPECT_STREQ(small, "intro-");
}

TEST(IntroRequests, ListsEachHeldSenderOnceWithNameAndCount) {
  HeldIntros<8, 4> q;
  PendingSenders<8> p;
  Key a = keyOf(10), b = keyOf(40);
  ASSERT_EQ(p.note(a.b, "Wren", 4, 1), NoteResult::New);   // b's pending entry is gone
  ASSERT_EQ(q.hold(a.b, dec(100, "one"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(q.hold(b.b, dec(110, "hey"), 2, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(q.hold(a.b, dec(120, "two"), 3, nullptr, 0, 0, 1), HoldResult::Held);

  IntroRequest r[4];
  ASSERT_EQ(introRequests(q, p, r, 4), 2u);
  EXPECT_EQ(memcmp(r[0].pub_key, a.b, PUB_KEY_SIZE), 0);
  EXPECT_STREQ(r[0].name, "Wren");
  EXPECT_EQ(r[0].held, 2);
  EXPECT_EQ(memcmp(r[1].pub_key, b.b, PUB_KEY_SIZE), 0);
  char want[kMaxNameLen + 1];
  introRequestName(want, sizeof want, b.b);
  EXPECT_STREQ(r[1].name, want);
  EXPECT_EQ(r[1].held, 1);
}

TEST(IntroRequests, APendingSenderWithNothingHeldIsNotARequest) {
  HeldIntros<4, 2> q;
  PendingSenders<4> p;
  Key a = keyOf(10);
  ASSERT_EQ(p.note(a.b, "Wren", 4, 1), NoteResult::New);
  IntroRequest r[2];
  EXPECT_EQ(introRequests(q, p, r, 2), 0u);
}

TEST(IntroRequests, AFullLengthNameIsKeptWhole) {
  HeldIntros<4, 2> q;
  PendingSenders<4> p;
  Key a = keyOf(10);
  const char* longest = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcde";   // 31 bytes
  ASSERT_EQ(strlen(longest), kMaxNameLen);
  ASSERT_EQ(p.note(a.b, longest, kMaxNameLen, 1), NoteResult::New);
  ASSERT_EQ(q.hold(a.b, dec(100, "x"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  IntroRequest r[1];
  ASSERT_EQ(introRequests(q, p, r, 1), 1u);
  EXPECT_STREQ(r[0].name, longest);
}

TEST(IntroRequests, StopsAtMax) {
  HeldIntros<8, 2> q;
  PendingSenders<8> p;
  for (uint8_t s = 0; s < 3; s++) {
    Key k = keyOf(uint8_t(10 + 40 * s));
    ASSERT_EQ(q.hold(k.b, dec(100 + s, "x"), s + 1u, nullptr, 0, 0, 1), HoldResult::Held);
  }
  IntroRequest r[2];
  EXPECT_EQ(introRequests(q, p, r, 2), 2u);
  EXPECT_EQ(introRequests(q, p, r, 0), 0u);
}

TEST(IntroRequests, NoneWhenHoldingIsCompiledOut) {
  HeldIntros<0> q;
  PendingSenders<4> p;
  Key a = keyOf(10);
  ASSERT_EQ(p.note(a.b, "Wren", 4, 1), NoteResult::New);
  IntroRequest r[2];
  EXPECT_EQ(introRequests(q, p, r, 2), 0u);
}

TEST(IntroRequests, DeclineDropsEveryHeldMessageAndForgetsTheSender) {
  HeldIntros<8, 4> q;
  PendingSenders<8> p;
  Key a = keyOf(10), b = keyOf(40);
  ASSERT_EQ(p.note(a.b, "Wren", 4, 1), NoteResult::New);
  ASSERT_EQ(q.hold(a.b, dec(100, "one"), 0xA1u, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(q.hold(b.b, dec(110, "hey"), 0xB1u, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(q.hold(a.b, dec(120, "two"), 0xA2u, nullptr, 0, 0, 1), HoldResult::Held);

  std::vector<uint32_t> revoked;
  EXPECT_EQ(declineSender(q, p, a.b, [&](const HeldIntro& h) { revoked.push_back(h.ack); }), 2u);
  ASSERT_EQ(revoked.size(), 2u);
  EXPECT_NE(std::find(revoked.begin(), revoked.end(), 0xA1u), revoked.end());
  EXPECT_NE(std::find(revoked.begin(), revoked.end(), 0xA2u), revoked.end());
  EXPECT_EQ(q.countFrom(a.b), 0u);
  EXPECT_EQ(p.get(a.b), nullptr);
  EXPECT_EQ(q.countFrom(b.b), 1u);   // someone else's request is untouched
}

TEST(IntroRequests, DecliningAPendingOnlySenderStillForgetsThem) {
  // The client's 0x22 always forgets the sender, held or not; the shared body keeps that.
  HeldIntros<4, 2> q;
  PendingSenders<4> p;
  Key a = keyOf(10);
  ASSERT_EQ(p.note(a.b, "Wren", 4, 1), NoteResult::New);
  int calls = 0;
  EXPECT_EQ(declineSender(q, p, a.b, [&](const HeldIntro&) { calls++; }), 0u);
  EXPECT_EQ(calls, 0);
  EXPECT_EQ(p.get(a.b), nullptr);
}

TEST(IntroRequests, DecliningAStrangerChangesNothing) {
  HeldIntros<4, 2> q;
  PendingSenders<4> p;
  Key a = keyOf(10), z = keyOf(90);
  ASSERT_EQ(p.note(a.b, "Wren", 4, 1), NoteResult::New);
  ASSERT_EQ(q.hold(a.b, dec(100, "one"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  int calls = 0;
  EXPECT_EQ(declineSender(q, p, z.b, [&](const HeldIntro&) { calls++; }), 0u);
  EXPECT_EQ(calls, 0);
  EXPECT_NE(p.get(a.b), nullptr);
  EXPECT_EQ(q.countFrom(a.b), 1u);
}

TEST(IntroRequests, DeclineAtZeroSlotsForgetsThePendingEntry) {
  HeldIntros<0> q;
  PendingSenders<4> p;
  Key a = keyOf(10);
  ASSERT_EQ(p.note(a.b, "Wren", 4, 1), NoteResult::New);
  EXPECT_EQ(declineSender(q, p, a.b, [](const HeldIntro&) {}), 0u);
  EXPECT_EQ(p.get(a.b), nullptr);
}

// ---- #2870 (Z5a): one name, one add-and-release sequence ------------------------------

TEST(IntroSenderName, TheSignedNameWins) {
  const uint8_t key[PUB_KEY_SIZE] = {0x3F, 0xA9, 0x1C};
  char out[kMaxNameLen + 1];
  introSenderName(out, sizeof out, key, "Wren");
  EXPECT_STREQ(out, "Wren");
}

TEST(IntroSenderName, NoSignedNameFallsBackToTheKeyPrefix) {
  const uint8_t key[PUB_KEY_SIZE] = {0x3F, 0xA9, 0x1C};
  char out[kMaxNameLen + 1];
  introSenderName(out, sizeof out, key, nullptr);
  EXPECT_STREQ(out, "intro-3FA91C");
  introSenderName(out, sizeof out, key, "");
  EXPECT_STREQ(out, "intro-3FA91C") << "an empty signed name is no name";
}

TEST(IntroSenderName, CutsToTheBufferAndDoesNothingAtZero) {
  const uint8_t key[PUB_KEY_SIZE] = {0x3F, 0xA9, 0x1C};
  char small[4];
  introSenderName(small, sizeof small, key, "Wrenfield");
  EXPECT_STREQ(small, "Wre");
  char untouched[2] = {'x', 0};
  introSenderName(untouched, 0, key, "Wren");
  EXPECT_EQ(untouched[0], 'x');
}

// The GUI's request list and MyMesh's introContactFor (the contact, the client's 0x23 list,
// the alert) both name a sender through introSenderName. A list that named it any other
// way would make the two screens disagree; this fails if it does.
TEST(IntroSenderName, TheGuiListNamesASenderAsTheClientDoes) {
  HeldIntros<8, 4> q;
  PendingSenders<8> p;
  Key a = keyOf(10), b = keyOf(40);
  ASSERT_EQ(p.note(a.b, "Wren", 4, 1), NoteResult::New);   // b's pending entry is gone
  ASSERT_EQ(q.hold(a.b, dec(100, "one"), 1, nullptr, 0, 0, 1), HoldResult::Held);
  ASSERT_EQ(q.hold(b.b, dec(110, "hey"), 2, nullptr, 0, 0, 1), HoldResult::Held);
  IntroRequest r[2];
  ASSERT_EQ(introRequests(q, p, r, 2), 2u);
  for (const IntroRequest& req : r) {
    const auto* pend = p.get(req.pub_key);
    char client[kMaxNameLen + 1];   // what introContactFor writes into ContactInfo::name
    introSenderName(client, sizeof client, req.pub_key, pend ? pend->name : nullptr);
    EXPECT_STREQ(req.name, client);
  }
}

// A stand-in for MyMesh's Ops, recording each step in order.
struct FakeAddOps {
  struct Contact { int id; };
  bool accepts = true, stored = true, is_connected = true;
  Contact contact{7};
  std::string log;
  bool add() { log += "add "; return accepts; }
  void markDirty() { log += "dirty "; }
  const Contact* find() { log += "find "; return stored ? &contact : nullptr; }
  void replyOk() { log += "ok "; }
  bool connected() { return is_connected; }
  void push(const Contact& c) { log += "push" + std::to_string(c.id) + " "; }
  void release(const Contact& c) { log += "release" + std::to_string(c.id) + " "; }
};

TEST(AddAndRelease, AnAddOnTheRadioPushesTheContactThenReleases) {
  // The `auto` path and the GUI's Accept. Fails if either stops pushing the new contact
  // to the client, or stops releasing what was held, or releases first.
  FakeAddOps ops;
  EXPECT_TRUE(addAndRelease(ops, AddReply::PushContact));
  EXPECT_EQ(ops.log, "add dirty find push7 release7 ");
}

TEST(AddAndRelease, NoClientConnectedStillReleases) {
  FakeAddOps ops;
  ops.is_connected = false;
  EXPECT_TRUE(addAndRelease(ops, AddReply::PushContact));
  EXPECT_EQ(ops.log, "add dirty find release7 ");
}

TEST(AddAndRelease, TheClientsAddGetsItsOkBeforeTheRelease) {
  FakeAddOps ops;
  EXPECT_TRUE(addAndRelease(ops, AddReply::Ok));
  EXPECT_EQ(ops.log, "add dirty find ok release7 ") << "the client's add is answered, never pushed";
}

TEST(AddAndRelease, ARefusedAddDoesNothingElse) {
  FakeAddOps ops;
  ops.accepts = false;
  EXPECT_FALSE(addAndRelease(ops, AddReply::PushContact));
  EXPECT_EQ(ops.log, "add ") << "the hold stays until it expires";
}

TEST(AddAndRelease, AContactNotFoundAfterTheAddIsNeitherPushedNorReleased) {
  FakeAddOps ops;
  ops.stored = false;
  EXPECT_TRUE(addAndRelease(ops, AddReply::PushContact));
  EXPECT_EQ(ops.log, "add dirty find ");
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
