// Native unit tests for the badge screens' layout (#1230): the owner's design on a
// 21 x 8 grid of 6 x 8 cells. Ages, word wrap, how a thread's messages become rows,
// what scrolls into view, and the selected row's marquee.

#include <gtest/gtest.h>
#include <climits>
#include <cstring>
#include <string>
#include <vector>
#include "helpers/ui/BadgeLayout.h"

using namespace badgeui;
using offband::screenOffMillis;       // #1245: shared with every ui-new board
using offband::screenOffSecsShown;

namespace {
std::string age(uint32_t secs) {
  char buf[8];
  formatAge(secs, buf, sizeof(buf));
  return buf;
}

// #1237: the layout measures pixels. These wrap tests use the fixed 6 px face, so a
// width in characters is still readable as one; the face tests below use the real
// proportional widths.
const Face& kFixed = fixedFace();
constexpr int kCellPx = 6;

std::vector<std::string> lines(const char* text, int chars, const Face& f = kFixed) {
  Span spans[16];
  const int n = wrap(f, text, chars * kCellPx, spans, 16);
  std::vector<std::string> out;
  for (int i = 0; i < n; i++) out.push_back(std::string(text + spans[i].start, spans[i].len));
  return out;
}

std::string rowText(const MsgView* msgs, const Row& r) {
  return std::string(msgs[r.msg].text + r.span.start, r.span.len);
}
}  // namespace

TEST(BadgeLayoutAge, NowThenMinutesHoursDays) {
  EXPECT_EQ("now", age(0));
  EXPECT_EQ("now", age(59));
  EXPECT_EQ("1m", age(60));
  EXPECT_EQ("59m", age(3599));
  EXPECT_EQ("1h", age(3600));
  EXPECT_EQ("23h", age(86399));
  EXPECT_EQ("1d", age(86400));
  EXPECT_EQ("99d", age(99u * 86400u));
  EXPECT_EQ("old", age(100u * 86400u));
}

namespace {
std::string when(int zone, uint32_t t, uint32_t now, bool trusted = true) {
  char buf[8];
  formatWhen(zone, t, now, trusted, buf, sizeof(buf));
  return buf;
}
constexpr uint32_t kNow = 1789492020;   // 2026-09-15 17:07 UTC, 13:07 EDT
}  // namespace

// #1233: with a zone set, today reads as the clock does; older, as an age.
TEST(BadgeLayoutWhen, TodayInTheZoneIsAClockTime) {
  EXPECT_EQ("12:04", when(offband::tz::kEastern, kNow - 3780, kNow));   // an hour and 3 minutes ago
}

TEST(BadgeLayoutWhen, YesterdayIsAnAge) {
  EXPECT_EQ("1d", when(offband::tz::kEastern, kNow - 86400, kNow));
}

TEST(BadgeLayoutWhen, NoZoneOrNoClockIsAnAge) {
  EXPECT_EQ("1h", when(offband::tz::kNotSet, kNow - 3780, kNow));
  EXPECT_EQ("1h", when(offband::tz::kEastern, 1000, 1000 + 3780));   // a clock never set (1970)
}

// The owner's bench (2026-09-15): after a reboot the badge's clock ran from the newest
// contact's last-heard time, hours behind. Until the phone or the GPS sets it, a row
// shows an age, which is true, rather than a clock time, which isn't.
TEST(BadgeLayoutWhen, AClockNobodyHasSetShowsAnAge) {
  EXPECT_EQ("3m", when(offband::tz::kEastern, kNow - 180, kNow, false));
  EXPECT_EQ("3m", when(offband::tz::kEastern, 1715770351 + 60, 1715770351 + 240, false));   // MeshCore's fallback start
}

namespace {
std::string position(long lat_e6, long lon_e6) {
  char buf[24];
  formatPosition(lat_e6, lon_e6, buf, sizeof(buf));
  return buf;
}
// #1297: sized for whichever `long` the host has, so the extreme-value assertion below
// means the same thing on both. `long` is 32-bit on the badge and on MinGW -- its widest
// altitude is "-2147484m", nine characters into the badge's own sixteen-byte buffers --
// and 64-bit on the Linux runner, where LONG_MIN needs eighteen.
std::string altitude(long mm) {
  char buf[32];
  formatAltitude(mm, buf, sizeof(buf));
  return buf;
}
}  // namespace

// #1235: the GPS screen's position, four decimals, hemispheres as letters.
TEST(BadgeLayoutGps, PositionInEachHemisphere) {
  EXPECT_EQ("39.1031N  84.5120W", position(39103100, -84512000));
  EXPECT_EQ("33.8688S  151.2093E", position(-33868800, 151209300));
}

TEST(BadgeLayoutGps, PositionRoundsAndCarries) {
  EXPECT_EQ("39.1032N  84.5121W", position(39103150, -84512050));   // halves round away from zero
  EXPECT_EQ("40.0000N  0.0000E", position(39999950, 0));             // the carry reaches the degrees
  EXPECT_EQ("0.0000N  0.0000E", position(-40, -49));                 // too small to have a side
}

TEST(BadgeLayoutGps, TheWidestPositionFitsTheRow) {
  EXPECT_EQ("90.0000S  180.0000W", position(-90000000, -180000000));
  // It fits a row after the leading space, in either face.
  EXPECT_LE(textPx(kFixed, (" " + position(-90000000, -180000000)).c_str()), kScreenPx);
}

TEST(BadgeLayoutGps, AltitudeInWholeMeters) {
  EXPECT_EQ("265m", altitude(265400));
  EXPECT_EQ("266m", altitude(265500));
  EXPECT_EQ("0m", altitude(-499));
  EXPECT_EQ("-86m", altitude(-86000));
  EXPECT_EQ("-87m", altitude(-86500));
  // The most negative value takes no signed overflow on the way.
  const std::string lowest = altitude(LONG_MIN);
  EXPECT_EQ('-', lowest[0]);
  EXPECT_EQ(std::to_string((0UL - (unsigned long)LONG_MIN + 500) / 1000) + "m", lowest.substr(1));

  // #1297: too small a buffer truncates and stays terminated -- it never overruns. This
  // is what the helper's old sixteen bytes were accidentally exercising on a 64-bit host,
  // asserted deliberately here instead. The badge cannot reach it: nine characters of
  // output into sixteen bytes.
  char tight[8];
  formatAltitude(LONG_MIN, tight, sizeof(tight));
  EXPECT_EQ(sizeof(tight) - 1, strlen(tight));
  EXPECT_EQ('-', tight[0]);
}

namespace {
std::string gpsState(bool on, bool module, bool fix, long sats) {
  char buf[16];
  formatGpsState(on, module, fix, sats, buf, sizeof(buf));
  return buf;
}
}  // namespace

TEST(BadgeLayoutGps, StateInAFewWords) {
  EXPECT_EQ("off", gpsState(false, true, false, 0));
  EXPECT_EQ("off", gpsState(false, false, true, 9));   // off says off, module or not
  EXPECT_EQ("No GPS Module", gpsState(true, false, false, 0));
  EXPECT_EQ("no fix", gpsState(true, true, false, 0));
  EXPECT_EQ("fix 9", gpsState(true, true, true, 9));
  EXPECT_EQ("fix", gpsState(true, true, true, 0));     // RMC's fix before GGA counts satellites
}

// A module that missed the check at boot still shows its fix once it has one.
TEST(BadgeLayoutGps, AFixOutranksTheModuleCheck) {
  EXPECT_EQ("fix 7", gpsState(true, false, true, 7));
}

// The longest word fits Settings' GPS row: " GPS", a space, then the value.
TEST(BadgeLayoutGps, NoGpsModuleFitsTheSettingsRow) {
  EXPECT_LE(textPx(kFixed, " GPS ") + textPx(kFixed, gpsState(true, false, false, 0).c_str()), kScreenPx);
}

// #2430: the GPS screen's first line with the receiver unpowered comes from the setting.
// On 2026-12-01 a Power-save sleep read "GPS is off".
TEST(BadgeLayoutGps, OnlyTheOffSettingSaysGpsIsOff) {
  EXPECT_STREQ(" GPS is off", gpsDarkLine(offband::GpsMode::Off));
  EXPECT_STREQ("", gpsDarkLine(offband::GpsMode::PowerSave))
      << "the next line already says when Power save tries next";
  EXPECT_STREQ(" GPS has no power", gpsDarkLine(offband::GpsMode::On));
  EXPECT_EQ(nullptr, strstr(gpsDarkLine(offband::GpsMode::On), "off"));
}

// The longest of them fits the screen, and "no power" fits Settings' GPS row.
TEST(BadgeLayoutGps, TheDarkWordingFits) {
  EXPECT_LE(textPx(kFixed, gpsDarkLine(offband::GpsMode::On)), kScreenPx);
  char buf[16];
  offband::formatGpsDark(offband::GpsMode::On, offband::GpsActivity::On, 0, buf, sizeof buf);
  EXPECT_LE(textPx(kFixed, " GPS ") + textPx(kFixed, buf), kScreenPx);
  offband::formatGpsDark(offband::GpsMode::PowerSave, offband::GpsActivity::BackedOff, 28800, buf, sizeof buf);
  EXPECT_LE(textPx(kFixed, " GPS ") + textPx(kFixed, buf), kScreenPx);
}

TEST(BadgeLayoutGps, UtcTimeOfDay) {
  char buf[12];
  formatUtcTime(kNow + 42, buf, sizeof(buf));
  EXPECT_STREQ("17:07:42", buf);
  formatUtcTime(0, buf, sizeof(buf));
  EXPECT_STREQ("00:00:00", buf);
}

TEST(BadgeLayoutWrap, BreaksAtSpaces) {
  EXPECT_EQ((std::vector<std::string>{"anyone at the", "CTF table?"}), lines("anyone at the CTF table?", 15));
}

TEST(BadgeLayoutWrap, SplitsAWordLongerThanTheLine) {
  EXPECT_EQ((std::vector<std::string>{"abcd", "efgh", "ij"}), lines("abcdefghij", 4));
}

TEST(BadgeLayoutWrap, DropsSpacesAtABreak) {
  EXPECT_EQ((std::vector<std::string>{"hello", "world"}), lines("hello   world", 7));
}

TEST(BadgeLayoutWrap, ShortTextIsOneLine) {
  EXPECT_EQ((std::vector<std::string>{"omw, 5 min"}), lines("omw, 5 min", 19));
  EXPECT_TRUE(lines("", 19).empty());
}

TEST(BadgeLayoutWrap, StopsAtMaxLines) {
  Span spans[2];
  EXPECT_EQ(2, wrap(kFixed, "a b c d e", kCellPx, spans, 2));
}

// #1237: with a proportional face, what fits is measured, not counted. "iiiiiiii" is
// narrow and "MMMM" is wide, so the same box takes more of one than the other.
TEST(BadgeLayoutWrap, TheBodyFaceMeasuresEachCharacter) {
  const Face& body = bodyFace();
  EXPECT_LT(textPx(body, "iiiiiiii"), textPx(kFixed, "iiiiiiii"));
  EXPECT_EQ((std::vector<std::string>{"iiiiiiiiiiii"}), lines("iiiiiiiiiiii", 5, body));
  EXPECT_EQ((std::vector<std::string>{"MMMM", "MMMM"}), lines("MMMMMMMM", 4, body));
}

// However a line breaks, it never draws wider than its box -- except a box too narrow
// for even one character, where a line takes that character so the wrap still advances.
TEST(BadgeLayoutWrap, NoLineIsWiderThanItsBox) {
  const Face& body = bodyFace();
  const char* text = "flag drop at the CTF table, bring the badge and a laptop";
  for (int px = 2; px <= 128; px += 3) {
    Span spans[24];
    const int n = wrap(body, text, px, spans, 24);
    for (int i = 0; i < n; i++) {
      const bool fits = spanPx(body, text, spans[i]) <= px;
      EXPECT_TRUE(fits || spans[i].len == 1) << "at " << px << " px, line " << i;
    }
  }
}

// #1237: the faces stop at 0x7E. Anything else -- what translateUTF8ToBlocks leaves for
// an emoji or an accent -- measures as one block, which is what the screen draws.
TEST(BadgeLayoutFace, OutOfRangeCharactersMeasureAsBlocks) {
  const Face& body = bodyFace();
  const Face& meta = metaFace();
  EXPECT_EQ(body.missing, charPx(body, '\xDB'));
  EXPECT_EQ(meta.missing, charPx(meta, '\x07'));
  EXPECT_EQ(textPx(body, "ab") + body.missing, textPx(body, "a\xDB" "b"));
}

// #1238: the owner's three steps. Only the body text changes; the detail lines stay in
// the smallest face, as the mixed layout does.
TEST(BadgeLayoutTextSize, EachStepPicksItsBodyFace) {
  EXPECT_EQ(fixedFace().id, bodyFaceFor(kTextLarge).id);
  EXPECT_EQ(bodyFace().id, bodyFaceFor(kTextMedium).id);
  EXPECT_EQ(metaFace().id, bodyFaceFor(kTextSmall).id);
  EXPECT_EQ(metaFace().id, detailFace().id);
}

// #1244: the owner asked for the badge to start in the large size. NodePrefs ships the
// byte, not the enumerator, so this is what makes that byte mean large. The byte itself
// is held to this by a static_assert in BadgeScreens.cpp, which a native test cannot
// reach -- change one without the other and the badge stops building.
TEST(BadgeLayoutTextSize, ABadgeBootsIntoTheLargeFace) {
  EXPECT_EQ(0, (int)kDefaultTextSize);            // the value NodePrefs::ui_text_size holds
  EXPECT_EQ((int)kTextLarge, (int)kDefaultTextSize);
  EXPECT_EQ(fixedFace().id, bodyFaceFor(kDefaultTextSize).id);
}

// #1244: a size nothing ever wrote -- a corrupt preference, or one saved before #1238
// existed -- reads as the shipped default. It used to come back Org_01 while a fresh
// badge booted large, which is two answers to one question.
TEST(BadgeLayoutTextSize, AnUnknownSizeReadsAsTheShippedDefault) {
  for (int size : {99, 3, 255, -1}) {
    SCOPED_TRACE(size);
    EXPECT_EQ(bodyFaceFor(kDefaultTextSize).id, bodyFaceFor(size).id);
  }
}

// #1245: the Screen off setting. The owner, on the bench: fifteen seconds is too short
// by default, and it needs a setting.
TEST(BadgeLayoutScreenOff, TheStepsCycleAndComeBack) {
  uint16_t secs = kScreenOffSteps[0];
  for (int i = 1; i < kScreenOffStepCount; i++) {
    secs = nextScreenOffSecs(secs);
    EXPECT_EQ(kScreenOffSteps[i], secs) << "step " << i;
  }
  EXPECT_EQ(kScreenOffSteps[0], nextScreenOffSecs(secs));   // and round again
}

TEST(BadgeLayoutScreenOff, TheStepsOnlyGetLonger) {
  for (int i = 1; i < kScreenOffStepCount; i++) {
    EXPECT_GT(kScreenOffSteps[i], kScreenOffSteps[i - 1]) << "step " << i;
  }
  EXPECT_EQ(15, kScreenOffSteps[0]);                                   // the shortest is what it was
  EXPECT_EQ(300, kScreenOffSteps[kScreenOffStepCount - 1]);            // five minutes
}

// A value from somewhere else -- the phone, or a build that had different steps -- is not
// a dead end: the row cycles from the shortest step.
TEST(BadgeLayoutScreenOff, AValueOffTheStepsLandsOnOne) {
  for (uint16_t odd : {(uint16_t)0, (uint16_t)1, (uint16_t)45, (uint16_t)600, (uint16_t)65535}) {
    SCOPED_TRACE(odd);
    EXPECT_EQ(kScreenOffSteps[0], nextScreenOffSecs(odd));
  }
}

TEST(BadgeLayoutScreenOff, TheDefaultIsAMinuteAndIsAStep) {
  EXPECT_EQ(60, kDefaultScreenOffSecs);
  bool found = false;
  for (int i = 0; i < kScreenOffStepCount; i++) {
    if (kScreenOffSteps[i] == kDefaultScreenOffSecs) found = true;
  }
  EXPECT_TRUE(found) << "cycling from the default would jump to the shortest step";
}

// #1245: the timeout a board actually waits. This is the arithmetic every auto-off
// deadline is built from, and getting it wrong blanks the screen instantly or never.
TEST(BadgeLayoutScreenOff, ThePreferenceWinsAndTheBoardIsTheFallback) {
  EXPECT_EQ(60000u, screenOffMillis(60, 15000));       // the preference
  EXPECT_EQ(300000u, screenOffMillis(300, 15000));
  EXPECT_EQ(15000u, screenOffMillis(0, 15000));        // none set: the board's own
  EXPECT_EQ(0u, screenOffMillis(0, 0));                // a board that never blanks
  EXPECT_EQ(65535000u, screenOffMillis(65535, 15000)); // and no overflow at the top
}

// The compiled value stays in milliseconds the whole way. Dividing it into seconds first
// would have turned a board compiled with less than a second into one that blanks on the
// next tick, and quietly shortened one compiled between seconds.
TEST(BadgeLayoutScreenOff, ASubSecondBoardStillWaits) {
  EXPECT_EQ(500u, screenOffMillis(0, 500));
  EXPECT_EQ(1u, screenOffMillis(0, 1));
  EXPECT_EQ(15500u, screenOffMillis(0, 15500));
}

// What the row shows for the same pair: a compiled value between seconds rounds up, so
// the row never claims a shorter wait than the display takes.
TEST(BadgeLayoutScreenOff, TheRowNeverClaimsAShorterWaitThanTheDisplayTakes) {
  EXPECT_EQ(60, screenOffSecsShown(60, 15000));
  EXPECT_EQ(15, screenOffSecsShown(0, 15000));
  EXPECT_EQ(16, screenOffSecsShown(0, 15500));   // rounds up, not down
  EXPECT_EQ(1, screenOffSecsShown(0, 1));        // and a sub-second board reads as 1s
  EXPECT_EQ(1, screenOffSecsShown(0, 500));
  EXPECT_EQ(0, screenOffSecsShown(0, 0));        // a board that never blanks has no wait
  EXPECT_EQ(65535, screenOffSecsShown(0, 0xFFFFFFFFu));   // saturates rather than wraps
}

TEST(BadgeLayoutScreenOff, EveryStepHasAShortName) {
  char buf[16];
  screenOffName(15, buf, sizeof buf);   EXPECT_STREQ("15s", buf);
  screenOffName(30, buf, sizeof buf);   EXPECT_STREQ("30s", buf);
  screenOffName(60, buf, sizeof buf);   EXPECT_STREQ("1m", buf);
  screenOffName(120, buf, sizeof buf);  EXPECT_STREQ("2m", buf);
  screenOffName(300, buf, sizeof buf);  EXPECT_STREQ("5m", buf);
  screenOffName(90, buf, sizeof buf);   EXPECT_STREQ("1m30s", buf);   // a value from elsewhere
  screenOffName(0, buf, sizeof buf);    EXPECT_STREQ("-", buf);
}

// The Settings row renders into a 16-byte field, and nothing here may overrun it.
TEST(BadgeLayoutScreenOff, EveryNameFitsTheSettingsRow) {
  char buf[16];
  for (int i = 0; i < kScreenOffStepCount; i++) {
    screenOffName(kScreenOffSteps[i], buf, sizeof buf);
    EXPECT_LT(strlen(buf), sizeof buf);
    EXPECT_LE(textPx(detailFace(), buf), kScreenPx - 2 * kEdgePx);
  }
  screenOffName(65535, buf, sizeof buf);      // the widest a uint16 can be
  EXPECT_LT(strlen(buf), sizeof buf);
}

// #1370: the title bar is pinned to the navigation face while a body keeps its own, so
// the layout is now two-faced. These run every combination -- 3 navigation sizes x 3
// message sizes -- because the failure is a one or two pixel overlap that no single
// combination reveals: with nav and body equal, the old arithmetic and the new agree
// exactly, so a test that only exercised matching faces would pass while the mixed cases
// drew the title over the first row.

TEST(BadgeLayoutTitleChrome, NoCombinationOverlapsTheTitle) {
  for (int nav = kTextLarge; nav < kTextSteps; nav++) {
    for (int msg = kTextLarge; msg < kTextSteps; msg++) {
      const Face& title = titleFaceFor(nav);
      const Face& body = bodyFaceFor(msg);
      // The first content row must begin at or after the bottom of the title bar.
      EXPECT_GE(rowYUnderTitle(title, body, 1), title.row_px)
          << "nav " << nav << " msg " << msg << ": content starts inside the title";
      // And the title itself still starts at the top.
      EXPECT_EQ(0, rowYUnderTitle(title, body, 0)) << "nav " << nav << " msg " << msg;
    }
  }
}

TEST(BadgeLayoutTitleChrome, TheLastContentRowFitsInEveryCombination) {
  for (int nav = kTextLarge; nav < kTextSteps; nav++) {
    for (int msg = kTextLarge; msg < kTextSteps; msg++) {
      const Face& title = titleFaceFor(nav);
      const Face& body = bodyFaceFor(msg);
      const int rows = rowsUnderTitle(title, body);
      EXPECT_GT(rows, 0) << "nav " << nav << " msg " << msg;
      const int bottom = rowYUnderTitle(title, body, rows) + body.row_px;
      EXPECT_LE(bottom, kScreenRowsPx)
          << "nav " << nav << " msg " << msg << ": last row runs off the screen";
    }
  }
}

TEST(BadgeLayoutTitleChrome, RowsAreContiguousWithNoGapUnderTheTitle) {
  // Every content row sits exactly one body row after the previous one, and the first
  // sits flush under the title -- no gap, no overlap, at any combination.
  for (int nav = kTextLarge; nav < kTextSteps; nav++) {
    for (int msg = kTextLarge; msg < kTextSteps; msg++) {
      const Face& title = titleFaceFor(nav);
      const Face& body = bodyFaceFor(msg);
      EXPECT_EQ(title.row_px, rowYUnderTitle(title, body, 1)) << "nav " << nav << " msg " << msg;
      for (int r = 2; r <= rowsUnderTitle(title, body); r++) {
        EXPECT_EQ(body.row_px,
                  rowYUnderTitle(title, body, r) - rowYUnderTitle(title, body, r - 1))
            << "nav " << nav << " msg " << msg << " row " << r;
      }
    }
  }
}

TEST(BadgeLayoutTitleChrome, NavigationScreensAreUnchanged) {
  // Where the title and the body are the same face -- every navigation screen, and every
  // other variant, which never sets a separate message size -- the new arithmetic must
  // reproduce the old exactly: same row count, same positions. This is what makes the
  // change safe for the sixty variants that were not asked to change.
  for (int size = kTextLarge; size < kTextSteps; size++) {
    const Face& f = bodyFaceFor(size);
    EXPECT_EQ(rowsFor(f) - 1, rowsUnderTitle(f, f)) << "step " << size;
    for (int r = 0; r <= rowsFor(f) - 1; r++) {
      // The old arithmetic, written out rather than called: BadgeUi.h's rowY() is
      // `row * f.row_px` and lives in the badge UI, which this native test does not
      // include. Pinning the formula here is the stronger check anyway -- it would still
      // catch a change made to rowY() itself.
      EXPECT_EQ(r * f.row_px, rowYUnderTitle(f, f, r)) << "step " << size << " row " << r;
    }
  }
}

TEST(BadgeLayoutTitleChrome, TheRowCountDoesNotChangeForAnyCombination) {
  // A happy accident worth pinning rather than relying on silently: on this 64 px screen,
  // with these three faces, the rows that fit under a title of one face equal the rows
  // the old single-face arithmetic gave. So pinning the title moves content down by a
  // pixel or two but never costs a row -- and if a future face breaks that, this says so
  // instead of a screen quietly losing its last line.
  for (int nav = kTextLarge; nav < kTextSteps; nav++) {
    for (int msg = kTextLarge; msg < kTextSteps; msg++) {
      const Face& title = titleFaceFor(nav);
      const Face& body = bodyFaceFor(msg);
      EXPECT_EQ(rowsFor(body) - 1, rowsUnderTitle(title, body))
          << "nav " << nav << " msg " << msg;
    }
  }
}

// Each step down fits at least as many rows and characters as the one above.

TEST(BadgeLayoutTextSize, StepsGetSmaller) {
  int rows = 0, width = 0;
  for (int size = kTextLarge; size < kTextSteps; size++) {
    const Face& f = bodyFaceFor(size);
    EXPECT_GE(rowsFor(f), rows) << "step " << size;
    EXPECT_GE(kScreenPx / charPx(f, 'M'), width) << "step " << size;
    rows = rowsFor(f);
    width = kScreenPx / charPx(f, 'M');
  }
  EXPECT_EQ(8, rowsFor(bodyFaceFor(kTextLarge)));
  EXPECT_EQ(9, rowsFor(bodyFaceFor(kTextMedium)));
  EXPECT_EQ(10, rowsFor(bodyFaceFor(kTextSmall)));
}

// Every screen draws a title and then rows under it, and the GPS screen puts its last
// action on the final row. At each step that row has to be on the screen.
TEST(BadgeLayoutTextSize, TheLastRowFitsAtEveryStep) {
  for (int size = kTextLarge; size < kTextSteps; size++) {
    const Face& f = bodyFaceFor(size);
    const int list_rows = rowsFor(f) - 1;   // what the screens call kListRows
    EXPECT_GE(list_rows, 7) << "step " << size;
    EXPECT_LE((1 + list_rows - 1) * f.row_px + f.row_px, kScreenRowsPx) << "step " << size;
  }
}

// The Status screen's title is the body face and its lines are the detail face, so the
// lines have to fit in what the title leaves.
TEST(BadgeLayoutTextSize, StatusLinesFitUnderEveryTitle) {
  for (int size = kTextLarge; size < kTextSteps; size++) {
    const int title = bodyFaceFor(size).row_px;
    const int lines = (kScreenRowsPx - title - detailFace().row_px) / detailFace().row_px;
    EXPECT_GE(lines, 7) << "step " << size;   // six status lines and the footer
  }
}

TEST(BadgeLayoutTextSize, StepsAreNamed) {
  EXPECT_STREQ("large", textSizeName(kTextLarge));
  EXPECT_STREQ("medium", textSizeName(kTextMedium));
  EXPECT_STREQ("small", textSizeName(kTextSmall));
}

TEST(BadgeLayoutFace, FitPxCutsToWhatFits) {
  const Face& body = bodyFace();
  EXPECT_EQ(0, fitPx(body, "Offband-peer", 2));
  EXPECT_EQ(12, fitPx(body, "Offband-peer", 128));
  const int n = fitPx(body, "Offband-peer", textPx(body, "Off"));
  EXPECT_EQ(3, n);
}

// A channel message: the sender's tag in the left kTagPx of the FIRST row, its text after
// the tag on that row, and every row below reclaiming the tag column (design 1a, "Thread
// settled", as corrected by #1685).
TEST(BadgeLayoutThread, ChannelMessageTagsItsFirstRow) {
  const MsgView msgs[] = {{false, "Offband-peer", "anyone at the CTF table?"}};
  Row rows[8];
  const int n = layoutThread(kFixed, msgs, 1, true, -1, rows, 8);
  // #1669 took this to three rows when kTagPx went 30 -> 60 for the owner's 10-character
  // tag. #1685 brings it back to two: the tag is drawn once, so only the first row has to
  // clear it. The text is unchanged either way -- see WideningTheTagCostsROWS_NeverTEXT.
  ASSERT_EQ(2, n);
  EXPECT_TRUE(rows[0].first);
  EXPECT_EQ(kTagPx + kGapPx, rows[0].x_px);
  EXPECT_EQ("anyone at", rowText(msgs, rows[0]));
  EXPECT_FALSE(rows[1].first);
  EXPECT_EQ(contIndentPx(kFixed), rows[1].x_px)
      << "row 1 clears the hanging indent, not the whole tag column";
  EXPECT_EQ("the CTF table?", rowText(msgs, rows[1]));
  EXPECT_TRUE(rows[1].last);
}

// #1685, the regression this exists to catch. A tester photographed a long channel
// message whose every row started past the tag, leaving the bottom-left of the panel
// blank: "after the first line the message text could use more of the screen."
TEST(BadgeLayoutThread, ContinuationRowsReclaimTheTagColumn) {
  // The reported shape: one long message that wraps well past the tag's single row.
  const char* body = "SPAM okimesh.org OhioSender: KF8DDW Hops: 0 Path: EF3F 42EA 4AAB DA50";
  const MsgView msgs[] = {{false, "Offband-peer", body}};
  Row rows[32];
  const int n = layoutThread(kFixed, msgs, 1, true, -1, rows, 32);
  ASSERT_GT(n, 2) << "this body must wrap several times for the test to mean anything";

  EXPECT_EQ(kTagPx + kGapPx, rows[0].x_px) << "row 0 still clears the tag";
  for (int i = 1; i < n; i++) {
    EXPECT_EQ(contIndentPx(kFixed), rows[i].x_px)
        << "row " << i << " must sit at the hanging indent -- not the full tag column it "
           "used to clear, and not flush left either";
  }

  // The indent has to leave the continuation rows genuinely WIDER than the first, not
  // just shifted. Asserted on the width available rather than the width a particular
  // string happened to use: with this body the used widths differ by a single pixel, so
  // a span-based assertion would pass or fail on the wrap point rather than on the rule.
  const int first_px = kScreenPx - kEdgePx - (kTagPx + kGapPx);
  const int rest_px  = kScreenPx - kEdgePx - contIndentPx(kFixed);
  EXPECT_GT(rest_px, first_px)
      << "the hanging indent ate the width it was supposed to hand back";
}

// The caret owns the left edge when a message is selected, so a continuation row returns
// to the caret, not to zero. Without this the text would paint over the caret column.
TEST(BadgeLayoutThread, ASelectedMessageKeepsItsCaretColumnOnEveryRow) {
  const MsgView msgs[] = {{false, "Offband-peer", "anyone at the CTF table?"}};
  Row rows[8];
  const int n = layoutThread(kFixed, msgs, 1, true, 0, rows, 8);
  const int caret_px = charPx(kFixed, '>') + 1;
  ASSERT_GE(n, 2);
  EXPECT_EQ(kTagPx + kGapPx + caret_px, rows[0].x_px);
  EXPECT_EQ(caret_px + contIndentPx(kFixed), rows[1].x_px)
      << "a continuation row sits at caret + hanging indent; dropping the caret term "
         "would paint message text over the caret column";
}

// One sender in a DM, so no tag: the text gets the whole width.
TEST(BadgeLayoutThread, DmMessageUsesTheWholeWidth) {
  const MsgView msgs[] = {{false, "", "see you at the CTF table"}};
  Row rows[8];
  const int n = layoutThread(kFixed, msgs, 1, false, -1, rows, 8);
  ASSERT_EQ(2, n);
  EXPECT_EQ(0, rows[0].x_px);
  EXPECT_EQ("see you at the CTF", rowText(msgs, rows[0]));
}

// Mine sit flush right, clear of the status mark at the edge.
TEST(BadgeLayoutThread, OwnMessagesAreRightAligned) {
  const MsgView msgs[] = {{true, "", "omw, 5 min"}};
  Row rows[8];
  ASSERT_EQ(1, layoutThread(kFixed, msgs, 1, true, -1, rows, 8));
  EXPECT_EQ(kScreenPx - kMarkPx - kEdgePx - 10 * kCellPx, rows[0].x_px);
  EXPECT_TRUE(rows[0].first);
  EXPECT_TRUE(rows[0].last);
}

// The body face measures each character, so my message still ends at the same edge.
TEST(BadgeLayoutThread, OwnMessagesAreRightAlignedInTheBodyFace) {
  const Face& body = bodyFace();
  const MsgView msgs[] = {{true, "", "omw, 5 min"}};
  Row rows[8];
  ASSERT_EQ(1, layoutThread(body, msgs, 1, true, -1, rows, 8));
  EXPECT_EQ(kScreenPx - kMarkPx - kEdgePx - textPx(body, "omw, 5 min"), rows[0].x_px);
}

TEST(BadgeLayoutThread, MessagesStayInOrder) {
  const MsgView msgs[] = {{false, "Offband-peer", "one"}, {true, "", "two"}, {false, "Stryc", "three"}};
  Row rows[8];
  ASSERT_EQ(3, layoutThread(kFixed, msgs, 3, true, -1, rows, 8));
  EXPECT_EQ(0, rows[0].msg);
  EXPECT_EQ(1, rows[1].msg);
  EXPECT_EQ(2, rows[2].msg);
}

// The selected message: a caret at the left on each of its rows, everything else clear
// of it, and one meta row after it (design 1a, "Message selected").
TEST(BadgeLayoutThread, SelectedMessageGetsACaretAndAMetaRow) {
  const MsgView msgs[] = {{false, "Offband-peer", "anyone?"}, {false, "Stryc", "flag drop at the CTF table"}};
  Row rows[8];
  const int n = layoutThread(kFixed, msgs, 2, true, 1, rows, 8);
  // Four rows: "anyone?", TWO rows of the selected message, and the meta row. #1669 made
  // this five by widening the tag; #1685 gives the second row the tag column back and it
  // returns to four. The first row is still the tightest case on the whole screen --
  // 128 - 1 - 62 - 7 px, the caret and the widened tag coming off the same line.
  const int caret_px = charPx(kFixed, '>') + 1;
  ASSERT_EQ(4, n);
  EXPECT_FALSE(rows[0].caret);
  EXPECT_TRUE(rows[1].caret);
  EXPECT_EQ(kTagPx + kGapPx + caret_px, rows[1].x_px);   // clear of both tag and caret
  EXPECT_EQ("flag drop", rowText(msgs, rows[1]));
  EXPECT_TRUE(rows[2].caret);
  EXPECT_EQ(caret_px + contIndentPx(kFixed), rows[2].x_px)
      << "clear of the caret and the hanging indent, but no longer of the whole tag";
  EXPECT_EQ("at the CTF table", rowText(msgs, rows[2]));
  EXPECT_EQ(RowKind::Meta, rows[3].kind);
  EXPECT_EQ(1, rows[3].msg);
}

// The caret takes the body face's own '>' width, not a cell.
TEST(BadgeLayoutThread, TheBodyFaceShiftsForItsOwnCaret) {
  const Face& body = bodyFace();
  const MsgView msgs[] = {{false, "Offband-peer", "anyone at the CTF table?"}};
  Row rows[8];
  ASSERT_LE(1, layoutThread(body, msgs, 1, true, 0, rows, 8));
  EXPECT_TRUE(rows[0].caret);
  EXPECT_EQ(kTagPx + kGapPx + charPx(body, '>') + 1, rows[0].x_px);
}

TEST(BadgeLayoutThread, StopsAtMaxRows) {
  const MsgView msgs[] = {{false, "", "aaaa bbbb cccc dddd eeee ffff gggg hhhh iiii jjjj kkkk llll mmmm nnnn"}};
  Row rows[3];
  EXPECT_EQ(3, layoutThread(kFixed, msgs, 1, false, -1, rows, 3));
}

// With nothing selected, the newest rows sit at the bottom.
TEST(BadgeLayoutThreadTop, NewestAtTheBottom) {
  Row rows[10] = {};
  EXPECT_EQ(3, threadTop(rows, 10, 7, -1));
  EXPECT_EQ(0, threadTop(rows, 4, 7, -1));
}

// A selected message scrolls into view, as low on screen as it can sit.
TEST(BadgeLayoutThreadTop, SelectionScrollsIntoView) {
  Row rows[10] = {};
  for (int i = 0; i < 10; i++) rows[i].msg = (uint8_t)(i / 2);   // five messages of two rows
  EXPECT_EQ(0, threadTop(rows, 10, 7, 0));   // message 0 is rows 0-1: scroll to the top
  EXPECT_EQ(3, threadTop(rows, 10, 7, 4));   // the newest is already in view
  EXPECT_EQ(2, threadTop(rows, 10, 7, 1));   // rows 2-3: top goes to 2
}

// The inbox keeps one row of context above the selection.
TEST(BadgeLayoutListTop, KeepsContextAboveTheSelection) {
  EXPECT_EQ(0, listTop(0, 10, 7));
  EXPECT_EQ(0, listTop(1, 10, 7));
  EXPECT_EQ(3, listTop(4, 10, 7));
  EXPECT_EQ(3, listTop(9, 10, 7));   // never past the end
  EXPECT_EQ(0, listTop(2, 3, 7));    // everything fits
}

// A selected row too long for its box holds, slides to show its end, holds, and
// starts over (design 2a, "marquee-on-select").
TEST(BadgeLayoutMarquee, HoldsSlidesHolds) {
  EXPECT_EQ(0, marqueeOffset(100, 128, 5000));        // fits: never moves
  EXPECT_EQ(0, marqueeOffset(228, 128, 0));
  EXPECT_EQ(0, marqueeOffset(228, 128, kMarqueeHoldMs - 1));
  EXPECT_EQ(1, marqueeOffset(228, 128, kMarqueeHoldMs + kMarqueeMsPerPx));
  const uint32_t slide_end = kMarqueeHoldMs + 100 * kMarqueeMsPerPx;
  EXPECT_EQ(100, marqueeOffset(228, 128, slide_end));
  EXPECT_EQ(100, marqueeOffset(228, 128, slide_end + kMarqueeHoldMs - 1));
  EXPECT_EQ(0, marqueeOffset(228, 128, slide_end + kMarqueeHoldMs));   // round again
}

// ---- the GPS mode row (#1557) ----------------------------------------------------------

namespace {
std::string gpsValue(offband::GpsActivity a, uint32_t wait_s) {
  char buf[24];
  badgeui::formatGpsModeValue(a, wait_s, buf, sizeof(buf));
  return std::string(buf);
}
std::string gpsLabel(offband::GpsMode m) {
  char buf[24];
  badgeui::formatGpsModeLabel(m, buf, sizeof(buf));
  return std::string(buf);
}
std::string dur(uint32_t s) {
  char buf[8];
  badgeui::formatShortDuration(s, buf, sizeof(buf));
  return std::string(buf);
}
}  // namespace

// Rounding UP, so the number only ever decreases. Rounding down would show "1m" with 70 s
// left and still "1m" ten seconds later, which reads as a stuck screen.
TEST(GpsModeRow, ShortDurationRoundsUpSoItOnlyCountsDown) {
  EXPECT_EQ("now", dur(0));
  EXPECT_EQ("45s", dur(45));
  EXPECT_EQ("59s", dur(59));
  EXPECT_EQ("1m", dur(60));
  EXPECT_EQ("2m", dur(61));     // rounds up, not down to 1m
  EXPECT_EQ("30m", dur(1800));
  EXPECT_EQ("1h", dur(3600));
  EXPECT_EQ("2h", dur(3601));
  EXPECT_EQ("8h", dur(8 * 3600));
}

TEST(GpsModeRow, TheValueSaysWhichOfTheFourThingsIsHappening) {
  EXPECT_EQ("off", gpsValue(offband::GpsActivity::Off, 0));
  EXPECT_EQ("on", gpsValue(offband::GpsActivity::On, 0));
  EXPECT_EQ("seek", gpsValue(offband::GpsActivity::Searching, 0));
  EXPECT_EQ("30m", gpsValue(offband::GpsActivity::Sleeping, 1800));
  EXPECT_EQ("4h", gpsValue(offband::GpsActivity::BackedOff, 4 * 3600));
}

// Sleeping and backed off share the row's value -- both are just a wait -- so the BODY
// line is the only thing that distinguishes them, and it has to. One is normal; the other
// is "cannot get a fix here", which is what a conference attendee indoors will be looking
// at for hours, and it must read as a condition rather than as a fault.
TEST(GpsModeRow, TheBodyLineTellsSleepingFromGivenUp) {
  char buf[32];
  badgeui::formatGpsPowerSaveLine(offband::GpsActivity::Sleeping, 1800, buf, sizeof(buf));
  const std::string sleeping(buf);
  badgeui::formatGpsPowerSaveLine(offband::GpsActivity::BackedOff, 4 * 3600, buf, sizeof(buf));
  const std::string backed(buf);

  EXPECT_EQ(" next try in 30m", sleeping);
  EXPECT_EQ(" no sky; next try 4h", backed);
  EXPECT_NE(sleeping, backed) << "the two waits are indistinguishable on screen";

  // Nothing to explain while searching, or outside Power save -- the body's other lines
  // (position, altitude, time) want the space.
  for (auto a : {offband::GpsActivity::Off, offband::GpsActivity::On,
                 offband::GpsActivity::Searching}) {
    badgeui::formatGpsPowerSaveLine(a, 0, buf, sizeof(buf));
    EXPECT_STREQ("", buf);
  }
}

TEST(GpsModeRow, TheLabelNamesTheMode) {
  EXPECT_EQ("GPS: Off", gpsLabel(offband::GpsMode::Off));
  EXPECT_EQ("GPS: On", gpsLabel(offband::GpsMode::On));
  EXPECT_EQ("GPS: Power save", gpsLabel(offband::GpsMode::PowerSave));
}

// 21 columns is the whole row at the fixed face, shared between label and value, and the
// body line gets the same 21. Both have to fit for every state, or text clips on the badge
// and nobody finds out until the screen is in front of them.
//
// This test is why the copy looks the way it does: the first draft put the explanation in
// the row's value and came to 27 columns.
TEST(GpsModeRow, EveryRowAndBodyLineFitsTwentyOneColumns) {
  const std::vector<offband::GpsActivity> acts = {
      offband::GpsActivity::Off, offband::GpsActivity::On, offband::GpsActivity::Searching,
      offband::GpsActivity::Sleeping, offband::GpsActivity::BackedOff};
  // 8h is the longest wait the backoff cap can produce; 59s the longest short form.
  const std::vector<uint32_t> waits = {0, 59, 1800, 8 * 3600};

  for (auto m : {offband::GpsMode::Off, offband::GpsMode::On, offband::GpsMode::PowerSave}) {
    const std::string label = gpsLabel(m);
    for (auto a : acts) {
      for (uint32_t w : waits) {
        const std::string value = gpsValue(a, w);
        // One leading space, label, one separating space, value.
        EXPECT_LE(1 + label.size() + 1 + value.size(), (size_t)21)
            << "row '" << label << " " << value << "' is "
            << (1 + label.size() + 1 + value.size()) << " columns";

        char buf[32];
        badgeui::formatGpsPowerSaveLine(a, w, buf, sizeof(buf));
        EXPECT_LE(std::strlen(buf), (size_t)21)
            << "body line '" << buf << "' is " << std::strlen(buf) << " columns";
      }
    }
  }
}

// ---- the sender tag's two limits (#1669) ------------------------------------------------
//
// A tester asked for more than 5 characters of the node name; the owner's call was 10.
// The hazard is that the badge's message face is PROPORTIONAL -- bodyFaceFor(kTextMedium)
// returns Org_01 -- so a character count does not bound the pixel width, and a name of
// wide glyphs can paint over the message text. Both limits are therefore pinned here.

TEST(BadgeLayoutTag, TheOwnersFiguresArePinned) {
  EXPECT_EQ(10, kTagChars) << "the owner asked for 10 characters";
  EXPECT_EQ(60, kTagPx) << "10 characters at the 6 px nominal the old 30/5 pairing implied";
}

TEST(BadgeLayoutTag, TenNarrowCharactersFitTheReservation) {
  const Face& body = bodyFace();
  // Narrow glyphs: all ten should survive the pixel cap.
  EXPECT_GE(fitPx(body, "iiiiiiiiii", kTagPx), kTagChars);
  EXPECT_LE(textPx(body, "iiiiiiiiii"), kTagPx);
}

TEST(BadgeLayoutTag, AWideNameIsTruncatedRatherThanOverflowing) {
  const Face& body = bodyFace();
  // The clamp the render applies: at most kTagChars, and never wider than kTagPx.
  for (const char* wide : {"WWWWWWWWWW", "MMMMMMMMMM", "@@@@@@@@@@", "WMWMWMWMWM"}) {
    int n = fitPx(body, wide, kTagPx);
    if (n > kTagChars) n = kTagChars;
    ASSERT_GT(n, 0) << wide;
    const std::string shown(wide, (size_t)n);
    EXPECT_LE(textPx(body, shown.c_str()), kTagPx)
        << wide << " -> " << shown << " overruns the tag reservation and would paint "
        << "over the message text";
    EXPECT_LE(n, kTagChars) << wide;
  }
}

TEST(BadgeLayoutTag, TheWidenedTagStillLeavesUsableMessageWidth) {
  // The cost of the owner's call, stated rather than discovered later: the first row of
  // each message loses the tag's width, continuation rows do not.
  const Face& body = bodyFace();
  const int first_row_px = kScreenPx - (kTagPx + kGapPx);
  EXPECT_GT(fitPx(body, "anyone at the CTF table yet?", first_row_px), 8)
      << "a widened tag must still leave a readable first line";
  // And a continuation row keeps the whole width.
  EXPECT_GT(fitPx(body, "anyone at the CTF table yet?", kScreenPx),
            fitPx(body, "anyone at the CTF table yet?", first_row_px));
}

TEST(BadgeLayoutTag, WideningTheTagCostsROWS_NeverTEXT) {
  // The question this answers, because the cost was once described badly: widening the
  // tag does NOT trim anything out of a message. layoutThread WRAPS; a narrower line
  // means more rows, and every character still appears.
  const char* body_text = "anyone at the CTF table yet? bring the spare antenna";
  const MsgView msgs[] = {{false, "SenderName", body_text}};
  Row rows[32];
  const int n = layoutThread(kFixed, msgs, 1, true, -1, rows, 32);
  ASSERT_GT(n, 1) << "expected this to wrap";

  // Reassemble the rows. Word wrap consumes the space at each break, so joining the
  // row texts with a single space must reproduce the original exactly.
  std::string rebuilt;
  for (int i = 0; i < n; i++) {
    if (i) rebuilt += " ";
    rebuilt += rowText(msgs, rows[i]);
  }
  EXPECT_EQ(std::string(body_text), rebuilt)
      << "wrapping lost or duplicated text -- " << n << " rows";

  // The cost is confined to the first row. #1685: the tag is drawn once, so only row 0
  // pays for it; everything below runs the full width. Measured on this body, the old
  // every-row indent took 6 rows where this takes 4.
  EXPECT_EQ(kTagPx + kGapPx, rows[0].x_px) << "row 0 carries the tag and clears it";
  for (int i = 1; i < n; i++) {
    EXPECT_EQ(contIndentPx(kFixed), rows[i].x_px)
        << "row " << i << ": no tag on this row, so only the hanging indent";
  }
  EXPECT_EQ(4, n) << "this body should take 4 rows: the every-row indent needed 6, and "
                     "the 4-character hanging indent costs nothing back on this one";
}

// #1685: the two widths are what makes the hanging indent possible, so test the wrap
// itself and not only the thread layout that calls it.
TEST(BadgeLayoutWrap, HangingGivesTheFirstLineItsOwnWidth) {
  const char* text = "aaa bbb ccc ddd";
  Span wide[8], hanging[8];
  // Uniform: every line gets 12 px (two 6 px cells).
  const int uniform_n = wrapHanging(kFixed, text, 2 * kCellPx, 2 * kCellPx, wide, 8);
  // Hanging: the first line gets 12 px, the rest the whole string's worth.
  const int hanging_n = wrapHanging(kFixed, text, 2 * kCellPx, 64 * kCellPx, hanging, 8);
  EXPECT_GT(uniform_n, hanging_n) << "a wider continuation must need fewer lines";
  EXPECT_EQ(2, hanging_n);
  EXPECT_EQ("aa", std::string(text + hanging[0].start, hanging[0].len));
  EXPECT_EQ("a bbb ccc ddd", std::string(text + hanging[1].start, hanging[1].len));
}

// wrap() is now a delegation, so prove it still means what every other caller assumes.
TEST(BadgeLayoutWrap, TheUniformWrapIsTheHangingWrapWithEqualWidths) {
  const char* text = "anyone at the CTF table yet? bring the spare antenna";
  Span a[16], b[16];
  const int na = wrap(kFixed, text, 10 * kCellPx, a, 16);
  const int nb = wrapHanging(kFixed, text, 10 * kCellPx, 10 * kCellPx, b, 16);
  ASSERT_EQ(na, nb);
  for (int i = 0; i < na; i++) {
    EXPECT_EQ(a[i].start, b[i].start) << "line " << i;
    EXPECT_EQ(a[i].len, b[i].len) << "line " << i;
  }
}

// #1669: the hanging indent is FOUR CHARACTERS, not twenty-four pixels. Those are the
// same number at two of the three text sizes and different at the third, which is
// exactly how a hardcoded constant would survive review and then be wrong on the small
// face. Owner: "if it's variable by font size, you adjust by font size."
TEST(BadgeLayoutTag, TheHangingIndentScalesWithTheTextSize) {
  const Face& large  = bodyFaceFor(kTextLarge);
  const Face& medium = bodyFaceFor(kTextMedium);
  const Face& small  = bodyFaceFor(kTextSmall);

  // Four of the face's own character cells, whatever that face is.
  EXPECT_EQ(4 * large.missing,  contIndentPx(large));
  EXPECT_EQ(4 * medium.missing, contIndentPx(medium));
  EXPECT_EQ(4 * small.missing,  contIndentPx(small));

  // And it really does differ, so the test above is not comparing a constant to itself.
  EXPECT_NE(contIndentPx(small), contIndentPx(large))
      << "the small face has a narrower cell; if these match, the indent stopped "
         "following the face and a hardcoded pixel count crept back in";
  EXPECT_LT(contIndentPx(small), contIndentPx(large));
}

// The indent must never eat so much of the row that a continuation line is narrower than
// the first -- that would invert the whole point of #1685.
TEST(BadgeLayoutTag, TheIndentNeverCostsMoreThanTheTagItReplaces) {
  for (int size = 0; size < kTextSteps; size++) {
    const Face& f = bodyFaceFor(size);
    EXPECT_LT(contIndentPx(f), kTagPx + kGapPx)
        << "text size " << size << ": the hanging indent is at least as wide as the tag "
           "column, so continuation rows gained nothing";
  }
}

TEST(BadgeLayoutTag, TheStoreIsTheHardCeiling) {
  // BadgeStore::kSenderLen is 16 including the NUL, so 15 characters is the most that can
  // ever reach this layout regardless of kTagChars. Raising kTagChars past it would be
  // asking for characters the store cannot supply.
  EXPECT_LE(kTagChars, 15) << "kTagChars exceeds what BadgeStore::kSenderLen can hold";
}

// ---- what a client may set (#1788) ---------------------------------------------------

// Exactly the steps the Screen off row cycles through -- including the default -- and
// nothing between them, nothing past them, and not 0.
TEST(ClientScreenOff, OnlyTheRowsStepsAreAccepted) {
  for (int i = 0; i < kScreenOffStepCount; i++) EXPECT_TRUE(isScreenOffStep(kScreenOffSteps[i]));
  EXPECT_TRUE(isScreenOffStep(kDefaultScreenOffSecs));
  for (uint16_t s : {0, 1, 14, 16, 29, 31, 45, 90, 299, 301, 600, 65535}) {
    EXPECT_FALSE(isScreenOffStep(s)) << s << " s";
  }
}

// Every step the row can land on is one nextScreenOffSecs() reaches, so the two cannot
// disagree about what the row offers.
TEST(ClientScreenOff, TheStepsAreWhatTheRowCycles) {
  uint16_t s = kScreenOffSteps[0];
  for (int i = 0; i < kScreenOffStepCount; i++) {
    EXPECT_TRUE(isScreenOffStep(s));
    s = nextScreenOffSecs(s);
  }
  EXPECT_EQ(kScreenOffSteps[0], s) << "the cycle must come back round";
}

TEST(ClientTextSize, TheThreeSizesAndNothingElse) {
  EXPECT_TRUE(isTextSize(kTextLarge));
  EXPECT_TRUE(isTextSize(kTextMedium));
  EXPECT_TRUE(isTextSize(kTextSmall));
  EXPECT_FALSE(isTextSize(kTextSteps));
  EXPECT_FALSE(isTextSize(0xFF));
}

// ---- #1953: the BLE PIN ---------------------------------------------------------------

TEST(BlePin, DoubleSizeWhereItFits) {
  EXPECT_EQ(2, pinScale(41)) << "the Status screen's rows, no breadcrumb, tallest title";
  EXPECT_EQ(2, pinScale(47)) << "with the breadcrumb, which still leaves the rule its pixel";
}

TEST(BlePin, FallsBackRatherThanPaintOverARow) {
  EXPECT_EQ(1, pinScale(48)) << "one more pixel of rows would put the rule on the last row";
  EXPECT_EQ(1, pinScale(53));
}

TEST(BlePin, EverySizeSitsOnTheScreen) {
  EXPECT_EQ(56, pinFootY(1));
  EXPECT_EQ(48, pinFootY(2));
  EXPECT_LE(kPinDigits * 6 * 2 + kEdgePx, kScreenPx) << "six double-size digits fit across";
  EXPECT_LE(14 * 6, kScreenPx) << "' BT pin 123456' fits in the built-in face";
}

// Every row the zone picker lists, "not set" included, and nothing past the table.
TEST(ClientTimeZone, EveryListedZoneAndNothingPastIt) {
  for (int z = 0; z < offband::tz::kZoneCount; z++) EXPECT_TRUE(offband::tz::isStorable(z));
  EXPECT_TRUE(offband::tz::isStorable(offband::tz::kNotSet));
  EXPECT_FALSE(offband::tz::isStorable(offband::tz::kZoneCount));
  EXPECT_FALSE(offband::tz::isStorable(-1));
  EXPECT_FALSE(offband::tz::isStorable(255));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
