#pragma once

// #2874 (plan: docs/initiatives/standalone/2873-x1-status-led/PLAN.md, L1): what an RGB status
// LED shows, as a pure function of the status request, the heartbeat window and the operator's
// LED switch. No Arduino, no pins, host-tested in test/test_status_led_frame.
//
// The rule, as the owner ruled it on #2819 (2026-12-29):
//   - "LED off" is dark, in every state.
//   - No status color lit: a plain green blink in the heartbeat window, dark outside it.
//   - A status color lit: that color outside the window, dipped to dark inside it.
//
// Why a heartbeat window at all, on a board that already shows a color: the window is driven
// from the main loop (NRF52Board::heartbeatTick), so the dip IS the liveness signal of #275. A
// hung loop stops dipping, and a steady or breathing color stops looking like a working radio.

#include <stdint.h>

namespace offband {

struct LedRgb {
  uint8_t r, g, b;
};
inline bool operator==(LedRgb a, LedRgb b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
inline bool operator!=(LedRgb a, LedRgb b) { return !(a == b); }

constexpr LedRgb kLedDark{0, 0, 0};
// R6 (plan default): full green, like the other nRF52 boards' heartbeat and the status green.
constexpr LedRgb kLedHeartbeatGreen{0, 255, 0};

enum class LedKind : uint8_t { None, Steady, Flash };

// What the status code asks for. A Steady request counts as LIT whatever its color, so a
// breathing level of zero is still "a color is lit": the trough of a breath dips to dark rather
// than turning into a green blink (plan L1). Only None means "no status color".
struct LedRequest {
  LedKind kind;
  LedRgb color;
  uint16_t flash_ms;

  static LedRequest none() { return LedRequest{LedKind::None, kLedDark, 0}; }
  static LedRequest steady(LedRgb c) { return LedRequest{LedKind::Steady, c, 0}; }
  static LedRequest flash(LedRgb c, uint16_t ms) { return LedRequest{LedKind::Flash, c, ms}; }
};

// The frame rule. `effective` is None or Steady; a Flash is resolved to one of them by
// StatusLedSchedule below before it gets here.
inline LedRgb statusLedFrame(const LedRequest& effective, bool hb_window, bool led_enabled) {
  if (!led_enabled) return kLedDark;
  if (effective.kind == LedKind::None) return hb_window ? kLedHeartbeatGreen : kLedDark;
  return hb_window ? kLedDark : effective.color;
}

// Whether a requested flash may start now. A flash never starts inside the window (R5, plan
// finding 9): the companion's 4 s status cycle is a whole number of ~1 s heartbeat periods, so
// a 20 ms flash that lands inside a dip could keep landing there and that color never show.
inline bool statusLedFlashMayStart(bool hb_window) { return !hb_window; }

// Holds the request and times a flash. A flash requested inside the window waits for the
// window to end, then runs its full duration, timed from when it STARTS, not from the request.
// Its duration counts only time it is actually shown: a flash that starts just before a window
// is dipped like any lit color, and the dip doesn't eat into it, so it is still seen for its full
// length (R5; found by the Gemini review of the Epic).
//
// A None request does not cancel a flash that is waiting or running. ui-orig's status cycle
// asks for a flash at the start of the cycle and for None at the end of its lit half; if None
// cancelled the flash, a flash deferred past a dip would be cancelled before it ever showed,
// which is the exact case the deferral exists for. A Steady request or a new flash does
// replace it.
class StatusLedSchedule {
 public:
  void set(const LedRequest& req) {
    switch (req.kind) {
      case LedKind::Steady:
        _base = req;
        _flash_pending = _flash_running = false;
        break;
      case LedKind::Flash:
        _base = LedRequest::none();
        _flash_color = req.color;
        _flash_ms = req.flash_ms;
        _flash_running = false;
        _flash_pending = req.flash_ms > 0;
        _flash_deferred_counted = false;
        break;
      case LedKind::None:
      default:
        _base = LedRequest::none();
        break;
    }
  }

  // The request in effect at `now`, None or Steady. Advances the flash state.
  LedRequest effective(uint32_t now, bool hb_window) {
    if (_flash_pending) {
      if (statusLedFlashMayStart(hb_window)) {
        _flash_pending = false;
        _flash_running = true;
        _flash_last = now;
        _flash_last_window = hb_window;
        _flash_shown = 0;
        ++_flashes;
      } else if (!_flash_deferred_counted) {
        _flash_deferred_counted = true;
        ++_deferred;
      }
    }
    if (_flash_running) {
      // The time since the last call was shown only if the last call was outside the window.
      // Unsigned subtraction, so millis() wrapping doesn't matter.
      if (!_flash_last_window) _flash_shown += (uint32_t)(now - _flash_last);
      _flash_last = now;
      _flash_last_window = hb_window;
      if (_flash_shown < _flash_ms) return LedRequest::steady(_flash_color);
      _flash_running = false;
    }
    return _base;
  }

  uint32_t flashesStarted() const { return _flashes; }
  uint32_t flashesDeferred() const { return _deferred; }

 private:
  LedRequest _base = LedRequest::none();
  LedRgb _flash_color = kLedDark;
  uint16_t _flash_ms = 0;
  uint32_t _flash_last = 0;
  uint32_t _flash_shown = 0;
  bool _flash_last_window = false;
  bool _flash_pending = false;
  bool _flash_running = false;
  bool _flash_deferred_counted = false;
  uint32_t _flashes = 0;
  uint32_t _deferred = 0;
};

}  // namespace offband
