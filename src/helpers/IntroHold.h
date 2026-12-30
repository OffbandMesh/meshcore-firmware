#pragma once

// Held single-key DM introductions on the RECEIVING companion (#2327 B2, Epic #2330).
//
// WHAT THIS FILE IS. The queue and every rule about it -- capacity, the per-sender cap,
// replay, expiry, delivery on accept, decline -- with no radio, no mesh and no clock of
// its own, so each branch is walked by host tests (test/test_intro_hold). The caller
// supplies "now" and does the sending; this file only decides.
//
// WHY EVERY EXIT IS REPORTED. Under the owner's option (b) ruling the sender's client
// shows "awaiting acceptance" while a message sits here. A hold that ends without
// delivery and without telling the sender would leave that state standing until the
// sender's own 24 h timer, which is the false-state bug option (b) exists to avoid. So
// every way an entry leaves the queue other than delivery hands its ack back to the
// caller, which sends the revoked receipt. The one exit nothing can report -- a reboot
// wiping RAM -- is covered by the sender's timer (plan section 3a).
//
// The entry keeps the ACK this sender expects (computed by the caller from the plain-DM
// formula, IntroDm.h ackInput) and the inbound path, so the receipts and the delivery ACK
// can be sent without a contact.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <MeshCore.h>
#include <helpers/IntroDm.h>
#include <helpers/IntroHoldSecs.h>   // kDefaultHoldSecs, plan choice 7

// Sized for a room full of strangers (a conference), not for two people meeting. 32
// entries cost the T1000-E build 5.8 KB of static RAM (70.4% -> 72.9%), and the QCC badge
// is nRF52 too, so one size for every board. A full queue replaces its oldest entry
// (hold() below), so the size decides how long a message can wait, never whether a new
// one is accepted.
//
// 0 turns holding OFF for a board, through the HeldIntros<0> specialization below: the
// member costs nothing and every introduction is refused with the ordinary RefusedFull
// path, so the sender still gets a revoked receipt (reason Full) and is never left
// guessing. Only the RECEIVING side is off; such a board still sends introductions.
//
// Off on the Heltec V2 companions by owner decision (#2557, 2026-12-27) -- see
// variants/heltec_v2/platformio.ini for why that board and not the family.
#ifndef OFFBAND_INTRO_HELD
#define OFFBAND_INTRO_HELD 32
#endif
#ifndef OFFBAND_INTRO_PER_SENDER
#define OFFBAND_INTRO_PER_SENDER 2
#endif

namespace offband {
namespace intro_dm {

// Revoke reasons, as reserved for INTRO_REVOKED [0xC5][0x21][ack:4][reason] (#2432).
enum class RevokeReason : uint8_t {
  Full = 1,        // per-sender cap reached, or replaced by a newer one in a full queue
  Expired = 2,
  Declined = 3,
  Blocked = 4,
  IntroOff = 5,
};

// False on a board built with -D OFFBAND_INTRO_HELD=0 (#2557). Such a board cannot hold an
// introduction, so it declines to accept one at all: the receive path treats it exactly as a
// node whose owner set `dm.intro off`. See the HeldIntros<0> specialization below for why
// that is a gate and not a refusal on the radio.
constexpr bool kHoldingEnabled = (OFFBAND_INTRO_HELD > 0);

// HeldIntro::path_len for a message that arrived DIRECT. It has no path to send back, and a
// path return carrying an empty one would overwrite the sender's stored route with zero
// hops (plan review finding 1), so its receipts go as bare ACKs. Same value MeshCore uses
// for "no known path" (OUT_PATH_UNKNOWN), and never a valid encoded path length.
constexpr uint8_t kArrivedDirect = 0xFF;

struct HeldIntro {
  uint8_t pub_key[PUB_KEY_SIZE];
  uint32_t timestamp;     // sender's
  uint32_t held_at;       // ours: uptime seconds, never the RTC (an RTC set after boot jumps)
  uint32_t ack;           // the ACK the sender expects for this attempt
  uint8_t flags;
  uint8_t text_len;
  char text[kMaxHeldText];   // an ordinary TXT_MSG's text, up to MAX_TEXT_LEN (E1)
  uint8_t path_len;       // raw MeshCore path_len byte as a flood carried it, or kArrivedDirect
  uint8_t path[MAX_PATH_SIZE];
  bool used;
};

enum class HoldResult : uint8_t {
  Held,          // queued; send the held receipt
  Duplicate,     // the same message is already held (a resend); send the held receipt again
  Replay,        // older than one already held from this sender; drop silently
  RefusedFull,   // send a revoked receipt, reason Full
  Invalid,       // bad arguments; drop
  HeldReplaced,  // queued in place of the oldest entry, which was copied out: send the held
                 // receipt for the new one and a revoked receipt (Full) for the one replaced
};

// Uptime in seconds that never wraps with the 32-bit millisecond clock. getMillis()/1000
// drops back to zero every 49.7 days, and expire() reads a clock that went backwards as
// "no time passed", so a hold straddling the wrap would outlive its 24 h by weeks.
// Accumulates the unsigned millisecond difference instead. It must be fed at least once
// per wrap; the companion feeds it every minute.
class UptimeSecs {
  uint32_t _last_ms = 0;
  uint32_t _rem_ms = 0;
  uint32_t _secs = 0;
  bool _started = false;

public:
  uint32_t update(uint32_t now_ms) {
    if (!_started) {
      _started = true;
      _last_ms = now_ms;
      _secs = now_ms / 1000;
      _rem_ms = now_ms % 1000;
      return _secs;
    }
    const uint32_t d = now_ms - _last_ms;   // unsigned: correct across the wrap
    _last_ms = now_ms;
    _secs += d / 1000;
    _rem_ms += d % 1000;
    if (_rem_ms >= 1000) { _secs++; _rem_ms -= 1000; }
    return _secs;
  }
};

template <size_t N = OFFBAND_INTRO_HELD, size_t PerSender = OFFBAND_INTRO_PER_SENDER>
class HeldIntros {
  static_assert(N >= 1, "at least one held introduction; use HeldIntros<0> to turn it off");
  static_assert(PerSender >= 1 && PerSender <= N, "per-sender cap must fit the queue");
  HeldIntros(const HeldIntros&) = delete;
  HeldIntros& operator=(const HeldIntros&) = delete;

  HeldIntro _slots[N];

  static bool sameKey(const HeldIntro& h, const uint8_t* key) {
    return memcmp(h.pub_key, key, PUB_KEY_SIZE) == 0;
  }

public:
  HeldIntros() { clear(); }

  void clear() { memset(_slots, 0, sizeof(_slots)); }

  size_t count() const {
    size_t n = 0;
    for (const auto& h : _slots) n += h.used ? 1 : 0;
    return n;
  }

  size_t countFrom(const uint8_t* key) const {
    size_t n = 0;
    for (const auto& h : _slots) n += (h.used && sameKey(h, key)) ? 1 : 0;
    return n;
  }

  // Queue an introduction that already passed its MAC check and decoded (IntroDm.h).
  //
  // When the queue is full and `replaced` is given, the oldest entry (by arrival) is copied
  // into *replaced and its slot reused: at a conference the stranger who just sent is the
  // one most likely still nearby. The caller must revoke *replaced, which is why replacing
  // needs the out-parameter: without one there is nobody to tell that sender, so a full
  // queue refuses the newest instead. The per-sender cap always refuses, so one sender can
  // never push everyone else out.
  HoldResult hold(const uint8_t* key, const Decoded& d, uint32_t ack, const uint8_t* path,
                  uint8_t path_len, uint8_t path_bytes, uint32_t now, HeldIntro* replaced = nullptr) {
    if (key == nullptr || d.text_len > kMaxHeldText || path_bytes > MAX_PATH_SIZE ||
        (path_bytes > 0 && path == nullptr)) {
      return HoldResult::Invalid;
    }
    HeldIntro* free_slot = nullptr;
    size_t from_sender = 0;
    for (auto& h : _slots) {
      if (!h.used) { if (free_slot == nullptr) free_slot = &h; continue; }
      if (!sameKey(h, key)) continue;
      from_sender++;
      if (h.ack == ack) return HoldResult::Duplicate;
      // The same message on a later attempt (K9): its ACK differs, because the attempt
      // number is in the flags byte the ACK covers, but it is one message and must be
      // delivered once. Keep the newest attempt's ACK, the one the sender is most likely
      // still waiting on, so the receipt for this attempt and the delivery ACK match it.
      if (h.timestamp == d.timestamp && h.text_len == d.text_len &&
          (d.text_len == 0 || memcmp(h.text, d.text, d.text_len) == 0)) {
        h.ack = ack;
        return HoldResult::Duplicate;
      }
      if (d.timestamp < h.timestamp) return HoldResult::Replay;
    }
    if (from_sender >= PerSender) return HoldResult::RefusedFull;
    bool did_replace = false;
    if (free_slot == nullptr) {
      if (replaced == nullptr) return HoldResult::RefusedFull;
      for (auto& h : _slots) {   // full, so every slot is used; oldest arrival, first on a tie
        if (free_slot == nullptr || (int32_t)(h.held_at - free_slot->held_at) < 0) free_slot = &h;
      }
      *replaced = *free_slot;
      did_replace = true;
    }

    HeldIntro& h = *free_slot;
    memcpy(h.pub_key, key, PUB_KEY_SIZE);
    h.timestamp = d.timestamp;
    h.held_at = now;
    h.ack = ack;
    h.flags = d.flags;
    h.text_len = (uint8_t)d.text_len;
    if (d.text_len > 0) memcpy(h.text, d.text, d.text_len);
    h.path_len = path_len;
    if (path_bytes > 0) memcpy(h.path, path, path_bytes);
    h.used = true;
    return did_replace ? HoldResult::HeldReplaced : HoldResult::Held;
  }

  static constexpr size_t kSlots = N;

  // The key held in slot `i` when that slot is the first used one for its sender, else
  // nullptr. A paced drain walks the distinct senders with a plain index across loop
  // passes, so nothing has to be copied out of the queue (#2493).
  const uint8_t* senderAt(size_t i) const {
    if (i >= N || !_slots[i].used) return nullptr;
    for (size_t j = 0; j < i; j++)
      if (_slots[j].used && sameKey(_slots[j], _slots[i].pub_key)) return nullptr;
    return _slots[i].pub_key;
  }

  // Call `visit(key)` once for each distinct sender with something held, so a client that
  // connects after the hold can still be offered them. Returns how many senders.
  template <typename F>
  size_t forEachSender(F&& visit) const {
    size_t n = 0;
    for (size_t i = 0; i < N; i++) {
      if (!_slots[i].used) continue;
      bool seen = false;
      for (size_t j = 0; j < i && !seen; j++) seen = _slots[j].used && sameKey(_slots[j], _slots[i].pub_key);
      if (seen) continue;
      visit(_slots[i].pub_key);
      n++;
    }
    return n;
  }

  // The sender is now a contact: hand every held message from them to `deliver`, oldest
  // first, and free the slots. Returns how many were delivered.
  template <typename F>
  size_t release(const uint8_t* key, F&& deliver) {
    size_t n = 0;
    for (;;) {
      HeldIntro* oldest = nullptr;
      for (auto& h : _slots) {
        if (h.used && sameKey(h, key) && (oldest == nullptr || h.timestamp < oldest->timestamp)) oldest = &h;
      }
      if (oldest == nullptr) return n;
      deliver(*oldest);
      oldest->used = false;
      n++;
    }
  }

  // Drop every held message from `key` (declined, blocked, or introductions turned off),
  // handing each ack to `revoke`. Returns how many were dropped.
  template <typename F>
  size_t drop(const uint8_t* key, F&& revoke) {
    size_t n = 0;
    for (auto& h : _slots) {
      if (h.used && sameKey(h, key)) { revoke(h); h.used = false; n++; }
    }
    return n;
  }

  // Drop everything held (introductions turned off), handing each to `revoke`.
  template <typename F>
  size_t dropAll(F&& revoke) {
    size_t n = 0;
    for (auto& h : _slots) {
      if (h.used) { revoke(h); h.used = false; n++; }
    }
    return n;
  }

  // Drop every entry held for `hold_secs` or longer as of `now`. A clock that went
  // backwards (now < held_at) counts as zero elapsed, never as expired: an RTC fix after
  // boot must not mass-revoke the queue.
  template <typename F>
  size_t expire(uint32_t now, uint32_t hold_secs, F&& revoke) {
    size_t n = 0;
    for (auto& h : _slots) {
      if (!h.used || now < h.held_at) continue;
      if (now - h.held_at >= hold_secs) { revoke(h); h.used = false; n++; }
    }
    return n;
  }
};

// ---- Holding turned off for a board: HeldIntros<0> (#2557) --------------------------
//
// A board that cannot afford the queue's static RAM gets this instead, by building with
// -D OFFBAND_INTRO_HELD=0. It stores nothing: one byte for the object itself, no slot.
//
// `kHoldingEnabled` below is the compile-time companion to this. A board built with
// holding off ALSO stops accepting introductions at the DMK1 gate (MyMesh.cpp), exactly
// as a node whose owner set `dm.intro off` already does, so a stranger's introduction is
// ignored and hold() is never reached from the air at all. That is deliberate, and it is
// why this class does not answer on the radio:
//
//   An earlier draft had hold() return RefusedFull so the caller's existing revoke arm
//   would tell the sender. On a board with a real queue that arm fires once a queue is
//   genuinely full. With N = 0 it would fire for EVERY valid introduction, including a
//   byte-for-byte replay that a real queue drops silently -- one transmission per inbound
//   packet, routed back along the path the packet itself supplied. On shared, duty-cycle
//   regulated airtime that is an attacker-driven reflector and a battery drain, and
//   answering on attempt 1 (where a real board never refuses a NEW sender) fingerprints
//   the board besides. Reason Full would also have been untrue: the queue is not full,
//   the feature is off, and RevokeReason::IntroOff already exists for that.
//
// So hold() still returns RefusedFull as a belt-and-braces result for a caller that
// reaches it anyway -- it must return something, and refusing is the safe answer -- but
// the gate is what the behavior rests on. Nothing new goes on the wire either way, so a
// stock or Keymind sender sees nothing it has not already had to handle from a node with
// introductions switched off, and no client change is needed.
//
// This is a deliberate partial specialization of the public surface rather than a run of
// `if (N == 0)` branches through the primary template. Two reasons. It carries no slot,
// where a `_slots[N ? N : 1]` dummy would still cost a 244-byte entry. And a method added
// to the primary template later fails to compile at its call site here, loudly, instead of
// quietly operating on a slot that is never read.
template <size_t PerSender>
class HeldIntros<0, PerSender> {
  // The primary template's own assert does not apply to a specialization, so repeat it:
  // -D OFFBAND_INTRO_HELD=0 -D OFFBAND_INTRO_PER_SENDER=0 would otherwise slip through.
  static_assert(PerSender >= 1, "per-sender cap must be at least one, even with holding off");

  HeldIntros(const HeldIntros&) = delete;
  HeldIntros& operator=(const HeldIntros&) = delete;

public:
  HeldIntros() = default;

  void clear() {}
  size_t count() const { return 0; }
  size_t countFrom(const uint8_t*) const { return 0; }

  // `replaced` is left untouched: nothing was ever queued, so there is no older sender to
  // revoke, and the caller must not read it (its HeldReplaced arm is unreachable here).
  HoldResult hold(const uint8_t* key, const Decoded& d, uint32_t, const uint8_t* path, uint8_t,
                  uint8_t path_bytes, uint32_t, HeldIntro* = nullptr) {
    // Argument validation IDENTICAL to the primary template's, so a caller bug still
    // reports Invalid here rather than being masked by the refusal. Keep these in step:
    // dropping the path check made a null path with a non-zero length read as RefusedFull.
    if (key == nullptr || d.text_len > kMaxHeldText || path_bytes > MAX_PATH_SIZE ||
        (path_bytes > 0 && path == nullptr)) {
      return HoldResult::Invalid;
    }
    return HoldResult::RefusedFull;
  }

  template <typename F>
  size_t forEachSender(F&&) const { return 0; }
  template <typename F>
  size_t release(const uint8_t*, F&&) { return 0; }
  template <typename F>
  size_t drop(const uint8_t*, F&&) { return 0; }
  template <typename F>
  size_t dropAll(F&&) { return 0; }
  template <typename F>
  size_t expire(uint32_t, uint32_t, F&&) { return 0; }

  // #2490 (Epic F): the offer sweep and the 0x23 sweep walk the queue by slot. With no
  // slots there is nothing to walk, so a sweep over this finishes on its first step.
  static constexpr size_t kSlots = 0;
  const uint8_t* senderAt(size_t) const { return nullptr; }
};

// ---- Verified pending senders (#2327 section 3b, K6, K9, E2) ------------------------
//
// A sender whose DMK1 verified, while `dm.intro` is `ask` and the user hasn't accepted.
// Their TXT_MSGs reach us encrypted to a key pair we can't find among our contacts, so the
// mesh's unknown-sender hook tries each pending sender whose key starts with the packet's
// source hash, and a message that decrypts goes to the held queue.
//
// 32 entries, the same as the held queue, so a full room of strangers can each have one
// pending (review finding 4). A full list forgets one entry, in the order they were filled
// (a ring, so after forgets this is nearly but not strictly the oldest); messages already held
// from it stay held. An Offband sender introduces again on its next retry, because a retry
// that got no held receipt is not suppressed by an earlier DMR1 (IntroDm.h
// shouldIntroduce). A Keymind sender stops introducing for good once it has a DMR1, so its
// later DMs to us are lost until it reboots: the list is sized so that is rare.
//
// The name is kept so the client can be offered the sender again, under the name they
// signed, after it reconnects. The tag is the newest introduction seen from that key: an
// introduction no newer neither changes the name nor offers the sender again, but it may
// still be answered, so a sender whose clock went backwards still gets its DMR1.
// `replied_ms` paces DMR1 to one per key per minute, so replays and retries can't make us
// flood replies.
#ifndef OFFBAND_INTRO_PENDING
#define OFFBAND_INTRO_PENDING 32
#endif

constexpr uint32_t kReplyGapMs = 60UL * 1000UL;

struct PendingSender {
  uint8_t pub_key[PUB_KEY_SIZE];
  char name[kMaxNameLen + 1];
  uint32_t tag;
  uint32_t replied_ms;
  bool replied;
  bool used;
};

enum class NoteResult : uint8_t {
  New,     // first introduction from this key
  Newer,   // a later introduction from a key already pending: name and tag refreshed
  Stale,   // tag no newer than the last one seen: name kept, not offered again
  Invalid,
};

template <size_t N = OFFBAND_INTRO_PENDING>
class PendingSenders {
  static_assert(N >= 1, "at least one pending sender");
  PendingSenders(const PendingSenders&) = delete;
  PendingSenders& operator=(const PendingSenders&) = delete;

  PendingSender _slots[N];
  size_t _next = 0;   // ring: the next slot to fill when the list is full

  PendingSender* find(const uint8_t* key) {
    for (auto& p : _slots)
      if (p.used && memcmp(p.pub_key, key, PUB_KEY_SIZE) == 0) return &p;
    return nullptr;
  }

public:
  static constexpr size_t kSlots = N;

  PendingSenders() { clear(); }

  // Slot `i`'s sender, or nullptr for an empty slot: the walk the offer drain's pending
  // sweep makes (IntroOffer.h). Keys are unique here, so every sender appears once.
  const uint8_t* senderAt(size_t i) const {
    return i < N && _slots[i].used ? _slots[i].pub_key : nullptr;
  }

  void clear() {
    memset(_slots, 0, sizeof(_slots));
    _next = 0;
  }

  size_t count() const {
    size_t n = 0;
    for (const auto& p : _slots) n += p.used ? 1 : 0;
    return n;
  }

  const PendingSender* get(const uint8_t* key) const {
    return const_cast<PendingSenders*>(this)->find(key);
  }

  // Record a verified introduction. `name` need not be terminated; it is cut to 31 bytes.
  NoteResult note(const uint8_t* key, const char* name, size_t name_len, uint32_t tag) {
    if (key == nullptr || (name == nullptr && name_len > 0)) return NoteResult::Invalid;
    if (name_len > kMaxNameLen) name_len = kMaxNameLen;
    PendingSender* p = find(key);
    NoteResult r = NoteResult::Newer;
    if (p != nullptr) {
      if ((int32_t)(tag - p->tag) <= 0) return NoteResult::Stale;
    } else {
      p = nullptr;
      for (auto& s : _slots) if (!s.used) { p = &s; break; }
      if (p == nullptr) {   // full: the oldest goes
        p = &_slots[_next];
        _next = (_next + 1) % N;
      }
      memset(p, 0, sizeof(*p));
      memcpy(p->pub_key, key, PUB_KEY_SIZE);
      p->used = true;
      r = NoteResult::New;
    }
    p->tag = tag;
    memset(p->name, 0, sizeof(p->name));
    if (name_len > 0) memcpy(p->name, name, name_len);
    return r;
  }

  // Should a DMR1 go to `key` now? True at most once per kReplyGapMs per key, and records
  // the reply when it says yes. A key that isn't pending gets none.
  bool replyDue(const uint8_t* key, uint32_t now_ms) {
    PendingSender* p = find(key);
    if (p == nullptr) return false;
    if (p->replied && (uint32_t)(now_ms - p->replied_ms) < kReplyGapMs) return false;
    p->replied = true;
    p->replied_ms = now_ms;
    return true;
  }

  // Accepted, declined or blocked: no longer pending.
  bool forget(const uint8_t* key) {
    PendingSender* p = find(key);
    if (p == nullptr) return false;
    p->used = false;
    return true;
  }

  // Call `visit(p)` for each pending sender whose key starts with `hash`, the one-byte
  // source hash a TXT_MSG carries. Stops early if `visit` returns true.
  template <typename F>
  bool forEachMatching(uint8_t hash, F&& visit) const {
    for (const auto& p : _slots)
      if (p.used && p.pub_key[0] == hash && visit(p)) return true;
    return false;
  }
};

// ---- Requests, for the recipient's own screen (Epic Z, #2633) ---------------------------
//
// The on-device GUI shows the same requests the client's 0x23 sweep lists: each distinct
// sender with at least one message held, under the name they signed, or `intro-XXYYZZ`
// when the pending entry that held the name is gone (the name MyMesh's introContactFor
// gives the contact, and the client is sent).

struct IntroRequest {
  uint8_t pub_key[PUB_KEY_SIZE];
  char name[kMaxNameLen + 1];   // NUL-terminated
  uint8_t held;                 // messages waiting, capped at 255
};

// `intro-XXYYZZ` from the key's first three bytes, NUL-terminated, cut to `n`.
inline void introRequestName(char* out, size_t n, const uint8_t* key) {
  if (n) snprintf(out, n, "intro-%02X%02X%02X", key[0], key[1], key[2]);
}

// The name an introduced sender goes by everywhere: the one they signed, else
// `intro-XXYYZZ`. NUL-terminated, cut to `n`. The GUI's request list (introRequests below)
// and MyMesh's introContactFor -- the contact, the client's 0x23 list and the alert -- all
// take it from here, so the two screens cannot name one sender differently (#2870).
inline void introSenderName(char* out, size_t n, const uint8_t* key, const char* signed_name) {
  if (n == 0) return;
  if (signed_name != nullptr && signed_name[0] != 0) {
    strncpy(out, signed_name, n - 1);
    out[n - 1] = 0;
  } else {
    introRequestName(out, n, key);
  }
}

// Fill `out` with up to `max` requests, in the held queue's order. Returns how many.
template <typename Held, typename Pending>
size_t introRequests(const Held& held, const Pending& pending, IntroRequest* out, size_t max) {
  size_t n = 0;
  for (size_t i = 0; i < Held::kSlots && n < max; i++) {
    const uint8_t* key = held.senderAt(i);   // first slot of each sender only
    if (key == nullptr) continue;
    IntroRequest& r = out[n++];
    memcpy(r.pub_key, key, PUB_KEY_SIZE);
    const auto* p = pending.get(key);
    introSenderName(r.name, sizeof r.name, key, p != nullptr ? p->name : nullptr);
    const size_t c = held.countFrom(key);
    r.held = c > 255 ? 255 : uint8_t(c);
  }
  return n;
}

// Decline `key`: forget it as pending and drop everything held from it, handing each
// dropped message to `revoke` (MyMesh sends the sender its Declined receipt). The one
// body the client's 0x22 and the GUI's Decline both run. Returns how many were dropped.
template <typename Held, typename Pending, typename F>
size_t declineSender(Held& held, Pending& pending, const uint8_t* key, F&& revoke) {
  pending.forget(key);   // #2483 E2: stop decrypting their DMs, held or not
  return held.drop(key, revoke);
}

// What follows an add that the operator or the `auto` mode asked for.
//   Ok           the client asked (CMD_ADD_UPDATE_CONTACT): it gets its OK frame.
//   PushContact  the radio added it (the GUI's Accept, or `dm.intro auto`): the new contact
//                is pushed to a connected client, which did not ask and would not know.
enum class AddReply : uint8_t { Ok, PushContact };

// Every add of an introduced sender, in one order (Epic Z, #2633; #2870): add, mark the
// table for its lazy write, reply, then release what was held. The reply goes BEFORE the
// released messages, so a client hears about the contact before its first message
// arrives. `ops` supplies, from MyMesh:
//   bool add()                    the table accepted it
//   void markDirty()              schedule the lazy contacts write
//   const C* find()               the contact as stored, or nullptr
//   void replyOk()                write the OK frame
//   bool connected()              a client is connected
//   void push(const C&)           push PUSH_CODE_NEW_ADVERT for it
//   void release(const C&)        deliver what was held from it
// False if the table refused it: nothing else happens, and the hold stays until it expires.
template <typename Ops>
bool addAndRelease(Ops& ops, AddReply reply) {
  if (!ops.add()) return false;
  ops.markDirty();
  const auto* added = ops.find();
  if (reply == AddReply::Ok) ops.replyOk();
  else if (added != nullptr && ops.connected()) ops.push(*added);
  if (added != nullptr) ops.release(*added);
  return true;
}

}  // namespace intro_dm
}  // namespace offband
