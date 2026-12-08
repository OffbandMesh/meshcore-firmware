// Native tests on the REAL mesh receive path (#2335, Epic #2329, Feature #2327).
//
// [env:native] links neither Mesh.cpp nor Dispatcher.cpp and uses no-op crypto, so nothing
// there can say what happens to a packet on arrival. This env links the real Mesh,
// Dispatcher, Identity and crypto, builds packets with one identity and feeds them to a
// mesh holding another, so every decrypt and MAC check below is the real one.
//
// The tests marked BEFORE-STATE pin today's behavior for the two silent drops single-key DM
// fixes. Epic B (#2330) changes what a companion does with an introduction, and these flip
// when it lands.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <Mesh.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>
#include <helpers/TxtDataHelpers.h>
#include <helpers/IntroHold.h>

namespace {

class FakeRadio : public mesh::Radio {
public:
  int recvRaw(uint8_t*, int) override { return 0; }
  uint32_t getEstAirtimeFor(int len) override { return (uint32_t)len; }
  float packetScore(float, int) override { return 1.0f; }
  bool startSendRaw(const uint8_t*, int) override { return true; }
  bool isSendComplete() override { return true; }
  void onSendFinished() override {}
  bool isInRecvMode() const override { return true; }
};

class FakeMillis : public mesh::MillisecondClock {
public:
  unsigned long now = 1000;
  unsigned long getMillis() override { return now; }
};

class FakeRtc : public mesh::RTCClock {
public:
  uint32_t t = 1795000000;
  uint32_t getCurrentTime() override { return t; }
  void setCurrentTime(uint32_t v) override { t = v; }
};

// Deterministic, so a failure reproduces. Keys come from it, so each seed is one identity.
class SeqRng : public mesh::RNG {
  uint32_t s;
public:
  explicit SeqRng(uint32_t seed) : s(seed) {}
  void random(uint8_t* dest, size_t sz) override {
    for (size_t i = 0; i < sz; i++) { s = s * 1103515245u + 12345u; dest[i] = (uint8_t)(s >> 16); }
  }
};

// A mesh with a contact list of identities, recording what the receive path hands up.
// It overrides only the peer hooks; onAnonDataRecv is left to the default unless a test
// asks for a handler, which is exactly the companion's situation today.
class TestMesh : public mesh::Mesh {
public:
  std::vector<mesh::Identity> peers;
  std::vector<int> matches;
  int peer_data_calls = 0;
  int anon_handler_calls = 0;
  bool has_anon_handler = false;

  TestMesh(mesh::Radio& r, mesh::MillisecondClock& ms, mesh::RNG& rng, mesh::RTCClock& rtc,
           mesh::PacketManager& mgr, mesh::MeshTables& tables)
      : mesh::Mesh(r, ms, rng, rtc, mgr, tables) {}

  mesh::DispatcherAction deliver(mesh::Packet* p) { return onRecvPacket(p); }

protected:
  int searchPeersByHash(const uint8_t* hash) override {
    matches.clear();
    for (int i = 0; i < (int)peers.size(); i++)
      if (peers[i].isHashMatch(hash)) matches.push_back(i);
    return (int)matches.size();
  }
  void getPeerSharedSecret(uint8_t* dest, int idx) override {
    self_id.calcSharedSecret(dest, peers[matches[idx]]);
  }
  void onPeerDataRecv(mesh::Packet*, uint8_t, int, const uint8_t*, uint8_t*, size_t) override {
    peer_data_calls++;
  }
  void onAnonDataRecv(mesh::Packet* p, const uint8_t* s, const mesh::Identity& id, uint8_t* d, size_t n) override {
    if (has_anon_handler) { anon_handler_calls++; return; }
    if (intro_handler) {
      // #2483 E2: what the companion does with a DMK1 under `ask`, built from the same
      // pure pieces (IntroDm.h, IntroHold.h): verify, note as pending, pace the DMR1.
      using namespace offband::intro_dm;
      Intro in;
      auto verify = [&id](const uint8_t* sig, const uint8_t* m, int len) { return id.verify(sig, m, len); };
      if (readIntro(d, n, self_id.pub_key, verify, in)) {
        const NoteResult r = pending.note(id.pub_key, in.name, in.name_len, in.tag);
        if (r != NoteResult::Invalid) {
          // Stale (no newer tag) is not offered again, but is still answered, paced
          // (review finding 4: a sender whose clock went backwards needs its DMR1).
          if (r != NoteResult::Stale) intros_accepted++;
          if (pending.replyDue(id.pub_key, (uint32_t)now_ms)) replies_sent++;
          return;
        }
      }
    }
    mesh::Mesh::onAnonDataRecv(p, s, id, d, n);   // the default: what a companion runs
  }
  // #2483 E2: the companion's hook, from the same pure pieces.
  bool onUnknownPeerDataRecv(mesh::Packet* p, uint8_t src_hash, const uint8_t* mad, int mad_len) override {
    using namespace offband::intro_dm;
    unknown_hook_types.push_back(p->getPayloadType());
    return pending.forEachMatching(src_hash, [&](const PendingSender& ps) {
      mesh::Identity sender(ps.pub_key);
      uint8_t secret[PUB_KEY_SIZE];
      self_id.calcSharedSecret(secret, sender);
      uint8_t data[MAX_PACKET_PAYLOAD];
      int len = mesh::Utils::MACThenDecrypt(secret, data, mad, mad_len);
      if (len <= 0) return false;
      Decoded dec;
      if (!readTxt(data, (size_t)len, dec)) return true;
      const uint8_t path_len = p->isRouteFlood() ? (uint8_t)p->path_len : kArrivedDirect;
      const uint8_t path_bytes = path_len == kArrivedDirect ? 0 : (uint8_t)(((path_len >> 6) + 1) * (path_len & 63));
      uint8_t ack_in[kMaxTxtAckInput];
      const size_t ack_len = ackInput(ack_in, sizeof(ack_in), dec);
      uint32_t ack = 0;
      mesh::Utils::sha256((uint8_t*)&ack, 4, ack_in, (int)ack_len, ps.pub_key, PUB_KEY_SIZE);
      last_hold = held.hold(ps.pub_key, dec, ack, p->path, path_len, path_bytes, 1);
      return true;
    });
  }

public:
  bool intro_handler = false;
  unsigned long now_ms = 1000;
  int intros_accepted = 0;
  int replies_sent = 0;
  std::vector<uint8_t> unknown_hook_types;
  offband::intro_dm::PendingSenders<4> pending;
  offband::intro_dm::HeldIntros<8, 2> held;
  offband::intro_dm::HoldResult last_hold = offband::intro_dm::HoldResult::Invalid;
};

struct Node {
  FakeRadio radio;
  FakeMillis ms;
  FakeRtc rtc;
  SeqRng rng;
  StaticPoolPacketManager mgr{32};   // deliver() never frees: room for the E2 storm test
  SimpleMeshTables tables;
  TestMesh mesh;
  explicit Node(uint32_t seed) : rng(seed), mesh(radio, ms, rng, rtc, mgr, tables) {
    mesh.self_id = mesh::LocalIdentity(&rng);
  }
};

// A plain DM from `from` to `to`, as BaseChatMesh::composeMsgPacket lays it out.
mesh::Packet* plainDm(Node& from, const Node& to, const char* text) {
  uint8_t plain[5 + 64] = {};
  uint32_t ts = from.rtc.t;
  memcpy(plain, &ts, 4);
  plain[4] = (uint8_t)(TXT_TYPE_PLAIN << 2);
  size_t n = strlen(text);
  memcpy(&plain[5], text, n);
  uint8_t secret[PUB_KEY_SIZE];
  from.mesh.self_id.calcSharedSecret(secret, to.mesh.self_id);
  mesh::Packet* p = from.mesh.createDatagram(PAYLOAD_TYPE_TXT_MSG, to.mesh.self_id, secret, plain, 5 + n);
  if (p) p->header |= ROUTE_TYPE_FLOOD;
  return p;
}

// An ANON_REQ from `from` to `to` whose byte 4 is `sub`.
mesh::Packet* anonReq(Node& from, const Node& to, uint8_t sub) {
  uint8_t plain[12] = {};
  uint32_t ts = from.rtc.t;
  memcpy(plain, &ts, 4);
  plain[4] = sub;
  memcpy(&plain[5], "hello", 5);
  uint8_t secret[PUB_KEY_SIZE];
  from.mesh.self_id.calcSharedSecret(secret, to.mesh.self_id);
  mesh::Packet* p = from.mesh.createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, from.mesh.self_id, to.mesh.self_id,
                                                 secret, plain, 10);
  if (p) p->header |= ROUTE_TYPE_FLOOD;
  return p;
}

// A plain DM at a given attempt and timestamp, routed flood or direct.
mesh::Packet* dmAttempt(Node& from, const Node& to, const char* text, uint8_t attempt, uint32_t ts, bool flood) {
  uint8_t plain[5 + 64] = {};
  memcpy(plain, &ts, 4);
  plain[4] = (uint8_t)((TXT_TYPE_PLAIN << 2) | (attempt & 3));
  size_t n = strlen(text);
  memcpy(&plain[5], text, n);
  uint8_t secret[PUB_KEY_SIZE];
  from.mesh.self_id.calcSharedSecret(secret, to.mesh.self_id);
  mesh::Packet* p = from.mesh.createDatagram(PAYLOAD_TYPE_TXT_MSG, to.mesh.self_id, secret, plain, 5 + n);
  if (p) p->header |= flood ? ROUTE_TYPE_FLOOD : ROUTE_TYPE_DIRECT;
  return p;
}

// A DMK1 from `from` to `to` (K1, K2), signed by `signer` (normally `from`).
mesh::Packet* dmk1(Node& from, const Node& to, uint32_t tag, const char* name, const Node* signer = nullptr) {
  const mesh::LocalIdentity& sid = (signer ? signer : &from)->mesh.self_id;
  auto sign = [&sid](uint8_t* sig, const uint8_t* m, int n) { sid.sign(sig, m, n); };
  uint8_t plain[offband::intro_dm::kMaxIntroLen];
  size_t n = offband::intro_dm::encodeIntro(plain, sizeof(plain), tag, name, from.mesh.self_id.pub_key,
                                            to.mesh.self_id.pub_key, sign);
  if (n == 0) return nullptr;
  uint8_t secret[PUB_KEY_SIZE];
  from.mesh.self_id.calcSharedSecret(secret, to.mesh.self_id);
  mesh::Packet* p = from.mesh.createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, from.mesh.self_id, to.mesh.self_id,
                                                 secret, plain, n);
  if (p) p->header |= ROUTE_TYPE_FLOOD;
  return p;
}

}  // namespace

// ---- E2 (#2483): DMK1, the pending sender, and its held DM, end to end -----------------

TEST(MeshRecvIntro, DmFromAVerifiedPendingSenderIsHeldNotDropped) {
  Node a(1), b(2);
  b.mesh.intro_handler = true;
  b.mesh.deliver(dmk1(a, b, 100, "Alice"));
  ASSERT_EQ(b.mesh.intros_accepted, 1);
  EXPECT_EQ(b.mesh.replies_sent, 1) << "one DMR1";
  b.mesh.deliver(dmAttempt(a, b, "hello", 0, 5000, true));
  EXPECT_EQ(b.mesh.last_hold, offband::intro_dm::HoldResult::Held);
  EXPECT_EQ(b.mesh.held.count(), 1u);
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 0u) << "taken by the hook, so not counted";
  EXPECT_EQ(b.mesh.peer_data_calls, 0) << "not a contact: nothing reaches the app yet";
}

TEST(MeshRecvIntro, DmBeforeItsIntroductionIsCountedThenHeldOnTheRetry) {
  Node a(1), b(2);
  b.mesh.intro_handler = true;
  b.mesh.deliver(dmAttempt(a, b, "hello", 0, 5000, true));   // the DMK1 was lost
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 1u);
  EXPECT_EQ(b.mesh.held.count(), 0u);
  b.mesh.deliver(dmk1(a, b, 101, "Alice"));                  // K11: introduce before the retry
  b.mesh.deliver(dmAttempt(a, b, "hello", 1, 5000, true));
  EXPECT_EQ(b.mesh.held.count(), 1u);
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 1u) << "the retry was not counted";
}

TEST(MeshRecvIntro, ARetryOfAHeldDmIsHeldOnce) {
  Node a(1), b(2);
  b.mesh.intro_handler = true;
  b.mesh.deliver(dmk1(a, b, 100, "Alice"));
  b.mesh.deliver(dmAttempt(a, b, "hello", 0, 5000, true));
  b.mesh.deliver(dmk1(a, b, 101, "Alice"));
  b.mesh.deliver(dmAttempt(a, b, "hello", 1, 5000, true));   // same message, next attempt
  EXPECT_EQ(b.mesh.last_hold, offband::intro_dm::HoldResult::Duplicate);
  EXPECT_EQ(b.mesh.held.count(), 1u) << "K9: delivered once on accept";
}

TEST(MeshRecvIntro, ADirectDmIsHeldWithNoPathToReturn) {
  Node a(1), b(2);
  b.mesh.intro_handler = true;
  b.mesh.deliver(dmk1(a, b, 100, "Alice"));
  b.mesh.deliver(dmAttempt(a, b, "hello", 0, 5000, false));
  ASSERT_EQ(b.mesh.held.count(), 1u);
  // Its receipts must be bare ACKs: a path return with an empty path would replace the
  // sender's stored route with zero hops (review finding 1).
  b.mesh.held.release(a.mesh.self_id.pub_key, [](const offband::intro_dm::HeldIntro& h) {
    EXPECT_EQ(h.path_len, offband::intro_dm::kArrivedDirect);
  });
}

TEST(MeshRecvIntro, ReplayedIntroductionIsNotOfferedAgainAndRepliesStayPaced) {
  Node a(1), b(2);
  b.mesh.intro_handler = true;
  b.mesh.deliver(dmk1(a, b, 100, "Alice"));
  b.mesh.deliver(dmk1(a, b, 100, "Alice2"));   // same tag, a different packet
  b.mesh.deliver(dmk1(a, b, 99, "Alice3"));    // older
  EXPECT_EQ(b.mesh.intros_accepted, 1) << "offered once";
  EXPECT_EQ(b.mesh.replies_sent, 1) << "paced: one reply a minute";
  EXPECT_STREQ(b.mesh.pending.get(a.mesh.self_id.pub_key)->name, "Alice") << "a replay can't rename";
  EXPECT_EQ(b.mesh.getNumAnonDiscarded(), 0u) << "verified introductions, handled";
}

// Review finding 4: a sender with no RTC reboots and its tags restart lower. It is not
// offered again, but it still gets its DMR1, so it stops sending an introduction per DM.
TEST(MeshRecvIntro, ASenderWhoseClockWentBackStillGetsItsReply) {
  Node a(1), b(2);
  b.mesh.intro_handler = true;
  b.mesh.deliver(dmk1(a, b, 5000, "Alice"));
  EXPECT_EQ(b.mesh.replies_sent, 1);
  b.mesh.now_ms += offband::intro_dm::kReplyGapMs;
  b.mesh.deliver(dmk1(a, b, 40, "Alice"));   // after its reboot
  EXPECT_EQ(b.mesh.intros_accepted, 1);
  EXPECT_EQ(b.mesh.replies_sent, 2);
}

TEST(MeshRecvIntro, IntroductionStormGetsOneReplyPerMinute) {
  Node a(1), b(2);
  b.mesh.intro_handler = true;
  for (uint32_t t = 100; t < 110; t++) b.mesh.deliver(dmk1(a, b, t, "Alice"));
  EXPECT_EQ(b.mesh.intros_accepted, 10);
  EXPECT_EQ(b.mesh.replies_sent, 1);
  b.mesh.now_ms += offband::intro_dm::kReplyGapMs;
  b.mesh.deliver(dmk1(a, b, 200, "Alice"));
  EXPECT_EQ(b.mesh.replies_sent, 2);
}

TEST(MeshRecvIntro, IntroductionSignedByAnotherKeyIsRefused) {
  Node a(1), b(2), c(3);
  b.mesh.intro_handler = true;
  b.mesh.deliver(dmk1(a, b, 100, "Alice", &c));   // claims a's key, signed by c
  EXPECT_EQ(b.mesh.intros_accepted, 0);
  EXPECT_EQ(b.mesh.getNumAnonDiscarded(), 1u);
  b.mesh.deliver(dmAttempt(a, b, "hello", 0, 5000, true));
  EXPECT_EQ(b.mesh.held.count(), 0u) << "nothing pending, so nothing decrypted";
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 1u);
}

TEST(MeshRecvIntro, IntroductionForSomeoneElseIsRefused) {
  Node a(1), b(2), c(3);
  b.mesh.intro_handler = true;
  // A DMK1 a made for c, re-encrypted to b: the signature covers c's key, not b's (K3).
  auto sign = [&a](uint8_t* sig, const uint8_t* m, int n) { a.mesh.self_id.sign(sig, m, n); };
  uint8_t plain[offband::intro_dm::kMaxIntroLen];
  size_t n = offband::intro_dm::encodeIntro(plain, sizeof(plain), 100, "Alice", a.mesh.self_id.pub_key,
                                            c.mesh.self_id.pub_key, sign);
  uint8_t secret[PUB_KEY_SIZE];
  a.mesh.self_id.calcSharedSecret(secret, b.mesh.self_id);
  mesh::Packet* p = a.mesh.createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, a.mesh.self_id, b.mesh.self_id, secret, plain, n);
  ASSERT_NE(p, nullptr);
  p->header |= ROUTE_TYPE_FLOOD;
  b.mesh.deliver(p);
  EXPECT_EQ(b.mesh.intros_accepted, 0);
}

TEST(MeshRecvIntro, TheHookIsOfferedTxtMsgOnly) {
  Node a(1), b(2);
  b.mesh.intro_handler = true;
  b.mesh.deliver(dmk1(a, b, 100, "Alice"));
  uint8_t secret[PUB_KEY_SIZE];
  a.mesh.self_id.calcSharedSecret(secret, b.mesh.self_id);
  uint8_t req[16] = {1, 2, 3, 4, 5};
  mesh::Packet* p = a.mesh.createDatagram(PAYLOAD_TYPE_REQ, b.mesh.self_id, secret, req, sizeof(req));
  ASSERT_NE(p, nullptr);
  p->header |= ROUTE_TYPE_FLOOD;
  b.mesh.deliver(p);
  EXPECT_TRUE(b.mesh.unknown_hook_types.empty()) << "a REQ is never offered to the hook";
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 1u) << "and is still counted";
  EXPECT_EQ(b.mesh.held.count(), 0u);
}

// ---- D6: a DM from a sender the receiver doesn't hold ---------------------------------

TEST(MeshRecv, BeforeState_UnknownSenderDmIsDroppedAndCounted) {
  Node a(1), b(2);                       // b holds no contacts at all
  mesh::Packet* p = plainDm(a, b, "are you there");
  ASSERT_NE(p, nullptr);
  b.mesh.deliver(p);
  EXPECT_EQ(b.mesh.peer_data_calls, 0) << "nothing reaches the app";
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 1u) << "#2333: the drop is counted";
}

TEST(MeshRecv, KnownSenderDmIsDeliveredAndNotCounted) {
  Node a(1), b(2);
  b.mesh.peers.push_back(a.mesh.self_id);   // b holds a
  mesh::Packet* p = plainDm(a, b, "are you there");
  ASSERT_NE(p, nullptr);
  b.mesh.deliver(p);
  EXPECT_EQ(b.mesh.peer_data_calls, 1);
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 0u);
}

TEST(MeshRecv, DmForSomeoneElseIsNotCounted) {
  Node a(1), b(2), c(3);
  mesh::Packet* p = plainDm(a, c, "not for b");
  ASSERT_NE(p, nullptr);
  // Only count it if b's 1-byte hash happens not to collide with c's.
  if (b.mesh.self_id.isHashMatch(&c.mesh.self_id.pub_key[0])) GTEST_SKIP() << "hash collision";
  b.mesh.deliver(p);
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 0u);
}

// ---- D11: an ANON_REQ to a role with no handler ----------------------------------------

TEST(MeshRecv, BeforeState_AnonReqToCompanionDecryptsThenIsDiscardedAndCounted) {
  Node a(1), b(2);                        // no contacts needed: the key rides in the packet
  mesh::Packet* p = anonReq(a, b, 0x1F);  // no role reads 0x1F: a request nobody claims
  ASSERT_NE(p, nullptr);
  b.mesh.deliver(p);
  EXPECT_EQ(b.mesh.getNumAnonDiscarded(), 1u) << "A5: decrypted, then thrown away, now counted";
  EXPECT_EQ(b.mesh.getNumRecvUnknownPeer(), 0u) << "a different drop from D6";
}

TEST(MeshRecv, AnonReqToARoleWithAHandlerIsNotCounted) {
  Node a(1), b(2);
  b.mesh.has_anon_handler = true;         // repeater, room server, sensor
  mesh::Packet* p = anonReq(a, b, 0x1F);
  ASSERT_NE(p, nullptr);
  b.mesh.deliver(p);
  EXPECT_EQ(b.mesh.anon_handler_calls, 1);
  EXPECT_EQ(b.mesh.getNumAnonDiscarded(), 0u);
}

TEST(MeshRecv, TamperedAnonReqFailsTheMacAndIsNotCounted) {
  Node a(1), b(2);
  mesh::Packet* p = anonReq(a, b, 0x1F);
  ASSERT_NE(p, nullptr);
  p->payload[p->payload_len - 1] ^= 0x5A;  // break the ciphertext, so the MAC fails
  b.mesh.deliver(p);
  EXPECT_EQ(b.mesh.getNumAnonDiscarded(), 0u) << "only real, decrypted requests count";
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
