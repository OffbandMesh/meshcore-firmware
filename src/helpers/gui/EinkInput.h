#pragma once

// Input made while the e-paper panel refreshes (#2674 D2 #2921). The main loop
// runs through a refresh, so it keeps what was pressed and hands it to the GUI
// once the glass shows the screen. TouchQueue and TouchReplay (TouchFrame.h)
// keep and replay touch; this is the order it goes back in, and when.

#include <stdint.h>

namespace offband {
namespace gui {

// Keys and touches are kept in two queues, each with the time it was read.
// Whether the oldest waiting key goes to the GUI before the oldest waiting
// touch. A tie goes to the key, so one of the two can always go.
inline bool keyGoesFirst(bool key_waiting, uint32_t key_ms, bool touch_waiting, uint32_t touch_ms) {
  if (!key_waiting) return false;
  return !touch_waiting || int32_t(touch_ms - key_ms) >= 0;
}

// Keeps back a press that would land on something the glass doesn't show yet:
// the GUI redrew that spot during the refresh, or an earlier press in the same
// queue has just changed the screen. It waits for one more refresh. Only one,
// however much is drawn meanwhile, so a screen that keeps changing can't hold
// a press for good.
class GlassHold {
public:
  // How long to wait for that refresh to start. What changed is drawn and due
  // within the pacer's key gap (200 ms); if nothing goes out by then, nothing
  // visible changed there.
  static constexpr uint32_t kStartMs = 600;

  // The next queued read is a new press, and `unseen` says its spot has
  // changed since the glass last did. True: keep it back.
  bool keepBack(bool unseen, uint32_t now) {
    if (_holding) return true;
    if (_used || !unseen) return false;
    _holding = _used = true;
    _since = now;
    return true;
  }
  bool holding() const { return _holding; }
  // Called while no refresh is running.
  void tick(uint32_t now) {
    if (_holding && now - _since >= kStartMs) _holding = false;
  }
  void refreshEnded() { _holding = false; }
  // Everything kept has been handed over: the next press may be held again.
  void drained() { _used = _holding = false; }

private:
  bool _holding = false;
  bool _used = false;
  uint32_t _since = 0;
};

// Side-button events from a refresh, for after it.
template <typename Event>
class HeldEvents {
public:
  static constexpr uint8_t kCap = 8;
  // False when full: the event is lost, and the caller says so.
  bool add(Event e) {
    if (_n == kCap) return false;
    _ev[_n++] = e;
    return true;
  }
  bool take(Event* e) {
    if (!_n) return false;
    *e = _ev[0];
    for (uint8_t i = 1; i < _n; i++) _ev[i - 1] = _ev[i];
    _n--;
    return true;
  }

private:
  Event _ev[kCap] = {};
  uint8_t _n = 0;
};

}  // namespace gui
}  // namespace offband
