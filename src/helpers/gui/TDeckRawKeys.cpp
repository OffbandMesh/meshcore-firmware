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
  if (!buf || len < 1) return false;
  const uint8_t b = buf[0];
  return (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z');
}

namespace {

// A character key mode sends that no single key's matrix bit matches: two or
// more bits, printable, or Enter.
bool multiBitKeyModeChar(uint8_t b) {
  const bool two_bits = (b & (b - 1)) != 0;
  return two_bits && ((b >= 0x21 && b <= 0x7E) || b == 0x0D);
}

}  // namespace

RawVerdict tdeckRawVerdict(const uint8_t* buf, size_t len, RawProbe* probe) {
  RawProbe spare;
  RawProbe& p = probe ? *probe : spare;
  if (!buf || len != kTDeckRawLen) return RawVerdict::Ignore;   // a failed read teaches nothing
  if (tdeckRawLooksLikeKeyMode(buf, len)) {
    p.bad_reads = 0;
    p.last_idle = true;
    return RawVerdict::KeyMode;
  }
  if (!tdeckRawValid(buf, len)) {
    // A character and four 0xFF fillers is key mode's reply exactly: say so at
    // once, so the character isn't lost to the count below.
    bool filler = buf[0] != 0 && !(buf[0] & 0x80);
    for (size_t i = 1; i < len && filler; i++) filler = buf[i] == 0xFF;
    if (filler || ++p.bad_reads >= kTDeckBadReadsForKeyMode) {
      p.bad_reads = 0;
      p.last_idle = true;
      return RawVerdict::KeyMode;
    }
    return RawVerdict::Ignore;
  }
  p.bad_reads = 0;
  bool rest_zero = true, all_equal = true;
  for (size_t i = 1; i < len; i++) {
    if (buf[i]) rest_zero = false;
    if (buf[i] != buf[0]) all_equal = false;
  }
  const bool fresh = p.last_idle;
  p.last_idle = buf[0] == 0 && rest_zero;
  if (buf[0] && all_equal) {   // the key-mode byte, repeated
    p.last_idle = true;
    return RawVerdict::KeyMode;
  }
  if (fresh && rest_zero && multiBitKeyModeChar(buf[0])) {   // the key-mode byte, then zeros
    p.last_idle = true;
    return RawVerdict::KeyMode;
  }
  if (!rest_zero) p.confirmed = true;
  return RawVerdict::Matrix;
}

uint8_t tdeckKeyModeChar(const uint8_t* buf, size_t len) {
  if (!buf || len < 1) return 0;
  const uint8_t b = buf[0];
  // 0x00 is key mode's idle byte; bit 7 set is no character at all.
  return (b & 0x80) ? 0 : b;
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

void StickyMod::press() {
  if (_held++ == 0) _used = false;
}

void StickyMod::release(bool latch) {
  if (_held == 0) return;   // a release with no press: nothing held, nothing to latch
  if (--_held > 0) return;
  if (_used || !latch) return;   // a hold that typed was a hold, not a tap; or taps don't latch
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
  TDeckKeyOut o{0, false, false, false, 0};
  switch (cap.kind) {
    case TKey::Char:
      if (_alt.active() && cap.plain == 'b') {   // Alt+B: the keys' backlight, as key mode did it
        o.backlight = true;
        // Spends a held or Once Alt like any key would, and only Alt: a
        // Shift or Sym latch waits for a key that types.
        _alt.consume();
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
  _alt.consume();   // Alt has no meaning on a key that types: a latch is spent, as Shift's is on a digit
  if (out) *out = o;
  return true;
}

uint8_t TDeckRawKeys::update(const uint8_t* buf, size_t len, uint32_t now, TDeckKeyOut* out, uint8_t cap) {
  if (!tdeckRawValid(buf, len)) return 0;
  uint8_t n = 0;
  uint8_t typed_here = 0;   // keys this read typed: a hold needs exactly one
  // Pass 0: releases. Pass 1: modifier presses. Pass 2: other presses.
  // Releases go first so a modifier let go in the same poll as the next key
  // is pressed no longer applies to it (rollover); a modifier pressed with a
  // key in one poll still does.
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
        if (pass == 0 && pressed) continue;
        if (pass == 1 && !(pressed && mod)) continue;
        if (pass == 2 && !(pressed && !mod)) continue;
        // A pending hold ends at any key's press or release but a modifier
        // let go of: the held key let go of, or another key while it was
        // down. Letting go of the Shift that made it a capital changes
        // nothing about which key is held. A press below may arm a new one.
        if (pressed || !mod) _hold_armed = false;
        if (mod) {
          StickyMod& m = k.kind == TKey::Shift ? _shift : k.kind == TKey::Sym ? _sym : _alt;
          pressed ? m.press() : m.release(_sticky);
          continue;
        }
        if (!pressed) {
          if (k.kind == TKey::Backspace) _bsp_held = false;
          continue;
        }
        TDeckKeyOut o;
        if (!typeKey(k, now, &o)) continue;
        typed_here++;
        // A key whose cap has a symbol, that typed something else (not
        // already its symbol under Sym, and not Alt+B's backlight), can be
        // held for that symbol.
        _hold_armed = _hold_on && k.kind == TKey::Char && k.sym && o.byte && o.byte != uint8_t(k.sym);
        if (_hold_armed) {
          _hold_typed = o.byte;
          _hold_sym = uint8_t(k.sym);
          _hold_at = now + kTDeckHoldSymbolMs;
        }
        if (out && n < cap) out[n++] = o;
      }
    }
  }
  // Two keys typed in one poll: which to swap is a guess. A read that typed
  // nothing leaves a pending hold to the loop above (a Shift let go of keeps it).
  if (typed_here > 1) _hold_armed = false;
  for (uint8_t col = 0; col < kTDeckKeyCols; col++) _prev[col] = buf[col];
  return n;
}

bool TDeckRawKeys::hold(uint32_t now, TDeckKeyOut* out) {
  if (!_hold_armed || !due(now, _hold_at)) return false;
  _hold_armed = false;
  if (out) *out = TDeckKeyOut{_hold_sym, false, false, false, _hold_typed};
  return true;
}

void TDeckRawKeys::setSticky(bool on) {
  _sticky = on;
  if (!on) {   // a latch set while it was on would otherwise outlive it
    if (!_shift.held()) _shift.reset();
    if (!_sym.held()) _sym.reset();
    if (!_alt.held()) _alt.reset();
  }
}

void TDeckRawKeys::setHoldSymbols(bool on) {
  _hold_on = on;
  if (!on) _hold_armed = false;
}

bool TDeckRawKeys::repeat(uint32_t now, TDeckKeyOut* out) {
  if (!_bsp_held || !due(now, _bsp_next)) return false;
  _bsp_next = now + kTDeckRepeatEveryMs;
  if (out) *out = TDeckKeyOut{0x08, true, false, false, 0};
  return true;
}

void TDeckRawKeys::reset() {
  const bool sticky = _sticky, hold_on = _hold_on;
  *this = TDeckRawKeys();
  _sticky = sticky;
  _hold_on = hold_on;
}

}  // namespace gui
}  // namespace offband
