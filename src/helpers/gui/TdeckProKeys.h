#pragma once

// The T-Deck Pro keyboard (Epic C #2098), as plain values the GUI can act
// on. Arduino-free so the native tests cover it; the chip itself is driven by
// hw/Tca8418Keyboard.
//
// The keys are a 4x10 matrix on a TI TCA8418 at I2C 0x34. The chip keeps a
// 10-event FIFO; each event is one byte, bit 7 set for a press, bits 6:0 the
// key number. A matrix key is row * 10 + column + 1 (1-80); 97-114 are GPI
// events; 0 means the FIFO is empty (TI SCPS215G, 8.3.1 and 8.6.2.4).
//
// Our own code, from that datasheet. The key positions were cross-checked
// against two independent sources that agree, LilyGo's factory keymap and
// its column reversal (examples/factory2/peri_keypad.cpp) and another
// project's key table; no code is taken from either. C2 (#2150) confirms
// each position with a bench press of every key.

#include <stddef.h>
#include <stdint.h>

#include "MatrixKeys.h"

namespace offband {
namespace gui {

constexpr uint8_t kTca8418Addr = 0x34;
constexpr uint8_t kProKeyRows = 4;
constexpr uint8_t kProKeyCols = 10;
constexpr uint8_t kTca8418FifoDepth = 10;

// TCA8418 registers and bits (SCPS215G Table 9 and 8.6.2.1-8.6.2.11).
namespace tca8418 {
constexpr uint8_t kRegCfg = 0x01;
constexpr uint8_t kRegIntStat = 0x02;
constexpr uint8_t kRegKeyLckEc = 0x03;
constexpr uint8_t kRegKeyEventA = 0x04;   // reading it pops the FIFO
constexpr uint8_t kRegKpGpio1 = 0x1D;     // rows 0-7
constexpr uint8_t kRegKpGpio2 = 0x1E;     // columns 0-7
constexpr uint8_t kRegKpGpio3 = 0x1F;     // columns 8-9, bits 0-1

constexpr uint8_t kCfgKeIen = 0x01;        // INT on a key event
constexpr uint8_t kCfgOvrFlowIen = 0x08;   // INT on an overflow
constexpr uint8_t kCfgIntCfg = 0x10;       // INT releases 50 us on a clear, then re-asserts if events wait
constexpr uint8_t kCfgOvrFlowM = 0x20;     // overflow: the newest event pushes the oldest out

constexpr uint8_t kIntK = 0x01;
constexpr uint8_t kIntGpi = 0x02;
constexpr uint8_t kIntKLck = 0x04;
constexpr uint8_t kIntOvrFlow = 0x08;
constexpr uint8_t kIntCad = 0x10;
constexpr uint8_t kIntAll = kIntK | kIntGpi | kIntKLck | kIntOvrFlow | kIntCad;

constexpr uint8_t kEventCountMask = 0x0F;  // KEY_LCK_EC[3:0]

// The overflow flag is set only with both OVR_FLOW_M and OVR_FLOW_IEN on
// (SCPS215G 8.6.4, the overflow erratum), so both are.
constexpr uint8_t kCfgValue = kCfgKeIen | kCfgOvrFlowIen | kCfgIntCfg | kCfgOvrFlowM;
}  // namespace tca8418

// The KP_GPIO values that put `rows` rows and `cols` columns in the matrix.
struct MatrixSelect {
  uint8_t rows;   // KP_GPIO1
  uint8_t cols_lo;  // KP_GPIO2
  uint8_t cols_hi;  // KP_GPIO3
};
MatrixSelect tca8418MatrixSelect(uint8_t rows, uint8_t cols);

// One FIFO byte as a matrix position. False for an empty FIFO (0), a GPI
// event, or a key outside the 4x10 matrix; *row, *col and *pressed are then
// left alone. `col` is the chip's column, which runs right to left across the
// keycaps: the leftmost key is column 9.
bool tca8418Decode(uint8_t raw, uint8_t* row, uint8_t* col, bool* pressed);

// The shared key types (MatrixKeys.h), under this keyboard's names. This
// keyboard never sets ProKeyOut's `backlight`: Alt+B is the B key's symbol.
using ProKey = MatrixKey;
using ProKeyCap = MatrixKeyCap;
using ProKeyOut = MatrixKeyOut;

// The key at a chip position. {None} outside the matrix or where no switch is.
ProKeyCap proKeyAt(uint8_t row, uint8_t col);

// The column as the keycaps run, 0 at the left: the chip numbers them the
// other way.
inline uint8_t proKeyPhysicalCol(uint8_t col) { return uint8_t(kProKeyCols - 1 - col); }

// Shift, Alt and Sym, and Backspace repeat (owner's ruling 4, plan §9: no
// other key repeats). Each modifier works two ways:
// held while another key is pressed, it applies to that key; tapped on its
// own, it applies to the next key that types, a second tap locks it, and a
// third turns it off (owner, 2026-12-29, #2860: as on the color T-Deck).
// Shift gives the capital; Alt or Sym gives the symbol the keycap prints
// (both reach the same layer, since each key prints one symbol). A key with
// no symbol types its plain value under Alt or Sym.
class ProKeyState {
public:
  // A press or release at chip position (row, col). Returns true and fills
  // *out when it types something.
  bool event(uint8_t row, uint8_t col, bool pressed, uint32_t now, ProKeyOut* out);
  // A held Backspace's next repeat, when it is due. At most one per call,
  // so a loop held up by a refresh doesn't come back to a burst.
  bool repeat(uint32_t now, ProKeyOut* out);
  // A held key's symbol, when due (HoldSymbol).
  bool hold(uint32_t now, ProKeyOut* out) { return _hold.take(now, out); }
  // Forgets everything held or latched. For an overflow, where a release may
  // have been lost, and for a chip that stopped answering. The two settings
  // below are kept.
  void reset();

  // The Display › Keyboard settings. Sticky off: modifiers work only while
  // held. Hold off: holding a key types nothing more.
  void setSticky(bool on);
  void setHoldSymbols(bool on) { _hold.setOn(on); }

  bool shiftActive() const { return _shift.active(); }
  bool altActive() const { return _alt.active(); }
  // What is latched, as latchBits() has it. Alt and Sym are one modifier here
  // and show as Sym.
  uint8_t latched() const { return latchBits(_shift, _alt, StickyMod()); }

private:
  StickyMod _shift;   // both Shift keys
  StickyMod _alt;     // Alt and Sym, as one pair
  BackspaceRepeat _bsp;
  HoldSymbol _hold;
  bool _sticky = true;
};

// Raw FIFO bytes taken during an e-paper refresh, kept until the UI loop
// reads them. A full queue drops the newest and counts it, and push()
// returns false, so the caller can let go of anything held: the dropped
// byte may have been a release.
//
// Each byte carries a time, since the UI loop reads none until the refresh
// ends, longer than a key is held for its symbol (#2860). The chip doesn't say
// when a key moved, so the time errs toward a shorter hold: a press has the
// time it was taken from the chip, a release the last time the chip was seen
// with nothing waiting. A tap read late, after a stall, is then never taken
// for a hold.
class ProKeyQueue {
public:
  static constexpr uint8_t kCap = 32;
  // `now` is when the byte was taken, `quiet` when the chip last had none.
  bool push(uint8_t raw, uint32_t now, uint32_t quiet);
  // The oldest byte and its time, left in place. False when empty.
  bool front(uint8_t* raw, uint32_t* at) const;
  bool pop();
  uint8_t size() const { return _n; }
  uint32_t dropped() const { return _dropped; }
  // Events were lost, here or in the chip, perhaps the release of a key whose
  // press is still queued: proNextKey() lets go of everything once it has
  // read what is left.
  void noteLost() { _lost = true; }
  bool takeLost() {
    const bool lost = _lost;
    _lost = false;
    return lost;
  }

private:
  bool _lost = false;
  uint8_t _buf[kCap] = {};
  uint32_t _at[kCap] = {};
  uint8_t _head = 0, _n = 0;
  uint32_t _dropped = 0;
};

// The next thing the queued bytes type, in order; then, with the queue empty,
// a held Backspace's repeat or a held key's symbol due at `now`. False when
// there is nothing. A key let go of after its hold came due, all inside one
// refresh, still gives its symbol: the hold is taken before the release.
// `seen`, when set, is told each key pressed (diag builds' key log).
bool proNextKey(ProKeyQueue& q, ProKeyState& s, uint32_t now, ProKeyOut* out,
                void (*seen)(uint8_t row, uint8_t col) = nullptr);

}  // namespace gui
}  // namespace offband
