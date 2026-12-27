#pragma once

// The shell's tab bar as a strip that scrolls (Epic Z, #2633). Tabs keep
// their size (owner ruling, 2026-12-25), so a strip of `count` tabs can be
// longer than the window that shows it: across the bottom in portrait,
// down the rail in landscape. These functions say which tab comes next and
// where the strip sits so the selected tab is whole in view.
//
// Pure: no LVGL. Lengths are pixels along the strip; an offset is how far
// the strip has scrolled from its start (0: the first tab at the window's
// edge). Nothing here names how many tabs there are.

#include <stdint.h>

namespace offband {
namespace gui {

// The shell's tabs, in the bar's order (owner, 2026-12-25).
enum class ShellTab : uint8_t { Home, Chat, Dms, Nodes, Map, Setup, Count };

// Next and previous, wrapping at both ends. A `count` of 0 returns 0.
uint8_t nextTab(uint8_t cur, uint8_t count);
uint8_t prevTab(uint8_t cur, uint8_t count);

// The offset that shows tab `sel` whole, moving the least distance from
// `cur`: unchanged if it is already whole in view, else just far enough.
// Never below 0 or past the strip's end. A strip that fits the window is
// always at 0.
int16_t stripOffset(int16_t cur, uint8_t sel, uint8_t count, int16_t tab_px, int16_t window_px);

// Whether tabs are hidden before the window (the left or top edge cue) or
// after it (the right or bottom cue), at `offset`.
bool hiddenBefore(int16_t offset);
bool hiddenAfter(int16_t offset, uint8_t count, int16_t tab_px, int16_t window_px);

}  // namespace gui
}  // namespace offband
