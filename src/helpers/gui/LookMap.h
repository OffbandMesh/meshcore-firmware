#pragma once

// Epic Look (#2623): which tile category and icon each screen element takes.
// Pure tables, no LVGL, so a host test pins them; the screens index them.
//
// Settings pages are in SetPage order (ui-gui/Screens.h), which
// SetupScreens.cpp static_asserts against kSetupPageCount. Home cells are in
// kCellName order (Screens.cpp).

#include <stdint.h>

#include "GuiIcons.h"
#include "GuiTheme.h"

namespace offband {
namespace gui {

// Home: RADIO, HEARD, UNREAD, GPS, BATTERY, AIRTIME.
constexpr uint8_t kHomeCellCount = 6;
constexpr TileCat kHomeCellCat[kHomeCellCount] = {TileRadio,    TileMesh,  TileMessages,
                                                  TileLocation, TilePower, TileRadio};
// HEARD is 📶, what the radio received, rather than 👥: a count of nodes
// heard, not of contacts.
constexpr IconId kHomeCellIcon[kHomeCellCount] = {IconAntenna, IconSignal,  IconSpeech,
                                                  IconPin,     IconBattery, IconChartUp};
// The last cell reads SENSORS when a sensor is found (Epic M).
constexpr TileCat kHomeSensorsCat = TileHardware;
constexpr IconId kHomeSensorsIcon = IconThermometer;

// Settings: Node, Radio, Radio stats, Sensors, SD card, Privacy, Contacts,
// Messages & alerts, Display, Connectivity, Power, Actions, Debug,
// Experimental, About device.
constexpr uint8_t kSetupPageCount = 15;
constexpr TileCat kSetupPageCat[kSetupPageCount] = {
    TileLocation, TileRadio, TileRadio, TileHardware, TileHardware, TileSystem, TileMesh,  TileMessages,
    TileAppearance, TileMesh, TilePower, TileSystem,  TileSystem,   TileSystem, TileSystem};
// The same emoji the list has drawn since Epic G, now as ids.
constexpr IconId kSetupPageIcon[kSetupPageCount] = {
    IconPerson,  IconAntenna, IconChartUp, IconThermometer, IconFloppy, IconShield,   IconPeople,   IconBell,
    IconDesktop, IconSignal,  IconBattery, IconBolt,        IconWrench, IconTestTube, IconClipboard};

// Node and chat type tiles, in NodeType order (companion, repeater, room,
// sensor). The tile's color is ThemeTokens::typeTile[]; this is its icon.
constexpr IconId kNodeTypeIcon[NodeTypeCount] = {IconPerson, IconAntenna, IconPeople, IconThermometer};

}  // namespace gui
}  // namespace offband
