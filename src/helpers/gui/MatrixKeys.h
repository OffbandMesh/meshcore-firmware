#pragma once

// What a physical keyboard's keys do, for every GUI board that sees its
// keyboard's matrix (#2859): the key kinds, what a press types, sticky
// modifiers and Backspace's repeat. Arduino-free, so the native tests cover it.
//
// A board brings its own decoder (how its chip reports a key) and key table:
// TdeckProKeys.h for the T-Deck Pro, TDeckRawKeys.h for the T-Deck.

#include <stdint.h>

namespace offband {
namespace gui {

enum class MatrixKey : uint8_t { None, Char, Enter, Backspace, Space, Shift, Sym, Alt, Mic };

struct MatrixKeyCap {
  MatrixKey kind;
  char plain;   // what it types, for Char
  char sym;     // what it types under the symbol layer, as the keycap prints it; 0 for none
};

// One output for the GUI. `byte` is what classifyKey() takes: printable
// ASCII, 0x0D for Enter, 0x08 for Backspace. `repeat` marks a held
// Backspace's repeat, which must never become a Back once the field is empty.
// `tapped_shift` says a Shift tapped for one key, with no Shift key held,
// applied to this one: at a sentence start it asks for a lowercase letter
// (sentenceCase(), #2167). A locked Shift is not a tap: it means capitals,
// including at a sentence start.
//
// The last two are set only by a keyboard that has them. `backlight`, with
// `byte` 0, asks for the keys' backlight to be switched. `replaces`, when
// nonzero, is the character this one stands in for: a held key's symbol
// replacing the letter its press typed.
struct MatrixKeyOut {
  uint8_t byte;
  bool repeat;
  bool tapped_shift;
  bool backlight;
  uint8_t replaces;
};

// What a press of `cap` types with these layers on, or 0 for nothing: a
// modifier, no key, or the microphone key, which types only its symbol. The
// symbol layer wins over Shift; a key with no symbol types its plain value
// under it.
uint8_t matrixKeyByte(const MatrixKeyCap& cap, bool shift, bool sym);

// One sticky modifier, or a pair of keys that act as one. Held, it applies to
// every key typed while it is down, and latches nothing. Tapped on its own,
// it latches; what the next tap does is the board's choice (Tap).
enum class Latch : uint8_t { Off, Once, Locked };

// What a tap does.
//   Hold:   nothing. The modifier works only while held.
//   Once:   Off -> Once -> Off. Once applies to the next key that types.
//   Lock:   Off -> Once -> Locked -> Off. Locked stays until tapped again
//           (the on-screen Shift's Once/Lock, #1740).
enum class Tap : uint8_t { Hold, Once, Lock };

class StickyMod {
public:
  void press();
  void release(Tap tap);
  // A key typed while this modifier applied: a hold is now "used", so its
  // release latches nothing, and a Once latch clears.
  void consume();
  bool active() const { return _held > 0 || _latch != Latch::Off; }
  bool held() const { return _held > 0; }
  Latch latch() const { return _latch; }
  // Applies by a tap for one key, with no key of it held.
  bool tapped() const { return _latch == Latch::Once && _held == 0; }
  void reset() { *this = StickyMod(); }

private:
  uint8_t _held = 0;   // two keys at most: counted, so one let go of with the other down neither ends the hold nor latches
  bool _used = false;
  Latch _latch = Latch::Off;
};

// Backspace repeats while held: after kKeyRepeatDelayMs, then every
// kKeyRepeatEveryMs. No other key repeats.
constexpr uint32_t kKeyRepeatDelayMs = 500;
constexpr uint32_t kKeyRepeatEveryMs = 100;

class BackspaceRepeat {
public:
  void press(uint32_t now) {
    _held = true;
    _next = now + kKeyRepeatDelayMs;
  }
  void release() { _held = false; }
  // The next repeat, when it is due. At most one per call, so a loop held up
  // by a refresh doesn't come back to a burst.
  bool take(uint32_t now, MatrixKeyOut* out);

private:
  bool _held = false;
  uint32_t _next = 0;
};

// Whether `at` has come, across the millis() wrap.
inline bool keyDue(uint32_t now, uint32_t at) { return int32_t(now - at) >= 0; }

}  // namespace gui
}  // namespace offband
