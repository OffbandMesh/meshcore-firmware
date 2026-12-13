// Host tests for the forced-crash sequence (#2268).
//
// The sequence resets a bench board on purpose, once per kind of reset, and
// checks on the next boot that it got the reset it asked for. Its decision is
// the risky part: a wrong step means the board loops forever on one crash,
// silently skips one, or never stops. These pin it.

#include <gtest/gtest.h>

#include "helpers/diagnostics/ForcedCrash.h"

using namespace offband;

namespace {
ForcedCrashState st(uint8_t step, uint8_t attempted) { return ForcedCrashState{step, attempted}; }
constexpr uint32_t kLater = kForcedCrashDelayMs + 1000;
}  // namespace

// #2355, WR8 2026-12-13 on Arduino 3: step 4 was skipped and the sequence
// stopped there, because a skip ended the boot's turn with nothing left to
// reset the board. A skip has to run straight on to the next step.
TEST(ForcedCrash, SkippedStepsRunStraightOnToTheNext) {
  ForcedCrashState s = st(3, 0);
  uint8_t skipped = 0;
  EXPECT_EQ(ForcedCrashAction::Done, forcedCrashSkip(s, kLater, /*walks=*/false, /*twdt_on=*/true, &skipped))
      << "steps 4 and 5 skipped must end the sequence, not stall it";
  EXPECT_EQ(5, s.step);
  EXPECT_EQ(0b11000, skipped);
}

TEST(ForcedCrash, NothingIsSkippedWhenEveryStepCanRun) {
  ForcedCrashState s = st(3, 0);
  uint8_t skipped = 0;
  EXPECT_EQ(ForcedCrashAction::BadSp, forcedCrashSkip(s, kLater, true, true, &skipped));
  EXPECT_EQ(3, s.step);
  EXPECT_EQ(0, skipped);
}

TEST(ForcedCrash, AnUnwatchedLoopSkipsOnlyTheTaskWatchdogStep) {
  ForcedCrashState s = st(1, 0);
  uint8_t skipped = 0;
  EXPECT_EQ(ForcedCrashAction::Panic, forcedCrashSkip(s, kLater, true, /*twdt_on=*/false, &skipped));
  EXPECT_EQ(2, s.step);
  EXPECT_EQ(0b00010, skipped);
}

// #2355, WR8 2026-12-13: on Arduino 3 step 3 passed on the reset kind alone,
// the record unchecked, because the check keyed on the record walking frames.
TEST(ForcedCrash, EveryPanicStepChecksAKeptRecord) {
  EXPECT_TRUE(forcedCrashChecksRecord(3, true)) << "Arduino 3 keeps a record; step 3 must check it";
  EXPECT_TRUE(forcedCrashChecksRecord(4, true));
  EXPECT_TRUE(forcedCrashChecksRecord(5, true));
  EXPECT_FALSE(forcedCrashChecksRecord(3, false)) << "no record kept (RISC-V): nothing to check";
  EXPECT_FALSE(forcedCrashChecksRecord(1, true)) << "a watchdog step has no record rule";
  EXPECT_FALSE(forcedCrashChecksRecord(2, true));
}

TEST(ForcedCrash, WaitsForTheDelayBeforeActing) {
  EXPECT_EQ(ForcedCrashAction::Wait, forcedCrashDecide(true, st(0, 0), kForcedCrashDelayMs - 1, false));
  EXPECT_EQ(ForcedCrashAction::IntWdt, forcedCrashDecide(true, st(0, 0), kForcedCrashDelayMs, false));
}

TEST(ForcedCrash, StepsAreAttemptedInOrder) {
  EXPECT_EQ(ForcedCrashAction::IntWdt, forcedCrashDecide(true, st(0, 0), kLater, false));
  EXPECT_EQ(ForcedCrashAction::TaskWdt, forcedCrashDecide(true, st(1, 0), kLater, false));
  EXPECT_EQ(ForcedCrashAction::Panic, forcedCrashDecide(true, st(2, 0), kLater, false));
  EXPECT_EQ(ForcedCrashAction::BadSp, forcedCrashDecide(true, st(3, 0), kLater, false));
  EXPECT_EQ(ForcedCrashAction::BadSpNested, forcedCrashDecide(true, st(4, 0), kLater, false));
  EXPECT_EQ(ForcedCrashAction::Done, forcedCrashDecide(true, st(5, 0), kLater, false));
}

// #2355: steps 3-5 pass only when the record names the deliberate fault.
TEST(ForcedCrash, CleanPanicRecordMustWalkToTheEnd) {
  EXPECT_TRUE(forcedCrashRecordOk(3, true, false, true, true));
  EXPECT_FALSE(forcedCrashRecordOk(3, true, true, true, true)) << "a clean stack reported CORRUPTED";
  EXPECT_FALSE(forcedCrashRecordOk(3, true, false, false, true)) << "the record names something else";
  EXPECT_FALSE(forcedCrashRecordOk(3, false, false, true, true)) << "no record at all";
}

TEST(ForcedCrash, BadStackRecordMustSayCorrupted) {
  EXPECT_TRUE(forcedCrashRecordOk(4, true, true, true, true));
  EXPECT_FALSE(forcedCrashRecordOk(4, true, false, true, true)) << "the bad sp was walked as if sane";
  EXPECT_FALSE(forcedCrashRecordOk(4, true, true, false, true));
  EXPECT_FALSE(forcedCrashRecordOk(4, false, true, true, true));
}

TEST(ForcedCrash, NestedFaultMustLeaveTheFirstRecord) {
  EXPECT_TRUE(forcedCrashRecordOk(5, true, true, true, true));
  EXPECT_FALSE(forcedCrashRecordOk(5, true, false, true, true))
      << "the walk faulted but the record says the stack was clean";
  EXPECT_FALSE(forcedCrashRecordOk(5, true, false, false, true))
      << "the record names the walk, as on the WR8: the guard failed";
  EXPECT_FALSE(forcedCrashRecordOk(5, false, false, true, true));
}

// #2355, WR8 bench 2026-12-02: step 5 printed "reason=" empty and still
// passed, because the walk faulted before the reason was copied. Every panic
// step now needs the reason.
TEST(ForcedCrash, PanicRecordMustKeepItsReason) {
  EXPECT_FALSE(forcedCrashRecordOk(3, true, false, true, false)) << "a clean panic lost its reason";
  EXPECT_FALSE(forcedCrashRecordOk(4, true, true, true, false)) << "a refused walk lost the reason";
  EXPECT_FALSE(forcedCrashRecordOk(5, true, true, true, false))
      << "the walk faulted and the reason went with it, as on the WR8";
}

TEST(ForcedCrash, WatchdogStepsHaveNoRecordRule) {
  EXPECT_TRUE(forcedCrashRecordOk(1, false, false, false, false));
  EXPECT_TRUE(forcedCrashRecordOk(2, false, false, false, false));
}

TEST(ForcedCrash, AnAttemptedStepIsReportedBeforeAnythingElse) {
  // The previous boot tried step 1. This boot must say what reset it got
  // before trying step 2 -- otherwise a step that didn't work is invisible.
  for (uint8_t s = 0; s < kForcedCrashSteps; s++) {
    EXPECT_EQ(ForcedCrashAction::Report, forcedCrashDecide(true, st(s, 1), kLater, false)) << int(s);
  }
}

TEST(ForcedCrash, ReportWaitsForTheDelayToo) {
  EXPECT_EQ(ForcedCrashAction::Wait, forcedCrashDecide(true, st(0, 1), 100, false))
      << "the report goes out once the log and the rig are up, not in the first millisecond";
}

TEST(ForcedCrash, StopsAfterTheLastStep) {
  EXPECT_EQ(ForcedCrashAction::Done, forcedCrashDecide(true, st(kForcedCrashSteps, 0), kLater, false));
  EXPECT_NE(ForcedCrashAction::Panic, forcedCrashDecide(true, st(kForcedCrashSteps, 0), kLater, false))
      << "a finished sequence never crashes again";
}

TEST(ForcedCrash, InvalidStateStartsAtTheFirstStepWithNothingToReport) {
  // Power-on: RTC memory holds noise, including "attempted" bits and steps
  // past the end. Neither may be believed.
  EXPECT_EQ(ForcedCrashAction::IntWdt, forcedCrashDecide(false, st(2, 1), kLater, false));
  EXPECT_EQ(ForcedCrashAction::IntWdt, forcedCrashDecide(false, st(200, 0), kLater, false));
}

TEST(ForcedCrash, ActsOncePerBoot) {
  EXPECT_EQ(ForcedCrashAction::Wait, forcedCrashDecide(true, st(0, 0), kLater, true));
  EXPECT_EQ(ForcedCrashAction::Wait, forcedCrashDecide(true, st(kForcedCrashSteps, 0), kLater, true))
      << "the completion line prints once, not every loop pass";
}

TEST(ForcedCrash, EachStepExpectsItsOwnResetKind) {
  EXPECT_EQ(ForcedResetKind::IntWdt, forcedCrashExpected(1));
  EXPECT_EQ(ForcedResetKind::TaskWdt, forcedCrashExpected(2));
  EXPECT_EQ(ForcedResetKind::Panic, forcedCrashExpected(3));
  EXPECT_EQ(ForcedResetKind::Panic, forcedCrashExpected(4));
  EXPECT_EQ(ForcedResetKind::Panic, forcedCrashExpected(5));
  EXPECT_EQ(ForcedResetKind::Other, forcedCrashExpected(0));
  EXPECT_EQ(ForcedResetKind::Other, forcedCrashExpected(6));
}

TEST(ForcedCrash, EveryStepAndKindHasAName) {
  for (uint8_t n = 1; n <= kForcedCrashSteps; n++) EXPECT_STRNE("?", forcedCrashStepName(n)) << int(n);
  EXPECT_STREQ("?", forcedCrashStepName(0));
  EXPECT_STREQ("INT_WDT", forcedResetKindName(ForcedResetKind::IntWdt));
  EXPECT_STREQ("OTHER", forcedResetKindName(ForcedResetKind::Other));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
