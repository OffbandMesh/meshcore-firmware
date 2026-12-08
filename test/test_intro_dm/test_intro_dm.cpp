// Native tests for the introduced-DM codec (#2334, Feature #2327).
//
// Each rule has a positive and a negative case. The one that matters most for interop is
// NeverProducesALoginByte: if byte 4 of an introduction were ever 0 or >= ' ', a stock
// repeater or sensor that receives it would treat it as a login attempt.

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

TEST(IntroDm, RoundTripEmptyShortAndMax) {
  for (size_t n : {size_t(0), size_t(1), kMaxIntroText}) {
    std::string text(n, 'x');
    uint8_t buf[kMaxAnonPlain] = {};
    size_t len = encode(buf, sizeof(buf), 0x12345678u, 0, text.data(), text.size());
    ASSERT_EQ(len, kHeaderLen + n) << n;
    Decoded d{};
    ASSERT_TRUE(decode(buf, len, d)) << n;
    EXPECT_EQ(d.timestamp, 0x12345678u);
    EXPECT_EQ(d.flags, 0);
    EXPECT_EQ(std::string(d.text, d.text_len), text);
  }
}

TEST(IntroDm, MaxTextFillsTheAnonPayloadExactly) {
  EXPECT_EQ(kHeaderLen + kMaxIntroText, kMaxAnonPlain);
}

TEST(IntroDm, RefusesTextOverTheLimit) {
  std::string text(kMaxIntroText + 1, 'x');
  uint8_t buf[kMaxAnonPlain + 8] = {};
  EXPECT_EQ(encode(buf, sizeof(buf), 1, 0, text.data(), text.size()), 0u);
}

TEST(IntroDm, RefusesAttemptAboveThree) {
  uint8_t buf[32] = {};
  EXPECT_EQ(encode(buf, sizeof(buf), 1, 4, "hi", 2), 0u);
  EXPECT_NE(encode(buf, sizeof(buf), 1, 3, "hi", 2), 0u);
}

TEST(IntroDm, RefusesShortOutputBuffer) {
  uint8_t buf[kHeaderLen + 1] = {};
  EXPECT_EQ(encode(buf, sizeof(buf), 1, 0, "hi", 2), 0u);
  EXPECT_EQ(encode(buf, sizeof(buf), 1, 0, "h", 1), kHeaderLen + 1);
}

TEST(IntroDm, NeverProducesALoginByte) {
  uint8_t buf[kMaxAnonPlain] = {};
  for (uint8_t attempt = 0; attempt <= 3; attempt++) {
    size_t len = encode(buf, sizeof(buf), 0, attempt, " password-like", 14);
    ASSERT_GT(len, 0u);
    EXPECT_NE(buf[4], 0) << "0 reads as a blank-password login";
    EXPECT_LT(buf[4], ' ') << ">= ' ' reads as a password";
    EXPECT_GT(buf[4], 3) << "1..3 are the repeater's own anonymous request types";
  }
}

TEST(IntroDm, DecodeRejectsWrongSubType) {
  uint8_t buf[16] = {};
  size_t len = encode(buf, sizeof(buf), 1, 0, "hi", 2);
  Decoded d{};
  ASSERT_TRUE(decode(buf, len, d));
  for (uint8_t other : {uint8_t(0), uint8_t(1), uint8_t(2), uint8_t(3), uint8_t(' '), uint8_t(0x1E)}) {
    buf[4] = other;
    EXPECT_FALSE(decode(buf, len, d)) << (int)other;
  }
}

TEST(IntroDm, DecodeRejectsTruncatedAndNull) {
  uint8_t buf[16] = {};
  size_t len = encode(buf, sizeof(buf), 1, 0, "hi", 2);
  Decoded d{};
  EXPECT_FALSE(decode(buf, kHeaderLen - 1, d));
  EXPECT_FALSE(decode(nullptr, len, d));
  EXPECT_TRUE(decode(buf, kHeaderLen, d));  // header only = empty text, valid
  EXPECT_EQ(d.text_len, 0u);
}

TEST(IntroDm, DecodeRejectsNonPlainFlags) {
  uint8_t buf[16] = {};
  size_t len = encode(buf, sizeof(buf), 1, 0, "hi", 2);
  Decoded d{};
  buf[5] = (uint8_t)(1 << 2);  // TXT_TYPE_CLI_DATA
  EXPECT_FALSE(decode(buf, len, d));
  buf[5] = (uint8_t)(2 << 2);  // TXT_TYPE_SIGNED_PLAIN
  EXPECT_FALSE(decode(buf, len, d));
}

TEST(IntroDm, DecodeStripsCipherPadding) {
  // Decryption returns whole blocks; the tail after the text is zero padding.
  uint8_t buf[32] = {};
  size_t len = encode(buf, sizeof(buf), 1, 0, "hello", 5);
  Decoded d{};
  ASSERT_TRUE(decode(buf, 32, d));
  EXPECT_EQ(std::string(d.text, d.text_len), "hello");
  ASSERT_TRUE(decode(buf, len, d));
  EXPECT_EQ(d.text_len, 5u);
}

TEST(IntroDm, AckInputMatchesThePlainDmForTheSameAttempt) {
  const std::string text = "meet at the north gate";
  for (uint8_t attempt = 0; attempt <= 3; attempt++) {
    uint8_t buf[kMaxAnonPlain] = {};
    size_t len = encode(buf, sizeof(buf), 0xCAFEF00Du, attempt, text.data(), text.size());
    Decoded d{};
    ASSERT_TRUE(decode(buf, len, d));
    uint8_t ack[kMaxAckInput] = {};
    size_t n = ackInput(ack, sizeof(ack), d);
    EXPECT_EQ(std::string((const char*)ack, n), plainAckInput(0xCAFEF00Du, attempt, text)) << (int)attempt;
  }
}

TEST(IntroDm, AckInputExcludesTheSubType) {
  uint8_t buf[16] = {};
  size_t len = encode(buf, sizeof(buf), 7, 0, "a", 1);
  Decoded d{};
  ASSERT_TRUE(decode(buf, len, d));
  uint8_t ack[16] = {};
  size_t n = ackInput(ack, sizeof(ack), d);
  ASSERT_EQ(n, 6u);
  EXPECT_EQ(memchr(ack, kIntroDmSubType, n), nullptr);
}

TEST(IntroDm, AckInputRefusesShortBuffer) {
  uint8_t buf[16] = {};
  size_t len = encode(buf, sizeof(buf), 7, 0, "abc", 3);
  Decoded d{};
  ASSERT_TRUE(decode(buf, len, d));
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
