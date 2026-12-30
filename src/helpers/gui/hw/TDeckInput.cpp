#include "TDeckInput.h"

#include <Arduino.h>

using offband::gui::TDeckKeyOut;
using offband::gui::TDeckRawKeys;

bool TDeckKeyboard::begin() {
  if (!_presence.probe(_wire)) return false;
  if (_want_raw) {
    _raw_asks = 0;   // a late answer is a keyboard that just booted: in key mode
    enterRaw();
  } else if (_mode != Mode::Key) {
    // The settings went to key mode while it was away. It may not have
    // rebooted, so it's told.
    command(offband::gui::kTDeckKbKeyModeCmd);
    _mode = Mode::Key;
    _bl_user_off = false;   // raw mode's, as in configure()
    letGo();
  }
  return true;
}

void TDeckKeyboard::letGo() {
  _keys.reset();
  _qn = _qi = 0;
}

void TDeckKeyboard::lost() {
  _presence.lost(millis());
  letGo();
}

bool TDeckKeyboard::command(uint8_t cmd) {
  _wire.beginTransmission(offband::gui::kTDeckKeyboardAddr);
  _wire.write(cmd);
  return _wire.endTransmission() == 0;
}

void TDeckKeyboard::enterRaw() {
  letGo();
  _probe = offband::gui::RawProbe{};
  _raw_asks++;
  command(offband::gui::kTDeckKbRawModeCmd);
  _mode = Mode::Raw;
}

// Raw mode is asked for on a change only: every Settings change reapplies the
// settings, and a keyboard that fell back to key mode must not be asked again
// for each one.
void TDeckKeyboard::configure(bool sticky, bool hold_symbols) {
  _keys.setSticky(sticky);
  _keys.setHoldSymbols(hold_symbols);
  const bool on = sticky || hold_symbols;
  const bool changed = on != _want_raw;
  _want_raw = on;
  if (!present() || !changed) return;   // begin() applies it when the keyboard answers
  if (on) {
    if (_mode == Mode::Raw) return;
    _raw_asks = 0;   // turned on by hand: worth asking again, even after NoRaw
    enterRaw();
    return;
  }
  if (_mode == Mode::Raw) command(offband::gui::kTDeckKbKeyModeCmd);
  _mode = Mode::Key;
  letGo();
  if (_bl_user_off) {   // Alt+B's "off" was raw mode's; key mode's keyboard keeps its own
    _bl_user_off = false;
    setBacklight(_bl_duty);
  }
}

uint8_t TDeckKeyboard::read(bool* repeat, bool* tapped_shift) {
  if (repeat) *repeat = false;
  if (tapped_shift) *tapped_shift = false;
  _replaces = 0;
  if (!present()) return 0;
  return _mode == Mode::Raw ? readRaw(repeat, tapped_shift) : readKeyMode();
}

uint8_t TDeckKeyboard::readKeyMode() {
  if (_wire.requestFrom(offband::gui::kTDeckKeyboardAddr, uint8_t(1)) != 1) {
    lost();
    return 0;
  }
  const int b = _wire.read();
  return b < 0 ? 0 : uint8_t(b);
}

uint8_t TDeckKeyboard::keyModeAnswer(uint8_t byte) {
  letGo();
  if (_raw_asks < offband::gui::kTDeckMaxRawAsks) {
    enterRaw();
  } else {
    command(offband::gui::kTDeckKbKeyModeCmd);   // harmless if it never left
    _mode = Mode::NoRaw;
    if (_bl_user_off) {
      _bl_user_off = false;
      setBacklight(_bl_duty);
    }
  }
  return byte;   // the character key mode sent is still the key the user typed
}

uint8_t TDeckKeyboard::readRaw(bool* repeat, bool* tapped_shift) {
  using namespace offband::gui;
  if (_qi >= _qn) {
    _qi = _qn = 0;
    // The matrix first, every time: a key let go of just now must end its
    // Backspace repeat or its hold before either can fire once more.
    const uint32_t now = millis();
    uint8_t buf[kTDeckRawLen] = {};
    const uint8_t got = _wire.requestFrom(kTDeckKeyboardAddr, uint8_t(kTDeckRawLen));
    if (got == 0) {
      lost();
      return 0;
    }
    for (uint8_t i = 0; i < got; i++) {
      const int b = _wire.read();
      if (i < kTDeckRawLen) buf[i] = b < 0 ? 0 : uint8_t(b);
    }
    switch (tdeckRawVerdict(buf, got, &_probe)) {
      case RawVerdict::Ignore: break;   // nothing learned; a pending repeat or hold still counts
      // Byte 0 is the key the user typed; a run of bad reads typed nothing.
      case RawVerdict::KeyMode: return keyModeAnswer(tdeckKeyModeChar(buf, got));
      case RawVerdict::Matrix:
        // Raw mode proven: a mistaken key-mode verdict earlier must not count
        // toward falling back for good.
        if (_probe.confirmed) _raw_asks = 0;
        _qn = _keys.update(buf, got, now, _q, TDeckRawKeys::kMaxOut);
        break;
    }
    TDeckKeyOut o;
    if (_qn == 0 && (_keys.repeat(now, &o) || _keys.hold(now, &o))) {
      _q[0] = o;
      _qn = 1;
    }
  }
  while (_qi < _qn) {
    const TDeckKeyOut o = _q[_qi++];
    if (o.backlight) {   // Alt+B: dark (by Alt+B or the screen's dimming) turns on
      _bl_user_off = !_bl_user_off && _bl_duty != 0;
      setBacklight(_bl_duty);
      continue;
    }
    if (repeat) *repeat = o.repeat;
    if (tapped_shift) *tapped_shift = o.tapped_shift;
    _replaces = o.replaces;
    return o.byte;
  }
  return 0;
}

bool TDeckKeyboard::setBacklight(uint8_t duty) {
  if (!present()) return false;
  _bl_duty = duty;
  uint8_t cmd[offband::gui::kKeyboardBacklightCmdLen];
  offband::gui::keyboardBacklightCommand(_bl_user_off ? 0 : duty, cmd);
  _wire.beginTransmission(offband::gui::kTDeckKeyboardAddr);
  _wire.write(cmd, sizeof cmd);
  return _wire.endTransmission() == 0;
}

// One counter per direction, added to and taken atomically, so the loop
// takes a count without masking interrupts.
//
// One notch of the ball flips its direction line once, so every edge is a
// notch, rising or falling (#1727, measured on a T-Deck Plus 2026-12-28:
// separate rolls alternated fall, rise, fall, rise, and falls equaled rises
// in every direction). Counting falling edges alone, as before, dropped
// every other notch.
static volatile uint32_t s_pulses[TDeckTrackball::kDirs] = {};

#ifdef OFFBAND_GUI_PERF
// Diag builds: rising edges are also counted on their own, so a roll's log
// line can show falls and rises apart.
static volatile uint32_t s_rises[TDeckTrackball::kDirs] = {};
static int s_pins[TDeckTrackball::kDirs] = {-1, -1, -1, -1};
static inline void IRAM_ATTR onEdge(uint8_t d) {
  __atomic_fetch_add(&s_pulses[d], 1u, __ATOMIC_RELAXED);
  const bool high = s_pins[d] >= 0 && s_pins[d] < 32 && ((REG_READ(GPIO_IN_REG) >> s_pins[d]) & 1u);
  if (high) __atomic_fetch_add(&s_rises[d], 1u, __ATOMIC_RELAXED);
}

uint32_t TDeckTrackball::takeRises(Dir d) {
  if (d >= kDirs) return 0;
  return __atomic_exchange_n(&s_rises[d], 0u, __ATOMIC_RELAXED);
}
#else
static inline void IRAM_ATTR onEdge(uint8_t d) { __atomic_fetch_add(&s_pulses[d], 1u, __ATOMIC_RELAXED); }
#endif
static void IRAM_ATTR onUp() { onEdge(TDeckTrackball::Up); }
static void IRAM_ATTR onDown() { onEdge(TDeckTrackball::Down); }
static void IRAM_ATTR onLeft() { onEdge(TDeckTrackball::Left); }
static void IRAM_ATTR onRight() { onEdge(TDeckTrackball::Right); }

void TDeckTrackball::begin(int up, int down, int left, int right) {
  const int pins[kDirs] = {up, down, left, right};
  void (*const isr[kDirs])() = {onUp, onDown, onLeft, onRight};
  for (uint8_t i = 0; i < kDirs; i++) {
    if (pins[i] < 0) continue;
#ifdef OFFBAND_GUI_PERF
    s_pins[i] = pins[i];
#endif
    pinMode(pins[i], INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(pins[i]), isr[i], CHANGE);
  }
}

uint32_t TDeckTrackball::take(Dir d) {
  if (d >= kDirs) return 0;
  return __atomic_exchange_n(&s_pulses[d], 0u, __ATOMIC_RELAXED);
}
