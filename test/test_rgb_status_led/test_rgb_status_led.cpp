// #2874 L2 and L4: the RGB status LED driver (src/helpers/nrf52/RgbStatusLed.h) on a fake pin
// backend. Plan: docs/initiatives/standalone/2873-x1-status-led/PLAN.md.

#include <gtest/gtest.h>

#include <map>
#include <vector>

#include <helpers/nrf52/RgbStatusLed.h>

using namespace offband;

namespace {

constexpr uint8_t kR = 3, kG = 24, kB = 28;   // the X1's pins

struct FakePins {
  enum class Mode { Unset, Pwm, GpioDark };
  struct Write { uint8_t pin; uint8_t level; };
  std::map<uint8_t, Mode> mode;
  std::map<uint8_t, uint8_t> level;
  std::vector<Write> writes;
  int releases = 0;

  void pwm(uint8_t pin, uint8_t v) {
    mode[pin] = Mode::Pwm;
    level[pin] = v;
    writes.push_back({pin, v});
  }
  void release(uint8_t pin) {
    mode[pin] = Mode::GpioDark;
    level[pin] = 0;
    ++releases;
  }
  LedRgb shown() { return LedRgb{level[kR], level[kG], level[kB]}; }
};

constexpr LedRgb kBlue{0, 0, 255};

}  // namespace

TEST(Driver, BeginPutsAllThreePinsOnPwmDark) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  EXPECT_EQ(FakePins::Mode::Pwm, p.mode[kR]);
  EXPECT_EQ(FakePins::Mode::Pwm, p.mode[kG]);
  EXPECT_EQ(FakePins::Mode::Pwm, p.mode[kB]);
  EXPECT_EQ(kLedDark, p.shown());
}

TEST(Driver, SetStatusWritesNoPin) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  const size_t before = p.writes.size();
  led.setStatus(LedRequest::steady(kBlue));
  EXPECT_EQ(before, p.writes.size());
}

TEST(Driver, IdleBlinksGreenThroughPwm) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  led.render(0, true, true);
  EXPECT_EQ(kLedHeartbeatGreen, p.shown());
  EXPECT_EQ(FakePins::Mode::Pwm, p.mode[kG]);
  led.render(100, false, true);
  EXPECT_EQ(kLedDark, p.shown());
}

TEST(Driver, ALitColorDipsAndIsCounted) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  led.setStatus(LedRequest::steady(kBlue));
  led.render(0, false, true);
  EXPECT_EQ(kBlue, p.shown());
  led.render(10, true, true);
  led.render(20, true, true);   // the same window: one dip, not two
  EXPECT_EQ(kLedDark, p.shown());
  led.render(100, false, true);
  EXPECT_EQ(kBlue, p.shown());
  led.render(1000, true, true);
  EXPECT_EQ(2u, led.counters().dips);
}

TEST(Driver, WritesOnlyWhenTheOutputChanges) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  led.setStatus(LedRequest::steady(kBlue));
  led.render(0, false, true);
  const size_t after_first = p.writes.size();
  for (uint32_t t = 1; t < 50; ++t) led.render(t, false, true);
  EXPECT_EQ(after_first, p.writes.size());
}

TEST(Driver, LedOffIsDarkAndTheDriverKeepsRunning) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  led.setStatus(LedRequest::steady(kBlue));
  led.render(0, false, false);
  EXPECT_EQ(kLedDark, p.shown());
  led.render(10, true, false);
  EXPECT_EQ(kLedDark, p.shown());
  led.render(20, false, true);   // switched back on
  EXPECT_EQ(kBlue, p.shown());
}

// ---- L4: release before SYSTEM_OFF -----------------------------------------------------

TEST(Release, EveryPinEndsOnGpioDark) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  led.setStatus(LedRequest::steady(kBlue));
  led.render(0, false, true);
  ASSERT_EQ(kBlue, p.shown());
  led.release();
  EXPECT_EQ(FakePins::Mode::GpioDark, p.mode[kR]);
  EXPECT_EQ(FakePins::Mode::GpioDark, p.mode[kG]);
  EXPECT_EQ(FakePins::Mode::GpioDark, p.mode[kB]);
  EXPECT_TRUE(led.released());
  EXPECT_TRUE(led.counters().released);
}

TEST(Release, IsTerminalNothingWritesAfterIt) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  led.release();
  const size_t writes = p.writes.size();
  led.setStatus(LedRequest::steady(kBlue));
  led.render(0, true, true);
  led.render(100, false, true);
  led.begin();
  EXPECT_EQ(writes, p.writes.size());
  EXPECT_EQ(FakePins::Mode::GpioDark, p.mode[kG]);
}

TEST(Release, IsSafeToCallTwice) {
  FakePins p;
  RgbStatusLedT<FakePins> led(p, kR, kG, kB);
  led.begin();
  led.release();
  led.release();
  EXPECT_EQ(3, p.releases);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
