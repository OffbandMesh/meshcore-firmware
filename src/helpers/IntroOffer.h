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

}  // namespace intro_dm
}  // namespace offband
