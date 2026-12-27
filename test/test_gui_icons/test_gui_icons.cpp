// Epic Look (#2623), Look-1b (#2672): the color icon set, as the screens will
// read it. The pixels come from tools/gui/make_color_icons.py, whose own
// tests (scripts/test_make_color_icons.py) cover decoding and scaling.

#include <gtest/gtest.h>

#include <string.h>

#include "helpers/gui/GuiIcons.h"

using namespace offband::gui;

namespace {

int alphaAt(const IconBitmap& b, int x, int y) { return b.px[(y * b.w + x) * kIconBytesPerPx + 2]; }

}  // namespace

TEST(GuiIcons, EveryIconHasEverySize) {
  EXPECT_EQ(int(IconCount), 17);
  for (int id = 0; id < IconCount; id++) {
    for (int s = 0; s < IconSizeCount; s++) {
      const IconBitmap* b = iconBitmap(IconId(id), IconSize(s));
      ASSERT_NE(b, nullptr) << "icon " << id << " size " << s;
      EXPECT_EQ(b->w, kIconPx[s]) << "icon " << id;
      EXPECT_EQ(b->h, kIconPx[s]) << "icon " << id;
      EXPECT_NE(b->px, nullptr) << "icon " << id;
    }
  }
  EXPECT_EQ(kIconPx[IconSmall], 16);
  EXPECT_EQ(kIconPx[IconLarge], 24);
}

// Each icon is a drawn shape: some pixels opaque, and see-through at its
// corners, so it sits on any tile fill. A blank or solid square means the
// conversion broke. Corners, not "some fully clear pixel": the full-bleed
// square emoji (chart, signal) keep a little art in every edge pixel at 16 px
// (corner alpha 23-90, measured 2026-12-26).
TEST(GuiIcons, EveryIconIsAShapeOnTransparency) {
  for (int id = 0; id < IconCount; id++) {
    for (int s = 0; s < IconSizeCount; s++) {
      const IconBitmap& b = *iconBitmap(IconId(id), IconSize(s));
      int opaque = 0;
      for (int y = 0; y < b.h; y++)
        for (int x = 0; x < b.w; x++) opaque += alphaAt(b, x, y) == 255;
      // A sixteenth: the thinnest icons (bolt, pin, wrench) are 10.5-11.3%
      // fully opaque at 16 px, measured from the set on 2026-12-26.
      EXPECT_GT(opaque, b.w * b.h / 16) << "icon " << id << " size " << s;
      for (int c = 0; c < 4; c++) {
        int x = (c & 1) ? b.w - 1 : 0, y = (c & 2) ? b.h - 1 : 0;
        EXPECT_LT(alphaAt(b, x, y), 128) << "icon " << id << " size " << s << " corner " << c;
      }
    }
  }
}

TEST(GuiIcons, OutOfRangeIsNull) {
  EXPECT_EQ(iconBitmap(IconNone, IconSmall), nullptr);
  EXPECT_EQ(iconBitmap(IconCount, IconSmall), nullptr);
  EXPECT_EQ(iconBitmap(IconPerson, IconSizeCount), nullptr);
  EXPECT_EQ(iconGlyph(IconNone), nullptr);
}

// Every glyph a screen draws today has its color icon (Settings pages,
// SetupScreens.cpp kPageIcon; node kinds, Screens.cpp kindGlyph), plus the two
// Home cards new in Epic Look. Look-2 switches the screens to these ids.
TEST(GuiIcons, EveryScreenGlyphHasAColorIcon) {
  const char* const kToday[] = {"👤", "📡", "📈", "🌡", "💾", "🛡", "👥", "🔔", "🖥", "📶", "🔋", "⚡", "🔧", "🧪", "📋",
                                "💬", "📍"};
  for (const char* g : kToday) {
    IconId id = iconForGlyph(g);
    ASSERT_NE(id, IconNone) << g;
    EXPECT_STREQ(iconGlyph(id), g);
  }
  EXPECT_EQ(iconForGlyph("\xF0\x9F\x93\xA1"), IconAntenna);   // kindGlyph's repeater, as bytes
}

TEST(GuiIcons, GlyphLookupAcceptsOnlyTheEmojiAndItsPresentationSelector) {
  EXPECT_EQ(iconForGlyph("🛡\xEF\xB8\x8F"), IconShield);   // U+1F6E1 U+FE0F
  EXPECT_EQ(iconForGlyph("⚡\xEF\xB8\x8F"), IconBolt);
  EXPECT_EQ(iconForGlyph("🛡x"), IconNone);
  EXPECT_EQ(iconForGlyph("🛡🛡"), IconNone);
  EXPECT_EQ(iconForGlyph("\xF0\x9F\x9B"), IconNone);   // the first 3 of 🛡's 4 bytes
  EXPECT_EQ(iconForGlyph("A"), IconNone);
  EXPECT_EQ(iconForGlyph(""), IconNone);
  EXPECT_EQ(iconForGlyph(nullptr), IconNone);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
