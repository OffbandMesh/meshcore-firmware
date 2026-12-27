#pragma once

// GUI themes as token tables (design spec v0.3 §"Themes", D1 #1323 §1.2).
// A theme changes colors only; layouts never change with the theme.
// Colors are 0xRRGGBB. `wash` is the translucent highlight behind selected
// rows and own messages, stored as 0xAARRGGBB.

#include <stdint.h>

namespace offband {
namespace gui {

// Ids are saved in /prefs.json, so a new theme is only ever appended.
// Tinted (Epic Look #2623) is 4; an older firmware reading 4 falls back to
// Offband in GuiPrefs::sanitize(), as any unknown id does.
enum class ThemeId : uint8_t { Offband, Steel, MonoHC, Accent, Tinted };
constexpr uint8_t kThemeCount = 5;

enum NodeType : uint8_t { NodeCompanion, NodeRepeater, NodeRoom, NodeSensor, NodeTypeCount };

// What a tile is about, so a theme that fills tiles colors it by category
// (Epic Look #2623, mockups). The icon and title carry the meaning as well,
// so color is never the only cue.
enum TileCat : uint8_t {
  TileRadio,       // Home RADIO and AIRTIME; Radio, Radio stats
  TileMesh,        // Home HEARD; Contacts, Connectivity
  TileMessages,    // Home UNREAD; Messages & alerts; channels
  TileLocation,    // Home GPS; Node
  TileHardware,    // Sensors, SD card
  TilePower,       // Home BATTERY; Power
  TileAppearance,  // Display
  TileSystem,      // Privacy, Actions, Debug, Experimental, About device
  TileCatCount
};

struct ThemeTokens {
  uint32_t bg, bg2, bg3;
  uint32_t line, line2;
  uint32_t ink, ink2, dim;
  uint32_t sig, sigInk;
  uint32_t wash;  // 0xAARRGGBB
  uint32_t warn, ok, bad;
  uint32_t nodeType[NodeTypeCount];
  // Flat themes drop fills: type tiles become outlines and the icon carries
  // the type, so nothing depends on color alone.
  bool flat;
  // Epic Look (#2623). With filledTiles, a card or Settings tile is filled
  // with tile[its category] and its text is tileInk; without, it's bg2 with
  // a hairline edge and the theme's own ink (tile[] is bg2 and unused).
  bool filledTiles;
  uint32_t tile[TileCatCount];
  uint32_t tileInk;
  // A node's or chat's type tile: typeTile[type] behind the icon at
  // typeTileOpa (0-255). The older themes keep today's 14% of the bright
  // type color; Tinted is its category fill at 45% (owner's choice 4).
  uint32_t typeTile[NodeTypeCount];
  uint8_t typeTileOpa;
  // The screens' own icons in color (Noto Color Emoji images), or as today's
  // one-color glyphs. Off for Mono HC, the sunlight theme (owner, 2026-12-26).
  bool colorIcons;
};

// The default theme on first boot.
constexpr ThemeId kDefaultTheme = ThemeId::Offband;

// Look (spec v0.3 "Look", D1 §1.3), independent of the theme: Modern has
// rounded corners, tailed bubbles and pill chips; Classic is square
// hairline boxes, with your own message as a signal-colored outline.
enum class Look : uint8_t { Modern, Classic };
constexpr Look kDefaultLook = Look::Modern;

struct LookTokens {
  uint8_t radius;         // rows, fields, buttons
  uint8_t card_radius;    // cards: Home's cells, Settings tiles (Epic Look #2623)
  // Home's six cells as separate cards and Settings as a two-across tile
  // grid (Modern); Classic keeps the hairline grid and the list (#2623).
  bool cards;
  uint8_t bubble_radius;  // message bubbles
  uint8_t bubble_tail;    // bubble tail size
  bool pill_chips;        // fully rounded chips and toggles
  bool own_msg_outline;   // own message drawn as an outline over the wash
};

LookTokens lookTokens(Look look);

// The user-picked signal color applies to the Accent theme only; the other
// themes ignore it. Accent's wash is derived from that color, so the
// highlight always matches the pick.
ThemeTokens themeTokens(ThemeId id, uint32_t accent_rgb);

}  // namespace gui
}  // namespace offband
