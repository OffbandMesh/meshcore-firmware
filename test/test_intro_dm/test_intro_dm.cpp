// Native tests for the parts of the single-key DM codec that need no signatures (#2334,
// Feature #2327): the held TXT_MSG reader and its ACK input, the receipt masks, and the
// proven set. The DMK1/DMR1 format, which is signed, is tested with real Ed25519 in
// test/test_intro_dmk. Each rule has a positive and a negative case.
//
// #2483 E4: the original introduction format (sub-type 0x1F carrying up to 130 characters
// of text) and its tests are gone. It was never in a release; DMK1 replaced it.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>

#include <helpers/IntroDm.h>

using namespace offband::intro_dm;

namespace {

// What BaseChatMesh::composeMsgPacket hashes for a plain DM of attempt <= 3
// (BaseChatMesh.cpp:470-476): timestamp(4) + (attempt & 3) + text, no terminator.
std::string plainAckInput(uint32_t ts, uint8_t attempt, const std::string& text) {
  std::string s(4, '\0');
  memcpy(&s[0], &ts, 4);
  s.push_back((char)(attempt & 3));
  s += text;
  return s;
}

}  // namespace

// A TXT_MSG plaintext as BaseChatMesh::composeMsgPacket lays it out, block-padded.
std::string heldTxt(uint32_t ts, uint8_t attempt, const std::string& text) {
  std::string s = plainAckInput(ts, attempt, text);
  s.append(16 - (s.size() % 16), '\0');
  return s;
}

// The held message's ACK must be the one the sender's ordinary DM expects, at every
// attempt, or accepting it would never show as delivered (K10).
TEST(IntroDm, AckInputMatchesThePlainDmForTheSameAttempt) {
  const std::string text = "meet at the north gate";
  for (uint8_t attempt = 0; attempt <= 3; attempt++) {
    const std::string pt = heldTxt(0xCAFEF00Du, attempt, text);
    Decoded d{};
    ASSERT_TRUE(readTxt((const uint8_t*)pt.data(), pt.size(), d));
    uint8_t ack[kMaxTxtAckInput] = {};
    size_t n = ackInput(ack, sizeof(ack), d);
    EXPECT_EQ(std::string((const char*)ack, n), plainAckInput(0xCAFEF00Du, attempt, text)) << (int)attempt;
  }
}

TEST(IntroDm, AckInputRefusesShortBuffer) {
  const std::string pt = heldTxt(7, 0, "abc");
  Decoded d{};
  ASSERT_TRUE(readTxt((const uint8_t*)pt.data(), pt.size(), d));
  uint8_t ack[7] = {};
  EXPECT_EQ(ackInput(ack, sizeof(ack), d), 0u);
}

TEST(IntroDm, ReceiptValuesAreDistinctAndRoundTrip) {
  for (uint32_t ack : {0u, 1u, 0xDEADBEEFu, 0xFFFFFFFFu, kHeldMask, kRevokedMask}) {
    EXPECT_NE(heldAck(ack), ack);
    EXPECT_NE(revokedAck(ack), ack);
    EXPECT_NE(heldAck(ack), revokedAck(ack));
    EXPECT_EQ(classify(heldAck(ack), ack), Receipt::Held);
    EXPECT_EQ(classify(revokedAck(ack), ack), Receipt::Revoked);
    EXPECT_EQ(classify(ack, ack), Receipt::None) << "the plain ACK is delivery, not a receipt";
  }
}

TEST(IntroDm, AReceiptForAnotherMessageDoesNotMatch) {
  EXPECT_EQ(classify(heldAck(0x1111u), 0x2222u), Receipt::None);
  EXPECT_EQ(classify(revokedAck(0x1111u), 0x2222u), Receipt::None);
}

TEST(IntroDm, MatchAckNamesEachReplyToItsOwnMessage) {
  const uint32_t ack = 0xDEADBEEFu;
  EXPECT_EQ(matchAck(ack, ack), AckMatch::Delivered);
  EXPECT_EQ(matchAck(heldAck(ack), ack), AckMatch::Held);
  EXPECT_EQ(matchAck(revokedAck(ack), ack), AckMatch::Revoked);
}

TEST(IntroDm, MatchAckIgnoresOtherMessagesAndEmptySlots) {
  EXPECT_EQ(matchAck(0x1111u, 0x2222u), AckMatch::None);
  EXPECT_EQ(matchAck(heldAck(0x1111u), 0x2222u), AckMatch::None);
  EXPECT_EQ(matchAck(0u, 0u), AckMatch::None) << "a free slot (ack 0) must never match";
  EXPECT_EQ(matchAck(kHeldMask, 0u), AckMatch::None) << "heldAck(0) must not match a free slot";
}

TEST(IntroDm, ProvenSetRemembersAndRingsOverTheOldest) {
  ProvenSet<2> p;
  uint8_t a[PUB_KEY_SIZE] = {1}, b[PUB_KEY_SIZE] = {2}, c[PUB_KEY_SIZE] = {3};
  EXPECT_FALSE(p.contains(a));
  p.add(a); p.add(b);
  EXPECT_TRUE(p.contains(a));
  EXPECT_TRUE(p.contains(b));
  p.add(a);                       // already there: no new slot used
  EXPECT_EQ(p.size(), 2u);
  p.add(c);                       // full: overwrites the oldest, a
  EXPECT_FALSE(p.contains(a));
  EXPECT_TRUE(p.contains(b));
  EXPECT_TRUE(p.contains(c));
  p.add(nullptr);                 // ignored
  EXPECT_EQ(p.size(), 2u);
}

// ---- Review finding 1 (#2483): retries must not pin the whole ACK table ------------

namespace {
struct Slot { bool pinned; const void* contact; uint32_t msg_ts; };
}

TEST(IntroAckTable, AHeldReceiptFreesEarlierAttemptsOfTheSameMessage) {
  int bob = 0, carol = 0;
  Slot t[8] = {};
  t[0] = {true, &bob, 100};    // attempt 0, held
  t[1] = {true, &bob, 100};    // attempt 1, held
  t[2] = {false, &bob, 100};   // attempt 2, not held: ages out on its own
  t[3] = {true, &bob, 200};    // another message to bob
  t[4] = {true, &carol, 100};  // same timestamp, another contact
  t[5] = {true, &bob, 100};    // attempt 3, just pinned
  EXPECT_EQ(supersededAttempts(t, 8, 5), (1u << 0) | (1u << 1));
}

TEST(IntroAckTable, NothingToFreeForAFirstHeldReceiptOrABadIndex) {
  int bob = 0;
  Slot t[8] = {};
  t[2] = {true, &bob, 100};
  EXPECT_EQ(supersededAttempts(t, 8, 2), 0u) << "never frees the slot it pinned";
  EXPECT_EQ(supersededAttempts(t, 8, 8), 0u);
  EXPECT_EQ(supersededAttempts(t, 8, -1), 0u);
  EXPECT_EQ(supersededAttempts<Slot>(nullptr, 8, 0), 0u);
}

// ---- E2 (#2483): a TXT_MSG decrypted from a pending sender (K9) -------------------

namespace {
std::string txt(uint32_t ts, uint8_t flags_byte, const std::string& text, size_t pad = 0) {
  std::string s(4, '\0');
  memcpy(&s[0], &ts, 4);
  s.push_back((char)flags_byte);
  s += text;
  s.append(pad, '\0');
  return s;
}
}  // namespace

TEST(IntroTxt, ReadsPlainTextUpToTheNul) {
  const std::string s = txt(42, 0x02, "hello", 11);   // attempt 2, block padding
  Decoded d{};
  ASSERT_TRUE(readTxt((const uint8_t*)s.data(), s.size(), d));
  EXPECT_EQ(d.timestamp, 42u);
  EXPECT_EQ(d.flags, 0x02) << "attempt bits kept: the ACK covers them";
  EXPECT_EQ(std::string(d.text, d.text_len), "hello");
}

TEST(IntroTxt, AFullLengthMessageReads) {
  const std::string s = txt(1, 0, std::string(kMaxHeldText, 'q'));
  Decoded d{};
  ASSERT_TRUE(readTxt((const uint8_t*)s.data(), s.size(), d));
  EXPECT_EQ(d.text_len, kMaxHeldText);
}

TEST(IntroTxt, RefusesWhatIsNotPlainText) {
  Decoded d{};
  const std::string cli = txt(1, (uint8_t)(1 << 2), "reboot");   // TXT_TYPE_CLI_DATA
  EXPECT_FALSE(readTxt((const uint8_t*)cli.data(), cli.size(), d));
  const std::string signed_txt = txt(1, (uint8_t)(2 << 2), "x");  // TXT_TYPE_SIGNED_PLAIN
  EXPECT_FALSE(readTxt((const uint8_t*)signed_txt.data(), signed_txt.size(), d));
  const std::string empty = txt(1, 0, "", 4);
  EXPECT_FALSE(readTxt((const uint8_t*)empty.data(), empty.size(), d));
  const std::string over = txt(1, 0, std::string(kMaxHeldText + 1, 'q'));
  EXPECT_FALSE(readTxt((const uint8_t*)over.data(), over.size(), d));
  EXPECT_FALSE(readTxt((const uint8_t*)cli.data(), 5, d)) << "header only";
  EXPECT_FALSE(readTxt(nullptr, 20, d));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
