#include "MatrixKeys.h"

namespace offband {
namespace gui {

uint8_t matrixKeyByte(const MatrixKeyCap& cap, bool shift, bool sym) {
  switch (cap.kind) {
    case MatrixKey::Char:
      if (sym && cap.sym) return uint8_t(cap.sym);
      if (shift && cap.plain >= 'a' && cap.plain <= 'z') return uint8_t(cap.plain - 'a' + 'A');
      return uint8_t(cap.plain);
    case MatrixKey::Mic: return sym ? uint8_t(cap.sym) : 0;
    case MatrixKey::Space: return ' ';
    case MatrixKey::Enter: return 0x0D;
    case MatrixKey::Backspace: return 0x08;
    default: return 0;
  }
}

void StickyMod::press() {
  if (_held == 0) _used = false;
  if (_held < 2) _held++;   // a third press is one whose release was lost
}

void StickyMod::release(Tap tap) {
  if (_held == 0) return;   // a release with no press: nothing held, nothing to latch
  if (--_held > 0) return;
  if (_used || tap == Tap::Hold) return;   // a hold that typed was a hold, not a tap; or taps don't latch
  switch (_latch) {
    case Latch::Off: _latch = Latch::Once; break;
    case Latch::Once: _latch = Latch::Locked; break;
    case Latch::Locked: _latch = Latch::Off; break;
  }
}

void StickyMod::consume() {
  if (_held > 0) _used = true;
  if (_latch == Latch::Once) _latch = Latch::Off;
}

bool BackspaceRepeat::take(uint32_t now, MatrixKeyOut* out) {
  if (!_held || !keyDue(now, _next)) return false;
  _next = now + kKeyRepeatEveryMs;
  if (out) *out = MatrixKeyOut{0x08, true, false, false, 0};
  return true;
}

void HoldSymbol::typed(const MatrixKeyCap& cap, uint8_t byte, uint32_t now) {
  _armed = _on && cap.kind == MatrixKey::Char && cap.sym && byte && byte != uint8_t(cap.sym);
  if (!_armed) return;
  _typed = byte;
  _sym = uint8_t(cap.sym);
  _at = now + kHoldSymbolMs;
}

bool HoldSymbol::take(uint32_t now, MatrixKeyOut* out) {
  if (!_armed || !keyDue(now, _at)) return false;
  _armed = false;
  if (out) *out = MatrixKeyOut{_sym, false, false, false, _typed};
  return true;
}

uint8_t latchBits(const StickyMod& shift, const StickyMod& sym, const StickyMod& alt) {
  const StickyMod* const mods[3] = {&shift, &sym, &alt};
  uint8_t bits = 0;
  for (uint8_t i = 0; i < 3; i++) {
    if (mods[i]->latch() == Latch::Once) bits |= uint8_t(1u << i);
    if (mods[i]->latch() == Latch::Locked) bits |= uint8_t(1u << (i + kModLockedShift));
  }
  return bits;
}

}  // namespace gui
}  // namespace offband
