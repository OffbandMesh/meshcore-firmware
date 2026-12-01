#include "TouchFrame.h"

namespace offband {
namespace gui {

static uint16_t absDiff(uint16_t a, uint16_t b) { return a > b ? uint16_t(a - b) : uint16_t(b - a); }
static uint16_t satAdd(uint16_t a, uint16_t b) { return uint32_t(a) + b > 0xFFFF ? 0xFFFF : uint16_t(a + b); }

void DragMeter::begin(uint16_t x, uint16_t y, uint32_t ms) {
  *this = DragMeter();
  _active = true;
  _x0 = _x = x;
  _y0 = _y = y;
  _t0 = _t = ms;
  _reads = 1;
}

void DragMeter::move(uint16_t x, uint16_t y, uint32_t ms) {
  if (!_active) return;
  const uint16_t step = satAdd(absDiff(x, _x), absDiff(y, _y));
  if (step) _moved = _moved < 0xFFFF ? uint16_t(_moved + 1) : _moved;
  _path = satAdd(_path, step);
  if (step > _max_step) _max_step = step;
  if (_reads < 0xFFFF) _reads++;
  _x = x;
  _y = y;
  _t = ms;
}

DragMeter::Summary DragMeter::end() {
  Summary s{};
  if (!_active) return s;
  s.ms = _t - _t0;
  s.reads = _reads;
  s.moved_reads = _moved;
  s.dx = int16_t(int32_t(_x) - _x0);
  s.dy = int16_t(int32_t(_y) - _y0);
  s.path = _path;
  s.max_step = _max_step;
  s.reads_per_s = s.ms ? uint16_t(uint32_t(_reads) * 1000u / s.ms) : 0;
  *this = DragMeter();
  return s;
}

Gt911Frame parseGt911(uint8_t status, const uint8_t* point, size_t len, TouchPoint* out) {
  if (!(status & 0x80)) return Gt911Frame::NotReady;
  const uint8_t count = status & 0x0F;
  if (count > 5 || !out) return Gt911Frame::Invalid;
  if (count == 0) {
    out->pressed = false;
    return Gt911Frame::Released;
  }
  if (!point || len < kGt911PointLen) return Gt911Frame::Invalid;
  const uint16_t x = uint16_t(point[1] | (point[2] << 8));
  const uint16_t y = uint16_t(point[3] | (point[4] << 8));
  if (x > 4095 || y > 4095) return Gt911Frame::Invalid;   // a glitch, not a coordinate
  out->pressed = true;
  out->x = x;
  out->y = y;
  return Gt911Frame::Pressed;
}

bool isGt911ProductId(const uint8_t* id, size_t len) {
  return id && len >= 3 && id[0] == '9' && id[1] == '1' && id[2] == '1';
}

bool Gt911Tracker::update(uint8_t status, const uint8_t* point, size_t len, TouchPoint* out) {
  if (!out) return false;
  TouchPoint next = _last;
  const Gt911Frame f = parseGt911(status, point, len, &next);
  if (f == Gt911Frame::Invalid) return false;
  if (f == Gt911Frame::NotReady) {
    if (_last.pressed && _stale < kGt911StaleReads && ++_stale == kGt911StaleReads) _last.pressed = false;
  } else {
    _last = next;
    _stale = 0;
  }
  *out = _last;
  return true;
}

bool parseChsc6xFrame(const uint8_t* buf, size_t len, TouchPoint* out) {
  if (!buf || !out || len < kChsc6xFrameLen) return false;

  const bool all_zero = buf[2] == 0x00 && buf[3] == 0x00 && buf[4] == 0x00 && buf[6] == 0x00;
  const bool all_ones = buf[2] == 0xFF && buf[3] == 0xFF && buf[4] == 0xFF && buf[6] == 0xFF;
  if (all_zero || all_ones) return false;

  const uint8_t points = buf[2] & 0x07;
  out->pressed = points > 0;
  out->x = uint16_t((buf[3] & 0x0F) << 8) | buf[4];
  out->y = uint16_t((buf[5] & 0x0F) << 8) | buf[6];
  return true;
}

size_t cst66xxReportLen(uint8_t counts) {
  const unsigned entries = unsigned(counts & 0x0F) + unsigned(counts >> 4);
  if (entries > kCst66xxMaxEntries) return 0;
  return kCst66xxHeadLen + kCst66xxEntryLen * entries;
}

Cst66xxFrame parseCst66xx(const uint8_t* buf, size_t len, TouchPoint* out) {
  if (!buf || !out || len < kCst66xxHeadLen) return Cst66xxFrame::Invalid;
  const size_t need = cst66xxReportLen(buf[3]);
  if (need == 0 || len < need) return Cst66xxFrame::Invalid;

  uint16_t sum = 0x55;
  for (size_t i = kCst66xxHeadLen; i < need; i++) sum = uint16_t(sum + buf[i]);
  if (sum != uint16_t(buf[0] | (buf[1] << 8))) return Cst66xxFrame::Invalid;

  if (buf[2] != 0xFF) return Cst66xxFrame::Other;

  const uint8_t keys = buf[3] >> 4, fingers = buf[3] & 0x0F;
  for (uint8_t i = 0; i < fingers; i++) {
    const uint8_t* e = buf + kCst66xxHeadLen + kCst66xxEntryLen * (keys + i);
    if ((e[4] >> 4) == 0) continue;   // this finger is up
    out->pressed = true;
    out->x = uint16_t(e[0] | ((e[3] & 0x0F) << 8));
    out->y = uint16_t(e[1] | ((e[3] & 0xF0) << 4));
    return Cst66xxFrame::Pressed;
  }
  out->pressed = false;
  return Cst66xxFrame::Released;
}

bool Cst66xxTracker::report(const uint8_t* buf, size_t len, TouchPoint* out) {
  if (!out) return false;
  TouchPoint next = _last;
  const Cst66xxFrame f = parseCst66xx(buf, len, &next);
  if (f == Cst66xxFrame::Invalid) return false;
  // A gesture or proximity report still shows the chip is reporting.
  if (f != Cst66xxFrame::Other) _last = next;
  _stale = 0;
  *out = _last;
  return true;
}

void Cst66xxTracker::idle(TouchPoint* out) {
  if (_last.pressed && _stale < kCst66xxStaleReads && ++_stale == kCst66xxStaleReads) {
    _last.pressed = false;
    _stale_releases++;
  }
  if (out) *out = _last;
}

void Cst66xxTracker::reset() {
  _last.pressed = false;
  _stale = 0;
}

bool FailedReadGuard::update(bool ok, bool pressed) {
  if (ok) {
    _failed = 0;
    _pressed = pressed;
  } else if (_failed < kReleaseAfterFailedReads && ++_failed == kReleaseAfterFailedReads) {
    _pressed = false;
  }
  return _pressed;
}

void TouchQueue::start(bool pressed, uint32_t press_ms) {
  _last_pressed = pressed;
  _tail_is_held = false;
  _press_caught = false;   // a finger already down was pressed before this
  _continuing = pressed;
  if (pressed) _continued_press_ms = press_ms;
}

void TouchQueue::append(const TouchPoint& p, uint32_t ms, uint32_t held_ms, bool continues) {
  const uint8_t i = uint8_t((_head + _count) % kTouchQueueLen);
  _q[i] = p;
  _ms[i] = ms;
  _held_ms[i] = held_ms;
  _continues[i] = continues;
  _count++;
}

bool TouchQueue::offer(const TouchPoint& p, uint32_t ms) {
  if (p.pressed == _last_pressed) {
    if (!p.pressed) return true;   // nothing touched, nothing to keep
    if (_tail_is_held) {           // still down: move the newest point
      const uint8_t i = uint8_t((_head + _count - 1) % kTouchQueueLen);
      _q[i] = p;
      _ms[i] = ms;
      return true;
    }
  }
  // A press, a release, or the first point after a press.
  const bool edge = p.pressed != _last_pressed;
  if (_count == kTouchQueueLen) {
    _dropped++;
    // Still follow the finger, so a later gesture is never folded into the
    // last one kept: after a dropped edge nothing moves the tail again.
    _last_pressed = p.pressed;
    _tail_is_held = false;
    _press_caught = false;
    _continuing = false;
    return false;
  }
  uint32_t held_ms = 0;
  if (edge && p.pressed) {
    _press_caught = true;
    _press_ms = ms;
  } else if (edge) {
    if (_press_caught) held_ms = ms - _press_ms;
    _press_caught = false;
  }
  // The first held point after a press is its own entry, so the press keeps
  // where it started.
  if (edge) _continuing = false;
  _tail_is_held = p.pressed && !edge;
  append(p, ms, held_ms, _continuing);
  _last_pressed = p.pressed;
  return true;
}

bool TouchQueue::take(TouchPoint* p, uint32_t* ms) {
  if (_count == 0) return false;
  if (p) *p = _q[_head];
  if (ms) *ms = _ms[_head];
  _head = uint8_t((_head + 1) % kTouchQueueLen);
  if (--_count == 0) _tail_is_held = false;
  return true;
}

uint32_t TouchQueue::nextReleaseHeldMs() const {
  if (_count == 0 || _q[_head].pressed) return 0;
  return _held_ms[_head];
}

bool TouchQueue::nextContinuesPress() const { return _count != 0 && _continues[_head]; }

void TouchQueue::clear() {
  _head = _count = 0;
  _tail_is_held = false;
  _last_pressed = false;
  _press_caught = false;
  _continuing = false;
}

bool TouchReplay::next(uint32_t now, TouchPoint* p, uint32_t* taken_ms, bool* more, bool* restamp,
                       uint32_t* press_stamp) {
  if (restamp) *restamp = false;
  if (_holding) {
    if (!_hold_done) {
      // Pressed on this read too; once this one is past the hold time, the
      // next read ends the hold.
      _hold_done = now - _hold_from >= _long_ms + kHoldMarginMs;
      if (p) *p = _held;
      if (taken_ms) *taken_ms = _held_taken_ms;
      if (more) *more = false;   // the next read, a period on, holds again
      return true;
    }
    _holding = false;
  }
  TouchPoint t{};
  uint32_t ms = 0;
  const bool continues = _q.nextContinuesPress();
  if (!_q.take(&t, &ms)) return false;
  if (continues && restamp && press_stamp) {
    // Down from LVGL's own press stamp until this read; never less than 0
    // when the clocks disagree.
    const uint32_t from = _q.continuedPressMs();
    const uint32_t down = int32_t(ms - from) > 0 ? ms - from : 0;
    *restamp = true;
    *press_stamp = now - down;
  }
  bool again = !_q.empty();
  if (t.pressed && _q.nextReleaseHeldMs() >= _long_ms) {
    // The release that follows ends a long hold: keep this point down until
    // LVGL, which saw the press in this pass, has counted the hold itself.
    _holding = true;
    _hold_done = false;
    _held = t;
    _held_taken_ms = ms;
    _hold_from = now;
    again = false;
  }
  if (p) *p = t;
  if (taken_ms) *taken_ms = ms;
  if (more) *more = again;
  return true;
}

void TouchReplay::clear() {
  _holding = false;
  _q.clear();
}

void mapTouch(const TouchMapping& m, uint16_t* x, uint16_t* y) {
  uint16_t tx = *x, ty = *y;
  if (m.swap_xy) {
    uint16_t t = tx;
    tx = ty;
    ty = t;
  }
  if (tx >= m.w) tx = m.w - 1;
  if (ty >= m.h) ty = m.h - 1;
  if (m.mirror_x) tx = uint16_t(m.w - 1 - tx);
  if (m.mirror_y) ty = uint16_t(m.h - 1 - ty);
  *x = tx;
  *y = ty;
}

}  // namespace gui
}  // namespace offband
