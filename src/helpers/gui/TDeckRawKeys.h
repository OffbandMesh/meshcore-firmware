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
// [hypothesis] the testers' keyboards run a firmware with raw mode. LilyGo's
// current sketch has it; whether the units shipped with that version is what
// the diag image's raw probe answers (#1730).
//
// Nothing here is used unless the sticky-modifier setting is on, which is
// off by default: with it off the keyboard stays in key mode and types as
// it always has.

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

// A read that is plainly key mode's answer, not a matrix: a printable
// character in byte 0. A matrix byte can only reach 0x7F, and a key-mode
// letter (0x61-0x7A) would need five or more rows of one column held at
// once, which the probe's instructions never ask for. For the diag log only.
bool tdeckRawLooksLikeKeyMode(const uint8_t* buf, size_t len);

// One sticky modifier (Shift or Sym). Held, it applies to every key typed
// while it is down, and latches nothing. Tapped on its own, it steps
// Off -> Once -> Locked -> Off: Once applies to the next key that types and
// then clears; Locked stays until tapped again (the on-screen Shift's
// Once/Lock, #1740).
enum class Latch : uint8_t { Off, Once, Locked };

class StickyMod {
public:
  void press();
  void release();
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

// Backspace repeats while held, as on the T-Deck Pro.
constexpr uint32_t kTDeckRepeatDelayMs = 500;
constexpr uint32_t kTDeckRepeatEveryMs = 100;

// One output for the GUI. `byte` is what classifyKey() takes: printable
// ASCII, 0x0D for Enter, 0x08 for Backspace; 0 with `backlight` set for
// Alt+B, which key mode handled inside the keyboard and raw mode leaves to
// us. `tapped_shift` says a Once-latched Shift, with no Shift key held,
// applied (sentenceCase(), #2167). A Locked Shift is not a tap: it means
// capitals, including at a sentence start.
struct TDeckKeyOut {
  uint8_t byte;
  bool repeat;
  bool tapped_shift;
  bool backlight;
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
  // Forgets everything held or latched (a failed read run, or raw mode left).
  void reset();

  const StickyMod& shift() const { return _shift; }
  const StickyMod& sym() const { return _sym; }

private:
  bool typeKey(const TKeyCap& cap, uint32_t now, TDeckKeyOut* out);

  uint8_t _prev[kTDeckRawLen] = {};
  StickyMod _shift, _sym;
  uint8_t _alt_held = 0;
  bool _bsp_held = false;
  uint32_t _bsp_next = 0;
};

}  // namespace gui
}  // namespace offband
