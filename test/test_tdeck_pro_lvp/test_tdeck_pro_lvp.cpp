// #2146 (Epic C): the T-Deck Pro's low-voltage protection, end to end on the host.
//
// The board's cell voltage comes from the BQ27220 gauge, not an ADC pin. The running
// cutoff (C1 #2563) and SafeBoot's boot gate (C2a #2564) both read it, and both must agree
// on what counts as a reading: a gauge that doesn't answer reads 0 mV, "no reading", which
// neither the cutoff nor the gate may act on. If that ever slipped, a bus fault would power
// the board off, or hold it asleep, with a healthy cell.

#include <gtest/gtest.h>

#include <map>

#include "helpers/SafeBootWake.h"
#include "helpers/power/BatteryChips.h"
#include "helpers/power/Bq27220.h"
#include "helpers/ui/BatteryGauge.h"
#include "helpers/ui/LowBattCutoff.h"

using namespace offband;
using namespace offband::power;

namespace {

// The T-Deck Pro's thresholds, as its env sets them (plan §9 choice 5, recommended).
constexpr uint16_t kCutoffMv = 3400;
constexpr uint16_t kSleepMv = 3400;
constexpr uint16_t kWakeMv = 3700;
constexpr uint32_t kSustainMs = 300000;
constexpr uint32_t kTickMs = 8000;

// A gauge as the driver's read() sees it: the standard commands, or a NACK.
class Gauge : public GaugeBus {
public:
  std::map<uint8_t, uint16_t> regs;
  bool answers = true;
  bool initcomp = true;
  int initcomp_after_ms = -1;   // INITCOMP sets once this much delay has passed; -1 never
  uint32_t delayed_ms = 0;

  explicit Gauge(uint16_t mv) {
    regs[kGaugeVoltage] = mv;
    regs[kGaugeCurrent] = uint16_t(int16_t(-120));
    regs[kGaugeAverageCurrent] = uint16_t(int16_t(-118));
    regs[kGaugeStateOfCharge] = 20;
    regs[kGaugeRemaining] = 280;
    regs[kGaugeFullCharge] = 1400;
    regs[kGaugeDesignCapacity] = 1400;
    regs[kGaugeBatteryStatus] = 0x0000;
  }

  bool read(uint8_t cmd, uint8_t* out, size_t n) override {
    if (!answers || n != 2) return false;
    uint16_t v = 0;
    if (cmd == kGaugeOperationStatus)
      v = (initcomp || (initcomp_after_ms >= 0 && delayed_ms >= uint32_t(initcomp_after_ms))) ? 0x0020 : 0x0000;
    else if (regs.count(cmd)) v = regs[cmd];
    else return false;
    out[0] = uint8_t(v & 0xFF);
    out[1] = uint8_t(v >> 8);
    return true;
  }
  bool write(uint8_t, const uint8_t*, size_t) override { return answers; }
  void delayMs(uint32_t ms) override { delayed_ms += ms; }
};

// What the board's getBattMilliVolts() returns for this gauge: its voltage, or 0.
uint16_t boardMv(Gauge& g) {
  Bq27220 drv(g);
  GaugeReading r;
  return drv.read(&r) ? r.mv : 0;
}

// When the running cutoff first fires over ten minutes of 8 s checks, or 0 for never.
uint32_t cutoffFiresAt(uint16_t mv, bool external = false) {
  LowBattCutoffState st{};
  for (uint32_t t = 0; t <= 600000; t += kTickMs)
    if (lowBattShouldShutdown(st, t, mv, mv, kCutoffMv, kSustainMs, external)) return t;
  return 0;
}

}  // namespace

// ---- C1: the running cutoff on the gauge's reading -----------------------------------

TEST(TDeckProCutoff, AGaugeThatDoesNotAnswerNeverPowersOff) {
  Gauge g(3300);
  g.answers = false;
  ASSERT_EQ(boardMv(g), 0);
  EXPECT_EQ(cutoffFiresAt(boardMv(g)), 0u);
}

TEST(TDeckProCutoff, AGaugeStillInitializingNeverPowersOff) {
  Gauge g(3300);
  g.initcomp = false;
  ASSERT_EQ(boardMv(g), 0);
  EXPECT_EQ(cutoffFiresAt(boardMv(g)), 0u);
}

TEST(TDeckProCutoff, AnImplausibleGaugeVoltageNeverPowersOff) {
  for (uint16_t mv : {uint16_t(1), uint16_t(500), uint16_t(999), uint16_t(5001), uint16_t(65535)}) {
    Gauge g(mv);
    EXPECT_EQ(boardMv(g), 0) << mv;
    EXPECT_EQ(cutoffFiresAt(boardMv(g)), 0u) << mv;
  }
}

TEST(TDeckProCutoff, ASustainedLowCellOnBatteryPowersOffAfterTheWindow) {
  Gauge g(3350);
  const uint32_t t = cutoffFiresAt(boardMv(g));
  EXPECT_GE(t, kSustainMs);
  EXPECT_LT(t, kSustainMs + kTickMs);
}

TEST(TDeckProCutoff, ExternalPowerNeverPowersOff) {
  Gauge g(3350);
  EXPECT_EQ(cutoffFiresAt(boardMv(g), true), 0u);
}

TEST(TDeckProCutoff, AtTheLineIsNotBelowIt) {
  Gauge g(kCutoffMv);
  EXPECT_EQ(cutoffFiresAt(boardMv(g)), 0u);
}

TEST(TDeckProCutoff, ADeadGaugeFeedingTheAverageNeverPowersOff) {
  // The UIs feed every reading into the average, 0 mV included. A gauge that drops out
  // for minutes drags the average down, but the raw reading is 0, "no reading", so the
  // cutoff can't fire; and the first good reading after it resets the average whole.
  BatteryAverage avg;
  LowBattCutoffState st{};
  uint32_t t = 0;
  for (; t < 60000; t += 1000) avg.feed(3900);
  for (; t < 660000; t += 1000) {
    avg.feed(0);
    EXPECT_FALSE(lowBattShouldShutdown(st, t, 0, avg.value(), kCutoffMv, kSustainMs, false)) << t;
  }
  avg.feed(3390);   // the gauge is back, mid-transmit
  EXPECT_EQ(avg.value(), 3390);
  EXPECT_FALSE(lowBattShouldShutdown(st, t, 3390, avg.value(), kCutoffMv, kSustainMs, false));
}

TEST(TDeckProCutoff, ATransmitDipNeverReachesTheAverage) {
  // A 22 dBm transmit sags the cell; the average ignores dips until they keep happening,
  // so a healthy cell sagging under load can't hold both readings under the line.
  BatteryAverage avg;
  for (int i = 0; i < 60; i++) avg.feed(3480);
  LowBattCutoffState st{};
  for (uint32_t t = 0; t <= 600000; t += 1000) {
    const uint16_t raw = (t / 1000) % 3 == 0 ? 3380 : 3480;   // a transmit every 3 s
    avg.feed(raw);
    EXPECT_FALSE(lowBattShouldShutdown(st, t, raw, avg.value(), kCutoffMv, kSustainMs, false)) << t;
  }
}

TEST(TDeckProExternal, OneFailedReadKeepsTheLastAnswer) {
  uint8_t fails = 0;
  EXPECT_TRUE(externalAfterRead(true, 0x04, false, fails));
  EXPECT_TRUE(externalAfterRead(false, 0, true, fails));
  EXPECT_TRUE(externalAfterRead(false, 0, true, fails));
}

TEST(TDeckProExternal, AChargerThatStopsAnsweringReadsAsBattery) {
  // "External" switches the cutoff off; a charger that never answers again must not.
  uint8_t fails = 0;
  bool ext = externalAfterRead(true, 0x04, false, fails);
  for (int i = 0; i < kChargerStaleReads; i++) ext = externalAfterRead(false, 0, ext, fails);
  EXPECT_FALSE(ext);
  for (int i = 0; i < 100; i++) ext = externalAfterRead(false, 0, ext, fails);
  EXPECT_FALSE(ext);
  EXPECT_EQ(fails, kChargerStaleReads);   // saturates, never wraps
}

TEST(TDeckProExternal, AGoodReadClearsTheFailures) {
  uint8_t fails = 0;
  bool ext = externalAfterRead(true, 0x04, false, fails);
  ext = externalAfterRead(false, 0, ext, fails);
  ext = externalAfterRead(false, 0, ext, fails);
  ext = externalAfterRead(true, 0x04, ext, fails);
  EXPECT_EQ(fails, 0);
  ext = externalAfterRead(false, 0, ext, fails);
  EXPECT_TRUE(ext);
}

TEST(TDeckProExternal, AStaleExternalLetsALowCellPowerOff) {
  // The whole chain: USB was in, the charger stopped answering, the cell ran down.
  uint8_t fails = 0;
  bool ext = externalAfterRead(true, 0x04, false, fails);
  LowBattCutoffState st{};
  uint32_t fired = 0;
  for (uint32_t t = 0; t <= 600000 && !fired; t += kTickMs) {
    ext = externalAfterRead(false, 0, ext, fails);
    if (lowBattShouldShutdown(st, t, 3350, 3350, kCutoffMv, kSustainMs, ext)) fired = t;
  }
  EXPECT_NE(fired, 0u);
}

// ---- C2a: SafeBoot's boot gate on the gauge's reading --------------------------------

namespace {

constexpr int kSamples = 8;  // DEFAULT_SAFE_BOOT_STABLE_SAMPLES

enum class Gate { ContinueNoReading, Boot, Sleep };

// SafeBoot's checkAndMaybeSleep() with the gauge as its source: eight samples, any
// implausible one continues the boot as "no reading", then the decision.
Gate gate(Gauge& g, bool woke = false, bool unclean = false, bool cooldown = false) {
  uint16_t mv = 0;
  int stable = 0;
  for (int i = 0; i < kSamples; i++) {
    Bq27220 drv(g);
    const uint16_t s = gaugeBootMillivolts(drv, g, kGaugeBootInitWaitMs);
    if (!safeBootReadingIsPlausible(s)) return Gate::ContinueNoReading;
    stable = s >= kWakeMv ? stable + 1 : 0;
    mv = s;
  }
  return safeBootShouldProceed(mv, stable, kSamples, kWakeMv, kSleepMv, cooldown, woke, unclean)
             ? Gate::Boot
             : Gate::Sleep;
}

}  // namespace

// #2730: a refusal on external power boots so the app can charge the cell.
TEST(TDeckProGate, ALowCellOnExternalPowerBootsToCharge) {
  Gauge g(3382);   // the 2026-12-27 unit, on USB
  ASSERT_EQ(gate(g), Gate::Sleep);
  EXPECT_TRUE(safeBootBootsToCharge(true, false, true, true));
}

TEST(TDeckProGate, ALowCellOnBatteryStillSleeps) {
  EXPECT_FALSE(safeBootBootsToCharge(true, false, true, false));
}

TEST(TDeckProGate, AChargerThatDoesNotAnswerIsNotExternalPower) {
  EXPECT_FALSE(safeBootBootsToCharge(true, false, false, true));
  EXPECT_FALSE(safeBootBootsToCharge(true, false, false, false));
}

TEST(TDeckProGate, AForcedCooldownStillSleepsOnExternalPower) {
  // An unclean reset after a hold gets its cooldown, plugged in or not.
  EXPECT_FALSE(safeBootBootsToCharge(true, true, true, true));
}

TEST(TDeckProGate, ABootThatWasntRefusedNeedsNoOverride) {
  EXPECT_FALSE(safeBootBootsToCharge(false, false, true, true));
}

TEST(TDeckProGate, AGaugeThatDoesNotAnswerContinuesTheBoot) {
  Gauge g(3300);
  g.answers = false;
  EXPECT_EQ(gate(g), Gate::ContinueNoReading);
}

TEST(TDeckProGate, AColdBootWaitsForTheGaugeThenGates) {
  // Cold power-up on a flat cell: the gauge answers, but INITCOMP sets after ~1 s. The
  // gate waits for it and sleeps, rather than booting past it as "no reading".
  Gauge g(3300);
  g.initcomp = false;
  g.initcomp_after_ms = 1000;
  EXPECT_EQ(gate(g), Gate::Sleep);
  EXPECT_GE(g.delayed_ms, 1000u);
  EXPECT_LE(g.delayed_ms, 1000u + kGaugeBootPollMs);
}

TEST(TDeckProGate, AGaugeThatNeverInitializesContinuesTheBootAfterTheWait) {
  Gauge g(3300);
  g.initcomp = false;
  EXPECT_EQ(gate(g), Gate::ContinueNoReading);
  EXPECT_GE(g.delayed_ms, kGaugeBootInitWaitMs);
  EXPECT_LE(g.delayed_ms, kGaugeBootInitWaitMs + kGaugeBootPollMs);
}

TEST(TDeckProGate, AGaugeThatDoesNotAnswerIsNotWaitedFor) {
  Gauge g(3300);
  g.answers = false;
  Bq27220 drv(g);
  EXPECT_EQ(gaugeBootMillivolts(drv, g, kGaugeBootInitWaitMs), 0);
  EXPECT_EQ(g.delayed_ms, 0u);
}

TEST(TDeckProGate, AnImplausibleButReadyGaugeIsNotWaitedFor) {
  Gauge g(500);
  Bq27220 drv(g);
  EXPECT_EQ(gaugeBootMillivolts(drv, g, kGaugeBootInitWaitMs), 0);
  EXPECT_EQ(g.delayed_ms, 0u);
}

TEST(TDeckProGate, ALowCellSleeps) {
  Gauge g(3399);
  EXPECT_EQ(gate(g), Gate::Sleep);
  EXPECT_EQ(gate(g, true), Gate::Sleep);
}

TEST(TDeckProGate, AHealthyCellBoots) {
  Gauge g(3700);
  EXPECT_EQ(gate(g), Gate::Boot);
  EXPECT_EQ(gate(g, true), Gate::Boot);
}

TEST(TDeckProGate, BetweenTheLinesAFreshCleanBootGetsItsChance) {
  Gauge g(3550);
  EXPECT_EQ(gate(g), Gate::Boot);
}

TEST(TDeckProGate, BetweenTheLinesAHeldBoardWaitsForTheWakeLine) {
  Gauge g(3550);
  EXPECT_EQ(gate(g, true), Gate::Sleep);
  EXPECT_EQ(gate(g, false, true), Gate::Sleep);
}

TEST(TDeckProGate, AForcedCooldownSleepsEvenAboveTheWakeLine) {
  Gauge g(4000);
  EXPECT_EQ(gate(g, true, true, true), Gate::Sleep);
}

TEST(TDeckProGate, TheDecisionMatrix) {
  // Every branch of safeBootShouldProceed(), on its own.
  EXPECT_TRUE(safeBootShouldProceed(3700, 8, 8, 3700, 3400, false, true, true));
  EXPECT_FALSE(safeBootShouldProceed(3700, 7, 8, 3700, 3400, false, true, false));  // not stable
  EXPECT_TRUE(safeBootShouldProceed(3700, 7, 8, 3700, 3400, false, false, false));  // band: fresh
  EXPECT_FALSE(safeBootShouldProceed(3399, 0, 8, 3700, 3400, false, false, false));
  EXPECT_TRUE(safeBootShouldProceed(3400, 0, 8, 3700, 3400, false, false, false));  // at the line
  EXPECT_FALSE(safeBootShouldProceed(4200, 8, 8, 3700, 3400, true, true, true));    // cooldown
}

// ---- One policy: the gate and the cutoff agree ---------------------------------------

TEST(TDeckProPolicy, NeitherActsOnAReadingTheOtherIgnores) {
  // For every gauge voltage, a reading the gate takes as "no reading" is one the cutoff
  // never fires on, so a gauge fault can't power the board off or hold it asleep.
  for (uint32_t mv = 0; mv <= 6000; mv += 25) {
    Gauge g{uint16_t(mv)};
    if (gate(g) == Gate::ContinueNoReading) EXPECT_EQ(cutoffFiresAt(boardMv(g)), 0u) << mv;
  }
}

TEST(TDeckProPolicy, TheCutoffStopsTheBoardWhereTheGateHoldsIt) {
  // A cell the cutoff powers off at is one SafeBoot won't boot again until the wake line,
  // so the board can't loop between the two.
  EXPECT_EQ(kCutoffMv, kSleepMv);
  EXPECT_LT(kSleepMv, kWakeMv);
  Gauge g(kCutoffMv - 1);
  ASSERT_NE(cutoffFiresAt(boardMv(g)), 0u);
  EXPECT_EQ(gate(g, true), Gate::Sleep);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
