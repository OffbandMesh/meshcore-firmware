#include "TabStrip.h"

namespace offband {
namespace gui {

// A tab out of range (a stale index) goes back to the first, either way.
uint8_t nextTab(uint8_t cur, uint8_t count) {
  if (cur >= count) return 0;
  return uint8_t((cur + 1u) % count);
}

uint8_t prevTab(uint8_t cur, uint8_t count) {
  if (cur >= count) return 0;
  return uint8_t((cur + count - 1u) % count);
}

namespace {
// How far the strip can scroll: its length past the window, or 0 when it fits.
int32_t maxOffset(uint8_t count, int16_t tab_px, int16_t window_px) {
  const int32_t len = int32_t(count) * (tab_px > 0 ? tab_px : 0);
  const int32_t over = len - (window_px > 0 ? window_px : 0);
  return over > 0 ? over : 0;
}
}  // namespace

int16_t stripOffset(int16_t cur, uint8_t sel, uint8_t count, int16_t tab_px, int16_t window_px) {
  const int32_t max = maxOffset(count, tab_px, window_px);
  if (max == 0) return 0;
  int32_t off = cur;
  if (sel < count) {
    const int32_t start = int32_t(sel) * tab_px;
    const int32_t end = start + tab_px;
    if (start < off) off = start;                           // hidden before: its start to the edge
    else if (end > off + window_px) off = end - window_px;  // hidden after: its end to the edge
  }
  if (off < 0) off = 0;
  if (off > max) off = max;
  return int16_t(off);
}

bool hiddenBefore(int16_t offset) { return offset > 0; }

bool hiddenAfter(int16_t offset, uint8_t count, int16_t tab_px, int16_t window_px) {
  return offset < maxOffset(count, tab_px, window_px);
}

}  // namespace gui
}  // namespace offband
