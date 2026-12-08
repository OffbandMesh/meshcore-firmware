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

// ---- The Keymind Cascade introduction: DMK1 and DMR1 (#2327 section 3b, E1) --------
//
// Keymind Cascade's one-key DM, byte for byte, so an Offband radio and a Keymind radio can
// introduce themselves to each other (plan K2, K3, K5, K7, K8). The introduction carries no
// text: the message itself follows as an ordinary full-length TXT_MSG.
//
//   DMK1, in an ANON_REQ:
//     tag(4, LE) . "DMK1" . name(1..31) . 0x00 . sig(64)
//     sig = Ed25519 by the sender over  recipient_pub(32) . tag . "DMK1" . name . 0x00
//   DMR1, in a RESPONSE datagram, from the recipient back to the introducer:
//     tag(4, copied from the DMK1) . "DMR1" . sig(64)
//     sig = Ed25519 by the recipient over  introducer_pub(32) . tag . "DMR1"
//
// WHERE THE SIGNATURE IS. Right after the name's NUL, never at the end of the buffer: the
// decrypted plaintext is block-aligned, so zero padding follows the signature. A decoder
// that read the last 64 bytes would fail on almost every packet (K5).
//
// WHY THE RECIPIENT'S KEY IS SIGNED. It binds the introduction to one recipient, so a
// captured DMK1 can't be replayed to anyone else (K3). The same holds for DMR1 and the
// introducer (K7).
//
// Signing and verifying are callables, so this file needs no identity and the host tests
// run the real Ed25519:
//   sign(uint8_t* sig_out, const uint8_t* msg, int msg_len)
//   verify(const uint8_t* sig, const uint8_t* msg, int msg_len) -> bool
// The caller binds the right key: its own identity to sign, the header key of the packet
// (DMK1) or the contact's key (DMR1) to verify.

constexpr uint8_t kIntroMarker[4] = {'D', 'M', 'K', '1'};
constexpr uint8_t kReplyMarker[4] = {'D', 'M', 'R', '1'};
constexpr size_t kTagLen = 4;
constexpr size_t kMarkerLen = 4;
constexpr size_t kMaxNameLen = 31;                           // ContactInfo::name is 32 with its NUL
constexpr size_t kNameWindow = kMaxNameLen + 1;              // where the NUL must fall (K5)
constexpr size_t kIntroFixed = kTagLen + kMarkerLen;         // before the name
constexpr size_t kMinIntroLen = kIntroFixed + 2 + SIGNATURE_SIZE;                 // 74 (K5)
constexpr size_t kMaxIntroLen = kIntroFixed + kNameWindow + SIGNATURE_SIZE;       // 104 (K2)
constexpr size_t kReplyLen = kTagLen + kMarkerLen + SIGNATURE_SIZE;               // 72 (K7)
constexpr size_t kReplyMaxPadded = kReplyLen + CIPHER_BLOCK_SIZE;                 // 88, exclusive (K8)

static_assert(kMinIntroLen == 74 && kMaxIntroLen == 104 && kReplyLen == 72,
              "K2/K5/K7 lengths are Keymind's wire format and must not move");
static_assert(kMaxIntroLen <= kMaxAnonPlain, "a DMK1 must always fit one ANON_REQ");

// The longest held message: an ordinary TXT_MSG's text (BaseChatMesh MAX_TEXT_LEN).
constexpr size_t kMaxHeldText = 10 * CIPHER_BLOCK_SIZE;
static_assert(kMaxHeldText == 160, "tracks BaseChatMesh.h MAX_TEXT_LEN");
constexpr size_t kMaxTxtAckInput = 5 + kMaxHeldText;   // ackInput() for a held TXT_MSG

// The name a sender with an empty node name introduces itself by (K2): "Unknown " and the
// first three bytes of its key in upper-case hex. `out` needs kFallbackNameLen + 1 bytes.
constexpr size_t kFallbackNameLen = 8 + 6;   // "Unknown " + XXYYZZ
inline void fallbackName(char* out, const uint8_t* sender_pub) {
  static const char hex[] = "0123456789ABCDEF";
  memcpy(out, "Unknown ", 8);
  for (int i = 0; i < 3; i++) {
    out[8 + 2 * i] = hex[sender_pub[i] >> 4];
    out[9 + 2 * i] = hex[sender_pub[i] & 0x0F];
  }
  out[kFallbackNameLen] = 0;
}

// Writes a DMK1 plaintext into `out` and signs it. `name` may be empty or null, which sends
// the fallback name; a longer name is cut to 31 bytes, as Keymind does. Returns the length
// (74..104), or 0 if `out_cap` is too small or a key is missing.
template <typename Signer>
size_t encodeIntro(uint8_t* out, size_t out_cap, uint32_t tag, const char* name,
                   const uint8_t* sender_pub, const uint8_t* recipient_pub, Signer&& sign) {
  if (out == nullptr || sender_pub == nullptr || recipient_pub == nullptr) return 0;
  char fallback[kFallbackNameLen + 1];
  if (name == nullptr || name[0] == 0) {
    fallbackName(fallback, sender_pub);
    name = fallback;
  }
  const size_t name_len = strnlen(name, kMaxNameLen);
  const size_t body_len = kIntroFixed + name_len + 1;
  if (out_cap < body_len + SIGNATURE_SIZE) return 0;
  memcpy(out, &tag, kTagLen);
  memcpy(out + kTagLen, kIntroMarker, kMarkerLen);
  memcpy(out + kIntroFixed, name, name_len);
  out[kIntroFixed + name_len] = 0;

  uint8_t msg[PUB_KEY_SIZE + kIntroFixed + kNameWindow];
  memcpy(msg, recipient_pub, PUB_KEY_SIZE);
  memcpy(msg + PUB_KEY_SIZE, out, body_len);
  sign(out + body_len, msg, (int)(PUB_KEY_SIZE + body_len));
  return body_len + SIGNATURE_SIZE;
}

struct Intro {
  uint32_t tag;
  const char* name;   // points into the caller's buffer, NUL-terminated there
  size_t name_len;    // 1..31
};

// Reads a decrypted ANON_REQ plaintext as a DMK1 and checks its signature (K5). `my_pub` is
// the receiver's own key, which the signature must cover; `verify` checks with the key the
// packet header carried. Returns false for anything that is not a well-formed, correctly
// signed introduction to us. Bytes after the signature (block padding) are ignored.
template <typename Verifier>
bool readIntro(const uint8_t* data, size_t len, const uint8_t* my_pub, Verifier&& verify, Intro& out) {
  if (data == nullptr || my_pub == nullptr || len < kMinIntroLen) return false;
  if (memcmp(data + kTagLen, kIntroMarker, kMarkerLen) != 0) return false;
  const uint8_t* name = data + kIntroFixed;
  size_t window = len - kTagLen - kMarkerLen - SIGNATURE_SIZE;
  if (window > kNameWindow) window = kNameWindow;
  const uint8_t* nul = (const uint8_t*)memchr(name, 0, window);
  if (nul == nullptr || nul == name) return false;          // no NUL in the window, or empty
  const size_t name_len = (size_t)(nul - name);
  if (name_len > kMaxNameLen) return false;
  const size_t body_len = kIntroFixed + name_len + 1;
  if (body_len + SIGNATURE_SIZE > len) return false;

  uint8_t msg[PUB_KEY_SIZE + kIntroFixed + kNameWindow];
  memcpy(msg, my_pub, PUB_KEY_SIZE);
  memcpy(msg + PUB_KEY_SIZE, data, body_len);
  if (!verify(data + body_len, msg, (int)(PUB_KEY_SIZE + body_len))) return false;

  memcpy(&out.tag, data, kTagLen);
  out.name = (const char*)name;
  out.name_len = name_len;
  return true;
}

// Writes a DMR1 plaintext answering an introduction with `tag` from `introducer_pub`, and
// signs it. Returns kReplyLen, or 0 if `out_cap` is too small.
template <typename Signer>
size_t encodeReply(uint8_t* out, size_t out_cap, uint32_t tag, const uint8_t* introducer_pub, Signer&& sign) {
  if (out == nullptr || introducer_pub == nullptr || out_cap < kReplyLen) return 0;
  memcpy(out, &tag, kTagLen);
  memcpy(out + kTagLen, kReplyMarker, kMarkerLen);
  uint8_t msg[PUB_KEY_SIZE + kTagLen + kMarkerLen];
  memcpy(msg, introducer_pub, PUB_KEY_SIZE);
  memcpy(msg + PUB_KEY_SIZE, out, kTagLen + kMarkerLen);
  sign(out + kTagLen + kMarkerLen, msg, (int)sizeof(msg));
  return kReplyLen;
}

// Reads a decrypted TXT_MSG plaintext from a pending sender (K9): timestamp(4) . flags(1)
// . text. Only TXT_TYPE_PLAIN is held; CLI data and signed text are not. The text ends at
// the first NUL or at `len`, and the zero padding after it is not text. `flags` is the whole
// byte, attempt bits included, because the ACK covers it (BaseChatMesh::onPeerDataRecv).
inline bool readTxt(const uint8_t* data, size_t len, Decoded& out) {
  if (data == nullptr || len <= 5) return false;
  if ((data[4] >> 2) != 0) return false;   // TXT_TYPE_PLAIN only
  const uint8_t* text = data + 5;
  size_t text_len = len - 5;
  const void* nul = memchr(text, 0, text_len);
  if (nul != nullptr) text_len = (size_t)((const uint8_t*)nul - text);
  if (text_len == 0 || text_len > kMaxHeldText) return false;
  memcpy(&out.timestamp, data, 4);
  out.flags = data[4];
  out.text = (const char*)text;
  out.text_len = text_len;
  return true;
}

// Is this decrypted RESPONSE plaintext shaped like a DMR1? Length and marker only, no
// signature check: enough to decide that it must not be read as any other response (E3).
inline bool looksLikeReply(const uint8_t* data, size_t len) {
  return data != nullptr && len >= kReplyLen && len < kReplyMaxPadded &&
         memcmp(data + kTagLen, kReplyMarker, kMarkerLen) == 0;
}

// Reads a decrypted RESPONSE plaintext as a DMR1 to us (K8). `my_pub` is our own key, which
// the signature covers; `verify` checks with the contact's key. On success `tag` is the
// introduction it answers, which the caller matches against its last one to that contact.
template <typename Verifier>
bool readReply(const uint8_t* data, size_t len, const uint8_t* my_pub, Verifier&& verify, uint32_t& tag) {
  if (my_pub == nullptr || !looksLikeReply(data, len)) return false;
  uint8_t msg[PUB_KEY_SIZE + kTagLen + kMarkerLen];
  memcpy(msg, my_pub, PUB_KEY_SIZE);
  memcpy(msg + PUB_KEY_SIZE, data, kTagLen + kMarkerLen);
  if (!verify(data + kTagLen + kMarkerLen, msg, (int)sizeof(msg))) return false;
  memcpy(&tag, data, kTagLen);
  return true;
}

// ---- Introductions we sent (#2327 section 3b, K8, K11, E3) -------------------------
//
// The tag of our last DMK1 to each recent contact, and whether that contact answered with
// a DMR1. A DMR1 is accepted only for the tag of our LAST introduction to that contact
// (K8), so an old or replayed one does nothing. Once answered, we stop introducing to that
// contact: it has verified our key and is holding our messages for its user.
//
// Keymind keeps this in an 8-entry ring that a reboot clears (K8); so do we. A contact
// pushed out of the ring is introduced to again, which costs one packet and nothing else.
template <size_t N = 8>
class IntroducedSet {
  static_assert(N >= 1, "at least one entry");
  static constexpr size_t kPrefix = 8;   // a collision only skips or repeats an introduction
  struct Entry { uint8_t key[kPrefix]; uint32_t tag; bool replied; bool used; };
  Entry _e[N];
  size_t _next = 0;

  Entry* find(const uint8_t* key) {
    for (auto& e : _e) if (e.used && memcmp(e.key, key, kPrefix) == 0) return &e;
    return nullptr;
  }

public:
  IntroducedSet() { memset(_e, 0, sizeof(_e)); }

  // We just sent a DMK1 with `tag`. Each introduction resets the contact's state (K11).
  void introduced(const uint8_t* key, uint32_t tag) {
    if (key == nullptr) return;
    Entry* e = find(key);
    if (e == nullptr) {
      e = &_e[_next];
      _next = (_next + 1) % N;
      memcpy(e->key, key, kPrefix);
      e->used = true;
    }
    e->tag = tag;
    e->replied = false;
  }

  // A DMR1 whose signature already verified with this contact's key. True if it answers
  // our last introduction to them, the first time; it is then recorded.
  bool acceptReply(const uint8_t* key, uint32_t tag) {
    Entry* e = key ? find(key) : nullptr;
    if (e == nullptr || e->replied || e->tag != tag) return false;
    e->replied = true;
    return true;
  }

  bool replied(const uint8_t* key) const {
    for (const auto& e : _e)
      if (e.used && memcmp(e.key, key, kPrefix) == 0) return e.replied;
    return false;
  }
};

// K11's length gate: the text an introduced attempt may carry, as Keymind sends it.
inline bool introTextFits(size_t text_len, uint8_t attempt) {
  return text_len <= kMaxHeldText && (attempt <= 3 || text_len <= kMaxHeldText - 2);
}

// Does this attempt go out behind a DMK1 (K11, E3)? Every attempt, to a CHAT contact only,
// unless introductions are off, the contact has shown it holds our key (`proven`), or it
// answered an introduction with a DMR1. Chat-only is now the ONLY login guard: DMK1 puts
// 'D' at byte 4, which a stock repeater or sensor reads as a password login, and a room
// server reads the name as one (plan D13, 3b).
inline bool shouldIntroduce(bool is_chat, uint8_t intro_mode, bool proven, bool replied, size_t text_len,
                            uint8_t attempt) {
  return is_chat && intro_mode != 0 && !proven && !replied && introTextFits(text_len, attempt);
}

enum class ReplyResult : uint8_t {
  NotReply,   // not shaped like a DMR1: handle as any other response
  Accepted,   // answers our last introduction to this contact: stop introducing
  Ignored,    // shaped like a DMR1 but failed a check: drop it, and NEVER pass it on
};

// A RESPONSE from a contact, checked for DMR1 before anything else (K8, E3). `verify` checks
// with that contact's key.
template <size_t N, typename Verifier>
ReplyResult checkReply(const uint8_t* data, size_t len, const uint8_t* my_pub, const uint8_t* contact_pub,
                       Verifier&& verify, IntroducedSet<N>& introduced) {
  if (!looksLikeReply(data, len)) return ReplyResult::NotReply;
  uint32_t tag = 0;
  if (!readReply(data, len, my_pub, verify, tag)) return ReplyResult::Ignored;
  return introduced.acceptReply(contact_pub, tag) ? ReplyResult::Accepted : ReplyResult::Ignored;
}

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
