// Host tests for the reset trace (#2263).
//
// WHY. The R8 GUI board reset eight times on battery and left nothing (#2165).
// The record that fixes that only matters if, on the next boot, a good record
// is reported, and a bad or missing one is never reported as good. These tests
// pin both directions. Every judge rule has a case that a regressed rule would
// get wrong.
//
// A "reset" here is: write some activity, then call resetTraceBoot() again
// with the next boot number, as the next boot does with the record retained
// memory kept.

#include <gtest/gtest.h>

#include <cstring>
#include <string>

#include "helpers/diagnostics/CrashLog.h"
#include "helpers/diagnostics/ResetTrace.h"

using namespace offband;

namespace {

std::string boot(uint32_t n, const char* reason = "INT_WDT", bool power_on = false) {
  char out[256];
  resetTraceBoot(n, reason, power_on, out, sizeof out);
  return std::string(out);
}

bool has(const std::string& s, const char* needle) { return s.find(needle) != std::string::npos; }

class ResetTrace : public ::testing::Test {
 protected:
  void SetUp() override {
    crashLogClear();
    std::memset(&resetTraceTestRecord(), 0, sizeof(ResetTraceRecord));
    resetTraceTestSetClock(0);
  }
};

}  // namespace

// ---------------------------------------------------------------------------
// The good path: the record survives and names what was running
// ---------------------------------------------------------------------------

TEST_F(ResetTrace, NamesTheActivityAndFileOpenAtTheReset) {
  boot(10, "POWERON", true);
  resetTraceTestSetClock(1000);
  resetTraceTick(1000);
  resetTraceSetBattery(3788);
  resetTraceTestSetClock(5000);
  ResetTraceSaved s = resetTraceEnter(Activity::FlashWrite, kRtFileContacts);
  resetTraceTick(7071);   // the last tick before the board died
  (void)s;                // never exited: the reset hit mid-write

  const std::string line = boot(11);
  EXPECT_TRUE(has(line, "[reset] reason=INT_WDT boot=11")) << line;
  EXPECT_TRUE(has(line, "prev_boot=10")) << line;
  EXPECT_TRUE(has(line, "up=7s")) << line;
  EXPECT_TRUE(has(line, "vbat=3788mV")) << line;
  EXPECT_TRUE(has(line, "c0=FLASH_WRITE(contacts)+2071ms")) << line;
}

TEST_F(ResetTrace, TheLineAlsoReachesTheRetainedCrashRing) {
  boot(1, "POWERON", true);
  boot(2);
  char ring[4096];
  bool wrapped = false;
  size_t wi = 0;
  const size_t n = crashLogTestReadRing(ring, sizeof ring, &wrapped, &wi);
  EXPECT_NE(std::string::npos, std::string(ring, n).find("[reset] reason=INT_WDT boot=2"))
      << "the line must land in CrashLog's ring, which the TF card and Settings > Debug read";
}

TEST_F(ResetTrace, NestedScopesRestoreTheOuterActivity) {
  boot(1, "POWERON", true);
  resetTraceTick(1);   // leaves BOOT
  {
    ResetTraceScope outer(Activity::LoopMesh);
    {
      ResetTraceScope inner(Activity::LoraTx, 7);
      EXPECT_EQ(uint8_t(Activity::LoraTx), resetTraceTestRecord().core[0].activity);
      EXPECT_EQ(7, resetTraceTestRecord().core[0].arg);
    }
    EXPECT_EQ(uint8_t(Activity::LoopMesh), resetTraceTestRecord().core[0].activity)
        << "leaving the inner scope must put the outer activity back";
    EXPECT_EQ(1, resetTraceTestRecord().core[0].depth);
  }
  EXPECT_EQ(uint8_t(Activity::Idle), resetTraceTestRecord().core[0].activity);
  EXPECT_EQ(0, resetTraceTestRecord().core[0].depth);
}

TEST_F(ResetTrace, TheFirstTickMovesIdleCoresOffBoot) {
  boot(1, "POWERON", true);
  EXPECT_EQ(uint8_t(Activity::Boot), resetTraceTestRecord().core[0].activity);
  resetTraceTick(500);
  EXPECT_EQ(uint8_t(Activity::Idle), resetTraceTestRecord().core[0].activity)
      << "once the loop runs, an unmarked core is idle, not still booting";
}

TEST_F(ResetTrace, AResetDuringSetupReadsAsBoot) {
  boot(4, "POWERON", true);   // no tick: the loop never ran
  const std::string line = boot(5);
  EXPECT_TRUE(has(line, "c0=BOOT")) << line;
}

TEST_F(ResetTrace, TheTaskWatchdogFlagIsReported) {
  boot(1, "POWERON", true);
  resetTraceSetFlag(kResetTraceFlagTaskWdt);
  EXPECT_TRUE(has(boot(2, "TASK_WDT"), "twdt=1"));
  EXPECT_TRUE(has(boot(3), "twdt=0")) << "a new boot starts with the flag clear";
}

// ---------------------------------------------------------------------------
// The judge never reports a bad record as good
// ---------------------------------------------------------------------------

TEST_F(ResetTrace, PowerOnReportsNoRecordWhateverMemoryHolds) {
  boot(1, "POWERON", true);
  ResetTraceScope s(Activity::SdWrite);   // a perfectly good record...
  const std::string line = boot(2, "POWERON", true);
  EXPECT_TRUE(has(line, "no record (power was off)")) << line;
  EXPECT_FALSE(has(line, "SD_WRITE")) << "power-on contents are noise and must not be reported";
}

TEST_F(ResetTrace, AnEmptyMemoryIsNoRecord) {
  // SetUp zeroed the record; nothing ran resetTraceBoot before this.
  const std::string line = boot(7);
  EXPECT_TRUE(has(line, "no record (retained memory held none)")) << line;
}

TEST_F(ResetTrace, AWrongCheckWordIsNoRecord) {
  boot(1, "POWERON", true);
  resetTraceTestRecord().check ^= 1;
  EXPECT_EQ(ResetTraceVerdict::NoRecord, resetTraceJudge(resetTraceTestRecord(), 2, false));
}

TEST_F(ResetTrace, AWrongMagicIsNoRecord) {
  boot(1, "POWERON", true);
  resetTraceTestRecord().magic = 0xDEADBEEF;
  EXPECT_EQ(ResetTraceVerdict::NoRecord, resetTraceJudge(resetTraceTestRecord(), 2, false));
}

TEST_F(ResetTrace, AnActivityOutOfRangeIsCorrupt) {
  boot(1, "POWERON", true);
  resetTraceTestRecord().core[0].activity = uint8_t(Activity::kCount);
  EXPECT_EQ(ResetTraceVerdict::Corrupt, resetTraceJudge(resetTraceTestRecord(), 2, false));
  EXPECT_TRUE(has(boot(2), "record corrupt"));
}

TEST_F(ResetTrace, ADepthOverTheCapIsCorrupt) {
  boot(1, "POWERON", true);
  resetTraceTestRecord().core[0].depth = kResetTraceMaxDepth + 1;
  EXPECT_EQ(ResetTraceVerdict::Corrupt, resetTraceJudge(resetTraceTestRecord(), 2, false));
}

TEST_F(ResetTrace, AFileArgOutOfRangeIsCorrupt) {
  boot(1, "POWERON", true);
  resetTraceTestRecord().core[0].activity = uint8_t(Activity::FlashWrite);
  resetTraceTestRecord().core[0].arg = kRtFileCount;
  EXPECT_EQ(ResetTraceVerdict::Corrupt, resetTraceJudge(resetTraceTestRecord(), 2, false));
}

TEST_F(ResetTrace, UnknownFlagBitsAreCorrupt) {
  boot(1, "POWERON", true);
  resetTraceTestRecord().flags = 0x80;
  EXPECT_EQ(ResetTraceVerdict::Corrupt, resetTraceJudge(resetTraceTestRecord(), 2, false));
}

TEST_F(ResetTrace, ZeroOrTooManyCoresIsCorrupt) {
  boot(1, "POWERON", true);
  resetTraceTestRecord().cores = 0;
  EXPECT_EQ(ResetTraceVerdict::Corrupt, resetTraceJudge(resetTraceTestRecord(), 2, false));
  resetTraceTestRecord().cores = kResetTraceMaxCores + 1;
  EXPECT_EQ(ResetTraceVerdict::Corrupt, resetTraceJudge(resetTraceTestRecord(), 2, false));
}

TEST_F(ResetTrace, ARecordFromAnOlderBootIsLabelledOlder) {
  boot(5, "POWERON", true);
  const std::string line = boot(9);   // boots 6-8 died before writing
  EXPECT_TRUE(has(line, "record from an older boot (written by 5, expected 8)")) << line;
}

TEST_F(ResetTrace, TheBootJustBeforeIsValidNotOlder) {
  boot(5, "POWERON", true);
  EXPECT_EQ(ResetTraceVerdict::Valid, resetTraceJudge(resetTraceTestRecord(), 6, false));
  EXPECT_EQ(ResetTraceVerdict::Older, resetTraceJudge(resetTraceTestRecord(), 7, false));
}

TEST_F(ResetTrace, NoBootCounterSaysTheOrderIsUnknown) {
  // Without a counter (nRF52 today) a record left by a boot that died before
  // an earlier one could be mistaken for the last boot's. The line must say
  // it can't tell, not present the record as certainly the last boot's.
  boot(0, "POWERON", true);
  const std::string line = boot(0, "WDT");
  EXPECT_TRUE(has(line, "boot=n/a")) << line;
  EXPECT_TRUE(has(line, "can't tell if an earlier boot died first")) << line;
  EXPECT_FALSE(has(line, "older boot")) << line;
}

TEST_F(ResetTrace, TheCounterCaseDoesNotCarryTheUnknownOrderNote) {
  boot(3, "POWERON", true);
  EXPECT_FALSE(has(boot(4), "can't tell")) << "with a counter the order is known";
}

TEST_F(ResetTrace, AMillisWrapBetweenStartAndTickStillGivesTheRightAge) {
  resetTraceTestSetClock(0xFFFFFF00u);
  boot(1, "POWERON", true);
  resetTraceTick(0xFFFFFF00u);
  resetTraceEnter(Activity::FlashWrite, kRtFileChannels);   // starts just before the wrap
  resetTraceTick(0x00000100u);                              // last tick just after it
  EXPECT_TRUE(has(boot(2), "c0=FLASH_WRITE(channels)+512ms")) << boot(3);
}

TEST_F(ResetTrace, TheMarkerWritesActivityDepthAndArgAsOneWord) {
  boot(1, "POWERON", true);
  resetTraceTick(1);
  resetTraceEnter(Activity::LoraTx, 0x1234);
  const ResetTraceCore& c = resetTraceTestRecord().core[0];
  ResetTraceCore expect;
  expect.activity = uint8_t(Activity::LoraTx);
  expect.depth = 1;
  expect.arg = 0x1234;
  EXPECT_EQ(expect.word, c.word) << "the three fields must sit in the one word the marker stores";
}

// ---------------------------------------------------------------------------
// Edges that must not crash or lie
// ---------------------------------------------------------------------------

TEST_F(ResetTrace, AnExitWithoutAnEnterIsHarmless) {
  boot(1, "POWERON", true);
  resetTraceTick(1);
  ResetTraceSaved bogus = {0xFF, 99, 99, 99};
  resetTraceExit(bogus);
  EXPECT_EQ(ResetTraceVerdict::Valid, resetTraceJudge(resetTraceTestRecord(), 2, false));
  EXPECT_EQ(uint8_t(Activity::Idle), resetTraceTestRecord().core[0].activity);
}

TEST_F(ResetTrace, DepthIsCappedSoARunawayNestStillJudgesValid) {
  boot(1, "POWERON", true);
  for (int i = 0; i < 20; i++) resetTraceEnter(Activity::BleNotify, 0);   // never exited
  EXPECT_EQ(kResetTraceMaxDepth, resetTraceTestRecord().core[0].depth);
  EXPECT_EQ(ResetTraceVerdict::Valid, resetTraceJudge(resetTraceTestRecord(), 2, false))
      << "a leak of scopes must not turn a real record into 'corrupt'";
}

TEST_F(ResetTrace, AStartAfterTheLastTickReadsAsUnderATick) {
  boot(1, "POWERON", true);
  resetTraceTick(100);
  resetTraceTestSetClock(150);
  resetTraceEnter(Activity::SdWrite, 0);   // after the last tick
  EXPECT_TRUE(has(boot(2), "c0=SD_WRITE+<tick")) << "never a negative or wrapped age";
}

TEST_F(ResetTrace, EveryActivityAndFileHasAName) {
  for (uint8_t a = 0; a < uint8_t(Activity::kCount); a++) {
    EXPECT_STRNE("?", resetTraceActivityName(a)) << int(a);
  }
  EXPECT_STREQ("?", resetTraceActivityName(uint8_t(Activity::kCount)));
  for (uint16_t f = 0; f < kRtFileCount; f++) EXPECT_STRNE("?", resetTraceFileName(f)) << f;
  EXPECT_STREQ("?", resetTraceFileName(kRtFileCount));
}

TEST_F(ResetTrace, FormatNeverOverrunsASmallBuffer) {
  boot(1, "POWERON", true);
  char tiny[24];
  std::memset(tiny, 'Z', sizeof tiny);
  const size_t n = resetTraceFormat(tiny, sizeof tiny, resetTraceTestRecord(), ResetTraceVerdict::Valid,
                                    "INT_WDT", 2);
  EXPECT_LT(n, sizeof tiny);
  EXPECT_EQ('\0', tiny[n]);
  EXPECT_EQ(0u, resetTraceFormat(nullptr, 10, resetTraceTestRecord(), ResetTraceVerdict::Valid, "x", 2));
}

// #2310: the WR8 on 2026-11-27 browned out, SafeBoot held it for one sleep, and the
// boot after said "Wake from deep sleep". The reason a hold carries must be marked
// as carried, and a boot that was never held must not grow the field.
TEST_F(ResetTrace, AHeldBootSaysHowManySafeBootSleepsCameBetween) {
  boot(1, "POWERON", true);
  char out[256];
  resetTraceBoot(2, "BROWNOUT", false, out, sizeof out, 1);
  const std::string line(out);
  EXPECT_TRUE(has(line, "[reset] reason=BROWNOUT boot=2 safeboot_sleeps=1 prev_boot=1")) << line;
}

TEST_F(ResetTrace, ABootThatWasNotHeldHasNoSafeBootField) {
  boot(1, "POWERON", true);
  const std::string line = boot(2, "BROWNOUT");
  EXPECT_FALSE(has(line, "safeboot_sleeps")) << line;
}

TEST_F(ResetTrace, TheSleepCountShowsEvenWhenThereIsNoRecord) {
  // The hold is a fact about this boot, whatever the record says about the last one.
  char out[256];
  resetTraceBoot(5, "INT_WDT", false, out, sizeof out, 3);
  EXPECT_TRUE(has(out, "safeboot_sleeps=3")) << out;
}

TEST_F(ResetTrace, AResetDuringATransmitSaysSoWithItsAge) {
  boot(1, "POWERON", true);
  resetTraceTestSetClock(1000);
  resetTraceLoraTx(true);
  resetTraceTick(1340);
  EXPECT_TRUE(has(boot(2, "BROWNOUT"), "tx=on+340ms"));
}

TEST_F(ResetTrace, AFinishedTransmitReadsOff) {
  boot(1, "POWERON", true);
  resetTraceLoraTx(true);
  resetTraceLoraTx(false);
  const std::string line = boot(2);
  EXPECT_TRUE(has(line, "tx=off")) << line;
  EXPECT_FALSE(has(line, "tx=on")) << line;
}

TEST_F(ResetTrace, AnOpenTransmitIsValidNotCorruption) {
  boot(1, "POWERON", true);
  resetTraceLoraTx(true);
  EXPECT_EQ(ResetTraceVerdict::Valid, resetTraceJudge(resetTraceTestRecord(), 2, false));
}

TEST_F(ResetTrace, TxOrContactsBytesOutOfRangeAreCorrupt) {
  boot(1, "POWERON", true);
  resetTraceTestRecord().tx_on = 2;
  EXPECT_EQ(ResetTraceVerdict::Corrupt, resetTraceJudge(resetTraceTestRecord(), 2, false));
  boot(3, "POWERON", true);
  resetTraceTestRecord().contacts_open = 7;
  EXPECT_EQ(ResetTraceVerdict::Corrupt, resetTraceJudge(resetTraceTestRecord(), 4, false));
}

TEST_F(ResetTrace, AResetBetweenContactSlicesSaysTheSaveWasOpen) {
  boot(1, "POWERON", true);
  resetTraceContactsSave(true);   // begin; then the loop runs other stages
  resetTraceEnter(Activity::LoopUi, 0);
  const std::string line = boot(2);
  EXPECT_TRUE(has(line, "open=contacts-save")) << line;
  EXPECT_TRUE(has(line, "c0=LOOP_UI")) << line;
}

TEST_F(ResetTrace, AFinishedContactsSaveIsNotReportedOpen) {
  boot(1, "POWERON", true);
  resetTraceContactsSave(true);
  resetTraceContactsSave(false);
  EXPECT_FALSE(has(boot(2), "open=contacts-save"));
}

TEST_F(ResetTrace, ThePanicFlagSaysWhetherThePanicPathRan) {
  // After an interrupt watchdog, panic_ran=0 is the evidence that the panic
  // code never ran -- the wedged-flash case on #2165.
  boot(1, "POWERON", true);
  EXPECT_TRUE(has(boot(2), "panic_ran=0"));
  resetTraceSetFlagFromIsr(kResetTraceFlagPanic);   // what the panic wrapper calls
  EXPECT_TRUE(has(boot(3, "PANIC"), "panic_ran=1"));
  EXPECT_EQ(ResetTraceVerdict::Valid, resetTraceJudge(resetTraceTestRecord(), 4, false));
}

TEST_F(ResetTrace, AnUnmarkedCoreSaysUnmarkedNotIdle) {
  boot(1, "POWERON", true);
  resetTraceTick(10);
  const std::string line = boot(2);
  EXPECT_TRUE(has(line, "c0=UNMARKED")) << line;
  EXPECT_FALSE(has(line, "IDLE")) << "no marked step open is not the same as idle";
}

TEST_F(ResetTrace, TheBootLineIsKeptForSettings) {
  boot(1, "POWERON", true);
  EXPECT_TRUE(has(resetTraceBootLine(), "[reset] reason=POWERON boot=1"));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
