// Native unit tests for the alert-output rule (#2855, plan task A1).
//
// The X1 vibrated on every channel message with the scope set to Self, because the motor
// was wired around the notify decision. The scope decision is already tested
// (test_notify_scope, test_channel_notify). This tests the second half: given an alert the
// scope allowed, the setting and the hardware decide sound and vibration, and nothing else.

#include <gtest/gtest.h>

#include "../../src/helpers/ui/AlertOutput.h"

using namespace offband;

namespace {
const uint8_t kAll[] = {ALERT_OUTPUT_TUNE_VIBE, ALERT_OUTPUT_TUNE, ALERT_OUTPUT_VIBE,
                        ALERT_OUTPUT_OFF};
}

// Positive: each value delivers what its name says, on a board with both outputs.
TEST(AlertDelivery, EachValueOnABoardWithBoth) {
  AlertDelivery d = alertDelivery(ALERT_OUTPUT_TUNE_VIBE, true, true, true);
  EXPECT_TRUE(d.sound);  EXPECT_TRUE(d.vibrate);
  d = alertDelivery(ALERT_OUTPUT_TUNE, true, true, true);
  EXPECT_TRUE(d.sound);  EXPECT_FALSE(d.vibrate);
  d = alertDelivery(ALERT_OUTPUT_VIBE, true, true, true);
  EXPECT_FALSE(d.sound); EXPECT_TRUE(d.vibrate);
  d = alertDelivery(ALERT_OUTPUT_OFF, true, true, true);
  EXPECT_FALSE(d.sound); EXPECT_FALSE(d.vibrate);
}

// Negative: a new contact, an ack or a sent message is not an arrival, so it never
// vibrates under any value (#1419). It still sounds where the value allows sound.
TEST(AlertDelivery, NonArrivalsNeverVibrate) {
  for (uint8_t v : kAll) {
    AlertDelivery d = alertDelivery(v, false, true, true);
    EXPECT_FALSE(d.vibrate) << "value " << int(v);
    EXPECT_EQ(v == ALERT_OUTPUT_TUNE_VIBE || v == ALERT_OUTPUT_TUNE, d.sound) << "value " << int(v);
  }
}

// Negative: Off delivers nothing, arrival or not.
TEST(AlertDelivery, OffDeliversNothing) {
  for (bool arrival : {true, false}) {
    AlertDelivery d = alertDelivery(ALERT_OUTPUT_OFF, arrival, true, true);
    EXPECT_FALSE(d.sound);
    EXPECT_FALSE(d.vibrate);
  }
}

// Negative: an output the board lacks is never chosen. The T1000-E has no motor; a board
// with a motor and no buzzer never sounds.
TEST(AlertDelivery, MissingHardwareIsNeverChosen) {
  for (uint8_t v : kAll) {
    EXPECT_FALSE(alertDelivery(v, true, true, false).vibrate) << "no motor, value " << int(v);
    EXPECT_FALSE(alertDelivery(v, true, false, true).sound) << "no sound, value " << int(v);
    AlertDelivery none = alertDelivery(v, true, false, false);
    EXPECT_FALSE(none.sound);
    EXPECT_FALSE(none.vibrate);
  }
  // A sound-only board: tune + vibe and tune only sound; vibe only and off are silent.
  EXPECT_TRUE(alertDelivery(ALERT_OUTPUT_TUNE_VIBE, true, true, false).sound);
  EXPECT_TRUE(alertDelivery(ALERT_OUTPUT_TUNE, true, true, false).sound);
  EXPECT_FALSE(alertDelivery(ALERT_OUTPUT_VIBE, true, true, false).sound);
  // A motor-only board vibrates under vibe only.
  EXPECT_TRUE(alertDelivery(ALERT_OUTPUT_VIBE, true, false, true).vibrate);
}

// An out-of-range value (a hand-edited prefs.json, a future value) reads as the default.
TEST(AlertDelivery, OutOfRangeReadsAsDefault) {
  for (uint8_t v : {uint8_t(4), uint8_t(0x7F), uint8_t(0xFF)}) {
    EXPECT_FALSE(alertOutputValid(v));
    AlertDelivery d = alertDelivery(v, true, true, true);
    EXPECT_TRUE(d.sound);
    EXPECT_TRUE(d.vibrate);
  }
}

// The button action's cycle: 0 -> 1 -> 2 -> 3 -> 0, every value visited, and an
// out-of-range value restarts at the default.
TEST(AlertOutputCycle, FollowsTheOrderAndVisitsEveryValue) {
  EXPECT_EQ(ALERT_OUTPUT_TUNE, alertOutputNext(ALERT_OUTPUT_TUNE_VIBE));
  EXPECT_EQ(ALERT_OUTPUT_VIBE, alertOutputNext(ALERT_OUTPUT_TUNE));
  EXPECT_EQ(ALERT_OUTPUT_OFF, alertOutputNext(ALERT_OUTPUT_VIBE));
  EXPECT_EQ(ALERT_OUTPUT_TUNE_VIBE, alertOutputNext(ALERT_OUTPUT_OFF));
  EXPECT_EQ(ALERT_OUTPUT_TUNE_VIBE, alertOutputNext(9));
  uint8_t v = ALERT_OUTPUT_TUNE_VIBE;
  int seen = 0;
  do { v = alertOutputNext(v); ++seen; } while (v != ALERT_OUTPUT_TUNE_VIBE && seen < 10);
  EXPECT_EQ(int(ALERT_OUTPUT_COUNT), seen);
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
