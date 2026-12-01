#include "TDeckRawKeys.h"

namespace offband {
namespace gui {

namespace {

constexpr TKeyCap C(char plain, char sym) { return TKeyCap{TKey::Char, plain, sym}; }
constexpr TKeyCap K(TKey kind, char sym = 0) { return TKeyCap{kind, 0, sym}; }

// [row][col], rows and columns in the order the keyboard's firmware scans
// them (rows on C3 GPIO 0, 3, 19, 12, 18, 6, 7; columns on 1, 4, 5, 11, 13).
// The Mic key prints "0" as its symbol, and types only that.
constexpr TKeyCap kKeys[kTDeckKeyRows][kTDeckKeyCols] = {
    {C('q', '#'), C('e', '2'), C('r', '3'), C('u', '_'), C('o', '+')},
    {C('w', '1'), C('s', '4'), C('g', '/'), C('h', ':'), C('l', '"')},
    {K(TKey::Sym), C('d', '5'), C('t', '('), C('y', ')'), C('i', '-')},
    {C('a', '*'), C('p', '@'), K(TKey::Shift), K(TKey::Enter), K(TKey::Backspace)},
    {K(TKey::Alt), C('x', '8'), C('v', '?'), C('b', '!'), C('$', 0)},
    {K(TKey::Space), C('z', '7'), C('c', '9'), C('n', ','), C('m', '.')},
    {K(TKey::Mic, '0'), K(TKey::Shift), C('f', '6'), C('j', ';'), C('k', '\'')},
};

bool due(uint32_t now, uint32_t at) { return int32_t(now - at) >= 0; }

bool isModifier(TKey k) { return k == TKey::Shift || k == TKey::Sym || k == TKey::Alt; }

}  // namespace

TKeyCap tdeckKeyAt(uint8_t row, uint8_t col) {
  if (row >= kTDeckKeyRows || col >= kTDeckKeyCols) return TKeyCap{TKey::None, 0, 0};
  return kKeys[row][col];
}

bool tdeckRawValid(const uint8_t* buf, size_t len) {
  if (!buf || len != kTDeckRawLen) return false;
  for (size_t i = 0; i < len; i++) {
    if (buf[i] & 0x80) return false;
  }
  return true;
}

bool tdeckRawLooksLikeKeyMode(const uint8_t* buf, size_t len) {
  return buf && len >= 1 && buf[0] >= 'a' && buf[0] <= 'z';
}

void StickyMod::press() {
  if (_held++ == 0) _used = false;
}

void StickyMod::release() {
  if (_held == 0) return;   // a release with no press: nothing held, nothing to latch
  if (--_held > 0) return;
  if (_used) return;        // a hold that typed: it was a hold, not a tap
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

bool TDeckRawKeys::typeKey(const TKeyCap& cap, uint32_t now, TDeckKeyOut* out) {
  const bool sym = _sym.active(), shift = _shift.active();
  TDeckKeyOut o{0, false, false, false};
  switch (cap.kind) {
    case TKey::Char:
      if (_alt_held && cap.plain == 'b') {   // Alt+B: the keys' backlight, as key mode did it
        o.backlight = true;
        if (out) *out = o;
        return true;
      }
      if (sym && cap.sym) {
        o.byte = uint8_t(cap.sym);
      } else if (shift && cap.plain >= 'a' && cap.plain <= 'z') {
        o.byte = uint8_t(cap.plain - 'a' + 'A');
      } else {
        o.byte = uint8_t(cap.plain);
      }
      break;
    case TKey::Mic:
      if (!sym) return false;   // types only its symbol; a latch waits for a key that types
      o.byte = uint8_t(cap.sym);
      break;
    case TKey::Space: o.byte = ' '; break;
    case TKey::Enter: o.byte = 0x0D; break;
    case TKey::Backspace:
      o.byte = 0x08;
      _bsp_held = true;
      _bsp_next = now + kTDeckRepeatDelayMs;
      break;
    default: return false;
  }
  o.tapped_shift = _shift.latch() == Latch::Once && !_shift.held();
  // Any key that types spends a Once latch, even one the modifier didn't
  // change (Shift on a digit, Sym on Space), as a phone's Shift does, so a
  // latch never lingers past the next character.
  _shift.consume();
  _sym.consume();
  if (out) *out = o;
  return true;
}

uint8_t TDeckRawKeys::update(const uint8_t* buf, size_t len, uint32_t now, TDeckKeyOut* out, uint8_t cap) {
  if (!tdeckRawValid(buf, len)) return 0;
  uint8_t n = 0;
  // Pass 0: modifier presses. Pass 1: other presses. Pass 2: releases.
  for (uint8_t pass = 0; pass < 3; pass++) {
    for (uint8_t col = 0; col < kTDeckKeyCols; col++) {
      const uint8_t changed = uint8_t(buf[col] ^ _prev[col]);
      if (!changed) continue;
      for (uint8_t row = 0; row < kTDeckKeyRows; row++) {
        const uint8_t bit = uint8_t(1u << row);
        if (!(changed & bit)) continue;
        const bool pressed = buf[col] & bit;
        const TKeyCap k = tdeckKeyAt(row, col);
        const bool mod = isModifier(k.kind);
        if (pass == 0 && !(pressed && mod)) continue;
        if (pass == 1 && !(pressed && !mod)) continue;
        if (pass == 2 && pressed) continue;
        if (mod) {
          StickyMod* m = k.kind == TKey::Shift ? &_shift : k.kind == TKey::Sym ? &_sym : nullptr;
          if (m) {
            pressed ? m->press() : m->release();
          } else if (pressed) {
            _alt_held++;
          } else if (_alt_held) {
            _alt_held--;
          }
          continue;
        }
        if (!pressed) {
          if (k.kind == TKey::Backspace) _bsp_held = false;
          continue;
        }
        TDeckKeyOut o;
        if (typeKey(k, now, &o) && out && n < cap) out[n++] = o;
      }
    }
  }
  for (uint8_t col = 0; col < kTDeckKeyCols; col++) _prev[col] = buf[col];
  return n;
}

bool TDeckRawKeys::repeat(uint32_t now, TDeckKeyOut* out) {
  if (!_bsp_held || !due(now, _bsp_next)) return false;
  _bsp_next = now + kTDeckRepeatEveryMs;
  if (out) *out = TDeckKeyOut{0x08, true, false, false};
  return true;
}

void TDeckRawKeys::reset() { *this = TDeckRawKeys(); }

}  // namespace gui
}  // namespace offband
