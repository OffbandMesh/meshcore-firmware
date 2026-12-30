#pragma once

// #2874 (plan: docs/initiatives/standalone/2873-x1-status-led/PLAN.md, L2 and L4): the one owner of
// an RGB status LED's three pins, on a board that defines PIN_STATUS_LED_R, _G and _B (today the
// MeshTracker X1, whose green channel is also the #275 heartbeat pin).
//
// Why one owner: on nRF52, once analogWrite() has put a pin on PWM, digitalWrite() no longer
// reaches it (HardwarePWM::addPin connects it through PSEL.OUT, and nothing disconnects it). The
// heartbeat used digitalWrite and ui-orig's status colors used analogWrite on the same pin, so the
// heartbeat's blink never showed and a hung radio looked like a working one (#2819).
//
// NRF52Board owns this driver and calls render() from heartbeatTick() on every loop pass. The
// status code only asks for a color with setStatus(); it writes no pin. Nothing else may write
// these pins while the radio runs; scripts/check_heartbeat_pin_writers.py holds that in config-lint.
//
// Header-only and templated on the pin backend, so the release sequence is host-tested
// (test/test_rgb_status_led) against a fake backend. A single header rather than .h + .cpp: the
// nRF52 envs compile src/helpers/nrf52/*.cpp only where each env lists a file by name.

#include <stdint.h>

#include "../ui/StatusLedFrame.h"

namespace offband {

struct RgbLedCounters {
  uint32_t frames;     // pin writes (one per output change)
  uint32_t dips;       // heartbeat windows in which a lit color was dipped
  uint32_t flashes;    // status flashes started
  uint32_t deferred;   // status flashes that waited for a window to end
  bool released;
};

// Pins must provide:
//   void pwm(uint8_t pin, uint8_t level);   // 0 = dark, 255 = full, polarity handled inside
//   void release(uint8_t pin);              // off PWM, GPIO output, driven dark
template <class Pins>
class RgbStatusLedT {
 public:
  RgbStatusLedT(Pins& pins, uint8_t pin_r, uint8_t pin_g, uint8_t pin_b)
      : _pins(pins), _r(pin_r), _g(pin_g), _b(pin_b) {}

  // Puts all three pins on PWM, dark. Called from NRF52Board::startHeartbeat() on every role, so
  // no role mixes digitalWrite and PWM on the heartbeat pin.
  void begin() {
    if (_released) return;
    write(kLedDark);
    _have_last = true;
  }

  // Stores the request. Writes no pin.
  void setStatus(const LedRequest& req) {
    if (_released) return;
    _sched.set(req);
  }

  // Asks the rule what to show and writes only when the output changes.
  void render(uint32_t now, bool hb_window, bool led_enabled) {
    if (_released) return;   // terminal: nothing re-lights the LED on the way into SYSTEM_OFF
    const LedRequest eff = _sched.effective(now, hb_window);
    const bool dipping = led_enabled && hb_window && eff.kind != LedKind::None;
    if (dipping && !_was_dipping) ++_dips;
    _was_dipping = dipping;
    const LedRgb out = statusLedFrame(eff, hb_window, led_enabled);
    if (!_have_last || out != _last) {
      write(out);
      _have_last = true;
    }
  }

  // Takes the three pins off PWM and leaves each a GPIO output driven dark, because the nRF52 keeps
  // pin state through SYSTEM_OFF and a pin left on a stopped PWM peripheral is in no known state.
  // TERMINAL (plan L4): call it only on a path that ends in SYSTEM_OFF, or in the reset those paths
  // fall back to. After it, render() and setStatus() do nothing until the next boot. Safe to call
  // twice.
  void release() {
    if (_released) return;
    _released = true;
    _pins.release(_r);
    _pins.release(_g);
    _pins.release(_b);
  }

  bool released() const { return _released; }

  RgbLedCounters counters() const {
    return RgbLedCounters{_frames, _dips, _sched.flashesStarted(), _sched.flashesDeferred(),
                          _released};
  }

 private:
  void write(LedRgb c) {
    _pins.pwm(_r, c.r);
    _pins.pwm(_g, c.g);
    _pins.pwm(_b, c.b);
    _last = c;
    ++_frames;
  }

  Pins& _pins;
  uint8_t _r, _g, _b;
  StatusLedSchedule _sched;
  LedRgb _last = kLedDark;
  bool _have_last = false;
  bool _was_dipping = false;
  bool _released = false;
  uint32_t _frames = 0;
  uint32_t _dips = 0;
};

}  // namespace offband

#if defined(NRF52_PLATFORM)
#include <Arduino.h>
#include <HardwarePWM.h>

namespace offband {

// The nRF52 backend. analogWrite() for every level, the green heartbeat included.
struct Nrf52RgbLedPins {
  void pwm(uint8_t pin, uint8_t level) {
    analogWrite(pin, LED_STATE_ON ? level : (uint8_t)(255 - level));
  }
  void release(uint8_t pin) {
    // removePin() only disconnects PSEL; it sets neither mode nor level, so both are set here.
    // Only the module that holds the pin is asked, so removePin()'s VERIFY never trips.
    for (int i = 0; i < HWPWM_MODULE_NUM; i++) {
      if (HwPWMx[i]->pin2channel(pin) >= 0) HwPWMx[i]->removePin(pin);
    }
    pinMode(pin, OUTPUT);
    digitalWrite(pin, !LED_STATE_ON);
  }
};

using RgbStatusLed = RgbStatusLedT<Nrf52RgbLedPins>;

}  // namespace offband
#endif
