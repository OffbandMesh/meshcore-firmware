// Native tests for GPS Off / On / Power save with backoff (#1554).
//
// This machine decides when a radio that draws 66-77 mA is powered, on a badge that will
// spend a conference weekend indoors where it cannot get a fix at all (#1553). Every rule
// below is a rule about whether that badge survives the weekend, which is why they are
// tested here and not discovered on hardware.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <helpers/GpsPowerMode.h>

using namespace offband;

namespace {

// Runs the machine forward. `fix_after_ms` is how long an attempt takes to succeed once
// GPS is powered; UINT32_MAX never fixes, which is the indoor case.
struct Sim {
  uint32_t ms = 0;
  int attempts = 0, fixes = 0, failures = 0;
  uint32_t powered_ms = 0;          // total time GPS was on
  std::vector<uint32_t> waits;      // each wait as it began

  int extensions = 0;

  // `acquiring_after_ms` is how long into an attempt the module starts showing it is
  // acquiring (#2628): the machine's `acquiring` input. UINT32_MAX never does, which is every test
  // written before the extension existed.
  void go(GpsPowerMachine& m, uint32_t fix_after_ms, uint32_t limit_ms,
          uint32_t step_ms = 1000, uint32_t acquiring_after_ms = UINT32_MAX) {
    uint32_t attempt_began = 0;
    bool was_on = false;
    bool fix = false;
    bool acquiring = false;
    while (ms < limit_ms) {
      const GpsPowerAction a = m.tick(ms, fix, acquiring);
      if (a.attempt_started) { attempts++; attempt_began = ms; }
      if (a.fix_acquired) fixes++;
      if (a.attempt_failed) failures++;
      if (a.attempt_extended) extensions++;
      if (a.next_wait_ms) {
        if (waits.empty() || waits.back() != a.next_wait_ms || a.fix_acquired ||
            a.attempt_failed) {
          waits.push_back(a.next_wait_ms);
        }
      }
      if (a.gps_on) powered_ms += step_ms;
      if (a.gps_on && !was_on) attempt_began = ms;
      was_on = a.gps_on;
      fix = a.gps_on && fix_after_ms != UINT32_MAX && (ms - attempt_began) >= fix_after_ms;
      acquiring = a.gps_on && acquiring_after_ms != UINT32_MAX &&
                 (ms - attempt_began) >= acquiring_after_ms;
      ms += step_ms;
    }
  }
};

constexpr uint32_t kHour = 3600000u;

}  // namespace

// ---- Off and On are unconditional ------------------------------------------------------

TEST(GpsPowerMode, OffNeverPowersTheRadio) {
  GpsPowerMachine m;
  m.setMode(GpsMode::Off, 0);
  for (uint32_t t = 0; t < 12 * kHour; t += 60000) {
    const GpsPowerAction a = m.tick(t, false);
    ASSERT_FALSE(a.gps_on) << "powered at t=" << t;
    ASSERT_EQ(GpsActivity::Off, a.activity);
  }
}

// On is today's behaviour and must be bit-for-bit unchanged: powered, always, and a fix
// arriving or not changes nothing.
TEST(GpsPowerMode, OnStaysPoweredWhateverHappens) {
  GpsPowerMachine m;
  m.setMode(GpsMode::On, 0);
  for (uint32_t t = 0; t < 12 * kHour; t += 60000) {
    const GpsPowerAction a = m.tick(t, t % 2 == 0);
    ASSERT_TRUE(a.gps_on) << "unpowered at t=" << t;
    ASSERT_EQ(GpsActivity::On, a.activity);
  }
}

// ---- Power save, with sky --------------------------------------------------------------

// A badge that can fix settles into the plain interval and never backs off.
TEST(GpsPowerMode, WithSkyItSettlesIntoTheIntervalAndNeverBacksOff) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim r;
  r.go(m, 20000, 12 * kHour);

  EXPECT_EQ(0, r.failures) << "a badge that fixes must never back off";
  EXPECT_EQ(0, m.failures());
  // 12 hours at an hourly interval: the boot attempt plus roughly one an hour.
  EXPECT_GE(r.fixes, 11);
  EXPECT_LE(r.fixes, 13);
  for (uint32_t w : r.waits) {
    EXPECT_EQ(kGpsIntervalMs, w) << "the wait grew even though nothing failed";
  }
}

// The point of the whole feature, stated as a number. Idle is 13.7 mA and searching is
// ~70 mA (#1553), so what matters is the fraction of time powered.
TEST(GpsPowerMode, WithSkyTheRadioIsPoweredUnderOnePercentOfTheTime) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim r;
  r.go(m, 20000, 24 * kHour);

  const double duty = (double)r.powered_ms / (24.0 * kHour);
  EXPECT_LT(duty, 0.01) << "powered " << duty * 100 << "% of the day";
}

// ---- Power save, indoors: the conference case -----------------------------------------

// Nothing ever fixes. The wait has to grow and then stop growing, and the badge has to
// stop grinding. Without backoff this is ~48 attempts a weekend at ~1.4 mAh each.
TEST(GpsPowerMode, IndoorsTheWaitDoublesToTheCapAndStaysThere) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim r;
  r.go(m, UINT32_MAX, 72 * kHour);

  ASSERT_GE(r.waits.size(), (size_t)6);
  // Nothing ever succeeds here, so the first wait recorded is the one after failure #1 --
  // and it is the plain interval, because one missed fix is not a pattern and a transient
  // miss should cost no more than a success does. Doubling runs from failure #2:
  // 1x, 2x, 4x, 8x, then pinned at the cap.
  EXPECT_EQ(1 * kHour, r.waits[0]) << "the first failure was treated as a pattern";
  EXPECT_EQ(2 * kHour, r.waits[1]);
  EXPECT_EQ(4 * kHour, r.waits[2]);
  EXPECT_EQ(8 * kHour, r.waits[3]);
  for (size_t i = 4; i < r.waits.size(); i++) {
    EXPECT_EQ(8 * kHour, r.waits[i]) << "wait " << i << " is not pinned at the cap";
  }
}

// The number that decides whether a con badge lasts: how many futile attempts over a
// 48-hour weekend. Hourly retries would be ~48.
TEST(GpsPowerMode, IndoorsAWeekendCostsUnderADozenAttempts) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim r;
  r.go(m, UINT32_MAX, 48 * kHour);

  EXPECT_LE(r.attempts, 12) << "backoff is not reducing the attempt count";
  EXPECT_EQ(r.attempts, r.failures) << "an attempt neither fixed nor failed";
  // And the radio is barely on: each attempt is one 90 s timeout.
  const double duty = (double)r.powered_ms / (48.0 * kHour);
  EXPECT_LT(duty, 0.01) << "powered " << duty * 100 << "% of the weekend";
}

// Walking outside has to bring it back immediately -- no reboot, no trip to Settings.
// This is the rule that makes backoff acceptable rather than a trap.
TEST(GpsPowerMode, OneSuccessResetsTheBackoffCompletely) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim indoors;
  indoors.go(m, UINT32_MAX, 30 * kHour);
  ASSERT_GT(m.failures(), 0u) << "it never backed off, so there is nothing to reset";

  // Now it can fix. The next attempt succeeds and the wait must be back to the interval.
  Sim outside;
  outside.ms = indoors.ms;
  outside.go(m, 20000, indoors.ms + 12 * kHour);

  EXPECT_EQ(0, (int)m.failures()) << "a success did not clear the failure count";
  ASSERT_FALSE(outside.waits.empty());
  EXPECT_EQ(kGpsIntervalMs, outside.waits.back())
      << "still waiting a backed-off interval after a fix";
}

// ---- what the screen is told (#1557) ---------------------------------------------------

// Sleeping and BackedOff are different states and must not be conflated: one is normal,
// the other is "I have given up for now", which is what a con attendee needs to see.
TEST(GpsPowerMode, SleepingAndBackedOffAreDistinguishable) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);

  // A success, then the wait: Sleeping.
  uint32_t t = 0;
  bool seen_sleeping = false, seen_backed_off = false, seen_searching = false;
  for (; t < 2 * kHour; t += 1000) {
    const GpsPowerAction a = m.tick(t, t < 30000);   // fixes almost at once, then not
    if (a.activity == GpsActivity::Sleeping) seen_sleeping = true;
    if (a.activity == GpsActivity::Searching) seen_searching = true;
  }
  EXPECT_TRUE(seen_searching);
  EXPECT_TRUE(seen_sleeping);

  // Now starve it and watch for BackedOff.
  for (; t < 30 * kHour; t += 1000) {
    const GpsPowerAction a = m.tick(t, false);
    if (a.activity == GpsActivity::BackedOff) seen_backed_off = true;
  }
  EXPECT_TRUE(seen_backed_off) << "the screen can never say it has given up";
}

// Searching is reported only while the radio is actually on. A screen that says
// "searching" with the radio down is lying about where the battery is going.
TEST(GpsPowerMode, SearchingIsReportedOnlyWhilePowered) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  for (uint32_t t = 0; t < 30 * kHour; t += 1000) {
    const GpsPowerAction a = m.tick(t, false);
    if (a.activity == GpsActivity::Searching) ASSERT_TRUE(a.gps_on) << "at t=" << t;
    if (a.activity == GpsActivity::Sleeping || a.activity == GpsActivity::BackedOff) {
      ASSERT_FALSE(a.gps_on) << "at t=" << t;
    }
  }
}

// ---- boot, mode changes, and the stored byte -------------------------------------------

// The clock is what GPS is for on this badge, so Power save attempts at once rather than
// sitting dark for the first hour.
TEST(GpsPowerMode, PowerSaveAttemptsImmediatelyOnEntry) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  const GpsPowerAction a = m.tick(0, false);
  EXPECT_TRUE(a.gps_on);
  EXPECT_EQ(GpsActivity::Searching, a.activity);
}

TEST(GpsPowerMode, AModeChangeMidAttemptTakesEffectAtOnce) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  ASSERT_TRUE(m.tick(1000, false).gps_on);

  m.setMode(GpsMode::Off, 2000);
  EXPECT_FALSE(m.tick(2000, false).gps_on) << "Off did not cut power immediately";

  m.setMode(GpsMode::On, 3000);
  EXPECT_TRUE(m.tick(3000, false).gps_on) << "On did not power up immediately";

  // And returning to Power save starts a fresh attempt with no inherited failures.
  m.setMode(GpsMode::PowerSave, 4000);
  const GpsPowerAction a = m.tick(4000, false);
  EXPECT_TRUE(a.gps_on);
  EXPECT_EQ(0, (int)m.failures()) << "failures carried across a mode change";
}

// An unrecognised byte is a pref from a build that knew more modes. It falls back to On --
// what this firmware did before Power save existed. Never to Power save, which would be a
// badge that mysteriously stops holding a fix; never to Off, because silence is a choice
// someone makes, the same argument #1522 made for tune ids.
TEST(GpsPowerMode, AnUnknownStoredModeFallsBackToOn) {
  EXPECT_EQ(GpsMode::Off, gpsModeFromStored(0));
  EXPECT_EQ(GpsMode::On, gpsModeFromStored(1));
  EXPECT_EQ(GpsMode::PowerSave, gpsModeFromStored(2));
  for (int b : {3, 4, 17, 99, 254, 255}) {
    EXPECT_EQ(GpsMode::On, gpsModeFromStored((uint8_t)b)) << "stored " << b;
    EXPECT_NE(GpsMode::PowerSave, gpsModeFromStored((uint8_t)b)) << "stored " << b;
    EXPECT_FALSE(isValidGpsMode((uint8_t)b)) << "stored " << b;
  }
}

// ---- the two attempt timeouts (review's critical finding) ------------------------------

// The trap this exists for: a 90 s timeout tuned on #1553's SHORT power-offs (16 s after
// 30 s off, 69 s after 5 min) would fail a genuine cold start after the hour-long sleep
// the machine actually uses -- and back the badge off WHILE IT IS OUTSIDE, which breaks
// the one promise backoff rests on.
TEST(GpsAttemptTimeout, AnOutdoorColdStartSlowerThanTheProbeTimeoutStillSucceeds) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim r;
  // 150 s to fix: slower than the 90 s probe timeout, well inside the 180 s first attempt.
  r.go(m, 150000, 12 * kHour);

  EXPECT_GT(r.fixes, 0) << "an outdoor cold start was timed out as if it were indoors";
  EXPECT_EQ(0, r.failures) << "a badge with sky was pushed into backoff";
  EXPECT_EQ(0, (int)m.failures());
}

TEST(GpsAttemptTimeout, TheFirstAttemptIsGenerousAndLaterProbesAreCheap) {
  GpsPowerConfig cfg;
  EXPECT_EQ(kGpsFirstAttemptTimeoutMs, gpsAttemptTimeoutMs(cfg, 0));
  EXPECT_GT(gpsAttemptTimeoutMs(cfg, 0), gpsAttemptTimeoutMs(cfg, 1))
      << "a probe must cost less than a serious attempt";
  for (int f : {1, 2, 5, 255}) {
    EXPECT_EQ(kGpsProbeAttemptTimeoutMs, gpsAttemptTimeoutMs(cfg, (uint8_t)f));
  }
}

// And a success has to restore the generous timeout, or a badge that recovers once is
// permanently stuck with probe-length attempts.
TEST(GpsAttemptTimeout, ASuccessRestoresTheGenerousTimeout) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim indoors;
  indoors.go(m, UINT32_MAX, 30 * kHour);
  ASSERT_GT(m.failures(), 0u);
  EXPECT_EQ(kGpsProbeAttemptTimeoutMs, gpsAttemptTimeoutMs(GpsPowerConfig(), m.failures()));

  // Outside, where acquisition takes 150 s -- longer than a probe allows. It has to get
  // there via one probe-length attempt that fails, then... it never would. So the rule
  // that matters is: once ANY fix lands, the generous timeout is back.
  Sim outside;
  outside.ms = indoors.ms;
  outside.go(m, 60000, indoors.ms + 12 * kHour);   // 60 s: inside even a probe
  ASSERT_EQ(0, (int)m.failures()) << "no fix landed, so the premise of this test is gone";
  EXPECT_EQ(kGpsFirstAttemptTimeoutMs, gpsAttemptTimeoutMs(GpsPowerConfig(), m.failures()));
}

// ---- a try long enough for a board that cold-starts on every wake (#2627) --------------
//
// On the T-Deck Pro, cutting GPS_EN takes the module's backup domain with it, so every
// wake is a cold start: 127 s and 132 s to time, or nothing (#2364, 2026-12-01). With the
// 90 s probe window, one miss means every later try ends before a cold start can finish.
// Two rules fix it, both off unless a board turns them on.

namespace {

// The values the T-Deck Pro sets (variants/lilygo_tdeck_pro/platformio.ini).
GpsPowerConfig coldWakeCfg() {
  GpsPowerConfig cfg;
  cfg.probe_attempt_timeout_ms = 180000;
  cfg.progress_cap_ms = 300000;
  return cfg;
}

// Drives one attempt from its start with a fixed `acquiring`, never fixing, and returns
// how long it ran before failing (or UINT32_MAX if it never failed within `limit`).
uint32_t attemptLength(GpsPowerMachine& m, uint32_t start, bool acquiring,
                       int* extensions = nullptr, uint32_t limit = 3600000) {
  for (uint32_t t = start; t < start + limit; t += 1000) {
    const GpsPowerAction a = m.tick(t, false, acquiring);
    if (a.attempt_extended && extensions) (*extensions)++;
    if (a.attempt_failed) return t - start;
  }
  return UINT32_MAX;
}

}  // namespace

// The defaults are what every board other than the T-Deck Pro builds with, so they have
// to be today's numbers exactly.
TEST(GpsColdWake, TheDefaultsAreTodaysNumbers) {
  EXPECT_EQ(90000u, kGpsProbeAttemptTimeoutMs);
  EXPECT_EQ(0u, kGpsProgressCapMs);
  const GpsPowerConfig cfg;
  EXPECT_EQ(90000u, cfg.probe_attempt_timeout_ms);
  EXPECT_EQ(0u, cfg.progress_cap_ms);
  // And a config built from the stored interval keeps them.
  const GpsPowerConfig fromPrefs = gpsConfigFromPrefs(600);
  EXPECT_EQ(90000u, fromPrefs.probe_attempt_timeout_ms);
  EXPECT_EQ(0u, fromPrefs.progress_cap_ms);
}

TEST(GpsColdWake, ByDefaultAcquiringDoesNotExtendATry) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  int ext = 0;
  EXPECT_EQ(kGpsFirstAttemptTimeoutMs, attemptLength(m, 0, true, &ext))
      << "a board that never set a cap had its try extended";
  EXPECT_EQ(0, ext);
}

TEST(GpsColdWake, ASetRetryWindowIsUsedAfterAMiss) {
  const GpsPowerConfig cfg = coldWakeCfg();
  EXPECT_EQ(180000u, gpsAttemptTimeoutMs(cfg, 1));
  EXPECT_EQ(180000u, gpsAttemptTimeoutMs(cfg, 200));

  GpsPowerMachine m(cfg);
  m.setMode(GpsMode::PowerSave, 0);
  const uint32_t first = attemptLength(m, 0, false);
  ASSERT_EQ(180000u, first);
  // The wait after one miss is the plain interval, then the next try starts.
  const uint32_t next = first + kGpsIntervalMs;
  EXPECT_EQ(180000u, attemptLength(m, next, false))
      << "the retry after a miss did not get the board's own window";
}

TEST(GpsColdWake, AcquiringAtTheWindowsEndRunsTheTryToTheCap) {
  GpsPowerMachine m(coldWakeCfg());
  m.setMode(GpsMode::PowerSave, 0);
  int ext = 0;
  EXPECT_EQ(300000u, attemptLength(m, 0, true, &ext));
  EXPECT_EQ(1, ext) << "the extension must be reported exactly once, when it starts";
}

TEST(GpsColdWake, AFixDuringTheExtensionSucceedsWithNoFailureCounted) {
  GpsPowerMachine m(coldWakeCfg());
  m.setMode(GpsMode::PowerSave, 0);
  Sim r;
  // Time from the module at 120 s, a fix at 250 s: past the 180 s window, inside the cap.
  r.go(m, 250000, 6 * kHour, 1000, 120000);
  EXPECT_GT(r.fixes, 0);
  EXPECT_EQ(0, r.failures);
  EXPECT_GT(r.extensions, 0);
  EXPECT_EQ(0, (int)m.failures());
}

TEST(GpsColdWake, NothingAcquiredAtTheWindowsEndFailsAtTheWindow) {
  GpsPowerMachine m(coldWakeCfg());
  m.setMode(GpsMode::PowerSave, 0);
  int ext = 0;
  EXPECT_EQ(180000u, attemptLength(m, 0, false, &ext))
      << "an indoor try with nothing in view was kept powered past its window";
  EXPECT_EQ(0, ext);
}

TEST(GpsColdWake, ACapAtOrBelowTheWindowNeverExtends) {
  for (uint32_t cap : {180000u, 100000u, 1u}) {
    GpsPowerConfig cfg = coldWakeCfg();
    cfg.progress_cap_ms = cap;
    GpsPowerMachine m(cfg);
    m.setMode(GpsMode::PowerSave, 0);
    int ext = 0;
    EXPECT_EQ(180000u, attemptLength(m, 0, true, &ext)) << "cap " << cap;
    EXPECT_EQ(0, ext) << "cap " << cap;
  }
}

// Decided once, at the window's end. The satellite count flickers between sentences
// (12-25: fix=0 sats=3, then 4), and a rule that re-checked it every tick would end the
// try on one empty reading.
TEST(GpsColdWake, TheExtensionIsDecidedOnceAtTheWindowsEnd) {
  GpsPowerMachine m(coldWakeCfg());
  m.setMode(GpsMode::PowerSave, 0);
  int ext = 0;
  uint32_t failed_at = UINT32_MAX;
  for (uint32_t t = 0; t < 400000; t += 1000) {
    const bool acquiring = t == 180000;   // seen at the window's end, then never again
    const GpsPowerAction a = m.tick(t, false, acquiring);
    if (a.attempt_extended) ext++;
    if (a.attempt_failed) { failed_at = t; break; }
  }
  EXPECT_EQ(1, ext);
  EXPECT_EQ(300000u, failed_at);
}

// Acquiring that only shows up after the window has ended is too late: the try already
// failed on the window's tick (review, #2627).
TEST(GpsColdWake, AcquiringAfterTheWindowEndedIsTooLate) {
  GpsPowerMachine m(coldWakeCfg());
  m.setMode(GpsMode::PowerSave, 0);
  int ext = 0;
  uint32_t failed_at = UINT32_MAX;
  for (uint32_t t = 0; t < 400000; t += 1000) {
    const GpsPowerAction a = m.tick(t, false, t >= 181000);
    if (a.attempt_extended) ext++;
    if (a.attempt_failed) { failed_at = t; break; }
  }
  EXPECT_EQ(0, ext);
  EXPECT_EQ(180000u, failed_at);
}

// The extension is per try: the next try starts with a plain window again.
TEST(GpsColdWake, EachTryStartsWithAPlainWindow) {
  GpsPowerMachine m(coldWakeCfg());
  m.setMode(GpsMode::PowerSave, 0);
  ASSERT_EQ(300000u, attemptLength(m, 0, true));
  EXPECT_EQ(180000u, attemptLength(m, 300000 + kGpsIntervalMs, false));
}

// The #2364 case itself, timed from the 12-01 14:34 wake: time from the module at 127 s,
// a fix at 132 s. No sky for the first try, then sky. Today's numbers never recover,
// because every retry ends at 90 s, before the module has even sent the time. The
// board's 180 s window recovers on the first retry.
TEST(GpsColdWake, ABoardThatColdStartsOnEveryWakeRecoversAfterAMiss) {
  auto run = [](GpsPowerConfig cfg, int* fixes) {
    GpsPowerMachine m(cfg);
    m.setMode(GpsMode::PowerSave, 0);
    Sim indoors;
    indoors.go(m, UINT32_MAX, 200000);           // the first try misses
    Sim outside;
    outside.ms = indoors.ms;
    outside.go(m, 132000, indoors.ms + 24 * kHour, 1000, 127000);
    *fixes = outside.fixes;
  };
  int today = 0, board = 0;
  run(GpsPowerConfig(), &today);
  run(coldWakeCfg(), &board);
  EXPECT_EQ(0, today) << "premise changed: today's numbers now recover on their own";
  EXPECT_GT(board, 0) << "a board that cold-starts on every wake still can't recover";
}

// A slower cold start than 12-01's: time at 175 s, the fix at 240 s. The 180 s window
// alone ends the try after the module has shown it is acquiring and before it fixes;
// the extension is what lands it.
TEST(GpsColdWake, ASlowColdStartIsLandedByTheExtensionNotTheWindow) {
  auto run = [](GpsPowerConfig cfg, int* fixes, int* failures) {
    GpsPowerMachine m(cfg);
    m.setMode(GpsMode::PowerSave, 0);
    Sim r;
    r.go(m, 240000, 6 * kHour, 1000, 175000);
    *fixes = r.fixes;
    *failures = r.failures;
  };
  GpsPowerConfig windowOnly = coldWakeCfg();
  windowOnly.progress_cap_ms = 0;
  int f0 = 0, x0 = 0, f1 = 0, x1 = 0;
  run(windowOnly, &f0, &x0);
  run(coldWakeCfg(), &f1, &x1);
  EXPECT_EQ(0, f0) << "premise changed: the window alone now lands this one";
  EXPECT_GT(f1, 0) << "the extension did not land a fix the module was acquiring";
  EXPECT_EQ(0, x1);
}

// The minimum stored interval sits above the longest try, or Power save is GPS held on
// with extra steps.
TEST(GpsColdWake, TheLongestTryFitsInsideTheShortestInterval) {
  const GpsPowerConfig cfg = coldWakeCfg();
  EXPECT_LE(cfg.progress_cap_ms, kGpsMinPsIntervalS * 1000u);
}

// ---- the stored pref, and the gps_enabled bool it lives beside (#1555) -----------------
//
// The whole risk here is an upgrade changing what a badge does. Prefs are keyed, so the
// mode key is simply absent from an existing file and the member keeps its default -- and
// that default has to mean "nothing stored" rather than naming a mode.

// The trap, and the reason for a sentinel at all. Defaulting to Off (0) would have stopped
// GPS working on every badge that has gps_enabled = 1 today, from a key that was never
// written. Same shape as #1522's tune encoding: a value a legacy file already holds must
// not come to mean something new.
TEST(GpsModePrefs, AFileWithNoModeKeyBehavesExactlyAsItDoesToday) {
  EXPECT_EQ(GpsMode::On, gpsModeFromPrefs(kGpsModeUnset, 1))
      << "a badge with GPS on would have lost it on upgrade";
  EXPECT_EQ(GpsMode::Off, gpsModeFromPrefs(kGpsModeUnset, 0))
      << "a badge with GPS off would have had it switched on";
  EXPECT_NE(GpsMode::PowerSave, gpsModeFromPrefs(kGpsModeUnset, 1))
      << "an upgrade must never land in the NEW mode by accident";
  EXPECT_NE(GpsMode::PowerSave, gpsModeFromPrefs(kGpsModeUnset, 0));
}

// Unset has to be checked BEFORE delegating to gpsModeFromStored(), which maps anything
// unrecognised to On. That is right for a byte from a newer firmware and wrong for unset:
// unset plus a disabled bool must stay Off, not switch GPS on.
TEST(GpsModePrefs, UnsetIsNotTreatedAsAnUnknownMode) {
  ASSERT_EQ(GpsMode::On, gpsModeFromStored(kGpsModeUnset))
      << "premise changed: the sentinel no longer collides with the unknown-mode fallback";
  EXPECT_EQ(GpsMode::Off, gpsModeFromPrefs(kGpsModeUnset, 0))
      << "the unset check is happening after the unknown-mode fallback, not before";
}

// The boolean decides on-or-off; the mode byte only says HOW while on. So a disabled node
// is Off whatever the byte remembers -- which is what makes the byte safe to keep across
// an off/on cycle.
TEST(GpsModePrefs, TheBooleanDecidesOnOrOffAndTheByteDecidesHow) {
  EXPECT_EQ(GpsMode::Off, gpsModeFromPrefs((uint8_t)GpsMode::PowerSave, 0));
  EXPECT_EQ(GpsMode::Off, gpsModeFromPrefs((uint8_t)GpsMode::On, 0));
  EXPECT_EQ(GpsMode::PowerSave, gpsModeFromPrefs((uint8_t)GpsMode::PowerSave, 1));
  EXPECT_EQ(GpsMode::On, gpsModeFromPrefs((uint8_t)GpsMode::On, 1));
}

// A stored Off while the bool says enabled is a contradiction -- an older layout or a
// partial write. The bool is what every other reader obeys, so it wins, and "enabled with
// no usable HOW" is On rather than something new.
TEST(GpsModePrefs, AContradictoryStoredOffResolvesToOnNotToSilence) {
  EXPECT_EQ(GpsMode::On, gpsModeFromPrefs((uint8_t)GpsMode::Off, 1));
  EXPECT_NE(GpsMode::PowerSave, gpsModeFromPrefs((uint8_t)GpsMode::Off, 1));
}

TEST(GpsModePrefs, TheBoolAChosenModeImpliesIsConsistent) {
  EXPECT_EQ(0, gpsEnabledForMode(GpsMode::Off));
  EXPECT_EQ(1, gpsEnabledForMode(GpsMode::On));
  // Power save is ENABLED -- GPS is in use, just not continuously. Reporting 0 would make
  // the app, the CLI and the observer all say GPS is off while it is cycling.
  EXPECT_EQ(1, gpsEnabledForMode(GpsMode::PowerSave));
}

// Choosing a mode and reading it back has to be a fixed point for the modes that are
// actually choosable while on.
TEST(GpsModePrefs, ChoosingAModeRoundTrips) {
  for (GpsMode m : {GpsMode::On, GpsMode::PowerSave}) {
    const uint8_t stored = gpsStoredModeForPick(m, kGpsModeUnset);
    EXPECT_EQ(m, gpsModeFromPrefs(stored, gpsEnabledForMode(m))) << gpsModeName(m);
  }
  EXPECT_EQ(GpsMode::Off,
            gpsModeFromPrefs(gpsStoredModeForPick(GpsMode::Off, kGpsModeUnset),
                             gpsEnabledForMode(GpsMode::Off)));
}

// ---- a writer that only knows the boolean ----------------------------------------------

// THE REVIEW FINDING, and the reason the two fields divide the work the way they do.
//
// In Power save, toggle GPS off from the phone and then back on -- something anyone would
// do. The first version made the mode authoritative, so the off write had to collapse it
// to Off and the on write had no memory of what it had been: the user landed in On and
// silently lost the battery saving. A bool write now never touches the mode byte, so the
// round trip returns them to Power save.
TEST(GpsEnabledWrite, OffThenOnFromTheAppRestoresPowerSaveRatherThanLosingIt) {
  const uint8_t stored = gpsStoredModeForPick(GpsMode::PowerSave, kGpsModeUnset);

  uint8_t enabled = 1;
  ASSERT_EQ(GpsMode::PowerSave, gpsModeFromPrefs(stored, enabled));

  enabled = 0;   // the app's toggle, which writes nothing but this
  EXPECT_EQ(GpsMode::Off, gpsModeFromPrefs(stored, enabled));

  enabled = 1;   // and back
  EXPECT_EQ(GpsMode::PowerSave, gpsModeFromPrefs(stored, enabled))
      << "a phone-side off/on cycle silently cost the badge its battery saving";
}

// Picking Off on the badge's own screen keeps the remembered HOW for the same reason.
TEST(GpsEnabledWrite, PickingOffRemembersHowItWasRunning) {
  const uint8_t ps = (uint8_t)GpsMode::PowerSave;
  EXPECT_EQ(ps, gpsStoredModeForPick(GpsMode::Off, ps))
      << "picking Off threw away the user's Power-save choice";
  // Picking a real mode does overwrite it, which is the point of picking one.
  EXPECT_EQ((uint8_t)GpsMode::On, gpsStoredModeForPick(GpsMode::On, ps));
}

// A node that has never seen this feature and gets toggled by the app stays coherent: it
// has no remembered HOW, so enabled means On.
TEST(GpsEnabledWrite, ALegacyNodeToggledByTheAppLandsOnOnNotPowerSave) {
  EXPECT_EQ(GpsMode::On, gpsModeFromPrefs(kGpsModeUnset, 1));
  EXPECT_EQ(GpsMode::Off, gpsModeFromPrefs(kGpsModeUnset, 0));
}

// ---- forcing a retry out of backoff ----------------------------------------------------

// The user-facing escape hatch, and the owner asked for it by name: someone staring at
// "backed off" with hours to wait needs a way to say "try now".
//
// setMode() IS that gesture -- it clears the failure count, backdates the wait so the next
// tick attempts immediately, and restores the generous timeout. Pinned here so a later
// change cannot quietly make a mode re-selection cheap-and-stateless and take the escape
// hatch away with it. The screen's job is not to swallow a selection that does not change
// the value (#1557).
TEST(GpsForceRetry, ReselectingPowerSaveWhileBackedOffRetriesAtOnce) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim indoors;
  indoors.go(m, UINT32_MAX, 30 * kHour);
  const uint8_t backed_off = m.failures();
  ASSERT_GT(backed_off, 1u) << "it never reached a long wait, so there is nothing to escape";

  // The gesture: pick Power save again.
  const uint32_t t = indoors.ms;
  m.setMode(GpsMode::PowerSave, t);

  EXPECT_EQ(0, (int)m.failures()) << "the failure count survived a re-selection";
  const GpsPowerAction a = m.tick(t, false);
  EXPECT_TRUE(a.gps_on) << "no immediate attempt -- the user is still waiting";
  EXPECT_TRUE(a.attempt_started);
  EXPECT_EQ(GpsActivity::Searching, a.activity);
  EXPECT_EQ(kGpsFirstAttemptTimeoutMs, gpsAttemptTimeoutMs(GpsPowerConfig(), m.failures()))
      << "the forced retry got a probe-length attempt instead of a real try";
}

// Going out through Off and back is the other route a user might take, and it has to work
// the same way rather than leaving the old failure count in place.
TEST(GpsForceRetry, ATripThroughOffAlsoClearsTheBackoff) {
  GpsPowerMachine m;
  m.setMode(GpsMode::PowerSave, 0);
  Sim indoors;
  indoors.go(m, UINT32_MAX, 30 * kHour);
  ASSERT_GT(m.failures(), 1u);

  uint32_t t = indoors.ms;
  m.setMode(GpsMode::Off, t);
  EXPECT_FALSE(m.tick(t, false).gps_on);
  t += 5000;
  m.setMode(GpsMode::PowerSave, t);
  EXPECT_EQ(0, (int)m.failures());
  EXPECT_TRUE(m.tick(t, false).attempt_started);
}

// ---- re-arming (#1557) -----------------------------------------------------------------

// THE rule that made the machine a member instead of a loop-local, and review was right
// that the orchestration around it was untested. A re-selection of the mode already in
// effect must re-arm, because that gesture is the only way out of a four-hour backoff.
TEST(GpsRearm, ABumpedGenerationRearmsEvenWhenTheModeHasNotChanged) {
  EXPECT_TRUE(gpsShouldRearm(true, GpsMode::PowerSave, 7, GpsMode::PowerSave, 8))
      << "re-selecting the mode in effect would be a silent no-op -- no way out of backoff";
}

TEST(GpsRearm, AChangedModeRearms) {
  EXPECT_TRUE(gpsShouldRearm(true, GpsMode::On, 7, GpsMode::PowerSave, 7));
  EXPECT_TRUE(gpsShouldRearm(true, GpsMode::PowerSave, 7, GpsMode::Off, 7));
}

TEST(GpsRearm, TheFirstCallAlwaysArms) {
  EXPECT_TRUE(gpsShouldRearm(false, GpsMode::On, 0, GpsMode::On, 0))
      << "an un-primed machine would never start";
}

// And a steady state must NOT re-arm, or the machine restarts every loop: the failure
// count would clear constantly, backoff would never grow, and an indoor badge would
// attempt forever at 70 mA -- the exact behaviour this epic exists to remove.
TEST(GpsRearm, NothingChangedDoesNotRearm) {
  EXPECT_FALSE(gpsShouldRearm(true, GpsMode::PowerSave, 7, GpsMode::PowerSave, 7))
      << "re-arming every loop would reset backoff forever and never let it grow";
}

// ---- the screen's mode cycle (#1557) ---------------------------------------------------

TEST(GpsModeCycle, ItVisitsEveryModeAndReturns) {
  GpsMode m = GpsMode::Off;
  m = nextGpsMode(m, true); EXPECT_EQ(GpsMode::On, m);
  m = nextGpsMode(m, true); EXPECT_EQ(GpsMode::PowerSave, m);
  m = nextGpsMode(m, true); EXPECT_EQ(GpsMode::Off, m);
}

// Power save must NOT be offered on a build that cannot run it. Those variants carry a
// SensorManager without the accessors a duty cycle needs (#1556), so the screen would
// show "Power save" while GPS simply stayed on -- a screen lying about the hardware is
// worse than one mode fewer.
TEST(GpsModeCycle, PowerSaveIsNotOfferedWhereNothingDrivesIt) {
  GpsMode m = GpsMode::Off;
  for (int i = 0; i < 12; i++) {
    m = nextGpsMode(m, false);
    ASSERT_NE(GpsMode::PowerSave, m) << "offered Power save on a build without it";
  }
  // And it still cycles usefully: Off <-> On.
  EXPECT_EQ(GpsMode::On, nextGpsMode(GpsMode::Off, false));
  EXPECT_EQ(GpsMode::Off, nextGpsMode(GpsMode::On, false));
}

// A badge already IN Power save when the feature is compiled out -- a downgrade, or the
// flag removed -- must still be able to cycle out of it rather than being stuck.
TEST(GpsModeCycle, AModeTheBuildNoLongerOffersCanStillBeLeft) {
  EXPECT_EQ(GpsMode::Off, nextGpsMode(GpsMode::PowerSave, false));
}

// ---- the backoff arithmetic itself -----------------------------------------------------

TEST(GpsBackoff, TheWaitDoublesFromTheSecondFailureAndSaturatesAtTheCap) {
  GpsPowerConfig cfg;
  // A success and a single failure both wait the plain interval. Backoff is for
  // CONSECUTIVE failure; one miss is not a pattern.
  EXPECT_EQ(1 * kHour, gpsBackoffWaitMs(cfg, 0));
  EXPECT_EQ(1 * kHour, gpsBackoffWaitMs(cfg, 1));
  EXPECT_EQ(2 * kHour, gpsBackoffWaitMs(cfg, 2));
  EXPECT_EQ(4 * kHour, gpsBackoffWaitMs(cfg, 3));
  EXPECT_EQ(8 * kHour, gpsBackoffWaitMs(cfg, 4));
  for (int f : {5, 10, 200, 255}) {
    EXPECT_EQ(8 * kHour, gpsBackoffWaitMs(cfg, (uint8_t)f)) << "failures=" << f;
  }
}

// The cap is a doubling count, so it has to bound the wait for ANY failure count -- the
// loop that applies it is the only thing standing between a long outage and an absurd
// wait.
TEST(GpsBackoff, TheCapBoundsTheWaitForEveryPossibleFailureCount) {
  GpsPowerConfig cfg;
  const uint32_t ceiling = cfg.interval_ms << cfg.max_backoff_shift;
  for (int f = 0; f <= 255; f++) {
    const uint32_t w = gpsBackoffWaitMs(cfg, (uint8_t)f);
    EXPECT_GE(w, cfg.interval_ms) << "failures=" << f << " waited less than the interval";
    EXPECT_LE(w, ceiling) << "failures=" << f << " exceeded the cap";
  }
}

// A wait that overflowed would come back SHORT, turning backoff into a tight retry loop --
// the exact failure it exists to prevent, and silent.
TEST(GpsBackoff, AnAbsurdIntervalSaturatesRatherThanWrappingToAShortWait) {
  GpsPowerConfig cfg;
  cfg.interval_ms = 0xF0000000u;
  cfg.max_backoff_shift = 8;
  for (uint8_t f = 0; f <= 8; f++) {
    EXPECT_GE(gpsBackoffWaitMs(cfg, f), cfg.interval_ms)
        << "failures=" << (int)f << " produced a SHORTER wait than the interval";
  }
}

// ---- config from the stored interval (#1556) -------------------------------------------

// A stored 0 is what an older prefs file reads as, and it must mean "the compiled
// default". A zero-length sleep would attempt continuously -- worse than never having had
// Power save at all, and a battery drain dressed as a power saver.
TEST(GpsConfigFromPrefs, AStoredZeroMeansTheCompiledDefaultNotNoSleep) {
  const GpsPowerConfig cfg = gpsConfigFromPrefs(0);
  EXPECT_EQ(kGpsIntervalMs, cfg.interval_ms);
  EXPECT_GT(cfg.interval_ms, 0u) << "a zero interval would attempt in a tight loop";
  // And it still produces a sane wait at every failure count.
  for (int f = 0; f <= 255; f++) {
    EXPECT_GE(gpsBackoffWaitMs(cfg, (uint8_t)f), kGpsIntervalMs);
  }
}

TEST(GpsConfigFromPrefs, ASensibleIntervalConvertsToMilliseconds) {
  EXPECT_EQ(60u * 1000u, gpsConfigFromPrefs(60).interval_ms);
  EXPECT_EQ(1800u * 1000u, gpsConfigFromPrefs(1800).interval_ms);
}

// An absurd stored value must clamp, not multiply into a wrap. A wrapped interval comes
// back SHORT, which is the one failure that turns this feature into its opposite.
TEST(GpsConfigFromPrefs, AnAbsurdIntervalClampsRatherThanWrapping) {
  for (uint32_t s : {kGpsMaxPsIntervalS, kGpsMaxPsIntervalS + 1, 0xFFFFFFFFu, 0x80000000u}) {
    const GpsPowerConfig cfg = gpsConfigFromPrefs(s);
    EXPECT_GE(cfg.interval_ms, kGpsIntervalMs)
        << "stored " << s << " s produced " << cfg.interval_ms << " ms -- shorter than the"
        << " compiled default, so a huge setting became a fast retry";
  }
}

// ---- a client writing the interval (#1791) ---------------------------------------------

// 0 is how a client hands the choice back to the compiled default. It must survive the
// write as 0, not be clamped up to the floor.
TEST(GpsPsIntervalForWrite, ZeroStaysTheCompiledDefault) {
  EXPECT_EQ(0u, gpsPsIntervalForWrite(0));
  EXPECT_EQ(kGpsIntervalMs, gpsConfigFromPrefs(gpsPsIntervalForWrite(0)).interval_ms);
}

TEST(GpsPsIntervalForWrite, ASensibleIntervalIsStoredUnchanged) {
  for (uint32_t s : {kGpsMinPsIntervalS, 1800u, 3600u, 4u * 3600u, kGpsMaxPsIntervalS}) {
    EXPECT_EQ(s, gpsPsIntervalForWrite(s));
  }
}

// An interval shorter than an attempt is GPS held on with extra steps. It must land on the
// floor, never be stored as asked.
TEST(GpsPsIntervalForWrite, ATooShortIntervalClampsUpToTheFloor) {
  for (uint32_t s : {1u, 30u, 179u, 180u, kGpsMinPsIntervalS - 1}) {
    const uint32_t stored = gpsPsIntervalForWrite(s);
    EXPECT_EQ(kGpsMinPsIntervalS, stored) << "asked " << s << " s";
    EXPECT_GT(gpsConfigFromPrefs(stored).interval_ms, kGpsFirstAttemptTimeoutMs)
        << "a stored interval shorter than one attempt is continuous searching";
  }
}

TEST(GpsPsIntervalForWrite, AHugeIntervalClampsDownWithoutWrapping) {
  for (uint32_t s : {kGpsMaxPsIntervalS + 1, 0x80000000u, 0xFFFFFFFFu}) {
    EXPECT_EQ(kGpsMaxPsIntervalS, gpsPsIntervalForWrite(s)) << "asked " << s << " s";
  }
}

// The mode byte from the wire: exactly the three modes, nothing else -- including the
// stored "unset" marker, which is a file state, not a choice a client can make.
TEST(GpsModeFromWire, OnlyTheThreeModesAreAccepted) {
  EXPECT_TRUE(isValidGpsMode((uint8_t)GpsMode::Off));
  EXPECT_TRUE(isValidGpsMode((uint8_t)GpsMode::On));
  EXPECT_TRUE(isValidGpsMode((uint8_t)GpsMode::PowerSave));
  EXPECT_FALSE(isValidGpsMode(3));
  EXPECT_FALSE(isValidGpsMode(0x7F));
  EXPECT_FALSE(isValidGpsMode(kGpsModeUnset));
}

// The 0xC5 GPS reply sends these enums as raw bytes and the client hard-codes the values
// (OffbandConfigProtocol.h). Reordering either enum would silently change the wire.
TEST(GpsWireValues, ModeAndActivityBytesAreFixed) {
  EXPECT_EQ(0, (int)GpsMode::Off);
  EXPECT_EQ(1, (int)GpsMode::On);
  EXPECT_EQ(2, (int)GpsMode::PowerSave);
  EXPECT_EQ(0, (int)GpsActivity::Off);
  EXPECT_EQ(1, (int)GpsActivity::On);
  EXPECT_EQ(2, (int)GpsActivity::Searching);
  EXPECT_EQ(3, (int)GpsActivity::Sleeping);
  EXPECT_EQ(4, (int)GpsActivity::BackedOff);
  EXPECT_EQ(0xFF, kGpsModeUnset);
}

// ---- millis() rollover -----------------------------------------------------------------

// The badge runs for days; millis() wraps at ~49.7. A wait computed across the wrap must
// still end, or GPS stays dark until a reboot.
TEST(GpsPowerMode, AWaitSpanningTheMillisRolloverStillEnds) {
  GpsPowerMachine m;
  const uint32_t near_wrap = 0xFFFFFFFFu - (uint32_t)(30 * 60000);   // 30 min short
  m.setMode(GpsMode::PowerSave, near_wrap);

  // Fail the first attempt so a wait begins just before the wrap.
  uint32_t t = near_wrap;
  for (int i = 0; i < 200; i++) { m.tick(t, false); t += 1000; }

  bool attempted_after_wrap = false;
  // Step across the wrap and well past one interval.
  for (int i = 0; i < 8000; i++) {
    const GpsPowerAction a = m.tick(t, false);
    if (a.attempt_started && t < near_wrap) attempted_after_wrap = true;  // t has wrapped
    t += 1000;
  }
  EXPECT_TRUE(attempted_after_wrap)
      << "no attempt after the rollover -- GPS would stay dark until a reboot";
}

// ---- the GUI's settings write (#2361) ---------------------------------------------------

// A new mode goes through setGpsMode(), whatever else changed with it: that one call
// stores both fields and applies the interval too.
TEST(GpsPrefsWrite, ANewModeIsAModeWrite) {
  EXPECT_EQ(GpsPrefsWrite::Mode, gpsPrefsWrite(GpsMode::On, GpsMode::PowerSave, 60, 60));
  EXPECT_EQ(GpsPrefsWrite::Mode, gpsPrefsWrite(GpsMode::PowerSave, GpsMode::Off, 60, 60));
  EXPECT_EQ(GpsPrefsWrite::Mode, gpsPrefsWrite(GpsMode::Off, GpsMode::On, 60, 60));
  EXPECT_EQ(GpsPrefsWrite::Mode, gpsPrefsWrite(GpsMode::On, GpsMode::Off, 60, 300))
      << "mode and interval together must be one write, not a mode write plus an apply";
}

TEST(GpsPrefsWrite, ANewIntervalAloneIsOnlyApplied) {
  EXPECT_EQ(GpsPrefsWrite::Interval, gpsPrefsWrite(GpsMode::PowerSave, GpsMode::PowerSave, 60, 300));
  EXPECT_EQ(GpsPrefsWrite::Interval, gpsPrefsWrite(GpsMode::Off, GpsMode::Off, 300, 10));
}

// The Privacy and Contacts pages write the same struct: with nothing about GPS changed,
// GPS is left alone, so their taps don't re-arm the power machine or rewrite the prefs.
TEST(GpsPrefsWrite, NothingChangedTouchesNothing) {
  for (GpsMode m : {GpsMode::Off, GpsMode::On, GpsMode::PowerSave})
    EXPECT_EQ(GpsPrefsWrite::None, gpsPrefsWrite(m, m, 60, 60)) << gpsModeName(m);
}

// ---- #2430: only an explicit user selection changes the setting -----------------------

// The guard's positive case: the stored pair is the selection, so nothing is touched.
TEST(GpsSelectionGuard, ASettingStillAsSelectedIsLeftAlone) {
  for (uint8_t m : {(uint8_t)0, (uint8_t)1, (uint8_t)2, kGpsModeUnset}) {
    for (uint8_t en : {(uint8_t)0, (uint8_t)1}) {
      const GpsSelection sel = gpsSelectionOf(m, en);
      uint8_t mode = m, enabled = en;
      EXPECT_TRUE(gpsSelectionHolds(sel, mode, enabled));
      EXPECT_FALSE(gpsSelectionRestore(sel, mode, enabled));
      EXPECT_EQ(m, mode);
      EXPECT_EQ(en, enabled);
    }
  }
}

// The incident, 2026-12-01: Power save selected, then the boolean cleared by something
// that was not a selection. The guard must see it and put Power save back.
TEST(GpsSelectionGuard, PowerSaveTurnedOffBehindTheWritersBackIsRestored) {
  const GpsSelection sel = gpsSelectionOf((uint8_t)GpsMode::PowerSave, 1);
  uint8_t mode = (uint8_t)GpsMode::PowerSave, enabled = 0;   // the unselected write
  ASSERT_EQ(GpsMode::Off, gpsModeFromPrefs(mode, enabled)) << "what the device showed";
  EXPECT_FALSE(gpsSelectionHolds(sel, mode, enabled));
  EXPECT_TRUE(gpsSelectionRestore(sel, mode, enabled));
  EXPECT_EQ((uint8_t)GpsMode::PowerSave, mode);
  EXPECT_EQ(1, enabled);
  EXPECT_EQ(GpsMode::PowerSave, gpsModeFromPrefs(mode, enabled));
}

// The mode byte alone is checked too: with the boolean off the resolved mode is Off
// either way, but the byte is what Off-then-On returns to (#1555), so a change to it
// is a change to the user's setting.
TEST(GpsSelectionGuard, AChangedModeByteUnderOffIsRestored) {
  const GpsSelection sel = gpsSelectionOf((uint8_t)GpsMode::PowerSave, 0);
  uint8_t mode = (uint8_t)GpsMode::On, enabled = 0;
  ASSERT_EQ(gpsModeFromPrefs(sel.mode, sel.enabled), gpsModeFromPrefs(mode, enabled));
  EXPECT_TRUE(gpsSelectionRestore(sel, mode, enabled));
  EXPECT_EQ((uint8_t)GpsMode::PowerSave, mode);
}

// Every unselected direction is caught, not only the one that was seen.
TEST(GpsSelectionGuard, EveryUnselectedChangeIsRestored) {
  const uint8_t modes[] = {0, 1, 2, kGpsModeUnset};
  for (uint8_t sm : modes)
    for (uint8_t se : {(uint8_t)0, (uint8_t)1})
      for (uint8_t nm : modes)
        for (uint8_t ne : {(uint8_t)0, (uint8_t)1}) {
          if (sm == nm && se == ne) continue;
          const GpsSelection sel = gpsSelectionOf(sm, se);
          uint8_t mode = nm, enabled = ne;
          EXPECT_TRUE(gpsSelectionRestore(sel, mode, enabled));
          EXPECT_EQ(sm, mode);
          EXPECT_EQ(se, enabled);
        }
}

// The default-constructed selection is "unset, disabled", never a mode: a guard that ran
// before the load would see a difference, which is why MyMesh holds it off until then.
TEST(GpsSelectionGuard, TheDefaultSelectionNamesNoMode) {
  const GpsSelection sel;
  EXPECT_EQ(kGpsModeUnset, sel.mode);
  EXPECT_EQ(0, sel.enabled);
}

// The picker: Power save offered only where the build runs it, in GpsMode order.
TEST(GpsPicker, OffersTheModesTheBuildRuns) {
  EXPECT_EQ(3, gpsPickCount(true));
  EXPECT_EQ(2, gpsPickCount(false));
  EXPECT_EQ(GpsMode::Off, gpsPickMode(0));
  EXPECT_EQ(GpsMode::On, gpsPickMode(1));
  EXPECT_EQ(GpsMode::PowerSave, gpsPickMode(2));
  for (GpsMode m : {GpsMode::Off, GpsMode::On, GpsMode::PowerSave})
    EXPECT_EQ(m, gpsPickMode((int)m)) << "the picker's current index is the mode's value";
}

// Positive: a pick of a different mode changes the setting.
TEST(GpsPicker, APickOfAnotherModeChangesIt) {
  EXPECT_TRUE(gpsPickChanges(GpsMode::PowerSave, 0, 3));
  EXPECT_TRUE(gpsPickChanges(GpsMode::PowerSave, 1, 3));
  EXPECT_TRUE(gpsPickChanges(GpsMode::Off, 2, 3));
  EXPECT_TRUE(gpsPickChanges(GpsMode::On, 0, 2));
}

// Negative: re-picking the current mode, or anything outside the list, writes nothing.
// The cursor opens on the current mode, so Enter straight after opening is a no-op.
TEST(GpsPicker, RePickingTheCurrentModeOrOutsideTheListChangesNothing) {
  for (GpsMode m : {GpsMode::Off, GpsMode::On, GpsMode::PowerSave})
    EXPECT_FALSE(gpsPickChanges(m, (int)m, 3)) << gpsModeName(m);
  EXPECT_FALSE(gpsPickChanges(GpsMode::On, -1, 3));
  EXPECT_FALSE(gpsPickChanges(GpsMode::On, 3, 3));
  EXPECT_FALSE(gpsPickChanges(GpsMode::On, 2, 2)) << "Power save is not on the list without the duty cycle";
}

// ---- #2430: what the text UIs say for a powered-off receiver --------------------------

static std::string dark(GpsMode m, GpsActivity a, uint32_t wait_s) {
  char buf[16];
  formatGpsDark(m, a, wait_s, buf, sizeof buf);
  return buf;
}

// Not `wait`: on Linux <sys/wait.h> declares `pid_t wait(int*)`, and `wait(0)` is then
// ambiguous, since 0 converts to a pointer as well. MinGW has no wait(), so Windows hid it.
static std::string waitText(uint32_t s) {
  char buf[8];
  formatGpsWait(s, buf, sizeof buf);
  return buf;
}

// Positive: the wait reads short and rounds up, so it only ever counts down.
TEST(GpsDarkText, TheWaitIsShortAndRoundsUp) {
  EXPECT_EQ("now", waitText(0));
  EXPECT_EQ("40s", waitText(40));
  EXPECT_EQ("2m", waitText(70));
  EXPECT_EQ("42m", waitText(42 * 60));
  EXPECT_EQ("1h", waitText(3600));
  EXPECT_EQ("4h", waitText(3 * 3600 + 1));
}

// Positive: each setting says what it is.
TEST(GpsDarkText, EachSettingSaysWhatItIs) {
  EXPECT_EQ("off", dark(GpsMode::Off, GpsActivity::Off, 0));
  EXPECT_EQ("save 42m", dark(GpsMode::PowerSave, GpsActivity::Sleeping, 42 * 60));
  EXPECT_EQ("save 4h", dark(GpsMode::PowerSave, GpsActivity::BackedOff, 4 * 3600));
  EXPECT_EQ("save", dark(GpsMode::PowerSave, GpsActivity::Searching, 0));
  EXPECT_EQ("no power", dark(GpsMode::On, GpsActivity::On, 0));
}

// Negative, the incident: no Power save or On state ever reads "off". Only the Off
// setting does.
TEST(GpsDarkText, OnlyTheOffSettingReadsOff) {
  for (GpsMode m : {GpsMode::On, GpsMode::PowerSave})
    for (GpsActivity a : {GpsActivity::Off, GpsActivity::On, GpsActivity::Searching,
                          GpsActivity::Sleeping, GpsActivity::BackedOff})
      for (uint32_t w : {0u, 59u, 3600u, 28800u})
        EXPECT_EQ(std::string::npos, dark(m, a, w).find("off")) << gpsModeName(m);
}

// Negative: a short buffer is cut, never overrun, and an empty one is left alone.
TEST(GpsDarkText, AShortBufferIsCutNotOverrun) {
  char buf[5];
  memset(buf, 'x', sizeof buf);
  formatGpsDark(GpsMode::PowerSave, GpsActivity::BackedOff, 4 * 3600, buf, sizeof buf);
  EXPECT_STREQ("save", buf);
  char none[1] = {'x'};
  formatGpsDark(GpsMode::Off, GpsActivity::Off, 0, none, 0);
  EXPECT_EQ('x', none[0]);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
