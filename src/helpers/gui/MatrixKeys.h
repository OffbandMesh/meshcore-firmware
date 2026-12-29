#pragma once

// What a physical keyboard's keys do, for every GUI board that sees its
// keyboard's matrix (#2859): the key kinds, what a press types, sticky
// modifiers, Backspace's repeat and holding a key for its symbol. Arduino-free,
// so the native tests cover it.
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
// it latches, unless Sticky keys is off (Tap).
enum class Latch : uint8_t { Off, Once, Locked };

// What a tap does, as the Sticky keys setting has it.
//   Hold:   nothing. The modifier works only while held (Sticky keys off).
//   Lock:   Off -> Once -> Locked -> Off. Once applies to the next key that
//           types; Locked stays until tapped again (the on-screen Shift's
//           Once/Lock, #1740).
enum class Tap : uint8_t { Hold, Lock };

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
  // Drops a latch and keeps a hold: sticky keys turned off.
  void unlatch() { _latch = Latch::Off; }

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

inline bool isModifierKey(MatrixKey k) { return k == MatrixKey::Shift || k == MatrixKey::Sym || k == MatrixKey::Alt; }

// Hold a key for its symbol (#1740, owner 2026-12-27; both T-Decks, #2860): a
// key with a symbol on its cap, held this long on its own, swaps the letter it
// typed for that symbol. The letter goes out on the press as before, so typing
// gains no delay; the swap is an output with `replaces` set, and the GUI makes
// it only if that letter is still the last thing in the field. 600 ms: 400 (a
// phone's long-press) felt quick on the bench and could catch a slow typist's
// press (owner, 2026-12-27); a typed key is down for about 100.
constexpr uint32_t kHoldSymbolMs = 600;

class HoldSymbol {
public:
  void setOn(bool on) {
    _on = on;
    if (!on) _armed = false;
  }
  bool on() const { return _on; }
  // Any key's press or release, before what it types. Only the key typed last
  // can be swapped, so this ends a pending hold, except when a modifier is let
  // go of: letting go of the Shift that made a capital changes nothing about
  // which key is held.
  void change(MatrixKey kind, bool pressed) {
    if (pressed || !isModifierKey(kind)) _armed = false;
  }
  // A press of `cap` typed `byte`. Arms if the cap has a symbol and the press
  // typed something else.
  void typed(const MatrixKeyCap& cap, uint8_t byte, uint32_t now);
  void cancel() { _armed = false; }
  // The swap, once it is due. At most one per press.
  bool take(uint32_t now, MatrixKeyOut* out);

private:
  bool _on = true;
  bool _armed = false;
  uint8_t _typed = 0, _sym = 0;
  uint32_t _at = 0;
};

// The latches as the compose foot line shows them (ShellModel::latchedMods):
// bit 0 Shift, 1 Sym, 2 Alt for one key; bits 4, 5, 6 the same locked. A
// held modifier with no latch sets nothing.
constexpr uint8_t kModShift = 0x01, kModSym = 0x02, kModAlt = 0x04, kModLockedShift = 4;
uint8_t latchBits(const StickyMod& shift, const StickyMod& sym, const StickyMod& alt);

}  // namespace gui
}  // namespace offband
