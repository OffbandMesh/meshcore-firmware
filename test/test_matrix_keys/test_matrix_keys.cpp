// #2859: the keyboard core both T-Decks share. A change here changes typing on
// every board with a keyboard matrix, so each rule is pinned on its own; the
// boards' own suites (test_tdeck_pro_keys, test_tdeck_raw_keys) pin what each
// keyboard types.

#include <gtest/gtest.h>

#include <type_traits>

#include "helpers/gui/MatrixKeys.h"
#include "helpers/gui/TDeckRawKeys.h"
#include "helpers/gui/TdeckProKeys.h"

using namespace offband::gui;

namespace {

void tap(StickyMod& m, Tap t) {
  m.press();
  m.release(t);
}

constexpr MatrixKeyCap kLetter{MatrixKey::Char, 'q', '#'};
constexpr MatrixKeyCap kNoSymbol{MatrixKey::Char, '$', 0};
constexpr MatrixKeyCap kMicKey{MatrixKey::Mic, 0, '0'};

}  // namespace

// One definition: a second copy of a type for either board fails to build.
static_assert(std::is_same<ProKey, TKey>::value, "both boards use MatrixKey");
static_assert(std::is_same<ProKeyCap, TKeyCap>::value, "both boards use MatrixKeyCap");
static_assert(std::is_same<ProKeyOut, TDeckKeyOut>::value, "both boards use MatrixKeyOut");

// ------------------------------------------------------- what a key types --

TEST(MatrixKeyByte, ALetterFollowsTheLayersAndTheSymbolWins) {
  EXPECT_EQ(matrixKeyByte(kLetter, false, false), 'q');
  EXPECT_EQ(matrixKeyByte(kLetter, true, false), 'Q');
  EXPECT_EQ(matrixKeyByte(kLetter, false, true), '#');
  EXPECT_EQ(matrixKeyByte(kLetter, true, true), '#');
}

TEST(MatrixKeyByte, AKeyWithNoSymbolOrCapitalTypesItsPlainValue) {
  EXPECT_EQ(matrixKeyByte(kNoSymbol, true, false), '$');
  EXPECT_EQ(matrixKeyByte(kNoSymbol, false, true), '$');
}

TEST(MatrixKeyByte, SpaceEnterAndBackspaceIgnoreTheLayers) {
  for (int layers = 0; layers < 4; layers++) {
    const bool shift = layers & 1, sym = layers & 2;
    EXPECT_EQ(matrixKeyByte({MatrixKey::Space, 0, 0}, shift, sym), ' ');
    EXPECT_EQ(matrixKeyByte({MatrixKey::Enter, 0, 0}, shift, sym), 0x0D);
    EXPECT_EQ(matrixKeyByte({MatrixKey::Backspace, 0, 0}, shift, sym), 0x08);
  }
}

TEST(MatrixKeyByte, NegativeMicWithoutTheSymbolLayerAndModifiersTypeNothing) {
  EXPECT_EQ(matrixKeyByte(kMicKey, false, false), 0);
  EXPECT_EQ(matrixKeyByte(kMicKey, true, false), 0);
  EXPECT_EQ(matrixKeyByte(kMicKey, false, true), '0');
  for (MatrixKey k : {MatrixKey::None, MatrixKey::Shift, MatrixKey::Sym, MatrixKey::Alt}) {
    EXPECT_EQ(matrixKeyByte({k, 0, 0}, true, true), 0) << int(k);
  }
}

// --------------------------------------------------------- sticky modifier --

TEST(StickyMod, LockStepsOffOnceLockedOff) {
  StickyMod m;
  tap(m, Tap::Lock);
  EXPECT_EQ(m.latch(), Latch::Once);
  tap(m, Tap::Lock);
  EXPECT_EQ(m.latch(), Latch::Locked);
  m.consume();
  EXPECT_EQ(m.latch(), Latch::Locked) << "typing doesn't clear a lock";
  tap(m, Tap::Lock);
  EXPECT_EQ(m.latch(), Latch::Off);
}

TEST(StickyMod, OnceCancelsOnTheSecondTapAndNeverLocks) {
  StickyMod m;
  for (int i = 0; i < 4; i++) {
    tap(m, Tap::Once);
    EXPECT_EQ(m.latch(), i % 2 ? Latch::Off : Latch::Once) << "tap " << i + 1;
  }
}

TEST(StickyMod, NegativeHoldLatchesNothingButWorksWhileDown) {
  StickyMod m;
  m.press();
  EXPECT_TRUE(m.active());
  m.release(Tap::Hold);
  EXPECT_EQ(m.latch(), Latch::Off);
  EXPECT_FALSE(m.active());
}

TEST(StickyMod, NegativeReleaseWithoutPressLatchesNothing) {
  for (Tap t : {Tap::Hold, Tap::Once, Tap::Lock}) {
    StickyMod m;
    m.release(t);
    EXPECT_EQ(m.latch(), Latch::Off);
    EXPECT_FALSE(m.active());
  }
}

TEST(StickyMod, NegativeAHoldThatTypedLatchesNothing) {
  for (Tap t : {Tap::Once, Tap::Lock}) {
    StickyMod m;
    m.press();
    m.consume();
    m.release(t);
    EXPECT_FALSE(m.active());
  }
}

TEST(StickyMod, TwoKeysAreOneHoldAndOneTap) {
  StickyMod m;
  m.press();
  m.press();
  m.release(Tap::Once);
  EXPECT_TRUE(m.held()) << "the other is still down";
  EXPECT_EQ(m.latch(), Latch::Off);
  m.release(Tap::Once);
  EXPECT_FALSE(m.held());
  EXPECT_EQ(m.latch(), Latch::Once);
}

TEST(StickyMod, NegativeTypingWithTwoKeysDownLatchesNothingWhenBothAreLetGo) {
  for (Tap t : {Tap::Once, Tap::Lock}) {
    StickyMod m;
    m.press();
    m.press();
    m.consume();
    m.release(t);
    EXPECT_TRUE(m.active()) << "one is still down";
    m.release(t);
    EXPECT_FALSE(m.active());
  }
}

TEST(StickyMod, NegativeAPressWhoseReleaseWasLostDoesNotPileUp) {
  StickyMod m;
  for (int i = 0; i < 5; i++) m.press();
  m.release(Tap::Once);
  m.release(Tap::Once);
  EXPECT_FALSE(m.held()) << "two releases always end the hold";
}

TEST(StickyMod, TappedIsAOnceLatchWithNoKeyDown) {
  StickyMod m;
  EXPECT_FALSE(m.tapped());
  tap(m, Tap::Lock);
  EXPECT_TRUE(m.tapped());
  m.press();
  EXPECT_FALSE(m.tapped()) << "held now";
  m.release(Tap::Lock);
  EXPECT_FALSE(m.tapped()) << "locked, not tapped";
}

// -------------------------------------------------------- Backspace repeat --

TEST(BackspaceRepeat, HalfASecondThenTenASecondAndNoBurst) {
  BackspaceRepeat r;
  MatrixKeyOut o{};
  r.press(1000);
  EXPECT_FALSE(r.take(1499, &o));
  ASSERT_TRUE(r.take(1500, &o));
  EXPECT_EQ(o.byte, 0x08);
  EXPECT_TRUE(o.repeat);
  EXPECT_FALSE(o.tapped_shift);
  EXPECT_FALSE(o.backlight);
  EXPECT_EQ(o.replaces, 0);
  EXPECT_FALSE(r.take(1599, &o));
  EXPECT_TRUE(r.take(4000, &o));
  EXPECT_FALSE(r.take(4000, &o)) << "a late loop gets one, not the backlog";
}

TEST(BackspaceRepeat, NegativeNothingBeforeAPressOrAfterARelease) {
  BackspaceRepeat r;
  EXPECT_FALSE(r.take(5000, nullptr));
  r.press(0);
  r.release();
  EXPECT_FALSE(r.take(5000, nullptr));
}

TEST(BackspaceRepeat, SurvivesTheMillisWrap) {
  BackspaceRepeat r;
  const uint32_t t = 0xFFFFFF00u;
  r.press(t);
  EXPECT_FALSE(r.take(t + 499, nullptr));
  EXPECT_TRUE(r.take(t + 500, nullptr));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
