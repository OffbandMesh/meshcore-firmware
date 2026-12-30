// #2874 L1: the RGB status LED's frame rule and flash scheduling (src/helpers/ui/StatusLedFrame.h).
// Plan: docs/initiatives/standalone/2873-x1-status-led/PLAN.md.

#include <gtest/gtest.h>

#include <helpers/ui/StatusLedFrame.h>

using namespace offband;

namespace {
constexpr LedRgb kBlue{0, 0, 255};
constexpr LedRgb kAmber{255, 90, 0};
constexpr LedRgb kRed{255, 0, 0};
constexpr LedRgb kDimGreen{0, 40, 0};
const LedRgb kColors[] = {kBlue, kAmber, kRed, kDimGreen, kLedHeartbeatGreen};
}  // namespace

// ---- positive: what the owner ruled ----------------------------------------------------

TEST(Frame, EachStatusColorShowsOutsideTheWindow) {
  for (LedRgb c : kColors) {
    EXPECT_EQ(c, statusLedFrame(LedRequest::steady(c), /*hb_window=*/false, /*enabled=*/true));
  }
}

TEST(Frame, EachStatusColorDipsToDarkInsideTheWindow) {
  for (LedRgb c : kColors) {
    EXPECT_EQ(kLedDark, statusLedFrame(LedRequest::steady(c), true, true));
  }
}

TEST(Frame, NoStatusColorBlinksPlainGreen) {
  EXPECT_EQ(kLedHeartbeatGreen, statusLedFrame(LedRequest::none(), true, true));
  EXPECT_EQ(kLedDark, statusLedFrame(LedRequest::none(), false, true));
}

TEST(Schedule, AFlashOutsideTheWindowStartsAtOnceAndRunsItsDuration) {
  StatusLedSchedule s;
  s.set(LedRequest::flash(kBlue, 20));
  EXPECT_EQ(LedKind::Steady, s.effective(1000, false).kind);
  EXPECT_EQ(kBlue, s.effective(1019, false).color);
  EXPECT_EQ(LedKind::None, s.effective(1020, false).kind);
  EXPECT_EQ(1u, s.flashesStarted());
  EXPECT_EQ(0u, s.flashesDeferred());
}

TEST(Schedule, ADeferredFlashRunsItsFullDurationFromWhenItStarts) {
  StatusLedSchedule s;
  s.set(LedRequest::flash(kAmber, 200));
  // Requested at t=0 inside the window, which ends at t=100.
  EXPECT_EQ(LedKind::None, s.effective(0, true).kind);
  EXPECT_EQ(LedKind::None, s.effective(99, true).kind);
  // Starts at 100, so it must still be lit at 299 -- 299 ms after the request.
  EXPECT_EQ(kAmber, s.effective(100, false).color);
  EXPECT_EQ(kAmber, s.effective(299, false).color);
  EXPECT_EQ(LedKind::None, s.effective(300, false).kind);
  EXPECT_EQ(1u, s.flashesStarted());
  EXPECT_EQ(1u, s.flashesDeferred());
}

TEST(Schedule, ADipDoesNotEatIntoAFlashThatStartedJustBeforeIt) {
  // Found by the Gemini review: a 20 ms flash starting 10 ms before the window used to lose its
  // second half to the dip. Its time now counts only while it is shown.
  StatusLedSchedule s;
  s.set(LedRequest::flash(kBlue, 20));
  EXPECT_EQ(kBlue, statusLedFrame(s.effective(990, false), false, true));
  EXPECT_EQ(kLedDark, statusLedFrame(s.effective(1000, true), true, true));    // dipped
  EXPECT_EQ(kLedDark, statusLedFrame(s.effective(1050, true), true, true));
  EXPECT_EQ(kBlue, statusLedFrame(s.effective(1100, false), false, true));     // 10 ms left
  EXPECT_EQ(kBlue, statusLedFrame(s.effective(1109, false), false, true));
  EXPECT_EQ(LedKind::None, s.effective(1110, false).kind);                     // 20 ms shown
}

TEST(Schedule, FlashTimingSurvivesMillisWrapping) {
  StatusLedSchedule s;
  s.set(LedRequest::flash(kBlue, 20));
  EXPECT_EQ(kBlue, s.effective(0xFFFFFFF6u, false).color);   // 10 ms before the wrap
  EXPECT_EQ(kBlue, s.effective(5, false).color);             // 15 ms shown
  EXPECT_EQ(LedKind::None, s.effective(10, false).kind);     // 20 ms shown
}

TEST(Schedule, NoneDoesNotCancelAWaitingFlash) {
  // ui-orig asks for None at the end of the lit half of its cycle. A flash that was deferred
  // past a dip must survive that, or the deferral would never show anything.
  StatusLedSchedule s;
  s.set(LedRequest::flash(kBlue, 20));
  s.effective(0, true);
  s.set(LedRequest::none());
  EXPECT_EQ(kBlue, s.effective(100, false).color);
}

TEST(Schedule, SteadyReplacesAFlash) {
  StatusLedSchedule s;
  s.set(LedRequest::flash(kBlue, 200));
  s.effective(0, false);
  s.set(LedRequest::steady(kDimGreen));
  EXPECT_EQ(kDimGreen, s.effective(10, false).color);
  EXPECT_EQ(kDimGreen, s.effective(500, false).color);
}

// The companion's real cadence: the heartbeat window is ~100 ms in every ~1000 ms, and the
// status cycle asks for a 20 ms flash every 4000 ms. Put the cycle in phase with the window,
// the worst case finding 9 describes, and every flash must still be shown.
TEST(Schedule, EveryCycleFlashShowsEvenInPhaseWithTheWindow) {
  StatusLedSchedule s;
  int shown = 0;
  bool lit_this_cycle = false;
  for (uint32_t t = 0; t < 40000; t += 10) {
    const bool window = (t % 1000) < 100;
    if (t % 4000 == 0) {
      if (t > 0 && lit_this_cycle) ++shown;
      lit_this_cycle = false;
      s.set(LedRequest::flash(kBlue, 20));
    }
    if (t % 4000 == 20) s.set(LedRequest::none());   // the cycle's off half, as ui-orig sends it
    const LedRgb out = statusLedFrame(s.effective(t, window), window, true);
    if (out == kBlue) lit_this_cycle = true;
  }
  if (lit_this_cycle) ++shown;
  EXPECT_EQ(10, shown);
  EXPECT_EQ(10u, s.flashesDeferred());
}

// ---- negative: what must never happen ---------------------------------------------------

TEST(Frame, LedOffIsDarkInEveryState) {
  for (bool window : {false, true}) {
    EXPECT_EQ(kLedDark, statusLedFrame(LedRequest::none(), window, false));
    for (LedRgb c : kColors) {
      EXPECT_EQ(kLedDark, statusLedFrame(LedRequest::steady(c), window, false));
    }
  }
}

TEST(Schedule, AFlashNeverStartsInsideTheWindow) {
  StatusLedSchedule s;
  s.set(LedRequest::flash(kRed, 20));
  for (uint32_t t = 0; t < 100; ++t) {
    EXPECT_EQ(LedKind::None, s.effective(t, true).kind) << "t=" << t;
  }
  EXPECT_EQ(0u, s.flashesStarted());
  EXPECT_FALSE(statusLedFlashMayStart(true));
}

TEST(Frame, TheTroughOfABreathNeverShowsGreen) {
  // A breathing level of zero is still a lit request.
  const LedRequest trough = LedRequest::steady(kLedDark);
  EXPECT_EQ(kLedDark, statusLedFrame(trough, true, true));
  EXPECT_EQ(kLedDark, statusLedFrame(trough, false, true));
  EXPECT_NE(kLedHeartbeatGreen, statusLedFrame(trough, true, true));
}

TEST(Schedule, AZeroLengthFlashIsNotAFlash) {
  StatusLedSchedule s;
  s.set(LedRequest::flash(kBlue, 0));
  EXPECT_EQ(LedKind::None, s.effective(0, false).kind);
  EXPECT_EQ(0u, s.flashesStarted());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
