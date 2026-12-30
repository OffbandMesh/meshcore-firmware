#pragma once

// The T-Deck's keyboard and trackball (Epic J #1434, J4 #1727). Our own
// code, from LilyGo's schematic and keyboard firmware's I2C protocol
// (KeyInput.h); nothing is taken from another library.

#include <stdint.h>

#include <Wire.h>

#include "../../ui/I2cPresence.h"
#include "../KeyInput.h"
#include "../TDeckRawKeys.h"

// The keyboard: an ESP32-C3 on the board I2C bus, polled. It needs the
// peripheral power rail (GPIO10), which the board turns on at boot.
//
// Two modes (Epic Q #1740). Key mode, LilyGo's default: the keyboard applies
// Shift and Sym itself and sends one finished character per read, so
// modifiers must be held. Raw mode, for Sticky keys: each read is the
// 5-byte key matrix, and TDeckRawKeys owns the layout, sticky Shift / Sym /
// Alt, Backspace repeat and Alt+B. Raw mode came to LilyGo's keyboard
// firmware in June 2025, and an older keyboard ignores the command and keeps
// answering in key mode. The driver spots that answer, asks once more (the
// keyboard may have rebooted), and then settles in key mode for this boot:
// mode() says NoRaw, and the GUI logs it. A key typed in the reply that
// gave key mode away is still delivered.
//
// A read that gets no answer, in either mode, marks the keyboard absent
// (#2861): present() goes false, the held keys and latches are let go, and
// retry() looks for it again. An idle keyboard does answer, with 0.
class TDeckKeyboard {
public:
  enum class Mode : uint8_t { Key, Raw, NoRaw };

  explicit TDeckKeyboard(TwoWire& wire = Wire) : _wire(wire) {}
  // Looks for the keyboard, and puts one that answers in the mode the settings
  // ask for. The caller sets the backlight.
  bool begin();
  bool present() const { return _presence.present(); }
  // While absent: begin() again, every 2 s. True when it answered.
  bool retry(uint32_t now) { return _presence.due(now) && begin(); }
  // The Display › Keyboard settings. Either on needs raw mode; both off is
  // key mode, as the keyboard ships. Takes effect at once, and again after a
  // late begin().
  void configure(bool sticky, bool hold_symbols);
  Mode mode() const { return _mode; }
  // The next key byte, or 0 when none is waiting or the read failed.
  uint8_t read() { return read(nullptr, nullptr); }
  // The same, in the T-Deck Pro keyboard's shape (Tca8418Keyboard.h). In key
  // mode this keyboard never repeats a key and sends only the final
  // character, so `repeat` and `tapped_shift` stay false; in raw mode both
  // are real.
  uint8_t read(bool* repeat, bool* tapped_shift = nullptr);
  // For the byte read() last returned: the character it replaces (a held
  // key's symbol standing in for the letter its press typed), or 0.
  uint8_t replaces() const { return _replaces; }
  // The keys' backlight, 0 (off) to 255. False if the keyboard didn't take it.
  // In raw mode Alt+B toggles it here, as the keyboard does in key mode.
  bool setBacklight(uint8_t duty);
  // The modifiers as raw mode holds them, for the compose line; all Off in
  // key mode.
  const offband::gui::StickyMod& shift() const { return _keys.shift(); }
  const offband::gui::StickyMod& sym() const { return _keys.sym(); }
  const offband::gui::StickyMod& alt() const { return _keys.alt(); }

private:
  bool command(uint8_t cmd);
  void enterRaw();
  uint8_t readKeyMode();
  uint8_t readRaw(bool* repeat, bool* tapped_shift);
  // A raw read gave key mode away: ask again or settle in key mode. Returns
  // the key-mode character, for read() to deliver.
  uint8_t keyModeAnswer(uint8_t byte);
  void letGo();   // no key held, latched or waiting to be read
  void lost();    // a read got no answer

  TwoWire& _wire;
  I2cPresence _presence{offband::gui::kTDeckKeyboardAddr};
  bool _want_raw = false;
  uint8_t _replaces = 0;
  Mode _mode = Mode::Key;
  uint8_t _raw_asks = 0;     // raw-mode commands sent this boot
  offband::gui::RawProbe _probe;   // what raw reads have shown (tdeckRawVerdict)
  offband::gui::TDeckRawKeys _keys;
  offband::gui::TDeckKeyOut _q[offband::gui::TDeckRawKeys::kMaxOut];
  uint8_t _qn = 0, _qi = 0;
  uint8_t _bl_duty = 0;      // what the GUI asked for
  bool _bl_user_off = false; // Alt+B turned it off (raw mode only)
};

// The trackball: four direction lines, each pulsing as the ball rolls.
// Pulses are counted in interrupts; the UI loop takes the counts.
class TDeckTrackball {
public:
  enum Dir : uint8_t { Up, Down, Left, Right, kDirs };
  void begin(int up, int down, int left, int right);
  // Pulses on `d` since the last take.
  uint32_t take(Dir d);
#ifdef OFFBAND_GUI_PERF
  // Diag builds (#1727): rising edges on `d` since the last take.
  uint32_t takeRises(Dir d);
#endif
};
