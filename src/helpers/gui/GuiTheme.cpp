#include "GuiTheme.h"

namespace offband {
namespace gui {

// Token values are the design of record: ObScreen.dc.html THEMES/EXTRA
// (spec v0.3). A wash given there as rgba(r,g,b,a) is stored with alpha
// round(a * 255): .09 -> 0x17, .12 -> 0x1F, .10 -> 0x1A.

namespace {

constexpr uint32_t kNodeTypes[NodeTypeCount] = {0x8CC8FF, 0xC3A5FF, 0xF2D27A, 0xFF9EC4};

// Epic Look (#2623): what a theme that predates it draws for tiles, which is
// what it drew before: no fills, and type tiles at 14% (36/255) of the type
// color. Call last, once bg2, ink and nodeType are set.
void plainTiles(ThemeTokens& t) {
  t.filledTiles = false;
  for (int i = 0; i < TileCatCount; i++) t.tile[i] = t.bg2;
  t.tileInk = t.ink;
  for (int i = 0; i < NodeTypeCount; i++) t.typeTile[i] = t.nodeType[i];
  t.typeTileOpa = 36;
  t.colorIcons = true;
}

ThemeTokens offband() {
  ThemeTokens t = {};
  t.bg = 0x0F1412;
  t.bg2 = 0x161C19;
  t.bg3 = 0x1D2521;
  t.line = 0x34403A;
  t.line2 = 0x232C28;
  t.ink = 0xEFF3E8;
  t.ink2 = 0xBAC4B5;
  t.dim = 0x7C8B82;
  t.sig = 0x7BEFA8;
  t.sigInk = 0x0F1412;
  t.wash = 0x177BEFA8;
  t.warn = 0xFFA552;
  t.ok = 0x7BEFA8;
  t.bad = 0xFF7A6E;
  for (int i = 0; i < NodeTypeCount; i++) t.nodeType[i] = kNodeTypes[i];
  t.flat = false;
  plainTiles(t);
  return t;
}

ThemeTokens steel() {
  ThemeTokens t = {};
  t.bg = 0x1D2D3D;
  t.bg2 = 0x22364A;
  t.bg3 = 0x2C455D;
  t.line = 0x416180;
  t.line2 = 0x2C455D;
  t.ink = 0xF5F5F8;
  t.ink2 = 0xB5D9FD;
  t.dim = 0x94BCE3;
  t.sig = 0x94BCE3;
  t.sigInk = 0x1D2D3D;
  t.wash = 0x1F94BCE3;
  t.warn = 0xFFA552;
  t.ok = 0x7BEFA8;
  t.bad = 0xFF8A80;
  for (int i = 0; i < NodeTypeCount; i++) t.nodeType[i] = kNodeTypes[i];
  t.flat = false;
  plainTiles(t);
  return t;
}

// Sunlight theme: selection by fill inversion, so the wash is opaque.
ThemeTokens monoHc() {
  ThemeTokens t = {};
  t.bg = 0x000000;
  t.bg2 = 0x000000;
  t.bg3 = 0x1A1A1A;
  t.line = 0xFFFFFF;
  t.line2 = 0x6B6B6B;
  t.ink = 0xFFFFFF;
  t.ink2 = 0xFFFFFF;
  t.dim = 0xC8C8C8;
  t.sig = 0xFFFFFF;
  t.sigInk = 0x000000;
  t.wash = 0xFF1A1A1A;
  t.warn = 0xFFFFFF;
  t.ok = 0xFFFFFF;
  t.bad = 0xFFFFFF;
  for (int i = 0; i < NodeTypeCount; i++) t.nodeType[i] = 0xFFFFFF;
  t.flat = true;
  plainTiles(t);
  t.colorIcons = false;   // the sunlight theme keeps one-color icons (owner, 2026-12-26)
  return t;
}

// Epic Look (#2623): the owner-approved mockups, 2026-12-26. A navy field,
// and tiles filled by category with white text; every fill clears 4.5:1
// against white (5.1-7.5). The palette was chosen from #2623's written
// description, not sampled from another firmware.
ThemeTokens tinted() {
  ThemeTokens t = {};
  t.bg = 0x10182E;
  t.bg2 = 0x162140;
  t.bg3 = 0x1D2A4F;
  t.line = 0x2E3D66;
  t.line2 = 0x22305A;
  t.ink = 0xF2F5FF;
  t.ink2 = 0xC9D3F0;
  t.dim = 0x8E9BC4;
  t.sig = 0x7CC4FF;
  t.sigInk = 0x10182E;
  t.wash = 0x1F7CC4FF;   // rgba(124,196,255,.12)
  t.warn = 0xFFA552;
  t.ok = 0x7BEFA8;
  t.bad = 0xFF7A6E;
  // The bright type colors stay: names, the map and one-color glyphs use them.
  for (int i = 0; i < NodeTypeCount; i++) t.nodeType[i] = kNodeTypes[i];
  t.flat = false;
  t.filledTiles = true;
  t.tile[TileRadio] = 0x2458D3;
  t.tile[TileMesh] = 0x0B7A6C;
  t.tile[TileMessages] = 0x6D3FD6;
  t.tile[TileLocation] = 0xA8570C;
  t.tile[TileHardware] = 0x8C3B4A;
  t.tile[TilePower] = 0x2F7D32;
  t.tile[TileAppearance] = 0xA3368F;
  t.tile[TileSystem] = 0x4A5568;
  t.tileInk = 0xFFFFFF;
  // Choice 4 (mockup 14): a type tile is its category's fill at about 45%.
  t.typeTile[NodeCompanion] = t.tile[TileRadio];
  t.typeTile[NodeRepeater] = t.tile[TileMessages];
  t.typeTile[NodeRoom] = t.tile[TileLocation];
  t.typeTile[NodeSensor] = t.tile[TileAppearance];
  t.typeTileOpa = 115;   // round(0.45 * 255)
  t.colorIcons = true;
  return t;
}

}  // namespace

// Compact-class values from the design (D1 #1323 §1.3; ObScreen.dc.html:338-339).
// card_radius is Epic Look's (#2623, owner "yes on 10px"). Set by name, so a
// field added later can't shift the others.
LookTokens lookTokens(Look look) {
  LookTokens l = {};
  if (look == Look::Classic) {
    l.own_msg_outline = true;   // everything else square and 0
    return l;
  }
  l.radius = 6;
  l.card_radius = 10;
  l.cards = true;
  l.bubble_radius = 10;
  l.bubble_tail = 3;
  l.pill_chips = true;
  return l;
}

ThemeTokens themeTokens(ThemeId id, uint32_t accent_rgb) {
  switch (id) {
    case ThemeId::Steel:
      return steel();
    case ThemeId::MonoHC:
      return monoHc();
    case ThemeId::Accent: {
      // Offband neutrals with the picked signal color. The prototype keeps a
      // fixed yellow wash whatever is picked (D1 gap 5); this derives it.
      ThemeTokens t = offband();
      t.sig = accent_rgb & 0xFFFFFF;
      t.wash = 0x1A000000u | (accent_rgb & 0xFFFFFF);
      return t;
    }
    case ThemeId::Tinted:
      return tinted();
    case ThemeId::Offband:
      break;
  }
  return offband();
}

}  // namespace gui
}  // namespace offband
