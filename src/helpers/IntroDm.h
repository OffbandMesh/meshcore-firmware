#pragma once

// The introduced DM: a first direct message that carries the sender's public key, so a
// recipient that has never heard the sender can still verify and read it (#2327).
//
// WHAT THIS FILE IS. The plaintext layout and its rules only -- no radio, no mesh, no
// crypto calls -- so every branch is walked by host tests (test/test_intro_dm). The
// packet around it is MeshCore's existing PAYLOAD_TYPE_ANON_REQ, built by
// Mesh::createAnonDatagram(): dest hash, the sender's full 32-byte key, then
// encrypt-then-MAC with ECDH(sender, recipient). The caller does the encryption and the
// hashing; this file decides what bytes go in and what bytes come out.
//
// PLAINTEXT LAYOUT
//
//   [0..3]  timestamp, little-endian (sender's RTC, as in a plain TXT_MSG)
//   [4]     kIntroDmSubType
//   [5]     flags: attempt & 3 (TXT_TYPE_PLAIN in the upper bits, i.e. zero)
//   [6..]   text, kMaxIntroText bytes at most, no terminator required
//
// WHY THE SUB-TYPE SITS AT BYTE 4, AND WHY ITS VALUE IS PINNED. Every stock non-chat role
// that receives an ANON_REQ reads byte 4 to decide what it is: a repeater or sensor treats
// 0 or any byte >= ' ' as the start of a login password (simple_repeater/MyMesh.cpp:916,
// simple_sensor/SensorMesh.cpp:461), and the repeater uses 1..3 for its own anonymous
// requests. The sub-type is therefore a control byte that is none of those, so a stray
// introduction can never be read as a login. The static_assert below holds that line.
// Separately, the caller must only ever send an introduction to a chat contact: a stock
// room server reads its password at byte 8 and, with read-only access allowed, would sign
// the sender in as a guest (simple_room_server/MyMesh.cpp:325-352). That rule lives in
// the send path, not here.
//
// THE ACK. The recipient acknowledges an introduced DM exactly as it would a plain one, so
// the sender's existing ACK table matches it. A plain DM's expected ACK is
// sha256(timestamp . flags . text, sender_pub_key) (BaseChatMesh.cpp:476); the sub-type
// byte is NOT part of it. ackInput() rebuilds those exact bytes for the caller to hash.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <MeshCore.h>

namespace offband {
namespace intro_dm {

// Largest plaintext createAnonDatagram() accepts: it refuses when
// data_len + 1 + PUB_KEY_SIZE + CIPHER_BLOCK_SIZE - 1 > MAX_PACKET_PAYLOAD (Mesh.cpp:514).
constexpr size_t kMaxAnonPlain = MAX_PACKET_PAYLOAD - 1 - PUB_KEY_SIZE - (CIPHER_BLOCK_SIZE - 1);

constexpr size_t kHeaderLen = 6;  // timestamp(4) + sub-type(1) + flags(1)
constexpr size_t kMaxIntroText = kMaxAnonPlain - kHeaderLen;

// The highest control byte, so it sits as far as possible from the repeater's 1, 2, 3
// and anything upstream allocates after them.
constexpr uint8_t kIntroDmSubType = 0x1F;

static_assert(kIntroDmSubType >= 0x04, "1..3 are the repeater's anonymous request types");
static_assert(kIntroDmSubType < 0x20, "0x20 and above is read as a login password by stock repeaters and sensors");
static_assert(kMaxAnonPlain == 136, "createAnonDatagram's size check changed; recheck kMaxIntroText");
static_assert(kMaxIntroText == 130, "the 130-character limit is documented in the #2327 plan");

// The ACK input for a plain DM is timestamp(4) + flags(1) + text.
constexpr size_t kMaxAckInput = 5 + kMaxIntroText;

struct Decoded {
  uint32_t timestamp;
  uint8_t flags;
  const char* text;   // points into the caller's buffer, NOT terminated
  size_t text_len;
};

// Writes the plaintext for an introduced DM into `out` (at least kHeaderLen + text_len
// bytes). Returns the number of bytes written, or 0 if the text is too long or the attempt
// is above 3 (an introduction is only ever a first attempt; see the #2327 plan, C2).
inline size_t encode(uint8_t* out, size_t out_cap, uint32_t timestamp, uint8_t attempt,
                     const char* text, size_t text_len) {
  if (out == nullptr || (text == nullptr && text_len > 0)) return 0;
  if (attempt > 3) return 0;
  if (text_len > kMaxIntroText) return 0;
  if (out_cap < kHeaderLen + text_len) return 0;
  memcpy(out, &timestamp, 4);
  out[4] = kIntroDmSubType;
  out[5] = (uint8_t)(attempt & 3);
  if (text_len > 0) memcpy(&out[kHeaderLen], text, text_len);
  return kHeaderLen + text_len;
}

// Reads a decrypted ANON_REQ plaintext. Returns false unless it is an introduced DM with
// a plain-text flags byte. Trailing zero padding from the block cipher is not text.
inline bool decode(const uint8_t* data, size_t len, Decoded& out) {
  if (data == nullptr || len < kHeaderLen) return false;
  if (data[4] != kIntroDmSubType) return false;
  if ((data[5] >> 2) != 0) return false;  // only TXT_TYPE_PLAIN may be introduced
  size_t text_len = len - kHeaderLen;
  const uint8_t* text = &data[kHeaderLen];
  const void* nul = memchr(text, 0, text_len);
  if (nul != nullptr) text_len = (size_t)((const uint8_t*)nul - text);
  if (text_len > kMaxIntroText) return false;
  memcpy(&out.timestamp, data, 4);
  out.flags = data[5];
  out.text = (const char*)text;
  out.text_len = text_len;
  return true;
}

// Rebuilds the bytes a plain DM's ACK is computed over: timestamp . flags . text.
// The caller hashes them with the SENDER's public key, as BaseChatMesh does. Returns the
// length written, or 0 if `out_cap` is too small.
inline size_t ackInput(uint8_t* out, size_t out_cap, const Decoded& d) {
  if (out == nullptr || out_cap < 5 + d.text_len) return 0;
  memcpy(out, &d.timestamp, 4);
  out[4] = d.flags;
  if (d.text_len > 0) memcpy(&out[5], d.text, d.text_len);
  return 5 + d.text_len;
}

// ---- Receipts (#2327 B6/C3, option (b)) -------------------------------------------
//
// The recipient answers an introduction over the air with ordinary path-return ACKs
// whose 4-byte value is the message's expected ACK XORed with one of these masks:
//
//   held     ack ^ kHeldMask      the recipient queued it, awaiting acceptance
//   revoked  ack ^ kRevokedMask   followed by one reason byte (RevokeReason, IntroHold.h)
//   delivered: the plain ack, unmasked, sent when the user accepts
//
// A stock sender finds no match for a masked value in its expected-ACK table and ignores
// it, exactly as for any ACK that isn't its own. The masks are distinct and non-zero, so
// none of the three values can equal another for the same ack. A masked value can match
// an unrelated pending ACK only by a 32-bit coincidence.
//
// The reason byte travels in the path return's extra, after the 4 ack bytes. It is read
// where extra_len is known (onContactPathRecv), never inside processAck(), which takes a
// bare pointer and is also fed a 4-byte stack value by the plain-ACK path.
constexpr uint32_t kHeldMask = 0x48454C44u;      // "HELD"
constexpr uint32_t kRevokedMask = 0x52564B44u;   // "RVKD"
static_assert(kHeldMask != 0 && kRevokedMask != 0 && kHeldMask != kRevokedMask,
              "receipt masks must be distinct and non-zero");

inline uint32_t heldAck(uint32_t ack) { return ack ^ kHeldMask; }
inline uint32_t revokedAck(uint32_t ack) { return ack ^ kRevokedMask; }

enum class Receipt : uint8_t { None, Held, Revoked };

// Classify an incoming ACK value against one expected ack.
inline Receipt classify(uint32_t incoming, uint32_t expected) {
  if (incoming == heldAck(expected)) return Receipt::Held;
  if (incoming == revokedAck(expected)) return Receipt::Revoked;
  return Receipt::None;
}

// Does an incoming ACK value answer this expected ack at all, and how? Delivered is the
// plain value. An empty slot (expected 0) matches nothing.
enum class AckMatch : uint8_t { None, Delivered, Held, Revoked };

inline AckMatch matchAck(uint32_t incoming, uint32_t expected) {
  if (expected == 0) return AckMatch::None;
  if (incoming == expected) return AckMatch::Delivered;
  switch (classify(incoming, expected)) {
    case Receipt::Held: return AckMatch::Held;
    case Receipt::Revoked: return AckMatch::Revoked;
    default: return AckMatch::None;
  }
}

// WHY A DIRECT-SENT INTRODUCTION'S REPLY MUST NOT UPDATE THE ROUTE. Every reply to an
// introduction -- held, revoked, or the delivery ACK on accept -- is a flooded path return
// carrying the path the introduction ARRIVED on. A direct packet arrives with no path, so
// that reply carries zero hops, and BaseChatMesh::onContactPathRecv replaces the sender's
// route with it unconditionally. A good multi-hop route would become "neighbour", and every
// DM after it would go nowhere until the path was reset. The sender records that the
// introduction went direct, and keeps its route when the reply comes.

// ---- Proven contacts (#2327 C1) ---------------------------------------------------
//
// Contacts we have received something decryptable from: a DM, an ACK, a path return.
// Any of those means they hold our key, so a DM to them needs no introduction. RAM only,
// a ring that overwrites its oldest entry. After a reboot it starts empty, and the first
// DM to each contact goes out as an introduction again. That costs nothing with an
// Offband recipient, which delivers an introduction from a known contact as an ordinary
// DM. A stock-firmware recipient discards it, and the DM arrives on the first plain
// retry instead.
template <size_t N = 32>
class ProvenSet {
  static_assert(N >= 1, "at least one entry");
  static constexpr size_t kPrefix = 8;   // collisions are harmless: a false "proven" sends plain
  uint8_t _keys[N][kPrefix];
  size_t _used = 0;
  size_t _next = 0;

public:
  ProvenSet() { memset(_keys, 0, sizeof(_keys)); }

  bool contains(const uint8_t* key) const {
    for (size_t i = 0; i < _used; i++) if (memcmp(_keys[i], key, kPrefix) == 0) return true;
    return false;
  }

  void add(const uint8_t* key) {
    if (key == nullptr || contains(key)) return;
    memcpy(_keys[_next], key, kPrefix);
    _next = (_next + 1) % N;
    if (_used < N) _used++;
  }

  size_t size() const { return _used; }
};

}  // namespace intro_dm
}  // namespace offband
