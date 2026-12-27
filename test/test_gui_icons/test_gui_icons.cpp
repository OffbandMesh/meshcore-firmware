// Epic Look (#2623), Look-1b (#2672): the color icon set, as the screens will
// read it. The pixels come from tools/gui/make_color_icons.py, whose own
// tests (scripts/test_make_color_icons.py) cover decoding and scaling.

#include <gtest/gtest.h>

#include <string.h>

#include "helpers/gui/GuiIcons.h"
#include "helpers/gui/LookMap.h"

using namespace offband::gui;

namespace {

int alphaAt(const IconBitmap& b, int x, int y) { return b.px[(y * b.w + x) * kIconBytesPerPx + 2]; }

}  // namespace

TEST(GuiIcons, EveryIconHasEverySizeAndStyle) {
  EXPECT_EQ(int(IconCount), 17);
  for (int id = 0; id < IconCount; id++) {
    for (int st = 0; st < IconStyleCount; st++) {
      for (int s = 0; s < IconSizeCount; s++) {
        const IconBitmap* b = iconBitmap(IconId(id), IconSize(s), IconStyle(st));
        ASSERT_NE(b, nullptr) << "icon " << id << " size " << s << " style " << st;
        EXPECT_EQ(b->w, kIconPx[s]) << "icon " << id;
        EXPECT_EQ(b->h, kIconPx[s]) << "icon " << id;
        EXPECT_NE(b->px, nullptr) << "icon " << id;
      }
    }
    // The default is the plain set.
    EXPECT_EQ(iconBitmap(IconId(id), IconSmall), iconBitmap(IconId(id), IconSmall, IconPlain));
    EXPECT_NE(iconBitmap(IconId(id), IconSmall, IconPlain)->px, iconBitmap(IconId(id), IconSmall, IconOnFill)->px);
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

// Option C: around every outlined icon there's a white edge. A ring pixel is
// opaque white (each channel at full RGB565 scale) with clear background
// within 2 px: at 24 px the ring has a soft outer pixel, so solid white never
// touches the clear background directly. A ring grown from the icon's own
// half-transparent edge had no opaque white pixel at all; this caught it.
TEST(GuiIcons, OnFillIconsAreRingedInWhite) {
  for (int id = 0; id < IconCount; id++) {
    for (int s = 0; s < IconSizeCount; s++) {
      const IconBitmap& b = *iconBitmap(IconId(id), IconSize(s), IconOnFill);
      int white_edge = 0, n = b.w * b.h;
      for (int i = 0; i < n; i++) {
        const uint8_t* p = b.px + i * kIconBytesPerPx;
        const bool white = p[0] == 0xFF && p[1] == 0xFF;
        if (!white || p[2] < 200) continue;
        const int x = i % b.w, y = i / b.w;
        auto clear = [&](int xx, int yy) {
          return xx < 0 || yy < 0 || xx >= b.w || yy >= b.h || b.px[(yy * b.w + xx) * kIconBytesPerPx + 2] < 64;
        };
        bool near_clear = false;
        for (int r = 1; r <= 2 && !near_clear; r++)
          near_clear = clear(x - r, y) || clear(x + r, y) || clear(x, y - r) || clear(x, y + r);
        if (near_clear) white_edge++;
      }
      EXPECT_GT(white_edge, b.w) << "icon " << id << " size " << s << ": no white outline";
    }
  }
}

TEST(GuiIcons, OutOfRangeIsNull) {
  EXPECT_EQ(iconBitmap(IconPerson, IconSmall, IconStyleCount), nullptr);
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

// ------------------------------------------------- Look-2 (#2655): LookMap

// The Settings list keeps the emoji it has drawn since Epic G, now by id, so
// the one-color path (Mono HC, e-paper) draws exactly what it drew before.
TEST(LookMap, SettingsPagesKeepTheirEmoji) {
  const char* const kEpicG[] = {"👤", "📡", "📈", "🌡", "💾", "🛡", "👥", "🔔", "🖥", "📶", "🔋", "⚡", "🔧", "🧪", "📋"};
  ASSERT_EQ(sizeof(kEpicG) / sizeof(kEpicG[0]), size_t(kSetupPageCount));
  for (int i = 0; i < kSetupPageCount; i++) EXPECT_STREQ(iconGlyph(kSetupPageIcon[i]), kEpicG[i]) << "page " << i;
}

TEST(LookMap, NodeTypesKeepTheirEmoji) {
  const char* const kEpicD[] = {"👤", "📡", "👥", "🌡"};   // Screens.cpp kindGlyph
  for (int i = 0; i < NodeTypeCount; i++) EXPECT_STREQ(iconGlyph(kNodeTypeIcon[i]), kEpicD[i]) << "type " << i;
}

// The plan's mapping (PLAN.md, Epic Look design), so a reshuffle is a
// deliberate edit here and not an accident.
TEST(LookMap, CategoriesAsPlanned) {
  const TileCat kHome[] = {TileRadio, TileMesh, TileMessages, TileLocation, TilePower, TileRadio};
  for (int i = 0; i < kHomeCellCount; i++) EXPECT_EQ(kHomeCellCat[i], kHome[i]) << "cell " << i;
  EXPECT_EQ(kHomeSensorsCat, TileHardware);
  EXPECT_EQ(kSetupPageCat[0], TileLocation);    // Node
  EXPECT_EQ(kSetupPageCat[1], TileRadio);       // Radio
  EXPECT_EQ(kSetupPageCat[8], TileAppearance);  // Display
  EXPECT_EQ(kSetupPageCat[10], TilePower);      // Power
  EXPECT_EQ(kSetupPageCat[14], TileSystem);     // About device
}

TEST(LookMap, EveryEntryIsInRange) {
  for (int i = 0; i < kHomeCellCount; i++) {
    EXPECT_LT(kHomeCellCat[i], TileCatCount);
    EXPECT_LT(kHomeCellIcon[i], IconCount);
  }
  for (int i = 0; i < kSetupPageCount; i++) {
    EXPECT_LT(kSetupPageCat[i], TileCatCount);
    EXPECT_LT(kSetupPageIcon[i], IconCount);
  }
  for (int i = 0; i < NodeTypeCount; i++) EXPECT_LT(kNodeTypeIcon[i], IconCount);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
