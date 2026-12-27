#pragma once
// #2648: the screen SafeBoot leaves on an e-paper panel before a low-battery sleep.
//
// E-paper keeps the last frame with no power, so a board SafeBoot refused to boot still
// showed the home screen it drew before the reset and looked awake (D1, #2568). This is
// the one signal that survives the sleep. Pure, so the decision and the layout are
// host-tested; SafeBoot.cpp does the drawing.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace offband {

// The panel in portrait, as the board is held, and the Adafruit GFX built-in font's cell.
constexpr int16_t kSafeBootScreenW = 240;
constexpr int16_t kSafeBootScreenH = 320;
constexpr int16_t kSafeBootGlyphW = 6;
constexpr int16_t kSafeBootGlyphH = 8;

// Paint only on the first sleep of a hold, and only for a reading that is actually low.
// A timed recheck finds the screen already there, and each full refresh draws current from
// a low cell for about a second. A forced cooldown after an unclean reset can refuse a
// boot with a good reading; "battery low" would be false there, so it paints nothing.
inline bool safeBootShouldPaintScreen(uint16_t attempts_before, uint16_t mv, uint16_t wake_mv)
{
    return attempts_before == 0 && mv < wake_mv;
}

struct SafeBootScreenLine {
    const char* text;
    uint8_t size;   // the font's scale: one glyph is 6*size by 8*size pixels
    int16_t y;      // top of the line
};

// "3.93 V": volts to two places, rounded to the nearest 10 mV, as the GUI's Home tab shows
// the battery (owner, 2026-12-26: one unit on every screen). Always terminated; returns buf.
inline const char* safeBootScreenVolts(char* buf, size_t n, uint16_t mv)
{
    if (buf == nullptr || n == 0) return buf;
    const unsigned cv = ((unsigned)mv + 5u) / 10u;   // hundredths of a volt
    snprintf(buf, n, "%u.%02u V", cv / 100u, cv % 100u);
    return buf;
}

// The screen, top to bottom. It serves both ways the board goes dark on a low cell: the
// running cutoff, and SafeBoot refusing a boot. Both end in SafeBoot's sleep, which starts
// the board again once the cell is charged, so the last line is true for both. volts_text
// is from safeBootScreenVolts(). Returns how many lines it wrote, at most max. The wording
// is the owner's to approve (#2648).
inline size_t safeBootScreenLines(const char* volts_text, SafeBootScreenLine* out, size_t max)
{
    const SafeBootScreenLine lines[] = {
        {"Battery low", 3, 50},
        {volts_text, 3, 100},
        {"Off to protect it.", 2, 170},
        {"Plug in to charge.", 2, 200},
        {"It starts by itself", 2, 250},
        {"when charged.", 2, 275},
    };
    size_t count = sizeof(lines) / sizeof(lines[0]);
    if (out == nullptr) return 0;
    if (count > max) count = max;
    for (size_t i = 0; i < count; i++) out[i] = lines[i];
    return count;
}

inline int16_t safeBootLineWidth(const SafeBootScreenLine& l)
{
    return (int16_t)((l.text ? strlen(l.text) : 0) * kSafeBootGlyphW * l.size);
}

// Centered; a line too wide for the panel starts at the left edge.
inline int16_t safeBootLineX(const SafeBootScreenLine& l, int16_t width = kSafeBootScreenW)
{
    const int16_t w = safeBootLineWidth(l);
    return w >= width ? 0 : (int16_t)((width - w) / 2);
}

}  // namespace offband
