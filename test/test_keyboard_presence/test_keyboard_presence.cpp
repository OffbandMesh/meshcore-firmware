// #2861: a keyboard that stops answering is noticed, looked for again every
// 2 s, and works again when it returns. The badge's CardKB always did this; the
// T-Deck's took "no answer" for "no key" and never looked again. The real
// drivers run here, on a mock bus.

#include <gtest/gtest.h>

#include <Arduino.h>
#include <Wire.h>

// What the trackball half of TDeckInput.cpp needs. No test here rolls it.
#define IRAM_ATTR
#define CHANGE 3
inline int digitalPinToInterrupt(int pin) { return pin; }
inline void attachInterrupt(int, void (*)(), int) {}

#include "helpers/gui/hw/TDeckInput.cpp"
#include "helpers/gui/hw/Tca8418Keyboard.cpp"
#include "helpers/ui/CardKbInput.cpp"

namespace {

using Bytes = std::vector<uint8_t>;

const Bytes kRawCmd = {kTDeckKbRawModeCmd};
const Bytes kKeyCmd = {kTDeckKbKeyModeCmd};
// Raw reads: Q is row 0 of column 0, E row 0 of column 1.
const Bytes kQDown = {0x01, 0, 0, 0, 0};
const Bytes kEDown = {0, 0x01, 0, 0, 0};
const Bytes kIdle = {0, 0, 0, 0, 0};
const Bytes kLShiftDown = {0, 0x40, 0, 0, 0};

int countWrites(const TwoWire& w, const Bytes& b) {
  int n = 0;
  for (const Bytes& x : w.writes) n += x == b;
  return n;
}

}  // namespace

// --- the shared logic ---

TEST(I2cPresence, FoundByAProbeAndNotDueWhilePresent) {
  TwoWire wire;
  wire.address = 0x55;
  I2cPresence p(0x55);
  EXPECT_FALSE(p.present());
  EXPECT_TRUE(p.probe(wire));
  EXPECT_TRUE(p.present());
  EXPECT_FALSE(p.due(1000000));
}

TEST(I2cPresence, NegativeAnotherAddressAnsweringIsNotIt) {
  TwoWire wire;
  wire.address = 0x5F;
  I2cPresence p(0x55);
  EXPECT_FALSE(p.probe(wire));
  EXPECT_FALSE(p.present());
}

TEST(I2cPresence, LostIsDueAfterTwoSecondsAndOncePerTwoSeconds) {
  I2cPresence p(0x55);
  p.lost(5000);
  EXPECT_FALSE(p.due(5000));
  EXPECT_FALSE(p.due(6999));
  EXPECT_TRUE(p.due(7000));
  EXPECT_FALSE(p.due(7001));
  EXPECT_FALSE(p.due(8999));
  EXPECT_TRUE(p.due(9000));
}

TEST(I2cPresence, TheTimerSurvivesTheMillisecondCounterWrapping) {
  I2cPresence p(0x55);
  const unsigned long before = 0ul - 500ul;   // 500 ms short of the wrap
  p.lost(before);
  EXPECT_FALSE(p.due(before + 1999ul));
  EXPECT_TRUE(p.due(before + 2000ul));
}

// --- the badge's CardKB: as before ---

class CardKb : public ::testing::Test {
protected:
  void SetUp() override { wire.address = cardkb::kAddress; }
  TwoWire wire;
  CardKbInput kb;
};

TEST_F(CardKb, ReadsAKeyThenIdleAndStaysPresent) {
  ASSERT_TRUE(kb.begin(wire));
  wire.replies = {{'a'}, {0}};
  EXPECT_EQ(kb.poll(1000), 'a');
  EXPECT_EQ(kb.poll(1020), 0);
  EXPECT_TRUE(kb.isPresent());
}

TEST_F(CardKb, NegativeReadsAtMostOncePerTwentyMilliseconds) {
  ASSERT_TRUE(kb.begin(wire));
  kb.poll(1000);
  kb.poll(1010);
  kb.poll(1019);
  EXPECT_EQ(wire.reads, 1);
}

TEST_F(CardKb, LostOnAReadWithNoAnswerAndReadAgainWhenItReturns) {
  ASSERT_TRUE(kb.begin(wire));
  wire.answering = false;
  EXPECT_EQ(kb.poll(1000), 0);
  EXPECT_FALSE(kb.isPresent());
  wire.answering = true;
  wire.replies = {{'b'}};
  const int probes = wire.probes;
  EXPECT_EQ(kb.poll(2999), 0);
  EXPECT_EQ(wire.probes, probes);     // not looked for yet
  EXPECT_EQ(kb.poll(3000), 'b');      // found and read in the same poll
  EXPECT_TRUE(kb.isPresent());
}

TEST_F(CardKb, AbsentAtBootIsLookedForOnTheFirstPoll) {
  wire.answering = false;
  EXPECT_FALSE(kb.begin(wire));
  wire.answering = true;
  kb.poll(10);
  EXPECT_TRUE(kb.isPresent());
}

TEST(CardKbNoBus, NegativePollBeforeBeginDoesNothing) {
  CardKbInput kb;
  EXPECT_EQ(kb.poll(1000), 0);
  EXPECT_FALSE(kb.isPresent());
}

// --- the T-Deck's keyboard ---

class TDeckKb : public ::testing::Test {
protected:
  void SetUp() override {
    g_mock_millis = 10000;
    wire.address = kTDeckKeyboardAddr;
  }
  void startRaw() {
    ASSERT_TRUE(kb.begin());
    kb.configure(true, false);
    ASSERT_EQ(kb.mode(), TDeckKeyboard::Mode::Raw);
  }
  // It stops answering, and one read finds out.
  void lose() {
    wire.answering = false;
    EXPECT_EQ(kb.read(), 0);
    EXPECT_FALSE(kb.present());
  }
  // It answers again and the 2 s are up.
  bool comeBack() {
    wire.answering = true;
    g_mock_millis += I2cPresence::kReprobeMillis;
    return kb.retry(g_mock_millis);
  }
  TwoWire wire;
  TDeckKeyboard kb{wire};
};

TEST_F(TDeckKb, KeyModeReadWithNoAnswerMarksItAbsent) {
  ASSERT_TRUE(kb.begin());
  ASSERT_EQ(kb.mode(), TDeckKeyboard::Mode::Key);
  lose();
}

TEST_F(TDeckKb, RawModeReadWithNoAnswerMarksItAbsent) {
  startRaw();
  lose();
}

TEST_F(TDeckKb, NegativeAnIdleKeyboardStaysPresentInKeyMode) {
  ASSERT_TRUE(kb.begin());
  for (int i = 0; i < 1000; i++) {
    EXPECT_EQ(kb.read(), 0);
    g_mock_millis += 10;
  }
  EXPECT_TRUE(kb.present());
}

TEST_F(TDeckKb, NegativeAnIdleKeyboardStaysPresentInRawMode) {
  startRaw();
  for (int i = 0; i < 1000; i++) {
    EXPECT_EQ(kb.read(), 0);
    g_mock_millis += 10;
  }
  EXPECT_TRUE(kb.present());
}

TEST_F(TDeckKb, NegativeWhileAbsentItIsNotReadAndRetryWaitsTwoSeconds) {
  ASSERT_TRUE(kb.begin());
  lose();
  const int reads = wire.reads, probes = wire.probes;
  kb.read();
  EXPECT_FALSE(kb.retry(g_mock_millis + 1999));
  EXPECT_EQ(wire.reads, reads);
  EXPECT_EQ(wire.probes, probes);
  EXPECT_FALSE(kb.retry(g_mock_millis + 2000));   // looked for; still gone
  EXPECT_EQ(wire.probes, probes + 1);
  EXPECT_FALSE(kb.present());
}

TEST_F(TDeckKb, NegativeRetryWhilePresentDoesNothing) {
  ASSERT_TRUE(kb.begin());
  const int probes = wire.probes;
  EXPECT_FALSE(kb.retry(g_mock_millis + 100000));
  EXPECT_EQ(wire.probes, probes);
}

TEST_F(TDeckKb, ReturnsToKeyModeAndTypes) {
  ASSERT_TRUE(kb.begin());
  lose();
  ASSERT_TRUE(comeBack());
  EXPECT_TRUE(kb.present());
  EXPECT_EQ(countWrites(wire, kRawCmd), 0);
  wire.replies = {{'x'}};
  EXPECT_EQ(kb.read(), 'x');
}

TEST_F(TDeckKb, ReturnsToRawModeAndTypes) {
  startRaw();
  EXPECT_EQ(countWrites(wire, kRawCmd), 1);
  lose();
  ASSERT_TRUE(comeBack());
  EXPECT_EQ(countWrites(wire, kRawCmd), 2);   // a keyboard that rebooted is in key mode
  EXPECT_EQ(kb.mode(), TDeckKeyboard::Mode::Raw);
  wire.replies = {kEDown, kIdle};
  EXPECT_EQ(kb.read(), 'e');
}

TEST_F(TDeckKb, TheBacklightIsTakenAgainOnReturnAndRefusedWhileAbsent) {
  startRaw();
  ASSERT_TRUE(kb.setBacklight(127));
  const Bytes lit = wire.writes.back();
  lose();
  EXPECT_FALSE(kb.setBacklight(127));
  ASSERT_TRUE(comeBack());
  const int n = countWrites(wire, lit);
  EXPECT_TRUE(kb.setBacklight(127));
  EXPECT_EQ(countWrites(wire, lit), n + 1);
}

TEST_F(TDeckKb, NegativeALatchedShiftDoesNotOutliveTheLoss) {
  startRaw();
  wire.replies = {kLShiftDown, kIdle};
  kb.read();
  g_mock_millis += 30;
  kb.read();
  ASSERT_NE(latchBits(kb.shift(), kb.sym(), kb.alt()), 0);
  lose();
  EXPECT_EQ(latchBits(kb.shift(), kb.sym(), kb.alt()), 0);
  ASSERT_TRUE(comeBack());
  wire.replies = {kQDown, kIdle};
  EXPECT_EQ(kb.read(), 'q');
}

TEST_F(TDeckKb, SettingsTurnedOffWhileAbsentPutItInKeyModeOnReturn) {
  startRaw();
  lose();
  kb.configure(false, false);
  ASSERT_TRUE(comeBack());
  EXPECT_EQ(kb.mode(), TDeckKeyboard::Mode::Key);
  EXPECT_EQ(countWrites(wire, kKeyCmd), 1);   // it may not have rebooted
  wire.replies = {{'x'}};
  EXPECT_EQ(kb.read(), 'x');
}

TEST_F(TDeckKb, AbsentAtBootIsFoundLate) {
  wire.answering = false;
  EXPECT_FALSE(kb.begin());
  kb.configure(true, false);
  EXPECT_TRUE(comeBack());
  EXPECT_EQ(kb.mode(), TDeckKeyboard::Mode::Raw);
}

// --- the T-Deck Pro's keyboard: only its late-start look is shared ---

class ProKb : public ::testing::Test {
protected:
  void SetUp() override {
    g_mock_millis = 10000;
    wire.address = kTca8418Addr;
    wire.registers = true;
  }
  TwoWire wire;
  Tca8418Keyboard kb{wire, -1, -1};
};

TEST_F(ProKb, AbsentAtBootIsFoundLateAndSetUp) {
  wire.answering = false;
  EXPECT_FALSE(kb.begin());
  EXPECT_FALSE(kb.present());
  wire.answering = true;
  EXPECT_TRUE(kb.retry(g_mock_millis));
  EXPECT_TRUE(kb.present());
  EXPECT_EQ(wire.reg[tca8418::kRegCfg], tca8418::kCfgValue);
}

TEST_F(ProKb, NegativeAChipThatAnswersButCannotBeSetUpIsNotPresent) {
  wire.registers = false;   // reads back 0, not what was written
  EXPECT_FALSE(kb.begin());
  EXPECT_FALSE(kb.present());
  EXPECT_FALSE(kb.retry(g_mock_millis + 1999));
  wire.registers = true;
  EXPECT_TRUE(kb.retry(g_mock_millis + 2000));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
