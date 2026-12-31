// #1687: how SafeBoot leaves a low-battery sleep.
//
// The defect these pin was measured, not inferred: on the QCC badge SafeBoot armed its
// button wake on P0.06 -- the buzzer gate, held low -- with a pull-up and SENSE_LOW, so the
// wake condition was true the instant the chip slept and it looped every 128 ms (#1689).
// On the T1000-E the button is active-high, and the same active-low arming did the same.
// The rules here decide the pull, the sense level, whether a button may be armed at all,
// and what the log line may claim.

#include <gtest/gtest.h>

#include <cstring>
#include <vector>

#include <helpers/SafeBootDisplay.h>
#include <helpers/SafeBootGps.h>
#include <helpers/SafeBootWake.h>
#include <helpers/SafeBootHold.h>
#include <helpers/SafeBootPowerHold.h>
#include <helpers/SafeBootEinkScreen.h>
#include <helpers/ui/VoltsText.h>

using namespace offband;

// ---- the button's polarity sets the pull and the sense ------------------------------

TEST(ButtonSense, AnActiveLowButtonIsPulledUpAndWakesOnLow) {
  const ButtonSense b = chooseButtonSense(/*pressed_high=*/false, /*idle_level=*/1);
  EXPECT_TRUE(b.usable);
  EXPECT_FALSE(b.sense_high);
  EXPECT_FALSE(b.pull_down);
}

TEST(ButtonSense, AnActiveHighButtonIsPulledDownAndWakesOnHigh) {
  // The T1000-E: USER_BTN_PRESSED=HIGH. Arming it pull-up + SENSE_LOW was the bug.
  const ButtonSense b = chooseButtonSense(/*pressed_high=*/true, /*idle_level=*/0);
  EXPECT_TRUE(b.usable);
  EXPECT_TRUE(b.sense_high);
  EXPECT_TRUE(b.pull_down);
}

// ---- a button that already reads pressed must never be armed ------------------------

TEST(ButtonSense, ALineThatReadsPressedAtIdleIsNotUsable) {
  // The QCC measurement: the line SafeBoot armed read 0 under the pull-up. With an
  // active-low wake that is "pressed" before the chip even sleeps -- an immediate wake.
  EXPECT_FALSE(chooseButtonSense(/*pressed_high=*/false, /*idle_level=*/0).usable);
  // And the mirror image for an active-high button that reads high at idle.
  EXPECT_FALSE(chooseButtonSense(/*pressed_high=*/true, /*idle_level=*/1).usable);
}

TEST(ButtonSense, AnUnreadableLevelIsNotUsable) {
  EXPECT_FALSE(chooseButtonSense(false, -1).usable);
  EXPECT_FALSE(chooseButtonSense(true, 2).usable);
}

// ---- the press that woke it is still down: wait for a human to let go ---------------

namespace {
// A button held for `held_ms`, then released, seen through the waiter's own clock.
struct FakeButton {
  bool pressed_high;
  uint32_t held_ms;
  uint32_t now = 0;
  uint32_t waited = 0;
  int read() const {
    const int pressed = pressed_high ? 1 : 0;
    return now < held_ms ? pressed : 1 - pressed;
  }
  void wait(uint32_t ms) { now += ms; waited += ms; }
};

int runWait(FakeButton& b, uint32_t max_ms) {
  return waitForButtonIdle(b.pressed_high, max_ms, [&b]() { return b.read(); },
                           [&b](uint32_t ms) { b.wait(ms); });
}
}  // namespace

TEST(ButtonRelease, AWakeTapStillDownAtBootIsArmedOnceReleased) {
  // QCC1/QCC2 2026-10-29: the tap that woke the badge was still down at the check, so the
  // next sleep ignored the button. A 250 ms tap must come back usable.
  FakeButton b{/*pressed_high=*/false, /*held_ms=*/250};
  const int level = runWait(b, kButtonReleaseWaitMs);
  EXPECT_TRUE(chooseButtonSense(false, level).usable);
  EXPECT_GE(b.waited, 250u);
  EXPECT_LT(b.waited, 250u + 2 * kButtonReleasePollMs);
}

TEST(ButtonRelease, ALongDeliberatePressIsStillWithinTheWindow) {
  FakeButton b{/*pressed_high=*/true, /*held_ms=*/3000};
  EXPECT_TRUE(chooseButtonSense(true, runWait(b, kButtonReleaseWaitMs)).usable);
}

TEST(ButtonRelease, AnIdleButtonCostsNoWait) {
  FakeButton b{/*pressed_high=*/false, /*held_ms=*/0};
  EXPECT_TRUE(chooseButtonSense(false, runWait(b, kButtonReleaseWaitMs)).usable);
  EXPECT_EQ(b.waited, 0u);
}

TEST(ButtonRelease, AStuckButtonIsStillRefusedAfterTheWindow) {
  // Negative: a line that never releases must not be armed, and the wait must end.
  FakeButton b{/*pressed_high=*/false, /*held_ms=*/UINT32_MAX};
  EXPECT_FALSE(chooseButtonSense(false, runWait(b, kButtonReleaseWaitMs)).usable);
  EXPECT_EQ(b.waited, kButtonReleaseWaitMs);
}

TEST(ButtonRelease, TheWaitNeverOverrunsItsLimit) {
  // A limit that is not a multiple of the poll step must still be the limit.
  FakeButton b{/*pressed_high=*/false, /*held_ms=*/UINT32_MAX};
  runWait(b, 45);
  EXPECT_EQ(b.waited, 45u);
  FakeButton z{/*pressed_high=*/false, /*held_ms=*/UINT32_MAX};
  runWait(z, 0);
  EXPECT_EQ(z.waited, 0u);
}

TEST(ButtonRelease, TheWindowCoversHumanPressesNotJustTheDebounce) {
  // The old check waited 10 ms. Anything under a second would repeat the defect.
  EXPECT_GE(kButtonReleaseWaitMs, 2000u);
}

// ---- #2647: the ESP32 button wake is never armed into a loop ----------------------
//
// Measured on the T-Deck Pro, D1 (#2568), 2026-12-26: SafeBoot slept for 240 s and woke in
// 0.29 s, then in 2.3 s and 13 ms on its 480 s and 600 s backoffs, with no timer wake among
// them. The ext1 button wake was the only other source armed.

namespace {
const ButtonSense kIdleActiveLow = chooseButtonSense(/*pressed_high=*/false, /*idle_level=*/1);
const ButtonSense kHeldActiveLow = chooseButtonSense(/*pressed_high=*/false, /*idle_level=*/0);
}  // namespace

TEST(Esp32ButtonWake, AnIdleButtonAfterAPowerOnIsArmed) {
  EXPECT_TRUE(safeBootEsp32ArmButton(/*can_wake=*/true, kIdleActiveLow, Esp32SleepWake::NotFromSleep));
}

TEST(Esp32ButtonWake, AnIdleButtonAfterATimerWakeIsArmed) {
  EXPECT_TRUE(safeBootEsp32ArmButton(true, kIdleActiveLow, Esp32SleepWake::Timer));
}

TEST(Esp32ButtonWake, AButtonThatReadsPressedIsNeverArmed) {
  // Its ext1 condition is already true: the chip would wake the moment it slept.
  EXPECT_FALSE(safeBootEsp32ArmButton(true, kHeldActiveLow, Esp32SleepWake::NotFromSleep));
  EXPECT_FALSE(safeBootEsp32ArmButton(true, kHeldActiveLow, Esp32SleepWake::Timer));
}

TEST(Esp32ButtonWake, AButtonWakeDisarmsTheNextSleepEvenWhenTheLineIsIdle) {
  // The T-Deck Pro's line read idle awake and fired in sleep. After a button wake the next
  // sleep runs on the timer alone, so a line that dips in sleep cannot hold a loop.
  EXPECT_FALSE(safeBootEsp32ArmButton(true, kIdleActiveLow, Esp32SleepWake::Button));
  // A timer wake that follows re-arms it.
  EXPECT_TRUE(safeBootEsp32ArmButton(true, kIdleActiveLow, Esp32SleepWake::Timer));
}

TEST(Esp32ButtonWake, AnUnknownWakeSourceDoesNotDisarmTheButton) {
  // "Other" is not the button, so it is no evidence against the button's line.
  EXPECT_TRUE(safeBootEsp32ArmButton(true, kIdleActiveLow, Esp32SleepWake::Other));
}

TEST(Esp32ButtonWake, APinThatCannotWakeTheChipIsNeverArmed) {
  // No button (PIN_USER_BTN=-1), or a pad that is not an RTC pin.
  EXPECT_FALSE(safeBootEsp32ArmButton(/*can_wake=*/false, kIdleActiveLow, Esp32SleepWake::NotFromSleep));
  EXPECT_FALSE(safeBootEsp32ArmButton(false, kIdleActiveLow, Esp32SleepWake::Timer));
}

TEST(Esp32ButtonWake, AnActiveHighButtonFollowsTheSameRules) {
  const ButtonSense idle = chooseButtonSense(/*pressed_high=*/true, /*idle_level=*/0);
  const ButtonSense held = chooseButtonSense(/*pressed_high=*/true, /*idle_level=*/1);
  EXPECT_TRUE(safeBootEsp32ArmButton(true, idle, Esp32SleepWake::Timer));
  EXPECT_TRUE(idle.sense_high);   // ext1 ANY_HIGH, never the old fixed ANY_LOW
  EXPECT_TRUE(idle.pull_down);
  EXPECT_FALSE(safeBootEsp32ArmButton(true, held, Esp32SleepWake::Timer));
  EXPECT_FALSE(safeBootEsp32ArmButton(true, idle, Esp32SleepWake::Button));
}

TEST(Esp32ButtonWake, EveryWakeSourceHasItsOwnName) {
  EXPECT_STREQ(esp32SleepWakeText(Esp32SleepWake::NotFromSleep), "not from sleep");
  EXPECT_STREQ(esp32SleepWakeText(Esp32SleepWake::Timer), "timer");
  EXPECT_STREQ(esp32SleepWakeText(Esp32SleepWake::Button), "button");
  EXPECT_STREQ(esp32SleepWakeText(Esp32SleepWake::Other), "other");
  EXPECT_STRNE(esp32SleepWakeText(Esp32SleepWake::Timer), esp32SleepWakeText(Esp32SleepWake::Button));
}

// ---- #2649: power enables held off through the sleep -------------------------------

TEST(SafeBootPowerHold, RealPinsAreHoldableAndNoPinIsNot) {
  EXPECT_TRUE(safeBootHoldPinUsable(0));
  EXPECT_TRUE(safeBootHoldPinUsable(41));   // the T-Deck Pro's modem enable
  EXPECT_TRUE(safeBootHoldPinUsable(48));   // the S3's highest GPIO
  EXPECT_FALSE(safeBootHoldPinUsable(-1));  // "no such pin"
  EXPECT_FALSE(safeBootHoldPinUsable(49));
  EXPECT_FALSE(safeBootHoldPinUsable(255));
}

TEST(SafeBootPowerHold, TheLogLineNamesEachPinAndWhatTheResetLeft) {
  const int pins[] = {41, 42, 45, 46};
  const int levels[] = {1, 1, 0, 0};
  char buf[96];
  EXPECT_STREQ(formatHoldPins(buf, sizeof buf, pins, levels, 4), "GPIO41=1 GPIO42=1 GPIO45=0 GPIO46=0");
}

TEST(SafeBootPowerHold, APinThatCannotBeHeldIsShownAsSkipped) {
  const int pins[] = {41, -1};
  const int levels[] = {1, -1};
  char buf[64];
  EXPECT_STREQ(formatHoldPins(buf, sizeof buf, pins, levels, 2), "GPIO41=1 GPIO-1=skip");
}

TEST(SafeBootPowerHold, AShortBufferIsTruncatedAndTerminated) {
  const int pins[] = {41, 42, 45, 46};
  const int levels[] = {1, 1, 0, 0};
  char buf[12];
  formatHoldPins(buf, sizeof buf, pins, levels, 4);
  EXPECT_EQ(strlen(buf), sizeof buf - 1);
  EXPECT_EQ(strncmp(buf, "GPIO41=1 GP", 11), 0);
  char none[1] = {'x'};
  formatHoldPins(none, sizeof none, pins, levels, 4);
  EXPECT_EQ(none[0], '\0');
  EXPECT_EQ(formatHoldPins(nullptr, 8, pins, levels, 4), nullptr);
}

TEST(SafeBootPowerHold, AnEmptyListIsAnEmptyLine) {
  char buf[8] = "junk";
  EXPECT_STREQ(formatHoldPins(buf, sizeof buf, nullptr, nullptr, 0), "");
}

// ---- #2648: the e-paper's low-battery screen ----------------------------------------

TEST(SafeBootEinkScreen, TheFirstSleepOfAHoldPaints) {
  EXPECT_TRUE(safeBootShouldPaintScreen(0, 3931, 3700 + 350));
  EXPECT_TRUE(safeBootShouldPaintScreen(0, 3399, 3700));
}

TEST(SafeBootEinkScreen, ALaterRecheckDoesNotRepaint) {
  // The screen is already on the glass; a refresh costs the low cell about a second.
  EXPECT_FALSE(safeBootShouldPaintScreen(1, 3931, 4050));
  EXPECT_FALSE(safeBootShouldPaintScreen(12, 3931, 4050));
}

TEST(SafeBootEinkScreen, AGoodReadingRefusedForACooldownSaysNothing) {
  // A forced cooldown after an unclean reset can refuse a boot at a good reading.
  EXPECT_FALSE(safeBootShouldPaintScreen(0, 4050, 4050));
  EXPECT_FALSE(safeBootShouldPaintScreen(0, 4200, 4050));
}

// #2930: the samples SafeBoot decides on.
namespace {
struct Sampler {
  std::vector<uint16_t> mv;   // what each read returns
  size_t reads = 0;
  std::vector<uint32_t> waits;
  SafeBootSamples run(int needed, uint16_t wake_mv) {
    return safeBootSample(needed, wake_mv, 100, [this] { return mv.at(reads++); },
                          [this](uint32_t ms) { waits.push_back(ms); });
  }
};
}  // namespace

TEST(SafeBootSample, EverySampleOverTheWakeLineIsStable) {
  Sampler s{{3700, 3710, 3705}};   // the line itself counts
  const SafeBootSamples r = s.run(3, 3700);
  EXPECT_TRUE(r.plausible);
  EXPECT_EQ(r.stable, 3);
  EXPECT_EQ(r.mv, 3705);
  EXPECT_EQ(s.waits, (std::vector<uint32_t>{100, 100, 100}));
}

TEST(SafeBootSample, ADipStartsTheCountAgain) {
  Sampler s{{3800, 3800, 3699, 3800}};
  const SafeBootSamples r = s.run(4, 3700);
  EXPECT_TRUE(r.plausible);
  EXPECT_EQ(r.stable, 1);
  EXPECT_EQ(r.mv, 3800);
}

TEST(SafeBootSample, AnImplausibleSampleEndsItAtOnce) {
  Sampler s{{3300, 0, 3300}};
  const SafeBootSamples r = s.run(3, 3700);
  EXPECT_FALSE(r.plausible);
  EXPECT_EQ(r.mv, 0);
  EXPECT_EQ(s.reads, 2u);          // the third is never taken
  EXPECT_EQ(s.waits.size(), 1u);   // and nothing waits on the way out
}

TEST(SafeBootEinkScreen, EveryLineFitsThePanelAndNoneOverlap) {
  char volts[kVoltsTextLen];
  formatVolts(65535, volts, sizeof volts);   // the widest reading there can be
  SafeBootScreenLine lines[8];
  const size_t n = safeBootScreenLines(volts, lines, 8);
  ASSERT_GE(n, 3u);
  EXPECT_STREQ(lines[1].text, "65.54 V");
  int16_t prev_bottom = 0;
  for (size_t i = 0; i < n; i++) {
    EXPECT_LE(safeBootLineWidth(lines[i]), kSafeBootScreenW) << lines[i].text;
    EXPECT_GE(lines[i].y, prev_bottom) << lines[i].text;
    prev_bottom = (int16_t)(lines[i].y + kSafeBootGlyphH * lines[i].size);
    EXPECT_LE(prev_bottom, kSafeBootScreenH) << lines[i].text;
  }
}

TEST(SafeBootEinkScreen, LinesAreCenteredAndAWideOneStartsAtTheEdge) {
  const SafeBootScreenLine l = {"3.93 V", 3, 0};   // 6 glyphs * 18 px = 108
  EXPECT_EQ(safeBootLineX(l), (240 - 108) / 2);
  const SafeBootScreenLine wide = {"0123456789012345678901", 2, 0};   // 264 px
  EXPECT_EQ(safeBootLineX(wide), 0);
}

TEST(SafeBootEinkScreen, TheLineListRespectsItsBounds) {
  SafeBootScreenLine lines[2];
  EXPECT_EQ(safeBootScreenLines("1 mV", lines, 2), 2u);
  EXPECT_EQ(safeBootScreenLines("1 mV", nullptr, 8), 0u);
}

// ---- which sleep -------------------------------------------------------------------

TEST(Nrf52Wake, TheBatteryComparatorComesFirst) {
  EXPECT_EQ(SafeBootWake::BatteryRise, chooseNrf52Wake(true, false, true));
  EXPECT_EQ(SafeBootWake::BatteryRise, chooseNrf52Wake(true, false, false));
}

TEST(Nrf52Wake, ACellAlreadyAboveTheLineCannotUseTheComparator) {
  // LPCOMP needs an upward crossing. Sleeping on it from above the line never wakes.
  EXPECT_EQ(SafeBootWake::TimedRestart, chooseNrf52Wake(true, true, false));
}

TEST(Nrf52Wake, ACellAboveTheLineIsNotLeftWaitingForAPress) {
  // The button is usable, but nothing is wrong with this cell. It rechecks by itself.
  EXPECT_EQ(SafeBootWake::TimedRestart, chooseNrf52Wake(true, true, true));
}

TEST(Nrf52Wake, TheLineMeansNothingWithoutAComparator) {
  EXPECT_EQ(SafeBootWake::ButtonOnly, chooseNrf52Wake(false, true, true));
  EXPECT_EQ(SafeBootWake::TimedRestart, chooseNrf52Wake(false, true, false));
}

TEST(Nrf52Wake, AUsableButtonAloneMeansButtonOnly) {
  EXPECT_EQ(SafeBootWake::ButtonOnly, chooseNrf52Wake(false, false, true));
}

TEST(Nrf52Wake, NoUsableWakeSourceMeansATimedRestartNotALoop) {
  // Before #1687 a board with a button but no comparator always entered SYSTEM_OFF on
  // the button, usable or not. An unusable one must take the timed path instead.
  EXPECT_EQ(SafeBootWake::TimedRestart, chooseNrf52Wake(false, false, false));
}

// ---- what the log may claim (#1690) --------------------------------------------------

TEST(WakeText, OnlyTheTimedKindsPrintASleepTime) {
  EXPECT_TRUE(safeBootWakeIsTimed(SafeBootWake::TimedDeepSleep));
  EXPECT_TRUE(safeBootWakeIsTimed(SafeBootWake::TimedRestart));
  EXPECT_FALSE(safeBootWakeIsTimed(SafeBootWake::BatteryRise));
  EXPECT_FALSE(safeBootWakeIsTimed(SafeBootWake::ButtonOnly));
}

TEST(WakeText, ASystemOffSleepNeverClaimsATimedWake) {
  for (SafeBootWake w : {SafeBootWake::BatteryRise, SafeBootWake::ButtonOnly}) {
    for (bool armed : {false, true}) {
      const char* t = safeBootWakeText(w, armed);
      EXPECT_EQ(nullptr, std::strstr(t, "after")) << t;
      EXPECT_EQ(nullptr, std::strstr(t, "sleep ")) << t;
    }
  }
}

TEST(WakeText, ABatterySleepMentionsTheButtonOnlyWhenItIsArmed) {
  EXPECT_NE(nullptr, std::strstr(safeBootWakeText(SafeBootWake::BatteryRise, true), "button"));
  EXPECT_EQ(nullptr, std::strstr(safeBootWakeText(SafeBootWake::BatteryRise, false), "button"));
}

TEST(WakeText, ButtonOnlyTellsThePersonWhatToDo) {
  EXPECT_NE(nullptr, std::strstr(safeBootWakeText(SafeBootWake::ButtonOnly, true), "press the button"));
}

// ---- #1889: the always-powered display goes to sleep first ----------------------------

TEST(DisplaySleep, TheStreamIsCommandsThenDisplayOffThenChargePumpOff) {
  // SSD1306 datasheet: control byte 0x00 = a command stream; 0xAE = display OFF (sleep);
  // 0x8D 0x10 = charge pump disabled. Display-off comes first so the glass goes dark even
  // if the bus drops the rest.
  const uint8_t want[] = {0x00, 0xAE, 0x8D, 0x10};
  ASSERT_EQ(sizeof(want), sizeof(kSsd1306SleepStream));
  for (size_t i = 0; i < sizeof(want); i++) EXPECT_EQ(want[i], kSsd1306SleepStream[i]) << i;
}

TEST(DisplaySleep, TheStreamNeverTurnsTheDisplayOn) {
  for (uint8_t b : kSsd1306SleepStream) {
    EXPECT_NE(0xAF, b) << "0xAF is display ON";
    EXPECT_NE(0x14, b) << "0x14 after 0x8D is charge pump ON";
  }
}

TEST(DisplaySleep, OnlyRealSevenBitAddressesAreAccepted) {
  EXPECT_TRUE(validI2cAddress(0x3C));
  EXPECT_TRUE(validI2cAddress(0x3D));
  EXPECT_FALSE(validI2cAddress(0x00));   // general call
  EXPECT_FALSE(validI2cAddress(0x07));   // reserved
  EXPECT_FALSE(validI2cAddress(0x78));   // 10-bit prefix
  EXPECT_FALSE(validI2cAddress(0x78 << 1));   // an 8-bit (shifted) address by mistake
}

TEST(DisplaySleep, TheBusIsUsedOnlyWhenBothLinesIdleHigh) {
  EXPECT_TRUE(i2cBusIdle(1, 1));
  EXPECT_FALSE(i2cBusIdle(0, 1));
  EXPECT_FALSE(i2cBusIdle(1, 0));
  EXPECT_FALSE(i2cBusIdle(0, 0));
}

TEST(DisplaySleep, OnlyAHeldDataLineCanBeClockedFree) {
  // A device stopped mid-byte by the reset holds SDA; clocking SCL lets it finish.
  EXPECT_TRUE(i2cBusRecoverable(0, 1));
  // SCL held low cannot be driven from here: leave the display alone, never hang.
  EXPECT_FALSE(i2cBusRecoverable(1, 0));
  EXPECT_FALSE(i2cBusRecoverable(0, 0));
  EXPECT_FALSE(i2cBusRecoverable(1, 1));   // nothing to recover
  EXPECT_EQ(9, kI2cRecoveryClocks);
}

// #1966: the T1000-E read 1 and 7 mV with its divider unpowered and powered off on a
// charged cell. A reading no running chip could survive is no reading at all.
TEST(SafeBootReading, ReadingsARunningChipCannotHaveAreNotBatteries) {
  EXPECT_FALSE(safeBootReadingIsPlausible(0));
  EXPECT_FALSE(safeBootReadingIsPlausible(1));
  EXPECT_FALSE(safeBootReadingIsPlausible(7));
  EXPECT_FALSE(safeBootReadingIsPlausible(kSafeBootMinPlausibleMv - 1));
}

TEST(SafeBootReading, EveryRealCellVoltageStillCounts) {
  EXPECT_TRUE(safeBootReadingIsPlausible(kSafeBootMinPlausibleMv));
  EXPECT_TRUE(safeBootReadingIsPlausible(3000));   // the badge floor
  EXPECT_TRUE(safeBootReadingIsPlausible(3399));   // below the T1000-E sleep line: still refuses
  EXPECT_TRUE(safeBootReadingIsPlausible(4170));   // the T1000-E's reading today
  // Below the lowest sleep line any board uses, or a flat cell would boot unchecked.
  EXPECT_LT(kSafeBootMinPlausibleMv, 3000);
}

// ---- #2032: the GPS goes off before a hold ------------------------------------------
//
// Measured on the QCC badge: a refused boot held with the GPS powered, 52-77 mA from the
// cell for the whole hold. SafeBoot now drives the enable to its off level first.

TEST(SafeBootGps, AnActiveHighEnableIsDrivenLow) {
  // The QCC badge: P0.24 gates Q1, HIGH powers the GPS.
  EXPECT_EQ(gpsEnableOffLevel(1), 0);
}

TEST(SafeBootGps, AnActiveLowEnableIsDrivenHigh) {
  // Heltec V4 and others: PIN_GPS_EN_ACTIVE=LOW. Driving LOW here would power the GPS.
  EXPECT_EQ(gpsEnableOffLevel(0), 1);
}

TEST(SafeBootGps, ANonZeroActiveLevelCountsAsHigh) {
  // HIGH is 1 in the Arduino cores, but any true value means active-high.
  EXPECT_EQ(gpsEnableOffLevel(2), 0);
}

TEST(SafeBootGps, ABoardWithoutAnEnableIsLeftAlone) {
  EXPECT_FALSE(gpsEnablePinUsable(-1));   // MicroNMEALocationProvider.h's "none"
}

TEST(SafeBootGps, ARealPinIsUsable) {
  EXPECT_TRUE(gpsEnablePinUsable(5));     // the QCC badge's PIN_GPS_EN
  EXPECT_TRUE(gpsEnablePinUsable(0));
}

// ---- #2310: the reset that started a hold survives the hold ----------------------
// Codes are esp_reset_reason_t: 8 = DEEPSLEEP, 9 = BROWNOUT on the IDF we build, 5 = INT_WDT.
// The rule only stores and returns a byte, so the exact values don't matter to it.

TEST(SafeBootHold, TheFirstSleepRecordsTheResetThatCausedIt) {
  const uint32_t w = safeBootHoldOnSleep(0, 0, 9);
  EXPECT_EQ(9, safeBootHeldReason(w, 1));
}

TEST(SafeBootHold, LaterSleepsKeepTheFirstReason) {
  // Every later boot of the hold reads DEEPSLEEP from the chip. That is SafeBoot's own
  // sleep, not news; overwriting with it is exactly the defect.
  uint32_t w = safeBootHoldOnSleep(0, 0, 9);
  w = safeBootHoldOnSleep(w, 1, 8);
  w = safeBootHoldOnSleep(w, 2, 8);
  EXPECT_EQ(9, safeBootHeldReason(w, 3));
}

TEST(SafeBootHold, ANewHoldReplacesALeftoverWord) {
  // attempts == 0 means the last hold ended (or never was): this reset starts a new one.
  const uint32_t stale = safeBootHoldOnSleep(0, 0, 9);
  EXPECT_EQ(5, safeBootHeldReason(safeBootHoldOnSleep(stale, 0, 5), 1));
}

TEST(SafeBootHold, ABootThatWasNotHeldHasNoHeldReason) {
  const uint32_t w = safeBootHoldOnSleep(0, 0, 9);
  EXPECT_EQ(-1, safeBootHeldReason(w, 0));   // attempts 0: not woken from SafeBoot
}

TEST(SafeBootHold, AColdPowerOnHoldsNone) {
  // A fresh state's word is 0. Even a positive attempt count must not invent a reason.
  EXPECT_EQ(-1, safeBootHeldReason(0, 0));
  EXPECT_EQ(-1, safeBootHeldReason(0, 2));
}

TEST(SafeBootHold, ReasonZeroIsStillAReason) {
  // ESP_RST_UNKNOWN is 0. The valid bit, not the code, says whether one was stored.
  EXPECT_EQ(0, safeBootHeldReason(safeBootHoldOnSleep(0, 0, 0), 1));
}

TEST(SafeBootHold, AWordWithoutTheValidBitIsReplacedMidHold) {
  // A hold started by an image without #2310 left reserved = 0; the next sleep fills it
  // with what it sees rather than carrying "nothing" forward forever.
  EXPECT_EQ(8, safeBootHeldReason(safeBootHoldOnSleep(0, 2, 8), 3));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
