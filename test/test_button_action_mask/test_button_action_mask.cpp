// #2855 (plan A4): which button actions the 0xC5 0x03 matrix mask offers, over every board.
//
// The client renders only what the mask carries (#474). The cycle-alert action (5) must be
// offered exactly where the alert output exists, and nowhere else, and no existing bit may
// move: shipped clients read them.

#include <gtest/gtest.h>

#include "../../examples/companion_radio/NodePrefs.h"

using offband::buttonActionMask;

namespace {
bool has(uint8_t mask, int action) { return (mask >> action) & 1; }
}

TEST(ButtonActionMask, CycleAlertOnlyWithTheAlertOutput) {
  for (int gps = 0; gps < 2; gps++) {
    for (int sound = 0; sound < 2; sound++) {
      EXPECT_TRUE(has(buttonActionMask(gps, sound, true), OFFBAND_UI_ACTION_CYCLE_ALERT));
      EXPECT_FALSE(has(buttonActionMask(gps, sound, false), OFFBAND_UI_ACTION_CYCLE_ALERT))
          << "gps=" << gps << " sound=" << sound;
    }
  }
}

// The X1 (GPS, buzzer, motor) offers all six; the T1000-E (GPS, buzzer, no motor) the same
// five it always did.
TEST(ButtonActionMask, TheTwoBoardsThatMatter) {
  EXPECT_EQ(0x3F, buttonActionMask(true, true, true));
  EXPECT_EQ(0x1F, buttonActionMask(true, true, false));
}

// Negative: the existing bits do not move, and none depends on the alert output.
TEST(ButtonActionMask, ExistingBitsAreUnchanged) {
  for (int gps = 0; gps < 2; gps++) {
    for (int sound = 0; sound < 2; sound++) {
      const uint8_t without = buttonActionMask(gps, sound, false);
      EXPECT_TRUE(has(without, OFFBAND_UI_ACTION_NONE));
      EXPECT_TRUE(has(without, OFFBAND_UI_ACTION_ADVERT));
      EXPECT_EQ((bool)gps, has(without, OFFBAND_UI_ACTION_GPS_TOGGLE));
      EXPECT_EQ((bool)sound, has(without, OFFBAND_UI_ACTION_CYCLE_SCOPE));
      EXPECT_EQ((bool)sound, has(without, OFFBAND_UI_ACTION_BATTERY_BEEP));
      EXPECT_EQ(without | (1 << OFFBAND_UI_ACTION_CYCLE_ALERT), buttonActionMask(gps, sound, true));
    }
  }
}

TEST(ButtonActionMask, TheActionNumberingIsTheWireContract) {
  EXPECT_EQ(5, OFFBAND_UI_ACTION_CYCLE_ALERT);
  EXPECT_EQ(6, OFFBAND_UI_ACTION_COUNT);
  EXPECT_LE(OFFBAND_UI_ACTION_COUNT, 8) << "the mask is one byte";
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
