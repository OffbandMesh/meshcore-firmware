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
    mesh::Mesh::onAnonDataRecv(p, s, id, d, n);   // the default: what a companion runs
  }
};

struct Node {
  FakeRadio radio;
  FakeMillis ms;
  FakeRtc rtc;
  SeqRng rng;
  StaticPoolPacketManager mgr{8};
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

}  // namespace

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
  mesh::Packet* p = anonReq(a, b, 0x1F);  // the reserved introduction sub-type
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
