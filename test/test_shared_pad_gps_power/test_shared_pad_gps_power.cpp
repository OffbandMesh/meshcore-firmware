// Native tests for the T-Deck Pro's GPS power order (#2359).
//
// The module's RX shares a pad with the log line. The order of the steps decides
// whether an unpowered module ever has a pin driven into it, which the datasheet
// forbids in hardware backup. The board runs these exact lists, so a wrong order here
// is a wrong order on the board.

#include <gtest/gtest.h>

#include <vector>

#include <helpers/RefCountedDigitalPin.h>
#include <helpers/sensors/GpsEnabledRule.h>
#include <helpers/sensors/SharedPadGpsPower.h>

using namespace offband;

namespace {

// An off list starts powered and must end unpowered; an on list the reverse.
const char* faultOf(const std::vector<PadStep>& v, bool start_powered) {
  return sharedPadSequenceFault(v.data(), v.size(), start_powered, !start_powered);
}

std::vector<PadStep> offList() {
  size_t n;
  const PadStep* s = sharedPadOffSteps(n);
  return std::vector<PadStep>(s, s + n);
}

std::vector<PadStep> onList() {
  size_t n;
  const PadStep* s = sharedPadOnSteps(n);
  return std::vector<PadStep>(s, s + n);
}

}  // namespace

// --- The shipped lists ------------------------------------------------------------

TEST(SharedPadOrder, ShippedOffListIsSafe) {
  EXPECT_EQ(faultOf(offList(), true), nullptr);
}

TEST(SharedPadOrder, ShippedOnListIsSafe) {
  EXPECT_EQ(faultOf(onList(), false), nullptr);
}

TEST(SharedPadOrder, OffThenOnRoundTripIsSafe) {
  std::vector<PadStep> both = offList();
  const std::vector<PadStep> on = onList();
  both.insert(both.end(), on.begin(), on.end());
  // Starting powered, the whole round trip must end powered with both pads back.
  EXPECT_EQ(sharedPadSequenceFault(both.data(), both.size(), true, true), nullptr)
      << "off list then on list";
}

TEST(SharedPadOrder, RejectsAnEmptyOffList) {
  // Doing nothing is not a way to turn the GPS off.
  EXPECT_NE(faultOf({}, true), nullptr);
}

TEST(SharedPadOrder, RejectsAnEmptyOnList) {
  EXPECT_NE(faultOf({}, false), nullptr);
}

TEST(SharedPadOrder, OffListCutsPowerLast) {
  const std::vector<PadStep> v = offList();
  ASSERT_FALSE(v.empty());
  EXPECT_EQ(v.back(), PadStep::PowerOff);
}

TEST(SharedPadOrder, OnListPowersFirst) {
  const std::vector<PadStep> v = onList();
  ASSERT_FALSE(v.empty());
  EXPECT_EQ(v.front(), PadStep::PowerOn);
}

// --- Orders the checker must reject -----------------------------------------------

TEST(SharedPadOrder, RejectsPowerOffBeforePadsAreLow) {
  EXPECT_NE(faultOf({PadStep::LogDarkLine, PadStep::DrainLog, PadStep::PowerOff,
                     PadStep::DetachLogTx, PadStep::DetachGpsRx, PadStep::HoldPadsLow},
                    true),
            nullptr);
}

TEST(SharedPadOrder, RejectsPowerOffWithOnePadFloating) {
  // The module's TX pad released but never held low: a floating pad can still feed it.
  EXPECT_NE(faultOf({PadStep::LogDarkLine, PadStep::DrainLog, PadStep::DetachLogTx,
                     PadStep::DetachGpsRx, PadStep::PowerOff},
                    true),
            nullptr);
}

TEST(SharedPadOrder, RejectsHoldingLowWhileStillAttached) {
  EXPECT_NE(faultOf({PadStep::LogDarkLine, PadStep::DrainLog, PadStep::DetachLogTx,
                     PadStep::HoldPadsLow, PadStep::PowerOff},
                    true),
            nullptr)
      << "UART1 RX never detached";
}

TEST(SharedPadOrder, RejectsDetachBeforeDrain) {
  EXPECT_NE(faultOf({PadStep::LogDarkLine, PadStep::DetachLogTx, PadStep::DrainLog,
                     PadStep::DetachGpsRx, PadStep::HoldPadsLow, PadStep::PowerOff},
                    true),
            nullptr);
}

TEST(SharedPadOrder, RejectsOffListWithNoDarkLine) {
  EXPECT_NE(faultOf({PadStep::DrainLog, PadStep::DetachLogTx, PadStep::DetachGpsRx,
                     PadStep::HoldPadsLow, PadStep::PowerOff},
                    true),
            nullptr);
}

TEST(SharedPadOrder, RejectsAttachBeforePower) {
  EXPECT_NE(faultOf({PadStep::AttachLogTx, PadStep::PowerOn, PadStep::Settle,
                     PadStep::AttachGpsRx, PadStep::LogBackLine},
                    false),
            nullptr);
}

TEST(SharedPadOrder, RejectsAttachWithoutSettle) {
  EXPECT_NE(faultOf({PadStep::PowerOn, PadStep::AttachGpsRx, PadStep::AttachLogTx,
                     PadStep::LogBackLine},
                    false),
            nullptr);
}

TEST(SharedPadOrder, RejectsOnListLeavingAPadDetached) {
  EXPECT_NE(faultOf({PadStep::PowerOn, PadStep::Settle, PadStep::AttachLogTx,
                     PadStep::LogBackLine},
                    false),
            nullptr);
}

TEST(SharedPadOrder, RejectsBackLineBeforeLogIsAttached) {
  EXPECT_NE(faultOf({PadStep::PowerOn, PadStep::Settle, PadStep::AttachGpsRx,
                     PadStep::LogBackLine, PadStep::AttachLogTx},
                    false),
            nullptr);
}

// --- The shared power pin: unchanged for every board that already uses it ---------

TEST(RefCountedDigitalPinShared, BaseClassStillCountsClaims) {
  RefCountedDigitalPin p(5, HIGH);
  p.begin();
  EXPECT_EQ(g_mock_pin_out[5], LOW);
  EXPECT_FALSE(p.isOn());
  p.claim();
  p.claim();
  EXPECT_EQ(g_mock_pin_out[5], HIGH);
  p.release();
  EXPECT_EQ(g_mock_pin_out[5], HIGH) << "one claim is still held";
  EXPECT_TRUE(p.isOn());
  p.release();
  EXPECT_EQ(g_mock_pin_out[5], LOW);
  EXPECT_FALSE(p.isOn());
  p.release();  // an extra release stays a no-op
  EXPECT_EQ(g_mock_pin_out[5], LOW);
}

TEST(RefCountedDigitalPinShared, ActiveLowStillInverts) {
  RefCountedDigitalPin p(6, LOW);
  p.begin();
  EXPECT_EQ(g_mock_pin_out[6], HIGH);
  p.claim();
  EXPECT_EQ(g_mock_pin_out[6], LOW);
}

namespace {
// What a board's override looks like to the provider: claim and release reach it
// through a base pointer, which is how MicroNMEALocationProvider holds it.
struct Recorder : RefCountedDigitalPin {
  int claims = 0, releases = 0;
  Recorder() : RefCountedDigitalPin(7) {}
  void claim() override { claims++; }
  void release() override { releases++; }
  bool isOn() const override { return claims > releases; }
};
}  // namespace

TEST(RefCountedDigitalPinShared, OverrideIsReachedThroughTheBase) {
  Recorder r;
  RefCountedDigitalPin* base = &r;
  g_mock_pin_out[7] = 0xAA;
  base->claim();
  base->release();
  EXPECT_EQ(r.claims, 1);
  EXPECT_EQ(r.releases, 1);
  EXPECT_EQ(g_mock_pin_out[7], 0xAA) << "the base class must not drive the pin";
}

// --- What the provider reports as enabled ------------------------------------------

TEST(GpsEnabledRule, EnablePinIsReadWhenPresent) {
  EXPECT_TRUE(gpsEnabledRule(39, HIGH, HIGH, nullptr));
  EXPECT_FALSE(gpsEnabledRule(39, LOW, HIGH, nullptr));
  EXPECT_TRUE(gpsEnabledRule(39, LOW, LOW, nullptr)) << "active-low enable";
}

TEST(GpsEnabledRule, EnablePinWinsOverAPowerObject) {
  // Every board that passes a power object today also has an enable pin. Their
  // answer must not change.
  RefCountedDigitalPin p(8);
  EXPECT_FALSE(gpsEnabledRule(39, LOW, HIGH, &p));
  p.claim();
  EXPECT_FALSE(gpsEnabledRule(39, LOW, HIGH, &p));
}

TEST(GpsEnabledRule, NoPinNoPowerObjectKeepsTheOldAnswer) {
  // The default for a board with neither: always enabled, as before #2359.
  EXPECT_TRUE(gpsEnabledRule(-1, 0, HIGH, nullptr));
}

TEST(GpsEnabledRule, NoPinFollowsThePowerObject) {
  Recorder r;
  EXPECT_FALSE(gpsEnabledRule(-1, 0, HIGH, &r));
  r.claim();
  EXPECT_TRUE(gpsEnabledRule(-1, 0, HIGH, &r));
  r.release();
  EXPECT_FALSE(gpsEnabledRule(-1, 0, HIGH, &r));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
