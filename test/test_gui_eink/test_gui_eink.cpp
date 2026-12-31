// #2009: the GUI on the T-Deck Pro's e-paper panel. Pixels to black and
// white, and when a refresh goes out.

#include <gtest/gtest.h>

#include "helpers/FixedEventQueue.h"
#include "helpers/gui/EinkFrame.h"
#include "helpers/gui/EinkInput.h"
#include "helpers/gui/GuiTheme.h"

using namespace offband::gui;

// What the flush feeds einkInk(): LVGL 8.3's lv_color_brightness() on the
// color as the RGB565 build stores it (lv_color_to32's 565 expansion).
static uint8_t lvBrightness(uint32_t rgb) {
  const uint32_t r5 = ((rgb >> 16) & 0xFF) >> 3, g6 = ((rgb >> 8) & 0xFF) >> 2, b5 = (rgb & 0xFF) >> 3;
  const uint32_t r = (r5 * 263 + 7) >> 5, g = (g6 * 259 + 3) >> 6, b = (b5 * 263 + 7) >> 5;
  return uint8_t((3 * r + b + 4 * g) >> 3);
}

static bool ink(uint32_t rgb) { return einkInk(lvBrightness(rgb)); }

TEST(EinkInk, OneCutoffNoGreys) {
  EXPECT_FALSE(einkInk(0));
  EXPECT_FALSE(einkInk(kEinkInkCutoff));
  EXPECT_TRUE(einkInk(kEinkInkCutoff + 1));
  EXPECT_TRUE(einkInk(255));
  // Every brightness is one or the other, and the change happens once.
  int flips = 0;
  for (int l = 1; l <= 255; l++) flips += einkInk(uint8_t(l)) != einkInk(uint8_t(l - 1));
  EXPECT_EQ(flips, 1);
}

TEST(EinkInk, PanelShowsTheHighContrastTheme) {
  EXPECT_EQ(kEinkTheme, ThemeId::MonoHC);
  EXPECT_TRUE(themeTokens(kEinkTheme, 0xF2C14E).flat);
}

TEST(EinkInk, HighContrastBackgroundsArePaper) {
  const ThemeTokens t = themeTokens(kEinkTheme, 0xF2C14E);
  EXPECT_FALSE(ink(t.bg));
  EXPECT_FALSE(ink(t.bg2));
  EXPECT_FALSE(ink(t.bg3));
  EXPECT_FALSE(ink(t.wash & 0xFFFFFF));   // opaque in this theme
  EXPECT_FALSE(ink(t.sigInk));            // text on a selected row
}

TEST(EinkInk, HighContrastTextAndLinesAreInk) {
  const ThemeTokens t = themeTokens(kEinkTheme, 0xF2C14E);
  for (uint32_t c : {t.line, t.line2, t.ink, t.ink2, t.dim, t.sig, t.warn, t.ok, t.bad}) EXPECT_TRUE(ink(c)) << std::hex << c;
  for (uint32_t c : t.nodeType) EXPECT_TRUE(ink(c)) << std::hex << c;
}

TEST(EinkInk, CutoffHasMarginBothSides) {
  // RGB565 rounding moves a brightness by a few steps; 16 either side keeps a
  // background from tipping into ink, or a hairline out of it.
  const ThemeTokens t = themeTokens(kEinkTheme, 0xF2C14E);
  EXPECT_LE(lvBrightness(t.bg3) + 16, kEinkInkCutoff);
  EXPECT_GE(lvBrightness(t.line2), kEinkInkCutoff + 16);
}

// LVGL 8.3's lv_color_mix() per channel: (fg * opa + bg * (255 - opa) + 128) / 255,
// near enough at 8 bits for a cutoff test.
static uint32_t mix(uint32_t fg, uint32_t bg, uint8_t opa) {
  uint32_t out = 0;
  for (int s = 0; s <= 16; s += 8) {
    const uint32_t f = (fg >> s) & 0xFF, b = (bg >> s) & 0xFF;
    out |= ((f * opa + b * (255 - opa) + 128) / 255) << s;
  }
  return out;
}

TEST(EinkInk, OpacityCuesAreLostOnThePanel) {
  // A known cost of one cutoff (owner's call, 2026-11-09: crisp over grey). In
  // the high-contrast theme, ink at 50% (a disabled row) or 60% (a message
  // still sending) over the background prints as full ink, the same as an
  // enabled row. That's why the GUI draws those states without opacity on
  // e-paper (#2259; test_gui_shell_flows checks each one). If this starts
  // failing, the cutoff moved: check those cues still read right.
  const ThemeTokens t = themeTokens(kEinkTheme, 0xF2C14E);
  EXPECT_TRUE(ink(mix(t.ink, t.bg, 128)));   // LV_OPA_50
  EXPECT_TRUE(ink(mix(t.ink, t.bg, 153)));   // LV_OPA_60
  EXPECT_TRUE(ink(mix(t.dim, t.bg, 128)));   // dim text, disabled
}

TEST(EinkInk, FaintBlendsStayPaper) {
  // The other side: a blend under about 31% of white stays paper, so a faint
  // wash or the outer edge of an anti-aliased corner doesn't speckle.
  const ThemeTokens t = themeTokens(kEinkTheme, 0xF2C14E);
  EXPECT_FALSE(ink(mix(t.ink, t.bg, 64)));   // LV_OPA_20, about 25%
  EXPECT_TRUE(ink(mix(t.ink, t.bg, 102)));   // LV_OPA_40
}

TEST(EinkInk, ColorThemesWouldLoseLines) {
  // Why the panel doesn't show the stored theme: at this cutoff the default
  // theme's dividers vanish into the paper. If this ever passes as ink, the
  // forced theme can be revisited.
  const ThemeTokens t = themeTokens(ThemeId::Offband, 0xF2C14E);
  EXPECT_FALSE(ink(t.line));
  EXPECT_FALSE(ink(t.line2));
}

TEST(EinkArea, GrowsToCoverEverything) {
  EinkArea a;
  EXPECT_TRUE(a.empty());
  a.add(10, 20, 30, 40);
  a.add(0, 25, 15, 100);
  EXPECT_FALSE(a.empty());
  EXPECT_EQ(a.x1, 0);
  EXPECT_EQ(a.y1, 20);
  EXPECT_EQ(a.x2, 30);
  EXPECT_EQ(a.y2, 100);
}

TEST(EinkArea, AnEmptyRectangleAddsNothing) {
  EinkArea a;
  a.add(5, 5, 4, 10);
  EXPECT_TRUE(a.empty());
  a.add(1, 1, 2, 2);
  a.add(50, 50, 40, 60);
  EXPECT_EQ(a.x2, 2);
  EXPECT_EQ(a.y2, 2);
}

TEST(EinkPacer, NothingDrawnNothingPushed) {
  EinkPacer p(1000, 20);
  EXPECT_EQ(p.due(0), EinkPush::None);
  EXPECT_EQ(p.due(100000), EinkPush::None);
}

TEST(EinkPacer, FirstRefreshIsFullAndImmediate) {
  EinkPacer p(1000, 20);
  p.mark(0, 0, 239, 319);
  EXPECT_EQ(p.due(5), EinkPush::Full);
}

TEST(EinkPacer, WaitsOutTheGapThenGoesPartial) {
  EinkPacer p(1000, 20);
  p.mark(0, 0, 239, 319);
  p.pushed(p.due(0), 0);
  EXPECT_TRUE(p.dirty().empty());
  p.mark(10, 10, 20, 20);
  EXPECT_EQ(p.due(999), EinkPush::None);
  EXPECT_EQ(p.due(1000), EinkPush::Partial);
}

TEST(EinkPacer, FramesInsideTheGapMergeIntoOneRefresh) {
  EinkPacer p(1000, 20);
  p.mark(0, 0, 239, 319);
  p.pushed(EinkPush::Full, 0);
  p.mark(10, 10, 20, 20);
  p.mark(100, 200, 110, 210);
  ASSERT_EQ(p.due(1500), EinkPush::Partial);
  EXPECT_EQ(p.dirty().x1, 10);
  EXPECT_EQ(p.dirty().y2, 210);
}

TEST(EinkPacer, EveryNthRefreshIsFull) {
  EinkPacer p(1000, 4);
  uint32_t t = 0;
  p.mark(0, 0, 1, 1);
  p.pushed(p.due(t), t);   // the first, full
  for (int round = 0; round < 3; round++) {
    for (int i = 0; i < 3; i++) {
      t += 1000;
      p.mark(0, 0, 1, 1);
      EXPECT_EQ(p.due(t), EinkPush::Partial) << round << "/" << i;
      p.pushed(EinkPush::Partial, t);
    }
    t += 1000;
    p.mark(0, 0, 1, 1);
    EXPECT_EQ(p.due(t), EinkPush::Full) << round;
    p.pushed(EinkPush::Full, t);
  }
}

TEST(EinkPacer, RequestFullTakesTheNextRefreshOnly) {
  EinkPacer p(1000, 20);
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::Full, 0);
  p.requestFull();
  EXPECT_EQ(p.due(5000), EinkPush::None);   // nothing drawn yet
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(5000), EinkPush::Full);
  p.pushed(EinkPush::Full, 5000);
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(6000), EinkPush::Partial);
}

TEST(EinkPacer, SurvivesMillisWrap) {
  EinkPacer p(1000, 20);
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::Full, 0xFFFFFF00u);
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(0xFFFFFF80u), EinkPush::None);
  EXPECT_EQ(p.due(0x00000400u), EinkPush::Partial);   // 1280 ms later, across the wrap
}

TEST(EinkPacer, NoneIsNotCountedAsAPush) {
  EinkPacer p(1000, 20);
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::None, 0);
  EXPECT_EQ(p.due(0), EinkPush::Full);   // still the first refresh
}

TEST(EinkPacer, NeverMeansNoFullRefreshOnATimer) {
  // The default since the B6 bench (#2113): partial after partial, past any
  // count the old every-20th rule would have used.
  EinkPacer p(1000, kEinkFullNever);
  uint32_t t = 0;
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(t), EinkPush::Full);   // start-up is still full
  p.pushed(EinkPush::Full, t);
  for (int i = 0; i < 600; i++) {
    t += 1000;
    p.mark(0, 0, 1, 1);
    ASSERT_EQ(p.due(t), EinkPush::Partial) << i;
    p.pushed(EinkPush::Partial, t);
  }
}

TEST(EinkPacer, NeverStillHonorsARequestedFull) {
  // A wake or a turn still asks for one, and gets it.
  EinkPacer p(1000, kEinkFullNever);
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::Full, 0);
  for (uint32_t t = 1000; t <= 300000; t += 1000) {
    p.mark(0, 0, 1, 1);
    p.pushed(p.due(t), t);
  }
  p.requestFull();
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(301000), EinkPush::Full);
  p.pushed(EinkPush::Full, 301000);
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(302000), EinkPush::Partial);
}

TEST(EinkPacer, TheDefaultIsNoTimedFull) {
  EinkPacer p;
  uint32_t t = 0;
  p.mark(0, 0, 1, 1);
  p.pushed(p.due(t), t);
  for (int i = 0; i < 60; i++) {
    t += EINK_MIN_PUSH_GAP_MS;
    p.mark(0, 0, 1, 1);
    ASSERT_EQ(p.due(t), EinkPush::Partial) << i;
    p.pushed(EinkPush::Partial, t);
  }
}

TEST(EinkPacer, ZeroFullEveryMeansEveryRefreshIsFull) {
  EinkPacer p(1000, 0);
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::Full, 0);
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(1000), EinkPush::Full);
}

// #2113 B6 bench: a swipe drew a refresh at its start and another after the
// gap. A drag that scrolls now holds the refresh until the lift.
namespace {
EinkPacer pacedAfterFirst() {
  EinkPacer p(1000, kEinkFullNever, 1500);
  p.mark(0, 0, 239, 319);
  p.pushed(EinkPush::Full, 0);
  return p;
}
}  // namespace

TEST(EinkPacer, ADragHoldsTheRefreshUntilTheLift) {
  EinkPacer p = pacedAfterFirst();
  p.dragging(true, 2000);
  p.mark(0, 40, 239, 280);
  EXPECT_EQ(p.due(2000), EinkPush::None);
  EXPECT_EQ(p.due(3000), EinkPush::None);
  p.dragging(false, 3100);
  EXPECT_EQ(p.due(3100), EinkPush::Partial);   // at once: the gap ran out long ago
}

TEST(EinkPacer, WithoutADragTheSameFrameGoesAtOnce) {
  EinkPacer p = pacedAfterFirst();
  p.mark(0, 40, 239, 280);
  EXPECT_EQ(p.due(2000), EinkPush::Partial);
}

TEST(EinkPacer, ALongDragStillShowsWhereItIs) {
  EinkPacer p = pacedAfterFirst();
  p.dragging(true, 2000);
  p.mark(0, 40, 239, 280);
  EXPECT_EQ(p.due(3499), EinkPush::None);
  ASSERT_EQ(p.due(3500), EinkPush::Partial);
  p.pushed(EinkPush::Partial, 4250);   // a refresh's 750 ms later
  p.dragging(true, 4250);              // still down: the hold starts again
  p.mark(0, 40, 239, 280);
  EXPECT_EQ(p.due(5749), EinkPush::None);
  EXPECT_EQ(p.due(5750), EinkPush::Partial);
}

TEST(EinkPacer, ADragDoesNotShortenTheGap) {
  EinkPacer p = pacedAfterFirst();
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::Partial, 2000);
  p.dragging(true, 2100);
  p.dragging(false, 2200);
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(2999), EinkPush::None);
  EXPECT_EQ(p.due(3000), EinkPush::Partial);
}

TEST(EinkPacer, TheFirstRefreshIsNeverHeld) {
  EinkPacer p(1000, kEinkFullNever, 1500);
  p.dragging(true, 0);
  p.mark(0, 0, 239, 319);
  EXPECT_EQ(p.due(10), EinkPush::Full);
}

// #2218: before the panel sleeps, the lock screen goes out at once, whole.

TEST(EinkPacer, BeforeSleepSendsAtOnceInsideTheGap) {
  EinkPacer p(1000, kEinkFullNever);
  p.mark(0, 0, 239, 319);
  p.pushed(EinkPush::Full, 0);
  p.mark(0, 0, 239, 319);   // the lock screen, drawn 10 ms after a refresh
  EXPECT_EQ(p.due(10), EinkPush::None);          // the loop would wait out the gap
  EXPECT_EQ(p.beforeSleep(), EinkPush::Full);    // sleeping can't
}

TEST(EinkPacer, BeforeSleepIsFullEvenForAPartialChange) {
  EinkPacer p(1000, kEinkFullNever);
  p.mark(0, 0, 239, 319);
  p.pushed(EinkPush::Full, 0);
  p.mark(10, 10, 20, 20);
  EXPECT_EQ(p.due(5000), EinkPush::Partial);
  EXPECT_EQ(p.beforeSleep(), EinkPush::Full);
}

TEST(EinkPacer, BeforeSleepIgnoresADragHold) {
  EinkPacer p(1000, kEinkFullNever, 1500);
  p.mark(0, 0, 239, 319);
  p.pushed(EinkPush::Full, 0);
  p.dragging(true, 2000);
  p.mark(0, 0, 239, 319);
  EXPECT_EQ(p.due(2100), EinkPush::None);
  EXPECT_EQ(p.beforeSleep(), EinkPush::Full);
}

TEST(EinkPacer, BeforeSleepSendsNothingWhenTheGlassIsCurrent) {
  EinkPacer p(1000, kEinkFullNever);
  EXPECT_EQ(p.beforeSleep(), EinkPush::None);   // nothing drawn yet
  p.mark(0, 0, 239, 319);
  p.pushed(p.beforeSleep(), 0);
  EXPECT_TRUE(p.dirty().empty());
  EXPECT_EQ(p.beforeSleep(), EinkPush::None);   // locked again with Lock already up
}

// The wake: the panel asks for a full refresh, and with the lock screen
// already on the glass nothing is drawn, so nothing is sent until the screen
// changes, and that first change goes out full.
TEST(EinkPacer, AWakeWithNothingDrawnSendsNothing) {
  EinkPacer p(1000, kEinkFullNever);
  p.mark(0, 0, 239, 319);
  p.pushed(p.beforeSleep(), 0);
  p.requestFull();
  EXPECT_EQ(p.due(60000), EinkPush::None);
  p.mark(0, 0, 239, 319);   // unlocked
  EXPECT_EQ(p.due(60010), EinkPush::Full);
}

// #2164: a key press takes the short gap, for the one refresh that shows it.
namespace {
EinkPacer keyPacerAfterFirst() {
  EinkPacer p(1000, kEinkFullNever, 1500, 200);
  p.mark(0, 0, 239, 319);
  p.pushed(EinkPush::Full, 0);
  return p;
}
}  // namespace

TEST(EinkPacer, AKeyTakesTheShortGap) {
  EinkPacer p = keyPacerAfterFirst();
  p.keyed();
  p.mark(10, 10, 20, 20);
  EXPECT_EQ(p.due(199), EinkPush::None);
  EXPECT_EQ(p.due(200), EinkPush::Partial);
}

TEST(EinkPacer, WithoutAKeyTheFullGapStands) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  EXPECT_EQ(p.due(200), EinkPush::None);
  EXPECT_EQ(p.due(999), EinkPush::None);
  EXPECT_EQ(p.due(1000), EinkPush::Partial);
}

TEST(EinkPacer, AKeyShortensOnlyTheNextGap) {
  EinkPacer p = keyPacerAfterFirst();
  p.keyed();
  p.mark(10, 10, 20, 20);
  p.pushed(p.due(200), 200);
  p.mark(10, 10, 20, 20);   // the next frame, with no key behind it
  EXPECT_EQ(p.due(400), EinkPush::None);
  EXPECT_EQ(p.due(1199), EinkPush::None);
  EXPECT_EQ(p.due(1200), EinkPush::Partial);
}

TEST(EinkPacer, AKeyWithNothingDrawnPushesNothing) {
  EinkPacer p = keyPacerAfterFirst();
  p.keyed();
  EXPECT_EQ(p.due(5000), EinkPush::None);
}

TEST(EinkPacer, AKeyInsideTheGapStillMergesFrames) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  p.keyed();
  p.mark(100, 200, 110, 210);
  ASSERT_EQ(p.due(250), EinkPush::Partial);
  EXPECT_EQ(p.dirty().x1, 10);
  EXPECT_EQ(p.dirty().y2, 210);
}

TEST(EinkPacer, TheKeyGapSurvivesMillisWrap) {
  EinkPacer p(1000, kEinkFullNever, 1500, 200);
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::Full, 0xFFFFFF80u);
  p.keyed();
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(0x00000047u), EinkPush::None);      // 199 ms later, across the wrap
  EXPECT_EQ(p.due(0x00000048u), EinkPush::Partial);   // 200 ms
}

TEST(EinkPacer, AKeyGapIsNeverLongerThanTheFullGap) {
  EinkPacer p(1000, kEinkFullNever, 1500, 5000);
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::Full, 0);
  p.keyed();
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(1000), EinkPush::Partial);
}

TEST(EinkPacer, AKeyDoesNotCutADragHoldShort) {
  EinkPacer p = keyPacerAfterFirst();
  p.dragging(true, 2000);
  p.keyed();
  p.mark(0, 40, 239, 280);
  EXPECT_EQ(p.due(2200), EinkPush::None);
  EXPECT_EQ(p.due(3500), EinkPush::Partial);
}

TEST(EinkPacer, TheDefaultKeyGapIsShorterThanTheFullGap) {
  static_assert(EINK_KEY_GAP_MS < EINK_MIN_PUSH_GAP_MS, "a key must not wait the full gap");
  EinkPacer p;
  p.mark(0, 0, 1, 1);
  p.pushed(EinkPush::Full, 0);
  p.keyed();
  p.mark(0, 0, 1, 1);
  EXPECT_EQ(p.due(EINK_KEY_GAP_MS), EinkPush::Partial);
}

// --- #2674 D1: a refresh the main loop runs through --------------------------

TEST(EinkPacerSteps, NothingIsDueWhileARefreshRuns) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  ASSERT_EQ(p.due(1000), EinkPush::Partial);
  EXPECT_EQ(p.running(), EinkPush::None);
  p.started(EinkPush::Partial);
  EXPECT_TRUE(p.busy());
  EXPECT_EQ(p.running(), EinkPush::Partial);   // which one, for the log
  p.mark(30, 30, 40, 40);
  p.requestFull();
  p.keyed();
  EXPECT_EQ(p.due(60000), EinkPush::None);
}

TEST(EinkPacerSteps, TheGapRunsFromTheEndOfTheRefresh) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  p.started(EinkPush::Partial);
  p.mark(10, 10, 20, 20);
  p.finished(1700);
  EXPECT_FALSE(p.busy());
  EXPECT_EQ(p.due(2699), EinkPush::None);
  EXPECT_EQ(p.due(2700), EinkPush::Partial);
}

TEST(EinkPacerSteps, WhatIsDrawnDuringARefreshIsKeptForTheNext) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  p.started(EinkPush::Partial);
  p.mark(100, 200, 110, 210);
  p.finished(1700);
  ASSERT_EQ(p.due(2700), EinkPush::Partial);
  EXPECT_EQ(p.dirty().x1, 100);   // and not what already went out
  EXPECT_EQ(p.dirty().y2, 210);
}

TEST(EinkPacerSteps, AFailedRefreshMakesTheNextOneFullAndTheWholeScreen) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  p.started(EinkPush::Partial);
  p.failed(11000, 240, 320);
  EXPECT_FALSE(p.busy());
  EXPECT_EQ(p.due(11999), EinkPush::None);   // still paced, so a dead panel can't take the loop
  ASSERT_EQ(p.due(12000), EinkPush::Full);
  EXPECT_EQ(p.dirty().x1, 0);
  EXPECT_EQ(p.dirty().y1, 0);
  EXPECT_EQ(p.dirty().x2, 239);
  EXPECT_EQ(p.dirty().y2, 319);
  EXPECT_EQ(p.beforeSleep(), EinkPush::Full);   // sleeping now sends it too
}

TEST(EinkPacerSteps, AFullAskedForDuringARefreshStillComes) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  p.started(EinkPush::Full);
  p.requestFull();   // the screen turned meanwhile
  p.mark(0, 0, 319, 239);
  p.finished(1700);
  EXPECT_EQ(p.due(2700), EinkPush::Full);
}

TEST(EinkPacerSteps, AKeyDuringARefreshTakesTheShortGapAfterIt) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  p.started(EinkPush::Partial);
  p.keyed();
  p.mark(30, 30, 40, 40);
  p.finished(1700);
  EXPECT_EQ(p.due(1899), EinkPush::None);
  EXPECT_EQ(p.due(1900), EinkPush::Partial);
}

TEST(EinkPacerSteps, AnEndWithNoStartChangesNothing) {
  EinkPacer p = keyPacerAfterFirst();
  p.mark(10, 10, 20, 20);
  p.finished(900);
  p.failed(950, 240, 320);
  EXPECT_EQ(p.due(1000), EinkPush::Partial);
  EXPECT_EQ(p.dirty().x2, 20);
}

TEST(EinkArea, ContainsItsEdgesAndNothingWhenEmpty) {
  EinkArea a;
  EXPECT_FALSE(a.contains(0, 0));
  a.add(10, 20, 30, 40);
  EXPECT_TRUE(a.contains(10, 20));
  EXPECT_TRUE(a.contains(30, 40));
  EXPECT_FALSE(a.contains(9, 20));
  EXPECT_FALSE(a.contains(30, 41));
}

// --- #2674 D2: input from a refresh, and when it goes back in ----------------

TEST(EinkInput, KeysAndTouchesGoInTheOrderTheyWereMade) {
  EXPECT_TRUE(keyGoesFirst(true, 100, true, 200));    // typed, then tapped Send
  EXPECT_FALSE(keyGoesFirst(true, 200, true, 100));   // tapped the field, then typed
  EXPECT_TRUE(keyGoesFirst(true, 150, true, 150));    // a tie can't block both
  EXPECT_TRUE(keyGoesFirst(true, 500, false, 0));
  EXPECT_FALSE(keyGoesFirst(false, 0, true, 100));
  EXPECT_FALSE(keyGoesFirst(false, 0, false, 0));
  EXPECT_TRUE(keyGoesFirst(true, 0xFFFFFFF0u, true, 0x10u));   // across the wrap
  EXPECT_FALSE(keyGoesFirst(true, 0x10u, true, 0xFFFFFFF0u));
}

TEST(GlassHold, APressOnAnUnseenSpotWaitsForTheNextRefresh) {
  GlassHold h;
  EXPECT_TRUE(h.keepBack(true, 1000));
  EXPECT_TRUE(h.holding());
  EXPECT_TRUE(h.keepBack(false, 1030));   // still kept, whatever the spot says now
  h.refreshEnded();
  EXPECT_FALSE(h.holding());
  EXPECT_FALSE(h.keepBack(true, 2000)) << "one refresh is all it waits for";
}

TEST(GlassHold, APressOnWhatTheGlassShowsGoesAtOnce) {
  GlassHold h;
  EXPECT_FALSE(h.keepBack(false, 1000));
  EXPECT_FALSE(h.holding());
}

TEST(GlassHold, OnceDrainedTheNextPressMayBeKeptAgain) {
  GlassHold h;
  ASSERT_TRUE(h.keepBack(true, 1000));
  h.refreshEnded();
  h.drained();
  EXPECT_TRUE(h.keepBack(true, 3000));
}

TEST(GlassHold, ARefreshThatNeverStartsCannotKeepAPressForGood) {
  GlassHold h;
  ASSERT_TRUE(h.keepBack(true, 0xFFFFFF00u));
  h.tick(0xFFFFFF00u + GlassHold::kStartMs - 1);
  EXPECT_TRUE(h.holding());
  h.tick(0xFFFFFF00u + GlassHold::kStartMs);   // across the wrap
  EXPECT_FALSE(h.holding());
  EXPECT_FALSE(h.keepBack(true, 1000));
}

// The queue the GUI keeps side-button presses in (UITask::_held_buttons).
TEST(HeldButtons, ComeBackInOrderAndSayWhenFull) {
  offband::FixedEventQueue<int, 8> h;
  int e = -1;
  EXPECT_FALSE(h.pop(e));
  for (int i = 0; i < 8; i++) EXPECT_TRUE(h.push(i));
  EXPECT_FALSE(h.push(99));
  for (int i = 0; i < 8; i++) {
    ASSERT_TRUE(h.pop(e));
    EXPECT_EQ(e, i);
  }
  EXPECT_FALSE(h.pop(e));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
