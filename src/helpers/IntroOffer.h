#pragma once
// When and how a held introduction's sender is offered to the companion client (#2327
// section 3c, Epic F #2490, task F1 #2493).
//
// The radio offers a sender it is holding messages from as a synthetic PUSH_CODE_NEW_ADVERT,
// so a client can accept it with the stock add command. It used to re-offer every held
// sender after EVERY contacts sync. The Offband client answers an advert for a node the
// radio hasn't saved with a since-filtered contacts sync, which can never return a held
// sender, so the two looped about once a second (meshcore-client#1399). The rule here ends
// that at the radio, for any client:
//
//   - At introduction time, offer only a sender that is NEW to the pending list. An Offband
//     sender introduces again before every attempt until it hears back, and each of those
//     would otherwise be another offer.
//   - After a contacts sync, re-offer only when it was a FULL sync (no `since` filter) that
//     ended normally. A since-filtered sync is a reconcile, not a refresh: re-offering after
//     it is the loop. A stalled or APP_START-terminated sync is not a completed refresh.
//
// Offers go out through a paced drain: one write per idle loop pass, only while the link
// accepts. The BLE send queue holds 12 frames and the held queue 32 senders, so writing
// them in one pass, as the old loop did, dropped the overflow silently.
//
// Pure: no radio, mesh or serial work, so every rule is walked by host tests.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "IntroHold.h"

namespace offband {
namespace intro_dm {

// How a contacts sync ended.
enum class SyncEnd : uint8_t {
  Normal,      // the end-of-contacts terminator was written
  Aborted,     // the stream stalled and was abandoned (STREAM_STALL_ABORT_MS)
  Terminated,  // CMD_APP_START arrived mid-stream and closed it
};

// Offer a sender when its DMK1 is noted? Only the first time it becomes pending.
inline bool offerOnIntro(NoteResult r) { return r == NoteResult::New; }

// Re-offer every held sender after a contacts sync? Only after a full refresh that ended
// normally. `since` is the sync's lastmod filter; 0 means unfiltered.
inline bool reofferAfterSync(uint32_t since, SyncEnd end) {
  return since == 0 && end == SyncEnd::Normal;
}

// The same rule with one addition: the FIRST sync of a connection that ends normally also
// re-offers, filtered or not. A client that reconnects and asks only for contacts changed
// since its last sync would otherwise never hear of a sender that introduced while it was
// away. Latched, so a client that re-syncs on every offer (meshcore-client#1399) gets one
// extra round per connection and no loop. `reset()` at each new connection.
class SyncReoffer {
  bool _done = false;

public:
  void reset() { _done = false; }
  bool onSyncEnd(uint32_t since, SyncEnd end) {
    if (end != SyncEnd::Normal) return false;   // the latch waits for a sync that finished
    bool first = !_done;
    _done = true;
    return first || reofferAfterSync(since, end);
  }
};

// A small FIFO of full keys waiting to be written, without duplicates. `push` refuses when
// full; the caller falls back to a sweep of the held queue, which covers every sender that
// has something held.
template <size_t M>
class KeyQueue {
  static_assert(M >= 1 && M <= 255, "queue size");
  uint8_t _keys[M][PUB_KEY_SIZE];
  uint8_t _n = 0;

public:
  size_t size() const { return _n; }
  bool empty() const { return _n == 0; }
  void clear() { _n = 0; }

  bool contains(const uint8_t* key) const {
    for (uint8_t i = 0; i < _n; i++)
      if (memcmp(_keys[i], key, PUB_KEY_SIZE) == 0) return true;
    return false;
  }

  // True if the key is queued (now or already); false only when the queue is full.
  bool push(const uint8_t* key) {
    if (key == nullptr) return false;
    if (contains(key)) return true;
    if (_n >= M) return false;
    memcpy(_keys[_n++], key, PUB_KEY_SIZE);
    return true;
  }

  const uint8_t* front() const { return _n ? _keys[0] : nullptr; }

  void pop() {
    if (_n == 0) return;
    memmove(_keys[0], _keys[1], (size_t)(_n - 1) * PUB_KEY_SIZE);
    _n--;
  }
};

// A walk over the held queue's distinct senders, one slot index per step, that survives
// across loop passes. Starting it again while it runs restarts from slot 0, so a later
// request is never served by the tail end of an earlier walk.
class SenderSweep {
  int16_t _i = -1;

public:
  void start() { _i = 0; }
  void stop() { _i = -1; }
  bool active() const { return _i >= 0; }
  size_t at() const { return (size_t)_i; }
  void next() { _i++; }
};

// One pass of a paced drain. Writes the queued keys first, then the sweep's senders, while
// `write(key)` accepts. Stops at the first refusal and leaves that key where it is, so it is
// written on a later pass rather than lost. When the sweep runs off the end of the held
// queue, `finish()` is called until it accepts (F2 writes its end marker there); only then
// does the sweep stop. Returns how many keys were written this pass.
template <size_t M, typename Held, typename Write, typename Finish>
size_t drainStep(KeyQueue<M>& queue, SenderSweep& sweep, const Held& held, Write&& write,
                 Finish&& finish) {
  size_t n = 0;
  while (const uint8_t* k = queue.front()) {
    if (!write(k)) return n;
    queue.pop();
    n++;
  }
  while (sweep.active()) {
    if (sweep.at() >= Held::kSlots) {
      if (!finish()) return n;
      sweep.stop();
      break;
    }
    const uint8_t* k = held.senderAt(sweep.at());
    if (k != nullptr) {
      if (!write(k)) return n;
      n++;
    }
    sweep.next();
  }
  return n;
}

template <size_t M, typename Held, typename Write>
size_t drainStep(KeyQueue<M>& queue, SenderSweep& sweep, const Held& held, Write&& write) {
  return drainStep(queue, sweep, held, write, [] { return true; });
}

// ---- INTRO_INBOUND: who is waiting, for the recipient's client (task F2 #2494) ----------
//
//   [code][sub][pubkey:32][held][name_len][name:name_len]
//
// `held` is how many messages from that key wait for the user to accept. 0 means nothing is
// waiting any more, and then the frame carries no name. Otherwise `name` is the name the
// sender signed (K2), unvalidated bytes, not NUL-terminated, 1-31 bytes; the radio's own
// `intro-XXYYZZ` when it no longer remembers one. An all-zero key with held 0 ends a sweep.
// `code`/`sub` are the 0xC5 frame and its sub-code (OffbandConfigProtocol.h), passed in so
// this header stays free of the companion's protocol table.
constexpr size_t kInboundHeaderLen = 2 + PUB_KEY_SIZE + 2;
constexpr size_t kInboundMaxLen = kInboundHeaderLen + kMaxNameLen;   // 67

// Returns the frame length, or 0 when it can't be written: no room, no key, a name over 31
// bytes, or a count above 0 with no name.
inline size_t encodeInbound(uint8_t* out, size_t cap, uint8_t code, uint8_t sub, const uint8_t* key,
                            size_t held, const char* name, size_t name_len) {
  if (out == nullptr || key == nullptr) return 0;
  if (held == 0) {
    name_len = 0;
  } else if (name == nullptr || name_len == 0 || name_len > kMaxNameLen) {
    return 0;
  }
  const size_t len = kInboundHeaderLen + name_len;
  if (cap < len) return 0;
  out[0] = code;
  out[1] = sub;
  memcpy(&out[2], key, PUB_KEY_SIZE);
  out[2 + PUB_KEY_SIZE] = (uint8_t)(held > 255 ? 255 : held);
  out[3 + PUB_KEY_SIZE] = (uint8_t)name_len;
  if (name_len > 0) memcpy(&out[kInboundHeaderLen], name, name_len);
  return len;
}

// The end-of-sweep frame: an all-zero key (never a real sender) with nothing held.
inline size_t encodeInboundEnd(uint8_t* out, size_t cap, uint8_t code, uint8_t sub) {
  if (out == nullptr || cap < kInboundHeaderLen) return 0;
  memset(out, 0, kInboundHeaderLen);
  out[0] = code;
  out[1] = sub;
  return kInboundHeaderLen;
}

// The start-of-sweep frame: an all-zero key with held 0xFF, no name. It opens every sweep,
// so the client marks its requests unconfirmed here and not at a 0x1F echo, which a stale
// unsolicited copy could be confused with when the client has its own 0x1F set in flight.
constexpr uint8_t kInboundStartHeld = 0xFF;
inline size_t encodeInboundStart(uint8_t* out, size_t cap, uint8_t code, uint8_t sub) {
  const size_t n = encodeInboundEnd(out, cap, code, sub);
  if (n != 0) out[2 + PUB_KEY_SIZE] = kInboundStartHeld;
  return n;
}

// Did a hold change that sender's held count? Only a new message does. A duplicate retry
// refreshes an existing entry, and a refusal, replay or invalid message holds nothing, so
// none of them sends a notice.
inline bool holdChangesCount(HoldResult r) {
  return r == HoldResult::Held || r == HoldResult::HeldReplaced;
}

// Alert on the radio itself (task F3 #2495)? Only for the first message waiting from a
// sender: a new message held when nothing from that sender was waiting before. A second
// message from someone already waiting stays silent (plan choice 10), and so does a message
// that made room by replacing that same sender's own oldest one (count 1 -> 1).
inline bool introAlertDue(HoldResult r, size_t count_before, size_t count_after) {
  return holdChangesCount(r) && count_before == 0 && count_after > 0;
}

// The on-screen request text (task F3 #2495), fitted to `max_w` as `width(text)` measures it.
// `name` must already be display-safe (DisplayDriver::translateUTF8ToBlocks). The text is
// "Request: <name>" (owner's wording, 2026-12-10); a name too wide is cut and ends in "..".
// Should even one character not fit, `out` holds that and the display clips it.
template <typename Width>
inline void fitAlertText(char* out, size_t cap, const char* name, int max_w, Width&& width) {
  if (out == nullptr || cap == 0) return;
  if (name == nullptr) name = "";
  const size_t full = strnlen(name, kMaxNameLen);
  const size_t floor = full < 1 ? full : 1;
  for (size_t l = full;; l--) {
    snprintf(out, cap, "Request: %.*s%s", (int)l, name, l < full ? ".." : "");
    if (width(out) <= max_w || l <= floor) return;
  }
}

// The recipient-side notices, gated on the client's opt-in (0xC5 0x1F signal=1).
//
//  - Every time the client sets signal=1, sweep: one notice per held sender, then the end
//    marker. The client treats a sweep as the complete list, so anything that ended while it
//    was away (an expiry, a decline from another client, a reboot) is cleared. Every set,
//    not only a change from 0: the client marks its requests unconfirmed at each echo with
//    signal=1, and would otherwise wait for an end that never comes.
//  - Between sweeps, `changed(key)` queues that sender. The count is read when the notice is
//    written, not when it is queued, so it is always the count after the operation, and a
//    key that changes twice before the write goes out once with the final count.
//  - Every sweep opens with the start marker. The client marks every request unconfirmed
//    there, confirms one per notice, and drops the unconfirmed at the end marker.
//  - A full queue falls back to a sweep, start marker included, so a sender whose count went
//    to 0 while its notice was dropped is still cleared at the end marker.
//  - signal=0 (a stock client, a new connection, or a disconnect) clears everything: nothing
//    is sent.
template <size_t M>
class InboundNotices {
  KeyQueue<M> _queue;
  SenderSweep _sweep;
  bool _on = false;
  bool _start = false;   // the start marker is owed before the sweep

  void sweep() {
    _start = true;
    _sweep.start();
  }

public:
  bool on() const { return _on; }
  bool pending() const { return _on && (_start || !_queue.empty() || _sweep.active()); }

  void setSignal(bool on) {
    _on = on;
    _start = false;
    _queue.clear();
    _sweep.stop();
    if (on) sweep();
  }

  void changed(const uint8_t* key) {
    if (!_on || key == nullptr) return;
    if (!_queue.push(key)) {
      _queue.clear();   // the sweep lists every held sender; the start marker clears the rest
      sweep();
    }
  }

  // `head()` writes the start marker, `write(key)` that sender's notice, `finish()` the end
  // marker. Each returns false when the link refuses, and is retried on a later pass.
  template <typename Held, typename Head, typename Write, typename Finish>
  size_t drain(const Held& held, Head&& head, Write&& write, Finish&& finish) {
    if (!_on) return 0;
    if (_start) {
      if (!head()) return 0;
      _start = false;
    }
    return drainStep(_queue, _sweep, held, write, finish);
  }
};

// What one frame-writer callback did. `Skipped` means there was nothing to write for that key
// (accepted since, or unencodable): it moves on without spending the pass's one frame.
enum class Wrote : uint8_t { Sent, Skipped, Busy };

// One idle pass of the companion's intro drain (Epic F). Writes AT MOST ONE frame: ESP32
// BLE's isWriteBusy() looks only at the last frame actually sent, so a pass that wrote while
// the link accepted would fill the whole send queue and starve the next command response.
// Offers go first (the queue, then the held sweep, then the pending sweep); notices only once
// no offer is waiting. Returns true if a frame was written.
template <size_t M, size_t K, typename Held, typename Pending, typename Offer, typename Head,
          typename Notice, typename End>
bool introDrainPass(KeyQueue<M>& offers, SenderSweep& held_sweep, SenderSweep& pending_sweep,
                    InboundNotices<K>& inbound, const Held& held, const Pending& pending,
                    Offer&& offer, Head&& head, Notice&& notice, End&& end) {
  bool sent = false;
  auto once = [&sent](Wrote w) -> bool {
    if (w == Wrote::Sent) sent = true;
    return w != Wrote::Busy;
  };
  auto offer1 = [&](const uint8_t* k) { return !sent && once(offer(k)); };
  drainStep(offers, held_sweep, held, offer1);
  KeyQueue<1> none;
  drainStep(none, pending_sweep, pending, offer1);
  if (sent || !offers.empty() || held_sweep.active() || pending_sweep.active()) return sent;
  inbound.drain(held, [&] { return !sent && once(head()); },
                [&](const uint8_t* k) { return !sent && once(notice(k)); },
                [&] { return !sent && once(end()); });
  return sent;
}

}  // namespace intro_dm
}  // namespace offband
