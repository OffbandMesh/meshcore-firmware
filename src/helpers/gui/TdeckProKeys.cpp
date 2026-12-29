#include "TdeckProKeys.h"

namespace offband {
namespace gui {

MatrixSelect tca8418MatrixSelect(uint8_t rows, uint8_t cols) {
  if (rows > 8) rows = 8;
  if (cols > 10) cols = 10;
  MatrixSelect m;
  m.rows = uint8_t((1u << rows) - 1);
  m.cols_lo = uint8_t((1u << (cols > 8 ? 8 : cols)) - 1);
  m.cols_hi = uint8_t(cols > 8 ? (1u << (cols - 8)) - 1 : 0);
  return m;
}

bool tca8418Decode(uint8_t raw, uint8_t* row, uint8_t* col, bool* pressed) {
  const uint8_t key = raw & 0x7F;
  if (key < 1 || key > 80) return false;   // empty FIFO, or a GPI event (97-114)
  const uint8_t r = uint8_t((key - 1) / 10), c = uint8_t((key - 1) % 10);
  if (r >= kProKeyRows || c >= kProKeyCols) return false;
  if (row) *row = r;
  if (col) *col = c;
  if (pressed) *pressed = (raw & 0x80) != 0;
  return true;
}

namespace {

constexpr ProKeyCap C(char plain, char alt) { return ProKeyCap{ProKey::Char, plain, alt}; }
constexpr ProKeyCap K(ProKey k) { return ProKeyCap{k, 0, 0}; }
constexpr ProKeyCap kNone = {ProKey::None, 0, 0};

// By chip position: column 0 is the rightmost keycap. Each row's comment
// reads left to right as the keycaps do.
const ProKeyCap kMap[kProKeyRows][kProKeyCols] = {
    // q w e r t y u i o p
    {C('p', '@'), C('o', '+'), C('i', '-'), C('u', '_'), C('y', ')'), C('t', '('), C('r', '3'), C('e', '2'),
     C('w', '1'), C('q', '#')},
    // a s d f g h j k l Backspace
    {K(ProKey::Backspace), C('l', '"'), C('k', '\''), C('j', ';'), C('h', ':'), C('g', '/'), C('f', '6'),
     C('d', '5'), C('s', '4'), C('a', '*')},
    // Alt z x c v b n m $ Enter
    {K(ProKey::Enter), C('$', 0), C('m', '.'), C('n', ','), C('b', '!'), C('v', '?'), C('c', '9'), C('x', '8'),
     C('z', '7'), K(ProKey::Alt)},
    // Shift Mic Space Sym Shift, then no switch
    {K(ProKey::Shift), K(ProKey::Sym), K(ProKey::Space), ProKeyCap{ProKey::Mic, 0, '0'}, K(ProKey::Shift), kNone,
     kNone, kNone, kNone, kNone},
};

}  // namespace

ProKeyCap proKeyAt(uint8_t row, uint8_t col) {
  if (row >= kProKeyRows || col >= kProKeyCols) return kNone;
  return kMap[row][col];
}

bool ProKeyState::event(uint8_t row, uint8_t col, bool pressed, uint32_t now, ProKeyOut* out) {
  const ProKeyCap cap = proKeyAt(row, col);
  _hold.change(cap.kind, pressed);   // a press below may arm a new one
  if (isModifierKey(cap.kind)) {
    StickyMod& m = cap.kind == ProKey::Shift ? _shift : _alt;
    pressed ? m.press() : m.release(_sticky ? Tap::Lock : Tap::Hold);
    return false;
  }
  if (!pressed) {
    if (cap.kind == ProKey::Backspace) _bsp.release();
    return false;
  }
  const uint8_t b = matrixKeyByte(cap, _shift.active(), _alt.active());
  if (!b) return false;   // no key, or Mic without Alt: a latch waits for a key that types
  if (cap.kind == ProKey::Backspace) _bsp.press(now);
  const bool tapped_shift = _shift.tapped();
  _shift.consume();   // a tapped modifier applies to one key
  _alt.consume();
  _hold.typed(cap, b, now);
  if (out) *out = ProKeyOut{b, false, tapped_shift, false, 0};
  return true;
}

bool ProKeyState::repeat(uint32_t now, ProKeyOut* out) { return _bsp.take(now, out); }

void ProKeyState::reset() {
  ProKeyState fresh;
  fresh._sticky = _sticky;
  fresh._hold.setOn(_hold.on());
  *this = fresh;
}

void ProKeyState::setSticky(bool on) {
  _sticky = on;
  if (on) return;
  _shift.unlatch();   // a latch set while it was on would otherwise outlive it
  _alt.unlatch();
}

bool ProKeyQueue::push(uint8_t raw, uint32_t now, uint32_t quiet) {
  if (_n >= kCap) {
    _dropped++;
    return false;
  }
  const uint8_t i = uint8_t((_head + _n) % kCap);
  _buf[i] = raw;
  _at[i] = (raw & 0x80) ? now : quiet;   // bit 7: a press
  _n++;
  return true;
}

bool ProKeyQueue::front(uint8_t* raw, uint32_t* at) const {
  if (!_n) return false;
  if (raw) *raw = _buf[_head];
  if (at) *at = _at[_head];
  return true;
}

bool ProKeyQueue::pop() {
  if (!_n) return false;
  _head = uint8_t((_head + 1) % kCap);
  _n--;
  return true;
}

bool proNextKey(ProKeyQueue& q, ProKeyState& s, uint32_t now, ProKeyOut* out,
                void (*seen)(uint8_t row, uint8_t col)) {
  uint8_t raw;
  uint32_t at;
  while (q.front(&raw, &at)) {
    uint8_t row, col;
    bool pressed;
    if (!tca8418Decode(raw, &row, &col, &pressed)) {
      q.pop();
      continue;
    }
    // Only a release's time is early enough to prove the hold (ProKeyQueue).
    // The release stays queued: the swap goes out first.
    if (!pressed && s.hold(at, out)) return true;
    q.pop();
    if (pressed && seen) seen(row, col);
    if (s.event(row, col, pressed, at, out)) return true;
  }
  if (q.takeLost()) {
    s.reset();   // what looks held may not be: no repeat and no swap from it
    return false;
  }
  return s.repeat(now, out) || s.hold(now, out);
}

}  // namespace gui
}  // namespace offband
