#pragma once

// The T-Deck's keyboard in raw mode (Epic Q #1740): the key map and sticky
// Shift and Sym, as plain values the GUI can act on. Arduino-free so the
// native tests cover it; the I2C side is hw/TDeckInput.
//
// The keyboard is an ESP32-C3 at 0x55 running LilyGo's firmware. In its
// default key mode it applies Shift and Sym itself and sends one finished
// character, so the radio never sees a modifier on its own. Command 0x03
// switches it to raw mode, where each read returns five bytes, one per
// matrix column, with bit r set while row r is held (rows 0-6, bit 7 unused).
// Command 0x04 switches back. Facts from LilyGo's public keyboard sketch
// (examples/Keyboard_ESP32C3, MIT); the table below is the key layout it
// scans, and no code is taken from it.
//
// [hypothesis] every unit's keyboard runs a firmware with raw mode. LilyGo's
// current sketch has it; one that doesn't answers in key mode, and the
// driver (hw/TDeckInput) falls back to key mode and says so in the log.
//
// Nothing here is used unless Sticky keys or Hold for symbols is on (Display
// › Keyboard, both on by default, owner 2026-12-27). With both off the
// keyboard stays in key mode and types as it always has.

#include <stddef.h>
#include <stdint.h>

namespace offband {
namespace gui {

constexpr uint8_t kTDeckKbRawModeCmd = 0x03;
constexpr uint8_t kTDeckKbKeyModeCmd = 0x04;
constexpr uint8_t kTDeckKeyCols = 5;
constexpr uint8_t kTDeckKeyRows = 7;
constexpr size_t kTDeckRawLen = kTDeckKeyCols;   // one byte per column

enum class TKey : uint8_t { None, Char, Enter, Backspace, Space, Shift, Sym, Alt, Mic };

struct TKeyCap {
  TKey kind;
  char plain;   // what it types, for Char
  char sym;     // what it types under Sym, as the keycap prints it; 0 for none
};

// The key at matrix position (row, col). {None} outside the matrix.
TKeyCap tdeckKeyAt(uint8_t row, uint8_t col);

// Whether five raw bytes can be a matrix read: the right length, and no
// column with bit 7 set (there is no row 7). It can't tell a matrix from
// key mode's one-character reply: see tdeckRawLooksLikeKeyMode().
bool tdeckRawValid(const uint8_t* buf, size_t len);

// A read that is plainly key mode's answer, not a matrix: a letter in byte
// 0. As column 0 of a matrix, a lowercase letter (0x61-0x7A) needs Space,
// Mic and two more of that column's keys held at once, and a capital
// (0x41-0x5A) needs Mic held with another of them. Neither happens in
// typing. Capitals count because a message usually starts with one. The
// driver uses this to fall back from raw mode on a keyboard without it.
bool tdeckRawLooksLikeKeyMode(const uint8_t* buf, size_t len);

// What one raw-mode read says, for the driver.
//   Matrix:  fold it into TDeckRawKeys.
//   Ignore:  a short read, or one bad read: nothing typed, nothing learned.
//   KeyMode: the keyboard is answering in key mode.
//
// Key mode writes one byte and the driver reads five. What the keyboard's
// I2C hardware sends for the other four has not been measured, so each
// likely answer is caught:
//   0xFF (the bus idles high): bit 7 is set, which no matrix column has.
//     kTDeckBadReadsForKeyMode such reads in a row mean key mode.
//   The byte repeated: five equal, nonzero bytes. As a matrix, that's the
//     same row held in every column at once.
//   0x00: byte 0 alone, and a key-mode character no single key makes (two
//     or more bits: a letter, a digit, punctuation, Enter) appearing out of
//     an idle read. As a matrix, that's two or more column-0 keys pressed
//     inside one 10 ms poll with nothing held before. Single-bit characters
//     stay ambiguous (Backspace reads as A, a space as Space).
// A letter in byte 0 is key mode whatever came before: as column 0 it needs
// three or four keys held at once (see tdeckRawLooksLikeKeyMode()).
//
// The probe carries state between calls. `confirmed` is set by a read only
// raw mode can give, a key in columns 1-4, so the driver can forget a
// mistaken key-mode verdict rather than fall back for good.
enum class RawVerdict : uint8_t { Matrix, Ignore, KeyMode };
constexpr uint8_t kTDeckBadReadsForKeyMode = 3;
// Raw-mode commands sent before the driver settles in key mode: the first,
// and one more after a key-mode answer, since a keyboard that rebooted is
// back in key mode.
constexpr uint8_t kTDeckMaxRawAsks = 2;
struct RawProbe {
  uint8_t bad_reads = 0;    // the run of reads with bit 7 set
  bool last_idle = true;    // the last good read had no key down
  bool confirmed = false;   // a read only raw mode gives: a key in columns 1-4
};
RawVerdict tdeckRawVerdict(const uint8_t* buf, size_t len, RawProbe* probe);
// After a KeyMode verdict: the character the user typed, which byte 0 holds
// (0 for none: key mode's idle byte, or a read with bit 7 set).
uint8_t tdeckKeyModeChar(const uint8_t* buf, size_t len);

// One sticky modifier (Shift, Sym or Alt). Held, it applies to every key typed
// while it is down, and latches nothing. Tapped on its own, it steps
// Off -> Once -> Locked -> Off: Once applies to the next key that types and
// then clears; Locked stays until tapped again (the on-screen Shift's
// Once/Lock, #1740).
enum class Latch : uint8_t { Off, Once, Locked };

class StickyMod {
public:
  void press();
  // `latch` false (Sticky keys off, hold-for-symbol on): a tap latches
  // nothing, and the modifier works only while held, as key mode's does.
  void release(bool latch = true);
  // A key typed while this modifier applied: a hold is now "used", so its
  // release latches nothing, and a Once latch clears.
  void consume();
  bool active() const { return _held > 0 || _latch != Latch::Off; }
  bool held() const { return _held > 0; }
  Latch latch() const { return _latch; }
  void reset() { *this = StickyMod(); }

private:
  uint8_t _held = 0;   // two Shift keys: counted, so one let go of with the other down neither ends the hold nor latches
  bool _used = false;
  Latch _latch = Latch::Off;
};

// The latches as the compose foot line shows them (ShellModel::latchedMods):
// bit 0 Shift, 1 Sym, 2 Alt for one key; bits 4, 5, 6 the same locked. A
// held modifier with no latch sets nothing.
constexpr uint8_t kModShift = 0x01, kModSym = 0x02, kModAlt = 0x04, kModLockedShift = 4;
uint8_t latchBits(const StickyMod& shift, const StickyMod& sym, const StickyMod& alt);

// Backspace repeats while held, as on the T-Deck Pro.
constexpr uint32_t kTDeckRepeatDelayMs = 500;
constexpr uint32_t kTDeckRepeatEveryMs = 100;

// Hold a key for its symbol (#1740, owner 2026-12-27): a key with a symbol on
// its cap, held this long on its own, swaps the letter it typed for that
// symbol. The letter goes out on the press as before, so typing gains no
// delay; the swap is an output with `replaces` set, and the GUI makes it only
// if that letter is still the last thing in the field. 600 ms: 400 (a phone's
// long-press) felt quick on the bench and could catch a slow typist's press
// (owner, 2026-12-27); a typed key is down for about 100.
constexpr uint32_t kTDeckHoldSymbolMs = 600;

// One output for the GUI. `byte` is what classifyKey() takes: printable
// ASCII, 0x0D for Enter, 0x08 for Backspace; 0 with `backlight` set for
// Alt+B, which key mode handled inside the keyboard and raw mode leaves to
// us. `tapped_shift` says a Once-latched Shift, with no Shift key held,
// applied (sentenceCase(), #2167). A Locked Shift is not a tap: it means
// capitals, including at a sentence start. `replaces`, when nonzero, is the
// character this one stands in for: a held key's symbol replacing the letter
// its press typed.
struct TDeckKeyOut {
  uint8_t byte;
  bool repeat;
  bool tapped_shift;
  bool backlight;
  uint8_t replaces;
};

// The keyboard's state across raw reads.
class TDeckRawKeys {
public:
  static constexpr uint8_t kMaxOut = 8;

  // Folds one raw read into the state. Writes what it typed to out[] (up to
  // `cap`) and returns how many. An invalid read changes nothing and
  // returns 0. Within one read, modifier presses are taken first, then
  // other presses, then releases, so a Shift and a letter that land in the
  // same poll type a capital.
  uint8_t update(const uint8_t* buf, size_t len, uint32_t now, TDeckKeyOut* out, uint8_t cap);
  // A held Backspace's next repeat, when due. At most one per call.
  bool repeat(uint32_t now, TDeckKeyOut* out);
  // A held key's symbol, once it has been down kTDeckHoldSymbolMs on its own.
  // At most once per press. Only the key typed last can be swapped: any other
  // key pressed or let go of in the meantime cancels it, except a modifier
  // let go of. Call it after folding in the latest read, so a key let go of
  // in that read is seen first.
  bool hold(uint32_t now, TDeckKeyOut* out);
  // Forgets everything held or latched (a failed read run, or raw mode left).
  // The two settings below are kept.
  void reset();

  // The Display › Keyboard settings raw mode serves. Sticky off: modifiers
  // work only while held. Hold off: holding a key types nothing more.
  void setSticky(bool on);
  void setHoldSymbols(bool on);

  const StickyMod& shift() const { return _shift; }
  const StickyMod& sym() const { return _sym; }
  // Alt does one thing on this keyboard, Alt+B for the keys' backlight (the
  // only Alt chord LilyGo's firmware gives a meaning the GUI uses). Sticky
  // like the others, owner 2026-12-27: Alt, then B, with no two keys held.
  const StickyMod& alt() const { return _alt; }

private:
  bool typeKey(const TKeyCap& cap, uint32_t now, TDeckKeyOut* out);

  uint8_t _prev[kTDeckRawLen] = {};
  StickyMod _shift, _sym, _alt;
  bool _bsp_held = false;
  uint32_t _bsp_next = 0;
  bool _sticky = true, _hold_on = true;
  // The key whose hold can still swap its letter: armed by its press, spent
  // by the swap, cancelled by its release or any other key's change.
  bool _hold_armed = false;
  uint8_t _hold_typed = 0, _hold_sym = 0;
  uint32_t _hold_at = 0;
};

}  // namespace gui
}  // namespace offband
