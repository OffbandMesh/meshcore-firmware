// Native tests for the DMK1/DMR1 introduction codec (#2485, Epic #2483, Feature #2327).
//
// Every signature here is made and checked by the REAL Ed25519 in lib/ed25519, through
// mesh::LocalIdentity, so a "bad signature is refused" case fails for the right reason.
//
// What these prove: our encoder and our decoder agree with each other and with the layout
// in plan section 3b (K2, K3, K5, K7, K8). What they cannot prove: that we agree with
// Keymind Cascade. Vectors we generate only check ourselves; the cross-check against a real
// Keymind radio is E5's, before this Epic merges.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <Identity.h>
#include <helpers/IntroDm.h>

using namespace offband::intro_dm;

namespace {

// Deterministic, so a failure reproduces. Each seed is one identity.
class SeqRng : public mesh::RNG {
  uint32_t s;
public:
  explicit SeqRng(uint32_t seed) : s(seed) {}
  void random(uint8_t* dest, size_t sz) override {
    for (size_t i = 0; i < sz; i++) { s = s * 1103515245u + 12345u; dest[i] = (uint8_t)(s >> 16); }
  }
};

mesh::LocalIdentity makeId(uint32_t seed) {
  SeqRng rng(seed);
  return mesh::LocalIdentity(&rng);
}

struct Fixture : ::testing::Test {
  mesh::LocalIdentity alice = makeId(11);   // the introducer
  mesh::LocalIdentity bob = makeId(22);     // the recipient
  mesh::LocalIdentity carol = makeId(33);   // anyone else

  auto signer(const mesh::LocalIdentity& id) {
    return [&id](uint8_t* sig, const uint8_t* m, int n) { id.sign(sig, m, n); };
  }
  auto verifier(const mesh::Identity& id) {
    return [&id](const uint8_t* sig, const uint8_t* m, int n) { return id.verify(sig, m, n); };
  }

  // Alice introduces herself to Bob. Returns the length; the buffer is block-padded with
  // zeros past it, as a decrypted packet is.
  size_t intro(uint8_t* buf, size_t cap, uint32_t tag, const char* name) {
    memset(buf, 0, cap);
    return encodeIntro(buf, cap, tag, name, alice.pub_key, bob.pub_key, signer(alice));
  }
  bool bobReads(const uint8_t* buf, size_t len, Intro& out) {
    return readIntro(buf, len, bob.pub_key, verifier(alice), out);
  }
};

// Round up to the cipher block, as the receiver's decrypt returns it.
size_t padded(size_t n) { return (n + CIPHER_BLOCK_SIZE - 1) / CIPHER_BLOCK_SIZE * CIPHER_BLOCK_SIZE; }

}  // namespace

// ---- DMK1, positive --------------------------------------------------------------

TEST_F(Fixture, IntroRoundTrip) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 0x01020304u, "Alice");
  ASSERT_EQ(len, 4u + 4u + 5u + 1u + SIGNATURE_SIZE);
  Intro in{};
  ASSERT_TRUE(bobReads(buf, len, in));
  EXPECT_EQ(in.tag, 0x01020304u);
  EXPECT_EQ(std::string(in.name, in.name_len), "Alice");
}

// K2: the exact bytes before the signature, so a layout drift shows here, not on the bench.
TEST_F(Fixture, IntroLayoutIsKeyminds) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 0xA1B2C3D4u, "Al");
  ASSERT_EQ(len, 75u);
  const uint8_t head[] = {0xD4, 0xC3, 0xB2, 0xA1, 'D', 'M', 'K', '1', 'A', 'l', 0x00};
  EXPECT_EQ(memcmp(buf, head, sizeof(head)), 0);
}

// K3: the signature covers recipient key . body through the NUL, made by the sender.
TEST_F(Fixture, IntroSignatureCoversRecipientKeyThenBody) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 7, "Alice");
  const size_t body = len - SIGNATURE_SIZE;
  uint8_t msg[PUB_KEY_SIZE + 64];
  memcpy(msg, bob.pub_key, PUB_KEY_SIZE);
  memcpy(msg + PUB_KEY_SIZE, buf, body);
  EXPECT_TRUE(alice.verify(buf + body, msg, (int)(PUB_KEY_SIZE + body)));
}

// K5: the decrypted plaintext is block-padded; the signature is found by the NUL.
TEST_F(Fixture, IntroWithBlockPaddingStillDecodes) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 9, "Alice");
  ASSERT_GT(padded(len), len);
  Intro in{};
  EXPECT_TRUE(bobReads(buf, padded(len), in));
}

TEST_F(Fixture, EmptyNameSendsTheFallback) {
  for (const char* empty : {"", (const char*)nullptr}) {
    uint8_t buf[128];
    size_t len = intro(buf, sizeof(buf), 1, empty);
    Intro in{};
    ASSERT_TRUE(bobReads(buf, len, in));
    char want[kFallbackNameLen + 1];
    snprintf(want, sizeof(want), "Unknown %02X%02X%02X", alice.pub_key[0], alice.pub_key[1], alice.pub_key[2]);
    EXPECT_EQ(std::string(in.name, in.name_len), want);
  }
}

TEST_F(Fixture, ThirtyOneByteNameIsTheLongest) {
  const std::string name(31, 'n');
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, name.c_str());
  ASSERT_EQ(len, kMaxIntroLen);
  Intro in{};
  ASSERT_TRUE(bobReads(buf, padded(len), in));
  EXPECT_EQ(std::string(in.name, in.name_len), name);
}

TEST_F(Fixture, LongerNameIsCutTo31OnSend) {
  const std::string name(40, 'z');
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, name.c_str());
  Intro in{};
  ASSERT_TRUE(bobReads(buf, len, in));
  EXPECT_EQ(in.name_len, kMaxNameLen);
}

TEST_F(Fixture, EncodeRefusesASmallBuffer) {
  uint8_t buf[kMinIntroLen];
  EXPECT_EQ(intro(buf, sizeof(buf), 1, "Alice"), 0u);
}

// ---- DMK1, negative --------------------------------------------------------------

TEST_F(Fixture, WrongMarkerIsRefused) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, "Alice");
  buf[7] = '2';
  Intro in{};
  EXPECT_FALSE(bobReads(buf, len, in));
}

TEST_F(Fixture, NoNulInTheWindowIsRefused) {
  // 32 name bytes and no NUL anywhere in the window min(32, len - 72).
  uint8_t buf[128] = {};
  memcpy(buf + 4, kIntroMarker, 4);
  memset(buf + 8, 'n', 32);
  memset(buf + 40, 0xEE, SIGNATURE_SIZE);
  Intro in{};
  EXPECT_FALSE(bobReads(buf, 8 + 32 + SIGNATURE_SIZE, in));
}

TEST_F(Fixture, EmptyNameOnTheWireIsRefused) {
  // A Keymind receiver refuses it (end == name), so we never send one and never take one.
  uint8_t buf[128] = {};
  memcpy(buf + 4, kIntroMarker, 4);
  buf[8] = 0;
  uint8_t msg[PUB_KEY_SIZE + 9];
  memcpy(msg, bob.pub_key, PUB_KEY_SIZE);
  memcpy(msg + PUB_KEY_SIZE, buf, 9);
  alice.sign(buf + 9, msg, sizeof(msg));
  Intro in{};
  EXPECT_FALSE(bobReads(buf, padded(9 + SIGNATURE_SIZE), in));
}

TEST_F(Fixture, ThirtyTwoByteNameIsRefused) {
  // Hand-built, since encodeIntro cuts to 31: 32 name bytes, the NUL just outside the window.
  const size_t body = 8 + 32 + 1;
  uint8_t buf[160] = {};
  memcpy(buf + 4, kIntroMarker, 4);
  memset(buf + 8, 'n', 32);
  uint8_t msg[PUB_KEY_SIZE + body];
  memcpy(msg, bob.pub_key, PUB_KEY_SIZE);
  memcpy(msg + PUB_KEY_SIZE, buf, body);
  alice.sign(buf + body, msg, sizeof(msg));
  Intro in{};
  EXPECT_FALSE(bobReads(buf, padded(body + SIGNATURE_SIZE), in));
}

TEST_F(Fixture, IntroForSomeoneElseIsRefused) {
  // Alice introduced herself to Bob; Carol must not accept it (K3, no replay to others).
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, "Alice");
  Intro in{};
  EXPECT_FALSE(readIntro(buf, len, carol.pub_key, verifier(alice), in));
}

TEST_F(Fixture, IntroClaimingAnotherSendersKeyIsRefused) {
  // Signed by Alice, but the packet header says Carol: the signature must not verify.
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, "Alice");
  Intro in{};
  EXPECT_FALSE(readIntro(buf, len, bob.pub_key, verifier(carol), in));
}

TEST_F(Fixture, TamperedTagIsRefused) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, "Alice");
  buf[0] ^= 0x01;
  Intro in{};
  EXPECT_FALSE(bobReads(buf, len, in));
}

TEST_F(Fixture, TamperedNameIsRefused) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, "Alice");
  buf[8] = 'M';
  Intro in{};
  EXPECT_FALSE(bobReads(buf, len, in));
}

TEST_F(Fixture, TruncatedSignatureIsRefused) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, "Alice");
  Intro in{};
  EXPECT_FALSE(bobReads(buf, len - 1, in));
  EXPECT_FALSE(bobReads(buf, kMinIntroLen - 1, in));
}

TEST_F(Fixture, NullArgumentsAreRefused) {
  uint8_t buf[128];
  size_t len = intro(buf, sizeof(buf), 1, "Alice");
  Intro in{};
  EXPECT_FALSE(readIntro(nullptr, len, bob.pub_key, verifier(alice), in));
  EXPECT_FALSE(readIntro(buf, len, nullptr, verifier(alice), in));
}

// ---- DMR1 ------------------------------------------------------------------------

TEST_F(Fixture, ReplyRoundTripAndLayout) {
  // Bob answers Alice's introduction with tag 0x11223344.
  uint8_t buf[96] = {};
  ASSERT_EQ(encodeReply(buf, sizeof(buf), 0x11223344u, alice.pub_key, signer(bob)), kReplyLen);
  const uint8_t head[] = {0x44, 0x33, 0x22, 0x11, 'D', 'M', 'R', '1'};
  EXPECT_EQ(memcmp(buf, head, sizeof(head)), 0);
  uint32_t tag = 0;
  ASSERT_TRUE(readReply(buf, kReplyLen, alice.pub_key, verifier(bob), tag));
  EXPECT_EQ(tag, 0x11223344u);
  // K8: the decrypted RESPONSE is block-padded to 80.
  EXPECT_TRUE(readReply(buf, padded(kReplyLen), alice.pub_key, verifier(bob), tag));
}

TEST_F(Fixture, ReplyOutsideTheLengthWindowIsRefused) {
  uint8_t buf[96] = {};
  encodeReply(buf, sizeof(buf), 5, alice.pub_key, signer(bob));
  uint32_t tag = 0;
  EXPECT_FALSE(readReply(buf, kReplyLen - 1, alice.pub_key, verifier(bob), tag));
  EXPECT_FALSE(readReply(buf, kReplyMaxPadded, alice.pub_key, verifier(bob), tag));
  EXPECT_TRUE(readReply(buf, kReplyMaxPadded - 1, alice.pub_key, verifier(bob), tag));
}

TEST_F(Fixture, ReplyWithABadSignatureIsRefused) {
  uint8_t buf[96] = {};
  encodeReply(buf, sizeof(buf), 5, alice.pub_key, signer(bob));
  uint32_t tag = 0;
  EXPECT_FALSE(readReply(buf, kReplyLen, alice.pub_key, verifier(carol), tag)) << "wrong signer";
  EXPECT_FALSE(readReply(buf, kReplyLen, carol.pub_key, verifier(bob), tag)) << "meant for Alice";
  buf[0] ^= 1;
  EXPECT_FALSE(readReply(buf, kReplyLen, alice.pub_key, verifier(bob), tag)) << "tampered tag";
}

TEST_F(Fixture, ReplyWithTheWrongMarkerIsNotAReply) {
  uint8_t buf[96] = {};
  encodeReply(buf, sizeof(buf), 5, alice.pub_key, signer(bob));
  buf[7] = '2';
  EXPECT_FALSE(looksLikeReply(buf, kReplyLen));
  uint32_t tag = 0;
  EXPECT_FALSE(readReply(buf, kReplyLen, alice.pub_key, verifier(bob), tag));
}

// An introduction is never mistaken for a reply, and the reverse.
TEST_F(Fixture, IntroAndReplyDoNotCross) {
  uint8_t ibuf[128];
  size_t ilen = intro(ibuf, sizeof(ibuf), 1, "Alice");
  EXPECT_FALSE(looksLikeReply(ibuf, ilen));
  uint8_t rbuf[96] = {};
  encodeReply(rbuf, sizeof(rbuf), 1, alice.pub_key, signer(bob));
  Intro in{};
  EXPECT_FALSE(readIntro(rbuf, padded(kReplyLen), alice.pub_key, verifier(bob), in));
}

// ---- E3 (#2483): who gets introduced, and what a DMR1 does (K8, K11) ---------------

TEST(IntroSend, EveryAttemptToAnUnprovenChatContactIsIntroduced) {
  for (uint8_t attempt : {0, 1, 2, 3, 4, 7})
    EXPECT_TRUE(shouldIntroduce(true, 1, false, false, false, 10, attempt)) << (int)attempt;
  EXPECT_TRUE(shouldIntroduce(true, 2, false, false, false, 10, 0)) << "auto introduces too";
}

TEST(IntroSend, ANonChatContactIsNeverIntroduced) {
  // The only login guard left (D13): a DMK1 to a repeater, sensor or room reads as a login.
  for (uint8_t attempt : {0, 1, 3, 5}) EXPECT_FALSE(shouldIntroduce(false, 1, false, false, false, 10, attempt));
}

TEST(IntroSend, NoIntroductionWhenOffProvenOrAnswered) {
  EXPECT_FALSE(shouldIntroduce(true, 0, false, false, false, 10, 0)) << "dm.intro off";
  EXPECT_FALSE(shouldIntroduce(true, 1, true, false, false, 10, 0)) << "they hold our key";
  EXPECT_FALSE(shouldIntroduce(true, 1, false, true, false, 10, 0)) << "they answered with DMR1";
}

// Review finding 2: the recipient keeps us pending in RAM only. A DMR1 stops the first
// attempt's introduction; a retry introduces again, unless a held receipt says they still
// hold us.
TEST(IntroSend, ARetryAfterADmr1IntroducesAgainUnlessHeld) {
  EXPECT_FALSE(shouldIntroduce(true, 1, false, true, false, 10, 0)) << "first attempt after a DMR1";
  for (uint8_t attempt : {1, 2, 3, 4})
    EXPECT_TRUE(shouldIntroduce(true, 1, false, true, false, 10, attempt)) << (int)attempt;
  for (uint8_t attempt : {0, 1, 3})
    EXPECT_FALSE(shouldIntroduce(true, 1, false, true, true, 10, attempt)) << "held: they have us";
  EXPECT_TRUE(shouldIntroduce(true, 1, false, false, true, 10, 1)) << "held alone never suppresses";
  EXPECT_FALSE(shouldIntroduce(true, 1, true, true, false, 10, 2)) << "proven still wins";
}

TEST(IntroSend, LengthGateIsKeyminds) {
  EXPECT_TRUE(shouldIntroduce(true, 1, false, false, false, kMaxHeldText, 3));
  EXPECT_FALSE(shouldIntroduce(true, 1, false, false, false, kMaxHeldText + 1, 0));
  EXPECT_FALSE(shouldIntroduce(true, 1, false, false, false, kMaxHeldText, 4)) << "attempt > 3 needs 2 bytes";
  EXPECT_TRUE(shouldIntroduce(true, 1, false, false, false, kMaxHeldText - 2, 4));
}

TEST_F(Fixture, Dmr1ForOurLastIntroductionStopsIntroductions) {
  IntroducedSet<8> sent;
  sent.introduced(bob.pub_key, 500);
  uint8_t buf[96] = {};
  encodeReply(buf, sizeof(buf), 500, alice.pub_key, signer(bob));   // Bob answers Alice
  EXPECT_EQ(checkReply(buf, padded(kReplyLen), alice.pub_key, bob.pub_key, verifier(bob), sent),
            ReplyResult::Accepted);
  EXPECT_TRUE(sent.replied(bob.pub_key));
  EXPECT_FALSE(shouldIntroduce(true, 1, false, sent.replied(bob.pub_key), false, 10, 0));
  EXPECT_EQ(checkReply(buf, kReplyLen, alice.pub_key, bob.pub_key, verifier(bob), sent), ReplyResult::Ignored)
      << "a repeat changes nothing";
}

TEST_F(Fixture, Dmr1WithAStaleTagIsIgnored) {
  IntroducedSet<8> sent;
  sent.introduced(bob.pub_key, 500);
  sent.introduced(bob.pub_key, 501);   // the retry's introduction
  uint8_t buf[96] = {};
  encodeReply(buf, sizeof(buf), 500, alice.pub_key, signer(bob));
  EXPECT_EQ(checkReply(buf, kReplyLen, alice.pub_key, bob.pub_key, verifier(bob), sent), ReplyResult::Ignored);
  EXPECT_FALSE(sent.replied(bob.pub_key));
}

TEST_F(Fixture, Dmr1WithABadSignatureIsIgnoredNotPassedOn) {
  IntroducedSet<8> sent;
  sent.introduced(bob.pub_key, 500);
  uint8_t buf[96] = {};
  encodeReply(buf, sizeof(buf), 500, alice.pub_key, signer(carol));   // forged by Carol
  EXPECT_EQ(checkReply(buf, kReplyLen, alice.pub_key, bob.pub_key, verifier(bob), sent), ReplyResult::Ignored)
      << "Ignored, not NotReply: it must not reach the client as a status or login response";
  EXPECT_FALSE(sent.replied(bob.pub_key));
}

TEST_F(Fixture, Dmr1FromSomeoneWeNeverIntroducedToIsIgnored) {
  IntroducedSet<8> sent;
  uint8_t buf[96] = {};
  encodeReply(buf, sizeof(buf), 500, alice.pub_key, signer(carol));
  EXPECT_EQ(checkReply(buf, kReplyLen, alice.pub_key, carol.pub_key, verifier(carol), sent), ReplyResult::Ignored);
}

// A DMR1 that arrives while a status request to that contact is outstanding: checkReply
// claims it (never NotReply), and onContactResponse returns before its status matching.
// A real status response is never shaped like a DMR1, so it still gets through.
TEST_F(Fixture, StatusResponseIsNotADmr1AndADmr1IsNeverAStatusResponse) {
  IntroducedSet<8> sent;
  uint8_t status[80] = {};
  uint32_t tag = 0x12345678;
  memcpy(status, &tag, 4);
  memset(status + 4, 0x41, 52);   // a status body, no "DMR1" marker at byte 4
  EXPECT_EQ(checkReply(status, 56, alice.pub_key, bob.pub_key, verifier(bob), sent), ReplyResult::NotReply);
  uint8_t dmr1[96] = {};
  encodeReply(dmr1, sizeof(dmr1), tag, alice.pub_key, signer(bob));   // even reusing the status tag
  EXPECT_NE(checkReply(dmr1, kReplyLen, alice.pub_key, bob.pub_key, verifier(bob), sent), ReplyResult::NotReply);
}

TEST(IntroducedSetRing, WhenFullTheOldestGoes) {
  IntroducedSet<2> s;
  uint8_t k1[32] = {1}, k2[32] = {2}, k3[32] = {3};
  s.introduced(k1, 1);
  s.introduced(k2, 2);
  s.introduced(k3, 3);   // pushes k1 out
  EXPECT_FALSE(s.acceptReply(k1, 1));
  EXPECT_TRUE(s.acceptReply(k3, 3));
  EXPECT_FALSE(s.acceptReply(nullptr, 3));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
