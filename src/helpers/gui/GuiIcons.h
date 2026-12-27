#pragma once

// The GUI's color icons (Epic Look #2623, Look-1b #2672): Noto Color Emoji
// artwork as raw pixels, no LVGL types, so the set is host-tested. The screens
// wrap a bitmap in an lv_img_dsc_t (LV_IMG_CF_TRUE_COLOR_ALPHA) to draw it.
//
// A theme without colorIcons (Mono HC), and the e-paper panel, draw the same
// emoji as today's one-color font glyph instead: iconGlyph() is that glyph,
// and iconForGlyph() takes a screen's existing glyph to its color icon.
//
// Regenerate the pixels with tools/gui/make_color_icons.py.

#include <stdint.h>

#include "GuiIconIds.h"   // generated: IconId

namespace offband {
namespace gui {

enum IconSize : uint8_t { IconSmall, IconLarge, IconSizeCount };
constexpr uint8_t kIconPx[IconSizeCount] = {16, 24};   // edge length, px

// IconOnFill: the icon inset a little with a white outline, for tiles filled
// with a category color, where a plain icon can vanish (Noto's person blue is
// 1.1:1 on some Tinted fills). Owner 2026-12-26, option C.
enum IconStyle : uint8_t { IconPlain, IconOnFill, IconStyleCount };

// Per pixel: RGB565 high byte, low byte (LV_COLOR_16_SWAP 1), then alpha.
constexpr uint8_t kIconBytesPerPx = 3;

struct IconBitmap {
  uint8_t w, h;
  const uint8_t* px;   // w * h * kIconBytesPerPx bytes
};

// nullptr for IconNone or any id, size or style past the set.
const IconBitmap* iconBitmap(IconId id, IconSize size, IconStyle style = IconPlain);

// The emoji as UTF-8, for the one-color path. nullptr past the set.
const char* iconGlyph(IconId id);

// The icon that draws this emoji, or IconNone. A trailing U+FE0F (emoji
// presentation selector) is accepted; anything else after it is not.
IconId iconForGlyph(const char* utf8);

// Generated tables (GuiIconData.cpp).
extern const IconBitmap kIconBitmaps[IconCount][IconStyleCount][IconSizeCount];
extern const char* const kIconGlyphUtf8[IconCount];

}  // namespace gui
}  // namespace offband
