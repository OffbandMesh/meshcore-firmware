#pragma once

// The GUI on a black-and-white e-paper panel (T-Deck Pro, #2009). Free of
// LVGL and the panel so it runs in the native tests.
//
// Two jobs:
// - Each pixel LVGL draws becomes black or white, at one cutoff and with no
//   dithering, so text and lines stay crisp (owner, 2026-11-09). The GUI's
//   themes are light ink on a dark background, so a bright pixel becomes
//   black ink and a dark one stays white paper. The panel always shows the
//   high-contrast theme, which is black and white by design; the cutoff is
//   set for its colors.
// - When to refresh. The panel takes most of a second over each one (772 ms
//   partial, measured on tdeck-pro-1, #2037) and can't be sent another
//   meanwhile, so frames are gathered and pushed together. A refresh is full
//   at start-up, after a wake and after a turn, and never on a timer: the
//   owner's ruling on the B6 bench (#2113), as LilyGo's own firmware does it,
//   after a full refresh every 20th flashed the screen black for no visible
//   gain. The gap runs from the END of one refresh, so the main loop always
//   gets that long free between two of them.

#include <stdint.h>

#include "GuiTheme.h"

namespace offband {
namespace gui {

// The theme the panel shows, whatever theme is stored.
constexpr ThemeId kEinkTheme = ThemeId::MonoHC;

// Brightness above this is black ink; at or below it, white paper. Set
// between the high-contrast theme's backgrounds (26 at most, bg3 0x1A1A1A)
// and its secondary hairline (106 after RGB565 rounding, line2 0x6B6B6B),
// with room on both sides. Text needs none of this: the e-paper image builds
// 1-bit fonts (fonts_eink/). The cutoff decides what LVGL still blends: the
// edges of rounded corners, arcs and images, and anything drawn below full
// opacity. A blend reads as ink once it is past about 31% of white, so a
// half-opacity disabled row, a scrim or a "sending" bubble prints the same
// as full ink (test_gui_eink pins it), so the GUI draws those states another
// way on this panel (ShellWidgets.h kEinkPanel, #2259).
constexpr uint8_t kEinkInkCutoff = 80;

// Whether a pixel with brightness `luma` (0-255) is black ink.
inline bool einkInk(uint8_t luma) { return luma > kEinkInkCutoff; }

// A rectangle of the screen, inclusive, in the coordinates LVGL draws in.
struct EinkArea {
  int16_t x1 = 0, y1 = 0, x2 = -1, y2 = -1;
  bool empty() const { return x2 < x1 || y2 < y1; }
  bool contains(int16_t x, int16_t y) const { return x >= x1 && x <= x2 && y >= y1 && y <= y2; }
  // Grows to cover the given rectangle too.
  void add(int16_t ax1, int16_t ay1, int16_t ax2, int16_t ay2);
};

enum class EinkPush : uint8_t { None, Partial, Full };

// full_every: every Nth refresh is full; 0 means every one; this means none
// (only the full refreshes requestFull() and the first push ask for).
constexpr uint8_t kEinkFullNever = 0xFF;

// Defaults: a second free after each refresh, and no full refresh on a timer.
// The gap is a bench value to tune, not a measurement.
#ifndef EINK_MIN_PUSH_GAP_MS
  #define EINK_MIN_PUSH_GAP_MS 1000
#endif
#ifndef EINK_FULL_EVERY
  #define EINK_FULL_EVERY ::offband::gui::kEinkFullNever
#endif

// While a drag scrolls, the refresh waits for the lift, up to this long
// since the drag began or the last refresh in it. The B6 bench (#2113): a
// refresh at the start of each swipe drew the first few pixels of it, then
// the min gap and a second refresh drew the rest, close to 3 s per swipe.
// The cap keeps a long slow drag showing where it is. A bench value to tune.
#ifndef EINK_DRAG_HOLD_MS
  #define EINK_DRAG_HOLD_MS 1500
#endif

// The gap before a refresh that shows a key press (#2164). With the full gap
// a key pressed just after a refresh took about 1.7 s to show: the gap, then
// the refresh. Only the refresh after a key takes it, so the loop keeps the
// full gap at every other time. A bench value to tune.
#ifndef EINK_KEY_GAP_MS
  #define EINK_KEY_GAP_MS 200
#endif

class EinkPacer {
public:
  explicit EinkPacer(uint32_t min_gap_ms = EINK_MIN_PUSH_GAP_MS, uint8_t full_every = EINK_FULL_EVERY,
                     uint32_t drag_hold_ms = EINK_DRAG_HOLD_MS, uint32_t key_gap_ms = EINK_KEY_GAP_MS)
      : _min_gap_ms(min_gap_ms),
        _full_every(full_every ? full_every : 1),
        _drag_hold_ms(drag_hold_ms),
        _key_gap_ms(key_gap_ms < min_gap_ms ? key_gap_ms : min_gap_ms) {}
  // Whether a finger is down and dragging something that scrolls. Called
  // before each due(); the refresh is held while it is (EINK_DRAG_HOLD_MS).
  void dragging(bool on, uint32_t now_ms);

  // A key was pressed: the next refresh waits only the key gap. Cleared by
  // that refresh, so a key never shortens more than one gap.
  void keyed() { _keyed = true; }

  // LVGL drew this rectangle into the frame buffer.
  void mark(int16_t x1, int16_t y1, int16_t x2, int16_t y2) { _dirty.add(x1, y1, x2, y2); }

  // The next refresh is full: the panel woke, turned, or lost its image.
  void requestFull() { _force_full = true; }

  // What to refresh now, if anything. The first refresh is always full.
  EinkPush due(uint32_t now_ms) const;

  // What to send before the panel sleeps (#2218): anything drawn and not yet
  // on the glass, as a full refresh, whatever the gap or a drag hold says.
  // The image stays up for as long as the panel sleeps, so it's a clean one.
  EinkPush beforeSleep() const { return _dirty.empty() ? EinkPush::None : EinkPush::Full; }

  // A refresh runs while the main loop goes on (#2674 D1), so it has a start
  // and an end. started(): the image `due()` or beforeSleep() asked for has
  // been sent. What is drawn from here on is for the next refresh, and
  // nothing is due until this one ends.
  void started(EinkPush kind);
  // The glass shows it. The gap runs from here.
  void finished(uint32_t now_ms);
  // It didn't finish, so what is on the glass is unknown: the whole w x h
  // screen goes out again, in full, after the gap.
  void failed(uint32_t now_ms, int16_t w, int16_t h);
  // The refresh on its way to the glass; None between them.
  EinkPush running() const { return _running; }
  bool busy() const { return _running != EinkPush::None; }

  // started() and finished() in one, for a refresh that blocked.
  void pushed(EinkPush kind, uint32_t now_ms) {
    started(kind);
    finished(now_ms);
  }

  const EinkArea& dirty() const { return _dirty; }

private:
  EinkPush _running = EinkPush::None;
  uint32_t _min_gap_ms;
  uint8_t _full_every;
  uint32_t _drag_hold_ms;
  uint32_t _key_gap_ms;   // never longer than _min_gap_ms
  bool _keyed = false;    // a key since the last refresh
  bool _dragging = false;
  uint32_t _hold_from_ms = 0;   // the drag's start, or its last refresh
  EinkArea _dirty;
  uint32_t _last_push_ms = 0;
  uint8_t _partials = 0;   // partial refreshes since the last full one
  bool _pushed_once = false;
  bool _force_full = false;
};

}  // namespace gui
}  // namespace offband
