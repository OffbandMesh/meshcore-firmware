#pragma once

// The UC8253 e-paper controller (GDEQ031T10, T-Deck Pro), our own driver on a
// bus the panel shares with the radio and the micro-SD (#2674 B1 #2914).
//
// Two rules this holds, and the host tests check:
// - A command and its data go out under one bus hold, so no other device's
//   bytes can land between them.
// - Nothing is sent while the panel holds BUSY. A refresh is a set of steps,
//   each of which starts only once BUSY has dropped, so poll() can be called
//   from a loop that does other work in between.
//
// Pure: the wire, the pins and the clock are behind EinkBus. The command
// sequence is the one the panel ran on tdeck-pro-1 since #2037.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace offband {
namespace gui {

// The controller's own orientation: portrait, 1 bit a pixel, 1 is white, the
// first pixel in the top bit.
constexpr int16_t kUcWidth = 240;
constexpr int16_t kUcHeight = 320;
constexpr size_t kUcStride = kUcWidth / 8;
constexpr size_t kUcFrameBytes = kUcStride * kUcHeight;

// An inclusive rectangle in the controller's coordinates.
struct UcWindow {
  int16_t x1, y1, x2, y2;
  size_t rowBytes() const { return size_t(x2 - x1 + 1) / 8; }
  int16_t rows() const { return int16_t(y2 - y1 + 1); }
};
constexpr UcWindow kUcWhole = {0, 0, kUcWidth - 1, kUcHeight - 1};

// A GUI pixel on the panel. The GUI turns 0, 90 or 270 degrees.
inline void ucRotate(uint16_t rotation, int16_t x, int16_t y, int16_t* px, int16_t* py) {
  if (rotation == 90) {
    *px = int16_t(kUcWidth - 1 - y);
    *py = x;
  } else if (rotation == 270) {
    *px = y;
    *py = int16_t(kUcHeight - 1 - x);
  } else {
    *px = x;
    *py = y;
  }
}

// A GUI rectangle (inclusive) as the window that covers it: turned, cut to the
// panel, and widened to the 8-pixel steps the controller addresses x in.
// False when none of it is on the panel.
inline bool ucWindowFor(uint16_t rotation, int16_t x1, int16_t y1, int16_t x2, int16_t y2, UcWindow* out) {
  if (x2 < x1 || y2 < y1) return false;
  int16_t ax, ay, bx, by;
  ucRotate(rotation, x1, y1, &ax, &ay);
  ucRotate(rotation, x2, y2, &bx, &by);
  UcWindow w = {ax < bx ? ax : bx, ay < by ? ay : by, ax < bx ? bx : ax, ay < by ? by : ay};
  if (w.x2 < 0 || w.y2 < 0 || w.x1 >= kUcWidth || w.y1 >= kUcHeight) return false;
  if (w.x1 < 0) w.x1 = 0;
  if (w.y1 < 0) w.y1 = 0;
  if (w.x2 >= kUcWidth) w.x2 = kUcWidth - 1;
  if (w.y2 >= kUcHeight) w.y2 = kUcHeight - 1;
  w.x1 = int16_t(w.x1 & ~7);
  w.x2 = int16_t(w.x2 | 7);
  *out = w;
  return true;
}

// One GUI pixel into a frame. Off the panel changes nothing.
inline void ucSetPixel(uint8_t* frame, uint16_t rotation, int16_t x, int16_t y, bool ink) {
  int16_t px, py;
  ucRotate(rotation, x, y, &px, &py);
  if (px < 0 || py < 0 || px >= kUcWidth || py >= kUcHeight) return;
  uint8_t& b = frame[size_t(py) * kUcStride + size_t(px >> 3)];
  const uint8_t bit = uint8_t(0x80 >> (px & 7));
  if (ink) {
    b = uint8_t(b & ~bit);
  } else {
    b = uint8_t(b | bit);
  }
}

// What the driver needs from the board.
class EinkBus {
public:
  virtual bool acquire() = 0;   // blocks until the bus is ours
  virtual void release() = 0;
  virtual void select(bool data) = 0;   // chip select on; what follows is data, or a command
  virtual void deselect() = 0;
  virtual bool write(const uint8_t* bytes, size_t n) = 0;   // always from the bounce buffer
  virtual bool busy() = 0;              // the panel is holding BUSY
  virtual void resetPulse() = 0;        // the panel's RST pin, settle time included
  virtual uint32_t nowMs() = 0;
  virtual void delayMs(uint32_t ms) = 0;
  virtual ~EinkBus() {}
};

class Uc8253 {
public:
  // BUSY is up within a millisecond of the command that raises it. Two ticks
  // of a millisecond clock is at least one whole one.
  static constexpr uint32_t kSettleMs = 2;
  // A refresh holds BUSY for about 650 ms (partial) or 1,015 ms (full). One
  // seen to end sooner than this never started.
  static constexpr uint32_t kMinRefreshMs = 300;

  enum class Result : uint8_t { Idle, Running, Done, Failed };
  enum class Fault : uint8_t {
    None,
    BusyTimeout,   // BUSY never dropped
    NotSeen,       // the refresh command was sent and BUSY never rose
    Bus,           // the bus couldn't be taken, or a write failed
  };

  explicit Uc8253(EinkBus& bus, uint32_t busy_limit_ms = 10000) : _bus(bus), _limit_ms(busy_limit_ms) {}

  // `bounce` is what the bus sends from, so it must be memory its DMA can
  // read. `sent` holds one frame: what is on its way to the glass, apart from
  // the frame the GUI goes on drawing into.
  void attach(uint8_t* bounce, size_t bounce_len, uint8_t* sent) {
    _bounce = bounce;
    _bounce_len = bounce_len;
    _sent = sent;
  }

  bool running() const { return _phase != Phase::Idle; }
  // The controller's memory is gone (never set up, asleep, or reset after a
  // fault), so the next refresh has to be full.
  bool mustBeFull() const { return _lost; }
  bool lastWasFull() const { return _full; }
  Fault fault() const { return _fault; }

  // Starts a refresh of `frame`: all of it, or the window. The image is copied,
  // so the caller may draw into `frame` again at once. False, with nothing
  // done, while one is running. Follow with poll() until it stops running.
  bool start(const uint8_t* frame, bool full, const UcWindow& w) {
    if (running() || !_bounce || !_sent) return false;
    _full = full || _lost;
    _window = _full ? kUcWhole : w;
    memcpy(_sent, frame, kUcFrameBytes);
    _fault = Fault::None;
    if (_lost) _bus.resetPulse();
    enter(Phase::Send);
    return true;
  }

  // One step, if the panel is ready for it. Done and Failed are each returned
  // once, and leave the driver idle.
  Result poll() {
    if (_phase == Phase::Idle) return Result::Idle;
    const uint32_t in_phase = _bus.nowMs() - _since_ms;
    if (_phase != Phase::Send && in_phase < kSettleMs) return Result::Running;
    if (_bus.busy()) return in_phase >= _limit_ms ? fail(Fault::BusyTimeout) : Result::Running;
    switch (_phase) {
      case Phase::Send:
        if (!sendImage()) return fail(Fault::Bus);
        enter(Phase::PowerOn);
        return Result::Running;
      case Phase::PowerOn:
        if (!command(kRefresh)) return fail(Fault::Bus);
        enter(Phase::Refresh);
        return Result::Running;
      default:
        break;
    }
    if (in_phase < kMinRefreshMs) return fail(Fault::NotSeen);
    if (!keepAsPrevious()) return fail(Fault::Bus);
    _phase = Phase::Idle;
    return Result::Done;
  }

  // Puts the controller to sleep; the image stays on the glass. A refresh still
  // running is cut off by a reset first, since nothing may be sent into it:
  // let it finish before calling this.
  bool sleep() {
    if (!_bounce) return false;
    if (running() || _bus.busy()) _bus.resetPulse();
    _phase = Phase::Idle;
    _lost = true;
    return command(kDeepSleep, {0xA5});
  }

private:
  enum class Phase : uint8_t { Idle, Send, PowerOn, Refresh };

  static constexpr uint8_t kPanelSetting = 0x00;
  static constexpr uint8_t kPowerOn = 0x04;
  static constexpr uint8_t kDeepSleep = 0x07;
  static constexpr uint8_t kPrevious = 0x10;   // the image a partial refresh compares with
  static constexpr uint8_t kRefresh = 0x12;
  static constexpr uint8_t kCurrent = 0x13;
  static constexpr uint8_t kVcomInterval = 0x50;
  static constexpr uint8_t kPartialWindow = 0x90;
  static constexpr uint8_t kPartialIn = 0x91;
  static constexpr uint8_t kPartialOut = 0x92;
  static constexpr uint8_t kCascade = 0xE0;
  static constexpr uint8_t kForceTemp = 0xE5;   // picks the waveform, and so its length

  void enter(Phase p) {
    _phase = p;
    _since_ms = _bus.nowMs();
  }

  Result fail(Fault f) {
    _phase = Phase::Idle;
    _fault = f;
    _lost = true;   // the next start() resets the panel and is full
    return Result::Failed;
  }

  // One bus hold around a command and whatever `body` sends as its data.
  template <typename Body>
  bool framed(uint8_t c, bool has_data, Body body) {
    if (!_bus.acquire()) return false;
    _bus.select(false);
    _bounce[0] = c;
    bool ok = _bus.write(_bounce, 1);
    _bus.deselect();
    if (ok && has_data) {
      _bus.select(true);
      ok = body();
      _bus.deselect();
    }
    _bus.release();
    return ok;
  }

  bool command(uint8_t c) {
    return framed(c, false, [] { return true; });
  }

  template <size_t N>
  bool command(uint8_t c, const uint8_t (&args)[N]) {
    return framed(c, true, [&] {
      memcpy(_bounce, args, N);
      return _bus.write(_bounce, N);
    });
  }

  // The window's rows of `_sent` into one of the controller's two images.
  bool image(uint8_t c, const UcWindow& w) {
    return framed(c, true, [&] {
      const size_t row = w.rowBytes();
      size_t used = 0;
      for (int16_t y = w.y1; y <= w.y2; y++) {
        if (used + row > _bounce_len) {
          if (!_bus.write(_bounce, used)) return false;
          used = 0;
        }
        memcpy(_bounce + used, _sent + size_t(y) * kUcStride + size_t(w.x1 / 8), row);
        used += row;
      }
      return _bus.write(_bounce, used);
    });
  }

  bool partialIn(const UcWindow& w) {
    return command(kPartialIn) &&
           command(kPartialWindow, {uint8_t(w.x1), uint8_t(w.x2), uint8_t(w.y1 >> 8), uint8_t(w.y1 & 0xFF),
                                    uint8_t(w.y2 >> 8), uint8_t(w.y2 & 0xFF), 0x01});
  }

  bool panelSetting() { return command(kPanelSetting, {0x1F, 0x0D}); }

  bool sendImage() {
    if (_lost && !panelSetting()) return false;
    bool ok;
    if (_full) {
      ok = image(kPrevious, _window) && image(kCurrent, _window);
    } else {
      ok = partialIn(_window) && image(kCurrent, _window) && command(kPartialOut) && partialIn(_window);
    }
    ok = ok && command(kCascade, {0x02});
    ok = ok && (_full ? command(kForceTemp, {0x5A}) : command(kForceTemp, {0x79}));
    ok = ok && (_full ? command(kVcomInterval, {0x97}) : command(kVcomInterval, {0xD7}));
    return ok && command(kPowerOn);
  }

  // After a refresh: a soft reset, which also turns the panel's drive voltages
  // off, then what the glass now shows into "previous".
  bool keepAsPrevious() {
    if (!_full && !command(kPartialOut)) return false;
    if (!command(kPanelSetting, {0x1E, 0x0D})) return false;
    _bus.delayMs(kSettleMs);
    if (!panelSetting()) return false;
    if (_full) {
      if (!image(kPrevious, _window)) return false;
    } else if (!(partialIn(_window) && image(kPrevious, _window) && command(kPartialOut))) {
      return false;
    }
    _lost = false;
    return true;
  }

  EinkBus& _bus;
  uint32_t _limit_ms;
  uint8_t* _bounce = nullptr;
  size_t _bounce_len = 0;
  uint8_t* _sent = nullptr;
  Phase _phase = Phase::Idle;
  uint32_t _since_ms = 0;
  UcWindow _window = kUcWhole;
  bool _full = true;
  bool _lost = true;
  Fault _fault = Fault::None;
};

inline const char* ucFaultName(Uc8253::Fault f) {
  switch (f) {
    case Uc8253::Fault::BusyTimeout: return "BUSY timeout";
    case Uc8253::Fault::NotSeen: return "refresh never started";
    case Uc8253::Fault::Bus: return "bus error";
    default: return "none";
  }
}

}  // namespace gui
}  // namespace offband
