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
#include <string.h>

#include <MeshCore.h>
#include <helpers/IntroDm.h>

// Sized for a room full of strangers (a conference), not for two people meeting. 32
// entries cost the T1000-E build 5.8 KB of static RAM (70.4% -> 72.9%), and the QCC badge
// is nRF52 too, so one size for every board. A full queue replaces its oldest entry
// (hold() below), so the size decides how long a message can wait, never whether a new
// one is accepted.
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

constexpr uint32_t kDefaultHoldSecs = 24UL * 60UL * 60UL;   // plan choice 7

struct HeldIntro {
  uint8_t pub_key[PUB_KEY_SIZE];
  uint32_t timestamp;     // sender's
  uint32_t held_at;       // ours: uptime seconds, never the RTC (an RTC set after boot jumps)
  uint32_t ack;           // the ACK the sender expects for this attempt
  uint8_t flags;
  uint8_t text_len;
  char text[kMaxHeldText];   // an ordinary TXT_MSG's text, up to MAX_TEXT_LEN (E1)
  uint8_t path_len;       // raw MeshCore path_len byte, as the packet carried it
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
  static_assert(N >= 1, "at least one held introduction");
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

}  // namespace intro_dm
}  // namespace offband
