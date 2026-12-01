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
  EXPECT_FALSE(kb.keys.repeat(t0 + kTDeckRepeatDelayMs - 50, &o));
  EXPECT_TRUE(kb.keys.repeat(t0 + kTDeckRepeatDelayMs, &o));
  EXPECT_TRUE(o.repeat);
  EXPECT_EQ(o.byte, 0x08);
  EXPECT_FALSE(kb.keys.repeat(t0 + kTDeckRepeatDelayMs + 10, &o)) << "one per call, paced";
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

TEST(StickyMod, NegativeReleaseWithoutPressLatchesNothing) {
  StickyMod m;
  m.release();
  EXPECT_EQ(m.latch(), Latch::Off);
  EXPECT_FALSE(m.active());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
