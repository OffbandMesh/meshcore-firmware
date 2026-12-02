// Native tests for the held-introduction queue (#2327 B2, Epic #2330).
//
// The rule under test that matters most: every way an entry leaves the queue other than
// delivery hands its ack back to be revoked, so a sender's "awaiting acceptance" never
// stands with nobody to end it (option (b), plan section 3a).

#include <gtest/gtest.h>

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

TEST(IntroHold, FullQueueRefusesTheNewestAndNeverEvicts) {
  HeldIntros<2, 1> q;
  Key a = keyOf(1), b = keyOf(40), c = keyOf(80);
  q.hold(a.b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  q.hold(b.b, dec(1, "b"), 2, nullptr, 0, 0, 1);
  EXPECT_EQ(q.hold(c.b, dec(1, "c"), 3, nullptr, 0, 0, 1), HoldResult::RefusedFull);
  EXPECT_EQ(q.countFrom(a.b), 1u) << "the oldest is not evicted";
  EXPECT_EQ(q.countFrom(b.b), 1u);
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
  Decoded big{1, 0, "x", kMaxIntroText + 1};
  EXPECT_EQ(q.hold(a.b, big, 1, nullptr, 0, 0, 1), HoldResult::Invalid);
  EXPECT_EQ(q.count(), 0u);
}

TEST(IntroHold, ReleaseOfAnUnknownSenderDeliversNothing) {
  HeldIntros<4, 2> q;
  q.hold(keyOf(1).b, dec(1, "a"), 1, nullptr, 0, 0, 1);
  EXPECT_EQ(q.release(keyOf(99).b, [](const HeldIntro&) { FAIL(); }), 0u);
  EXPECT_EQ(q.count(), 1u);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
