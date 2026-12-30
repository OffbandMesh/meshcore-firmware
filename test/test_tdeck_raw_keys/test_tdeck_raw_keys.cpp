// #1740: the T-Deck keyboard's raw mode, its key map and sticky Shift/Sym.
// A transposed table types the wrong letter on every key; a latch that never
// clears turns a whole message into capitals; a hold that also latches makes
// the key after a held-Shift capital a surprise; a key-mode reply taken for a
// matrix would press phantom keys.

#include <gtest/gtest.h>

#include <string>

#include "helpers/gui/KeyInput.h"
#include "helpers/gui/TDeckRawKeys.h"

using namespace offband::gui;

namespace {

struct Pos {
  uint8_t row, col;
};
// Positions from LilyGo's keyboard sketch (rows/cols in its scan order).
constexpr Pos kQ{0, 0}, kE{0, 1}, kA{3, 0}, kB{4, 3}, kM{5, 4}, kSpace{5, 0};
constexpr Pos kSym{2, 0}, kRShift{3, 2}, kLShift{6, 1}, kAlt{4, 0}, kEnter{3, 3}, kBsp{3, 4};
constexpr Pos kMic{6, 0}, kDollar{4, 4};

// Drives TDeckRawKeys with a held-key set, one raw read per change.
class Kb {
public:
  std::string typed;
  int backlight = 0;
  bool last_tapped = false;
  uint32_t now = 1000;

  void down(Pos p) { set(p, true); }
  void up(Pos p) { set(p, false); }
  void tap(Pos p) {
    down(p);
    up(p);
  }
  void send() {
    TDeckKeyOut out[TDeckRawKeys::kMaxOut];
    const uint8_t n = keys.update(bits, sizeof bits, now, out, TDeckRawKeys::kMaxOut);
    for (uint8_t i = 0; i < n; i++) take(out[i]);
    now += 30;
  }
  void take(const TDeckKeyOut& o) {
    if (o.backlight) {
      backlight++;
      return;
    }
    last_tapped = o.tapped_shift;
    if (o.byte == 0x0D) typed += "<E>";
    else if (o.byte == 0x08) typed += "<B>";
    else typed += char(o.byte);
  }

  // Two changes landing in one 10 ms poll.
  void roll(Pos release, Pos press) {
    bits[release.col] &= uint8_t(~(1u << release.row));
    bits[press.col] |= uint8_t(1u << press.row);
    send();
  }
  void chord(Pos a, Pos b) {
    bits[a.col] |= uint8_t(1u << a.row);
    bits[b.col] |= uint8_t(1u << b.row);
    send();
  }

  TDeckRawKeys keys;
  uint8_t bits[kTDeckRawLen] = {};

private:
  void set(Pos p, bool on) {
    if (on) bits[p.col] |= uint8_t(1u << p.row);
    else bits[p.col] &= uint8_t(~(1u << p.row));
    send();
  }
};

}  // namespace

// --- the key map ---

TEST(TDeckRawKeyMap, LettersAtTheirScanPositions) {
  EXPECT_EQ(tdeckKeyAt(0, 0).plain, 'q');
  EXPECT_EQ(tdeckKeyAt(0, 4).plain, 'o');
  EXPECT_EQ(tdeckKeyAt(1, 4).plain, 'l');
  EXPECT_EQ(tdeckKeyAt(5, 4).plain, 'm');
  EXPECT_EQ(tdeckKeyAt(6, 4).plain, 'k');
  EXPECT_EQ(tdeckKeyAt(3, 1).plain, 'p');
}

TEST(TDeckRawKeyMap, EveryLetterOnceAndTheModifiersWhereTheSketchScansThem) {
  int letters[26] = {};
  int shifts = 0, syms = 0, alts = 0;
  for (uint8_t r = 0; r < kTDeckKeyRows; r++) {
    for (uint8_t c = 0; c < kTDeckKeyCols; c++) {
      const TKeyCap k = tdeckKeyAt(r, c);
      if (k.kind == TKey::Char && k.plain >= 'a' && k.plain <= 'z') letters[k.plain - 'a']++;
      shifts += k.kind == TKey::Shift;
      syms += k.kind == TKey::Sym;
      alts += k.kind == TKey::Alt;
    }
  }
  for (int i = 0; i < 26; i++) EXPECT_EQ(letters[i], 1) << char('a' + i);
  EXPECT_EQ(shifts, 2);
  EXPECT_EQ(syms, 1);
  EXPECT_EQ(alts, 1);
  EXPECT_EQ(tdeckKeyAt(kSym.row, kSym.col).kind, TKey::Sym);
  EXPECT_EQ(tdeckKeyAt(kRShift.row, kRShift.col).kind, TKey::Shift);
  EXPECT_EQ(tdeckKeyAt(kLShift.row, kLShift.col).kind, TKey::Shift);
  EXPECT_EQ(tdeckKeyAt(kEnter.row, kEnter.col).kind, TKey::Enter);
  EXPECT_EQ(tdeckKeyAt(kBsp.row, kBsp.col).kind, TKey::Backspace);
}

TEST(TDeckRawKeyMap, NegativeOutsideTheMatrixIsNone) {
  EXPECT_EQ(tdeckKeyAt(7, 0).kind, TKey::None);
  EXPECT_EQ(tdeckKeyAt(0, 5).kind, TKey::None);
  EXPECT_EQ(tdeckKeyAt(255, 255).kind, TKey::None);
}

// --- raw reads ---

TEST(TDeckRawRead, NegativeBit7OrWrongLengthIsRejectedAndChangesNothing) {
  const uint8_t bad[5] = {0x80, 0, 0, 0, 0};
  EXPECT_FALSE(tdeckRawValid(bad, 5));
  const uint8_t q[5] = {0x01, 0, 0, 0, 0};
  EXPECT_FALSE(tdeckRawValid(q, 4));
  EXPECT_FALSE(tdeckRawValid(nullptr, 5));
  TDeckRawKeys k;
  TDeckKeyOut out[8];
  EXPECT_EQ(k.update(bad, 5, 0, out, 8), 0);
  // The rejected read left no state behind: q still types once from clear.
  EXPECT_EQ(k.update(q, 5, 0, out, 8), 1);
  EXPECT_EQ(out[0].byte, 'q');
}

TEST(TDeckRawRead, KeyModeReplyIsRecognizedForTheDiagLog) {
  const uint8_t key_mode_q[5] = {'q', 0xFF, 0xFF, 0xFF, 0xFF};
  EXPECT_TRUE(tdeckRawLooksLikeKeyMode(key_mode_q, 5));
  EXPECT_FALSE(tdeckRawValid(key_mode_q, 5));
  const uint8_t matrix_q[5] = {0x01, 0, 0, 0, 0};
  EXPECT_FALSE(tdeckRawLooksLikeKeyMode(matrix_q, 5));
  // A message's first letter is usually a capital, typed with Shift held.
  const uint8_t key_mode_cap_h[5] = {'H', 0, 0, 0, 0};
  EXPECT_TRUE(tdeckRawLooksLikeKeyMode(key_mode_cap_h, 5));
}

TEST(TDeckRawRead, NegativeOrdinaryChordsInColumnZeroAreNotKeyMode) {
  // Sym+Q, Space+Q (a fast "q "), Shift+A (Shift is in another column), idle.
  const uint8_t reads[][5] = {{0x05, 0, 0, 0, 0}, {0x21, 0, 0, 0, 0}, {0x08, 0, 0x08, 0, 0}, {0, 0, 0, 0, 0}};
  for (const auto& r : reads) EXPECT_FALSE(tdeckRawLooksLikeKeyMode(r, 5));
  EXPECT_FALSE(tdeckRawLooksLikeKeyMode(nullptr, 5));
  EXPECT_FALSE(tdeckRawLooksLikeKeyMode(reads[0], 0));
}

TEST(TDeckRawVerdict, AMatrixReadIsMatrixAndClearsTheBadRun) {
  RawProbe p;
  p.bad_reads = 2;
  const uint8_t q[5] = {0x01, 0, 0, 0, 0};
  EXPECT_EQ(tdeckRawVerdict(q, 5, &p), RawVerdict::Matrix);
  EXPECT_EQ(p.bad_reads, 0);
  const uint8_t idle[5] = {};
  EXPECT_EQ(tdeckRawVerdict(idle, 5, &p), RawVerdict::Matrix);
}

TEST(TDeckRawVerdict, ALetterIsKeyModeAtOnce) {
  RawProbe p;
  const uint8_t key_mode_h[5] = {'h', 0, 0, 0, 0};
  EXPECT_EQ(tdeckRawVerdict(key_mode_h, 5, &p), RawVerdict::KeyMode);
  EXPECT_EQ(tdeckKeyModeChar(key_mode_h, 5), 'h');
}

TEST(TDeckRawVerdict, ThreeBadReadsInARowAreKeyModeAndTwoAreNot) {
  RawProbe p;
  const uint8_t filler[5] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF};   // key mode's idle byte and 0xFF filler
  EXPECT_EQ(tdeckRawVerdict(filler, 5, &p), RawVerdict::Ignore);
  EXPECT_EQ(tdeckRawVerdict(filler, 5, &p), RawVerdict::Ignore);
  EXPECT_EQ(tdeckRawVerdict(filler, 5, &p), RawVerdict::KeyMode);
  EXPECT_EQ(p.bad_reads, 0);
  EXPECT_EQ(tdeckKeyModeChar(filler, 5), 0);   // nothing was typed
}

TEST(TDeckRawVerdict, NegativeAGoodReadBetweenBadOnesRestartsTheCount) {
  RawProbe p;
  const uint8_t filler[5] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF};
  const uint8_t idle[5] = {};
  EXPECT_EQ(tdeckRawVerdict(filler, 5, &p), RawVerdict::Ignore);
  EXPECT_EQ(tdeckRawVerdict(filler, 5, &p), RawVerdict::Ignore);
  EXPECT_EQ(tdeckRawVerdict(idle, 5, &p), RawVerdict::Matrix);
  EXPECT_EQ(tdeckRawVerdict(filler, 5, &p), RawVerdict::Ignore);
}

TEST(TDeckRawVerdict, NegativeAShortReadTeachesNothing) {
  RawProbe p;
  p.bad_reads = 1;
  const uint8_t key_mode_h[5] = {'h', 0, 0, 0, 0};
  EXPECT_EQ(tdeckRawVerdict(key_mode_h, 1, &p), RawVerdict::Ignore);
  EXPECT_EQ(tdeckRawVerdict(nullptr, 5, &p), RawVerdict::Ignore);
  EXPECT_EQ(p.bad_reads, 1);   // a failed read neither counts as bad nor clears the run
}

// The three fillers key mode's four unsent bytes might come back as.
TEST(TDeckRawVerdict, ADigitWithFFFillerIsKeyModeAtOnceAndKeepsTheDigit) {
  RawProbe p;
  const uint8_t one[5] = {'1', 0xFF, 0xFF, 0xFF, 0xFF};
  EXPECT_EQ(tdeckRawVerdict(one, 5, &p), RawVerdict::KeyMode);
  EXPECT_EQ(tdeckKeyModeChar(one, 5), '1');
}

TEST(TDeckRawVerdict, TheByteRepeatedIsKeyMode) {
  RawProbe p;
  const uint8_t space[5] = {0x20, 0x20, 0x20, 0x20, 0x20};   // as a matrix: Space, Z, C, N, M at once
  EXPECT_EQ(tdeckRawVerdict(space, 5, &p), RawVerdict::KeyMode);
  EXPECT_EQ(tdeckKeyModeChar(space, 5), ' ');
}

TEST(TDeckRawVerdict, EnterOrADigitWithZeroFillerAfterIdleIsKeyMode) {
  for (const uint8_t c : {uint8_t(0x0D), uint8_t('1'), uint8_t('?')}) {
    RawProbe p;
    const uint8_t idle[5] = {};
    const uint8_t key[5] = {c, 0, 0, 0, 0};
    EXPECT_EQ(tdeckRawVerdict(idle, 5, &p), RawVerdict::Matrix);
    EXPECT_EQ(tdeckRawVerdict(key, 5, &p), RawVerdict::KeyMode) << int(c);
  }
}

TEST(TDeckRawVerdict, NegativeAColumnZeroKeyAddedToAHeldOneIsAMatrix) {
  // Space held, then Q: 0x21 is '!' in key mode, but it grew out of a held key.
  RawProbe p;
  const uint8_t space[5] = {0x20, 0, 0, 0, 0};
  const uint8_t space_q[5] = {0x21, 0, 0, 0, 0};
  EXPECT_EQ(tdeckRawVerdict(space, 5, &p), RawVerdict::Matrix);
  EXPECT_EQ(tdeckRawVerdict(space_q, 5, &p), RawVerdict::Matrix);
}

TEST(TDeckRawVerdict, NegativeSingleKeysAndModifierChordsAfterIdleAreAMatrix) {
  // One key each (Q, A, Space, Mic), and Sym+A / Alt+Q: none is a key-mode character.
  for (const uint8_t c : {uint8_t(0x01), uint8_t(0x08), uint8_t(0x20), uint8_t(0x40), uint8_t(0x0C), uint8_t(0x11)}) {
    RawProbe p;
    const uint8_t key[5] = {c, 0, 0, 0, 0};
    EXPECT_EQ(tdeckRawVerdict(key, 5, &p), RawVerdict::Matrix) << int(c);
  }
}

TEST(TDeckRawVerdict, AKeyBeyondColumnZeroConfirmsRawMode) {
  RawProbe p;
  const uint8_t only_col0[5] = {0x01, 0, 0, 0, 0};
  EXPECT_EQ(tdeckRawVerdict(only_col0, 5, &p), RawVerdict::Matrix);
  EXPECT_FALSE(p.confirmed);   // key mode with zero filler could look like this
  const uint8_t e[5] = {0, 0x01, 0, 0, 0};
  EXPECT_EQ(tdeckRawVerdict(e, 5, &p), RawVerdict::Matrix);
  EXPECT_TRUE(p.confirmed);
}

// --- rollover ---

TEST(TDeckRawKeys, AModifierLetGoInTheSamePollAsTheNextKeyNoLongerAppliesToIt) {
  Kb kb;
  kb.down(kSym);
  kb.tap(kE);          // Sym+E: 2
  kb.roll(kSym, kA);   // Sym up and A down in one poll
  kb.up(kA);
  EXPECT_EQ(kb.typed, "2a");
}

TEST(TDeckRawKeys, AModifierPressedInTheSamePollAsAKeyStillAppliesToIt) {
  Kb kb;
  kb.chord(kSym, kA);   // both down in one poll: *
  kb.up(kA);
  kb.up(kSym);          // used while held: latches nothing
  kb.tap(kQ);
  EXPECT_EQ(kb.typed, "*q");
}

TEST(TDeckRawRead, AHeldKeyTypesOnceNotOnEveryRead) {
  Kb kb;
  kb.down(kQ);
  kb.send();
  kb.send();
  kb.up(kQ);
  EXPECT_EQ(kb.typed, "q");
}

// --- held modifiers: as key mode always worked ---

TEST(TDeckRawKeys, HeldShiftCapitalsAndLatchesNothing) {
  Kb kb;
  kb.down(kLShift);
  kb.tap(kQ);
  kb.tap(kE);
  kb.up(kLShift);
  kb.tap(kA);
  EXPECT_EQ(kb.typed, "QEa");
}

TEST(TDeckRawKeys, ShiftAndLetterInTheSamePollTypeACapital) {
  Kb kb;
  kb.bits[kRShift.col] |= uint8_t(1u << kRShift.row);
  kb.bits[kQ.col] |= uint8_t(1u << kQ.row);
  kb.send();
  EXPECT_EQ(kb.typed, "Q");
}

TEST(TDeckRawKeys, HeldSymTypesTheKeycapSymbol) {
  Kb kb;
  kb.down(kSym);
  kb.tap(kM);   // "."
  kb.tap(kQ);   // "#"
  kb.up(kSym);
  EXPECT_EQ(kb.typed, ".#");
}

TEST(TDeckRawKeys, NegativeShiftOnANonLetterIsNotLilyGosMinus32) {
  Kb kb;
  kb.down(kLShift);
  kb.tap(kSpace);
  kb.tap(kDollar);
  kb.up(kLShift);
  EXPECT_EQ(kb.typed, " $");   // key mode would have sent 0x00 and 0x04
}

// --- sticky: the feature ---

TEST(TDeckRawKeys, TappedShiftCapitalsTheNextKeyOnly) {
  Kb kb;
  kb.tap(kLShift);
  EXPECT_EQ(kb.keys.shift().latch(), Latch::Once);
  kb.tap(kQ);
  EXPECT_TRUE(kb.last_tapped);
  kb.tap(kE);
  EXPECT_FALSE(kb.last_tapped);
  EXPECT_EQ(kb.typed, "Qe");
}

TEST(TDeckRawKeys, TappedSymTypesAPeriodWithOneKeyAtATime) {
  Kb kb;   // the tester's ask: a period without holding two small keys
  kb.tap(kSym);
  kb.tap(kM);
  kb.tap(kM);
  EXPECT_EQ(kb.typed, ".m");
}

TEST(TDeckRawKeys, DoubleTapLocksAndAThirdTapUnlocks) {
  Kb kb;
  kb.tap(kLShift);
  kb.tap(kLShift);
  EXPECT_EQ(kb.keys.shift().latch(), Latch::Locked);
  kb.tap(kQ);
  EXPECT_FALSE(kb.last_tapped) << "a lock is capitals, not a tap undoing a sentence capital";
  kb.tap(kE);
  kb.tap(kLShift);
  EXPECT_EQ(kb.keys.shift().latch(), Latch::Off);
  kb.tap(kA);
  EXPECT_EQ(kb.typed, "QEa");
}

TEST(TDeckRawKeys, EitherShiftKeyStepsTheSameLatch) {
  Kb kb;
  kb.tap(kLShift);
  kb.tap(kRShift);
  EXPECT_EQ(kb.keys.shift().latch(), Latch::Locked);
}

TEST(TDeckRawKeys, NegativeOneShiftLetGoWhileTheOtherIsHeldNeitherEndsTheHoldNorLatches) {
  Kb kb;
  kb.down(kLShift);
  kb.down(kRShift);
  kb.up(kLShift);
  kb.tap(kQ);
  kb.up(kRShift);
  kb.tap(kE);
  EXPECT_EQ(kb.typed, "Qe");
  EXPECT_EQ(kb.keys.shift().latch(), Latch::Off);
}

TEST(TDeckRawKeys, ALatchWaitsThroughAModifierAndAMicPressThatTypeNothing) {
  Kb kb;
  kb.tap(kLShift);
  kb.tap(kMic);   // no Sym: types nothing
  kb.tap(kQ);
  EXPECT_EQ(kb.typed, "Q");
}

TEST(TDeckRawKeys, MicTypesItsZeroUnderSym) {
  Kb kb;
  kb.tap(kSym);
  kb.tap(kMic);
  EXPECT_EQ(kb.typed, "0");
}

TEST(TDeckRawKeys, AltBTogglesTheBacklightAndTypesNothing) {
  Kb kb;
  kb.tap(kLShift);   // a waiting latch is not spent by Alt+B
  kb.down(kAlt);
  kb.tap(kB);
  kb.up(kAlt);
  EXPECT_EQ(kb.backlight, 1);
  EXPECT_EQ(kb.typed, "");
  kb.tap(kQ);
  EXPECT_EQ(kb.typed, "Q");
}

TEST(TDeckRawKeys, TappedAltThenBTogglesTheBacklightWithNoTwoKeysHeld) {
  Kb kb;
  kb.tap(kAlt);
  EXPECT_EQ(kb.keys.alt().latch(), Latch::Once);
  kb.tap(kB);
  EXPECT_EQ(kb.backlight, 1);
  EXPECT_EQ(kb.typed, "");
  EXPECT_EQ(kb.keys.alt().latch(), Latch::Off);   // spent: the next B types
  kb.tap(kB);
  EXPECT_EQ(kb.typed, "b");
  EXPECT_EQ(kb.backlight, 1);
}

TEST(TDeckRawKeys, NegativeATappedAltIsSpentByALetterThatTypesPlain) {
  Kb kb;
  kb.tap(kAlt);
  kb.tap(kQ);   // Alt means nothing on Q: it types q, and the latch doesn't wait for a B
  kb.tap(kB);
  EXPECT_EQ(kb.typed, "qb");
  EXPECT_EQ(kb.backlight, 0);
}

TEST(TDeckRawKeys, LockedAltTogglesTheBacklightOnEveryB) {
  Kb kb;
  kb.tap(kAlt);
  kb.tap(kAlt);
  EXPECT_EQ(kb.keys.alt().latch(), Latch::Locked);
  kb.tap(kB);
  kb.tap(kB);
  EXPECT_EQ(kb.backlight, 2);
  kb.tap(kAlt);
  EXPECT_EQ(kb.keys.alt().latch(), Latch::Off);
}

TEST(TDeckRawKeys, NegativeAHeldAltThatToggledLatchesNothingOnRelease) {
  Kb kb;
  kb.down(kAlt);
  kb.tap(kB);
  kb.up(kAlt);
  EXPECT_EQ(kb.keys.alt().latch(), Latch::Off);
  kb.tap(kB);
  EXPECT_EQ(kb.typed, "b");
}

// --- Alt with the keys printed 1-4: a canned reply (#2866, owner 2026-12-30) ---

namespace {
constexpr Pos kW{1, 0}, kR{0, 2}, kS{1, 1}, kD{2, 1};
}  // namespace

TEST(TDeckAltCanned, HeldAltAndTheKeysPrintedOneToFourPickTheirReplies) {
  const Pos keys[kCannedReplies] = {kW, kE, kR, kS};
  for (int i = 0; i < kCannedReplies; i++) {
    Kb kb;
    kb.down(kAlt);
    kb.tap(keys[i]);
    kb.up(kAlt);
    ASSERT_EQ(kb.typed.size(), 1u) << i;
    EXPECT_EQ(cannedSlotForKey(uint8_t(kb.typed[0])), i);
    EXPECT_EQ(kb.keys.alt().latch(), Latch::Off) << "a used hold latches nothing";
  }
}

TEST(TDeckAltCanned, TappedAltThenTheKeyPicksOneReplyAndIsSpent) {
  Kb kb;
  kb.tap(kAlt);
  kb.tap(kW);
  kb.tap(kW);
  ASSERT_EQ(kb.typed.size(), 2u);
  EXPECT_EQ(cannedSlotForKey(uint8_t(kb.typed[0])), 0);
  EXPECT_EQ(kb.typed[1], 'w');
}

TEST(TDeckAltCanned, NegativeWithoutAltTheKeysTypeTheirLetterAndDigit) {
  Kb kb;
  kb.tap(kW);
  kb.down(kSym);
  kb.tap(kW);
  kb.tap(kS);
  kb.up(kSym);
  EXPECT_EQ(kb.typed, "w14");
}

TEST(TDeckAltCanned, NegativeAltWithFiveIsNoReply) {
  Kb kb;
  kb.down(kAlt);
  kb.tap(kD);
  EXPECT_EQ(kb.typed, "d");
}

TEST(TDeckAltCanned, NegativeHoldingTheKeySwapsNothing) {
  Kb kb;
  kb.down(kAlt);
  kb.down(kW);
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o)) << "no letter was typed, so there is none to swap for 1";
}

TEST(TDeckLatchBits, OnceAndLockedEachHaveTheirBit) {
  Kb kb;
  kb.tap(kLShift);   // Shift once
  kb.tap(kSym);
  kb.tap(kSym);      // Sym locked
  EXPECT_EQ(latchBits(kb.keys.shift(), kb.keys.sym(), kb.keys.alt()), uint8_t(kModShift | (kModSym << kModLockedShift)));
  kb.tap(kAlt);
  EXPECT_EQ(latchBits(kb.keys.shift(), kb.keys.sym(), kb.keys.alt()),
            uint8_t(kModShift | kModAlt | (kModSym << kModLockedShift)));
}

TEST(TDeckLatchBits, NegativeAHeldModifierWithNoLatchShowsNothing) {
  Kb kb;
  kb.down(kLShift);
  EXPECT_EQ(latchBits(kb.keys.shift(), kb.keys.sym(), kb.keys.alt()), 0);
  kb.tap(kQ);
  kb.up(kLShift);
  EXPECT_EQ(latchBits(kb.keys.shift(), kb.keys.sym(), kb.keys.alt()), 0);
}

TEST(TDeckRawKeys, NegativeBWithoutAltTypesB) {
  Kb kb;
  kb.tap(kB);
  EXPECT_EQ(kb.backlight, 0);
  EXPECT_EQ(kb.typed, "b");
}

TEST(TDeckRawKeys, EnterAndBackspaceAreTheBytesClassifyKeyTakes) {
  Kb kb;
  kb.tap(kEnter);
  kb.tap(kBsp);
  EXPECT_EQ(kb.typed, "<E><B>");
  EXPECT_EQ(classifyKey(0x0D), KeyKind::Enter);
  EXPECT_EQ(classifyKey(0x08), KeyKind::Backspace);
}

TEST(TDeckRawKeys, HeldBackspaceRepeatsAfterTheDelayAndStopsOnRelease) {
  Kb kb;
  kb.down(kBsp);
  const uint32_t t0 = kb.now;
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.repeat(t0 + kKeyRepeatDelayMs - 50, &o));
  EXPECT_TRUE(kb.keys.repeat(t0 + kKeyRepeatDelayMs, &o));
  EXPECT_TRUE(o.repeat);
  EXPECT_EQ(o.byte, 0x08);
  EXPECT_FALSE(kb.keys.repeat(t0 + kKeyRepeatDelayMs + 10, &o)) << "one per call, paced";
  kb.up(kBsp);
  EXPECT_FALSE(kb.keys.repeat(t0 + 5000, &o));
}

TEST(TDeckRawKeys, NegativeNoOtherKeyRepeats) {
  Kb kb;
  kb.down(kQ);
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.repeat(kb.now + 5000, &o));
}

TEST(TDeckRawKeys, ResetForgetsHoldsAndLatches) {
  Kb kb;
  kb.tap(kLShift);
  kb.tap(kLShift);
  kb.down(kBsp);
  kb.keys.reset();
  EXPECT_EQ(kb.keys.shift().latch(), Latch::Off);
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.repeat(kb.now + 5000, &o));
}

// --- hold a key for its symbol (#1740, owner 2026-12-27) ---
// A swap that fires on the wrong key deletes a letter the user meant; one
// that fires late or twice turns a held letter into "##".

namespace {
// Down at kb.now - 30: Kb::send() moves the clock on after each read.
uint32_t pressedAt(const Kb& kb) { return kb.now - 30; }
}  // namespace

TEST(TDeckHoldSymbol, HoldingALetterSwapsItForItsSymbolOnceAtTheThreshold) {
  Kb kb;
  kb.down(kQ);
  const uint32_t t0 = pressedAt(kb);
  EXPECT_EQ(kb.typed, "q") << "the letter goes out on the press, with no delay";
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.hold(t0 + kHoldSymbolMs - 1, &o));
  ASSERT_TRUE(kb.keys.hold(t0 + kHoldSymbolMs, &o));
  EXPECT_EQ(o.byte, '#');
  EXPECT_EQ(o.replaces, 'q');
  EXPECT_FALSE(o.repeat);
  EXPECT_FALSE(kb.keys.hold(t0 + 5000, &o)) << "one swap per press";
}

TEST(TDeckHoldSymbol, AShiftedLetterSwapsToo) {
  Kb kb;
  kb.down(kLShift);
  kb.down(kA);
  const uint32_t t0 = pressedAt(kb);
  EXPECT_EQ(kb.typed, "A");
  TDeckKeyOut o;
  ASSERT_TRUE(kb.keys.hold(t0 + kHoldSymbolMs, &o));
  EXPECT_EQ(o.byte, '*');
  EXPECT_EQ(o.replaces, 'A');
}

TEST(TDeckHoldSymbol, LettingGoOfShiftWhileTheLetterIsHeldStillSwaps) {
  Kb kb;
  kb.down(kLShift);
  kb.down(kA);
  const uint32_t t0 = pressedAt(kb);
  kb.up(kLShift);   // the usual way a capital is typed: Shift up first
  TDeckKeyOut o;
  ASSERT_TRUE(kb.keys.hold(t0 + kHoldSymbolMs, &o));
  EXPECT_EQ(o.byte, '*');
  EXPECT_EQ(o.replaces, 'A');
}

TEST(TDeckHoldSymbol, NegativeALetterLetGoOfBeforeTheThresholdIsOnlyTheLetter) {
  Kb kb;
  kb.tap(kQ);
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o));
  EXPECT_EQ(kb.typed, "q");
}

TEST(TDeckHoldSymbol, NegativeAnyOtherKeyDuringTheHoldCancelsIt) {
  {
    Kb kb;   // a second letter, then let go of: neither may be swapped
    kb.down(kQ);
    kb.down(kE);
    kb.up(kE);
    TDeckKeyOut o;
    EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o));
  }
  {
    Kb kb;   // a modifier pressed while the letter is held
    kb.down(kQ);
    kb.down(kLShift);
    TDeckKeyOut o;
    EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o));
  }
}

TEST(TDeckHoldSymbol, TheLastLetterOfARollCanStillBeHeld) {
  Kb kb;
  kb.down(kQ);
  kb.down(kE);   // Q still down: E is the last typed, and its own hold counts
  const uint32_t t0 = pressedAt(kb);
  TDeckKeyOut o;
  ASSERT_TRUE(kb.keys.hold(t0 + kHoldSymbolMs, &o));
  EXPECT_EQ(o.byte, '2');
  EXPECT_EQ(o.replaces, 'e');
}

TEST(TDeckHoldSymbol, NegativeTwoLettersInOnePollAreNotSwapped) {
  Kb kb;
  kb.chord(kQ, kE);
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o)) << "which one to swap would be a guess";
}

TEST(TDeckHoldSymbol, NegativeKeysWithNoSymbolToSwapToNeverFire) {
  for (Pos p : {kDollar, kSpace, kEnter, kMic}) {
    Kb kb;
    kb.down(p);
    TDeckKeyOut o;
    EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o)) << "row " << int(p.row) << " col " << int(p.col);
  }
}

TEST(TDeckHoldSymbol, NegativeUnderSymTheKeyAlreadyTypedItsSymbol) {
  Kb kb;
  kb.down(kSym);
  kb.down(kQ);
  EXPECT_EQ(kb.typed, "#");
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o));
}

TEST(TDeckHoldSymbol, NegativeAltBHeldIsTheBacklightNotASwap) {
  Kb kb;
  kb.down(kAlt);
  kb.down(kB);
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o));
}

TEST(TDeckHoldSymbol, NegativeTurnedOffAHeldLetterIsOnlyTheLetter) {
  Kb kb;
  kb.keys.setHoldSymbols(false);
  kb.down(kQ);
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o));
  EXPECT_EQ(kb.typed, "q");
}

TEST(TDeckHoldSymbol, NegativeResetKeepsTheSettings) {
  Kb kb;
  kb.keys.setHoldSymbols(false);
  kb.keys.reset();   // raw mode re-entered
  kb.down(kQ);
  TDeckKeyOut o;
  EXPECT_FALSE(kb.keys.hold(kb.now + 5000, &o));
}

// --- Sticky keys off with raw mode kept for holding ---

TEST(TDeckStickyOff, NegativeATappedModifierLatchesNothing) {
  Kb kb;
  kb.keys.setSticky(false);
  kb.tap(kLShift);
  kb.tap(kSym);
  kb.tap(kA);
  EXPECT_EQ(kb.typed, "a");
  EXPECT_EQ(kb.keys.shift().latch(), Latch::Off);
  EXPECT_EQ(kb.keys.sym().latch(), Latch::Off);
}

TEST(TDeckStickyOff, AHeldModifierStillWorks) {
  Kb kb;
  kb.keys.setSticky(false);
  kb.down(kLShift);
  kb.tap(kA);
  kb.up(kLShift);
  EXPECT_EQ(kb.typed, "A");
}

TEST(TDeckStickyOff, TurningItOffClearsALatchSetWhileOn) {
  Kb kb;
  kb.tap(kLShift);
  kb.tap(kLShift);   // locked
  kb.keys.setSticky(false);
  EXPECT_EQ(kb.keys.shift().latch(), Latch::Off);
  kb.tap(kA);
  EXPECT_EQ(kb.typed, "a");
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
