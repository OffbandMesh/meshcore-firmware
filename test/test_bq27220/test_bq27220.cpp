// #2144 (A2 #2312): the BQ27220 reader and the capacity write, against a
// simulated gauge.
//
// What goes wrong if these break: a stale or half-read gauge reports a voltage
// the cutoff acts on; a capacity rewritten at every boot throws away what the
// gauge has learned about the cell; a write that fails part-way leaves the
// gauge in CONFIG UPDATE with gauging suspended; a sealed gauge is left
// unsealed.

#include <gtest/gtest.h>

#include <map>
#include <vector>

#include "helpers/power/BatteryCapacity.h"
#include "helpers/power/Bq27220.h"

using namespace offband::power;

namespace {

// A BQ27220 as far as this driver can see it: the standard commands, the
// Control subcommands it sends, and the data-memory write protocol, which
// commits a value only when its checksum and length are right.
class FakeGauge : public PowerChipBus {
public:
  std::map<uint8_t, uint16_t> regs;
  uint8_t sec = kGaugeSecUnsealed;
  bool initcomp = true;
  bool cfgupdate = false;
  uint16_t device = kGaugeDeviceNumber;

  // Fault injection.
  bool keys_work = true;        // the default unseal keys unseal it
  bool never_enters_cfg = false;
  bool ignores_dm = false;      // accepts the protocol but keeps its value
  int fail_read_cmd = -1;       // NACK a read of this command
  int short_read_cmd = -1;      // return too few bytes for this command
  int fail_write_cmd = -1;      // NACK a write to this command

  // What the driver did.
  std::vector<uint16_t> controls;
  int bus_ops = 0;
  int dm_commits = 0;

  FakeGauge() {
    regs[kGaugeVoltage] = 4119;
    regs[kGaugeCurrent] = uint16_t(int16_t(-130));
    regs[kGaugeAverageCurrent] = uint16_t(int16_t(-128));
    regs[kGaugeStateOfCharge] = 48;
    regs[kGaugeRemaining] = 1376;
    regs[kGaugeFullCharge] = 2872;
    regs[kGaugeDesignCapacity] = 3000;
    regs[kGaugeBatteryStatus] = 0x5028;
  }

  uint16_t opStatus() const {
    return uint16_t((uint16_t(sec & 3) << 1) | (initcomp ? 0x0020 : 0) | (cfgupdate ? 0x0400 : 0));
  }

  bool read(uint8_t cmd, uint8_t* out, size_t n) override {
    bus_ops++;
    if (int(cmd) == fail_read_cmd) return false;
    if (int(cmd) == short_read_cmd) return false;   // requestFrom() < n
    uint16_t v = 0;
    if (cmd == kGaugeOperationStatus) v = opStatus();
    else if (cmd == kGaugeMacData) v = mac_;
    else v = regs[cmd];
    if (n >= 1) out[0] = uint8_t(v & 0xFF);
    if (n >= 2) out[1] = uint8_t(v >> 8);
    return true;
  }

  bool write(uint8_t cmd, const uint8_t* d, size_t n) override {
    bus_ops++;
    if (int(cmd) == fail_write_cmd) return false;
    if (cmd == kGaugeControl && n == 2) {
      control(uint16_t(d[0] | (d[1] << 8)));
    } else if (cmd == kGaugeMacSubclass && n == 4 && cfgupdate) {
      pending_.assign(d, d + n);
    } else if (cmd == kGaugeMacSum && n == 2 && cfgupdate && pending_.size() == 4) {
      if (d[0] == dmChecksum(pending_.data(), 4) && d[1] == kDmWriteLen16) {
        const uint16_t addr = uint16_t(pending_[0] | (pending_[1] << 8));
        const uint16_t value = uint16_t((pending_[2] << 8) | pending_[3]);
        dm_[addr] = value;
        dm_commits++;
      }
      pending_.clear();
    }
    return true;
  }

  void delayMs(uint32_t) override {}

  bool dmHas(uint16_t addr) const { return dm_.count(addr) != 0; }

private:
  uint16_t mac_ = 0;
  uint16_t last_key_ = 0;
  std::vector<uint8_t> pending_;
  std::map<uint16_t, uint16_t> dm_;

  void control(uint16_t sub) {
    controls.push_back(sub);
    if (sub == kGaugeCtlDeviceNumber) {
      mac_ = device;
    } else if (sub == kGaugeUnsealKey2 && last_key_ == kGaugeUnsealKey1) {
      if (keys_work && sec == kGaugeSecSealed) sec = kGaugeSecUnsealed;
    } else if (sub == kGaugeCtlSealed) {
      sec = kGaugeSecSealed;
    } else if (sub == kGaugeCtlEnterCfgUpdate) {
      if (sec != kGaugeSecSealed && !never_enters_cfg) cfgupdate = true;
    } else if (sub == kGaugeCtlExitCfgUpdateReinit) {
      if (cfgupdate && !ignores_dm) {
        if (dmHas(kDmDesignCapacity)) regs[kGaugeDesignCapacity] = dm_[kDmDesignCapacity];
        if (dmHas(kDmFullChargeCapacity)) regs[kGaugeFullCharge] = dm_[kDmFullChargeCapacity];
      }
      cfgupdate = false;
    }
    last_key_ = sub;
  }
};

bool sent(const FakeGauge& g, uint16_t sub) {
  for (uint16_t c : g.controls)
    if (c == sub) return true;
  return false;
}

}  // namespace

// ---- the setting ----------------------------------------------------------

TEST(BatteryCapacity, UnsetMeansStock) { EXPECT_EQ(batteryCapacityTarget(0, 1400), 1400); }

TEST(BatteryCapacity, SetValueWins) { EXPECT_EQ(batteryCapacityTarget(3000, 1400), 3000); }

TEST(BatteryCapacity, OutOfRangeFallsBackToStock) {
  EXPECT_EQ(batteryCapacityTarget(kBattCapMinMah - 1, 1400), 1400);
  EXPECT_EQ(batteryCapacityTarget(kBattCapMaxMah + 1, 1400), 1400);
  EXPECT_EQ(batteryCapacityTarget(kBattCapMinMah, 1400), kBattCapMinMah);
  EXPECT_EQ(batteryCapacityTarget(kBattCapMaxMah, 1400), kBattCapMaxMah);
}

TEST(BatteryCapacity, StepDividesTheRange) {
  EXPECT_EQ((kBattCapMaxMah - kBattCapMinMah) % kBattCapStepMah, 0);
  EXPECT_TRUE(batteryCapacityValid(1400));   // the T-Deck Pro's stock cell
}

// ---- the data-memory frame ------------------------------------------------

TEST(Bq27220Frame, AddressLowFirstValueHighFirst) {
  uint8_t f[4];
  dmWriteFrame(kDmDesignCapacity, 1400, f);
  EXPECT_EQ(f[0], 0x9F);
  EXPECT_EQ(f[1], 0x92);
  EXPECT_EQ(f[2], 0x05);
  EXPECT_EQ(f[3], 0x78);
}

TEST(Bq27220Frame, ChecksumByHand) {
  // 0x9F + 0x92 + 0x05 + 0x78 = 0x1AE; low byte 0xAE; 0xFF - 0xAE = 0x51.
  uint8_t f[4];
  dmWriteFrame(kDmDesignCapacity, 1400, f);
  EXPECT_EQ(dmChecksum(f, 4), 0x51);
  EXPECT_EQ(kDmWriteLen16, 6);
}

// ---- the reading ----------------------------------------------------------

TEST(Bq27220Read, GoodRead) {
  FakeGauge g;
  Bq27220 gauge(g);
  GaugeReading r;
  ASSERT_TRUE(gauge.read(&r));
  EXPECT_TRUE(r.valid);
  EXPECT_EQ(r.mv, 4119);
  EXPECT_EQ(r.soc, 48);
}

// #2930: a read took six more words, and a failure on any of them threw away a
// good voltage.
TEST(Bq27220Read, AWordNobodyUsesCannotFailTheReading) {
  for (uint8_t cmd : {kGaugeCurrent, kGaugeAverageCurrent, kGaugeRemaining, kGaugeFullCharge,
                      kGaugeDesignCapacity, kGaugeBatteryStatus}) {
    FakeGauge g;
    g.fail_read_cmd = cmd;
    Bq27220 gauge(g);
    GaugeReading r;
    EXPECT_TRUE(gauge.read(&r)) << "cmd 0x" << std::hex << int(cmd);
    EXPECT_EQ(r.mv, 4119);
    EXPECT_EQ(g.bus_ops, 3);
  }
}

TEST(Bq27220Read, NackIsNoReading) {
  for (uint8_t cmd : {kGaugeOperationStatus, kGaugeVoltage, kGaugeStateOfCharge}) {
    FakeGauge g;
    g.fail_read_cmd = cmd;
    Bq27220 gauge(g);
    GaugeReading r;
    EXPECT_FALSE(gauge.read(&r)) << "cmd 0x" << std::hex << int(cmd);
    EXPECT_FALSE(r.valid);
    EXPECT_EQ(r.mv, 0);
  }
}

TEST(Bq27220Read, ShortReadIsNoReading) {
  FakeGauge g;
  g.short_read_cmd = kGaugeVoltage;
  Bq27220 gauge(g);
  GaugeReading r;
  EXPECT_FALSE(gauge.read(&r));
  EXPECT_EQ(r.mv, 0);
}

TEST(Bq27220Read, StillInitializingIsNoReading) {
  FakeGauge g;
  g.initcomp = false;
  Bq27220 gauge(g);
  GaugeReading r;
  EXPECT_FALSE(gauge.read(&r));
  EXPECT_EQ(r.mv, 0);
}

TEST(Bq27220Read, ConfigUpdateIsNoReading) {
  FakeGauge g;
  g.cfgupdate = true;
  Bq27220 gauge(g);
  GaugeReading r;
  EXPECT_FALSE(gauge.read(&r));
}

TEST(Bq27220Read, VoltageOutsideThePlausibleRange) {
  const struct {
    uint16_t mv;
    bool ok;
  } cases[] = {{0, false},
               {uint16_t(offband::kSafeBootMinPlausibleMv - 1), false},
               {offband::kSafeBootMinPlausibleMv, true},
               {kGaugeMaxPlausibleMv, true},
               {uint16_t(kGaugeMaxPlausibleMv + 1), false},
               {0xFFFF, false}};
  for (const auto& c : cases) {
    FakeGauge g;
    g.regs[kGaugeVoltage] = c.mv;
    Bq27220 gauge(g);
    GaugeReading r;
    EXPECT_EQ(gauge.read(&r), c.ok) << c.mv << " mV";
    EXPECT_EQ(r.mv, c.ok ? c.mv : 0) << c.mv << " mV";
  }
}

TEST(Bq27220Read, SharesSafeBootsFloor) {
  // The rule the plan sets: a reading the boot gate ignores is never one the
  // runtime cutoff acts on.
  for (uint16_t mv = 0; mv < 6000; mv += 7)
    if (gaugeMvPlausible(mv)) EXPECT_TRUE(offband::safeBootReadingIsPlausible(mv)) << mv;
}

TEST(Bq27220Read, StateOfChargeOver100IsNoReading) {
  FakeGauge g;
  g.regs[kGaugeStateOfCharge] = 101;
  Bq27220 gauge(g);
  GaugeReading r;
  EXPECT_FALSE(gauge.read(&r));
  g.regs[kGaugeStateOfCharge] = 100;
  EXPECT_TRUE(gauge.read(&r));
}

TEST(Bq27220Identify, RightAndWrongDevice) {
  FakeGauge g;
  Bq27220 gauge(g);
  uint16_t dev = 0;
  ASSERT_TRUE(gauge.identify(&dev));
  EXPECT_EQ(dev, kGaugeDeviceNumber);
  g.device = 0x0541;   // a different TI gauge at the same address
  ASSERT_TRUE(gauge.identify(&dev));
  EXPECT_NE(dev, kGaugeDeviceNumber);
  g.fail_write_cmd = kGaugeControl;
  EXPECT_FALSE(gauge.identify(&dev));
}

// ---- the capacity write ---------------------------------------------------

TEST(Bq27220Capacity, AlreadyHeldWritesNothing) {
  FakeGauge g;
  g.regs[kGaugeDesignCapacity] = 1400;
  Bq27220 gauge(g);
  EXPECT_EQ(gauge.setCapacity(1400), GaugeCapResult::Unchanged);
  EXPECT_TRUE(g.controls.empty());
  EXPECT_EQ(g.dm_commits, 0);
}

TEST(Bq27220Capacity, UnsealedGaugeIsWrittenAndLeftUnsealed) {
  // The unit on the bench: design 3000, unsealed (A1 capture, 2026-12-03).
  FakeGauge g;
  Bq27220 gauge(g);
  EXPECT_EQ(gauge.setCapacity(1400), GaugeCapResult::Written);
  EXPECT_EQ(g.regs[kGaugeDesignCapacity], 1400);
  EXPECT_EQ(g.regs[kGaugeFullCharge], 1400);
  EXPECT_EQ(g.dm_commits, 2);
  EXPECT_FALSE(g.cfgupdate);
  EXPECT_EQ(g.sec, kGaugeSecUnsealed);
  EXPECT_FALSE(sent(g, kGaugeUnsealKey1));
  EXPECT_FALSE(sent(g, kGaugeCtlSealed));
}

TEST(Bq27220Capacity, SealedGaugeIsUnsealedThenSealedAgain) {
  FakeGauge g;
  g.sec = kGaugeSecSealed;
  Bq27220 gauge(g);
  EXPECT_EQ(gauge.setCapacity(3000 - 1000), GaugeCapResult::Written);
  EXPECT_EQ(g.regs[kGaugeDesignCapacity], 2000);
  EXPECT_TRUE(sent(g, kGaugeUnsealKey1));
  EXPECT_TRUE(sent(g, kGaugeUnsealKey2));
  EXPECT_EQ(g.sec, kGaugeSecSealed);
  EXPECT_FALSE(g.cfgupdate);
}

TEST(Bq27220Capacity, WrongKeysAreLockedAndTouchNothing) {
  FakeGauge g;
  g.sec = kGaugeSecSealed;
  g.keys_work = false;
  Bq27220 gauge(g);
  EXPECT_EQ(gauge.setCapacity(1400), GaugeCapResult::Locked);
  EXPECT_FALSE(sent(g, kGaugeCtlEnterCfgUpdate));
  EXPECT_EQ(g.dm_commits, 0);
  EXPECT_EQ(g.regs[kGaugeDesignCapacity], 3000);
}

TEST(Bq27220Capacity, NeverEnteringConfigUpdateTimesOutAndStillLeaves) {
  FakeGauge g;
  g.never_enters_cfg = true;
  Bq27220 gauge(g);
  EXPECT_EQ(gauge.setCapacity(1400), GaugeCapResult::Timeout);
  EXPECT_EQ(g.dm_commits, 0);
  EXPECT_TRUE(sent(g, kGaugeCtlExitCfgUpdateReinit));
  EXPECT_FALSE(g.cfgupdate);
}

TEST(Bq27220Capacity, FailedWriteLeavesConfigUpdate) {
  for (uint8_t cmd : {kGaugeMacSubclass, kGaugeMacSum}) {
    FakeGauge g;
    g.fail_write_cmd = cmd;
    Bq27220 gauge(g);
    EXPECT_EQ(gauge.setCapacity(1400), GaugeCapResult::BusError) << int(cmd);
    EXPECT_TRUE(sent(g, kGaugeCtlExitCfgUpdateReinit)) << int(cmd);
    EXPECT_FALSE(g.cfgupdate) << "gauging left suspended, cmd " << int(cmd);
  }
}

TEST(Bq27220Capacity, FailedWriteOnASealedGaugeSealsItAgain) {
  FakeGauge g;
  g.sec = kGaugeSecSealed;
  g.fail_write_cmd = kGaugeMacSum;
  Bq27220 gauge(g);
  EXPECT_EQ(gauge.setCapacity(1400), GaugeCapResult::BusError);
  EXPECT_EQ(g.sec, kGaugeSecSealed);
  EXPECT_FALSE(g.cfgupdate);
}

TEST(Bq27220Capacity, ReadBackThatDiffersIsAMismatch) {
  FakeGauge g;
  g.ignores_dm = true;   // e.g. another profile is the active one
  Bq27220 gauge(g);
  EXPECT_EQ(gauge.setCapacity(1400), GaugeCapResult::Mismatch);
  EXPECT_FALSE(g.cfgupdate);
}

TEST(Bq27220Capacity, ReadFailureBeforeWritingTouchesNothing) {
  FakeGauge g;
  g.fail_read_cmd = kGaugeDesignCapacity;
  Bq27220 gauge(g);
  EXPECT_EQ(gauge.setCapacity(1400), GaugeCapResult::BusError);
  EXPECT_TRUE(g.controls.empty());
}

TEST(Bq27220Capacity, OutOfRangeTargetNeverReachesTheBus) {
  for (uint16_t mah : {uint16_t(0), uint16_t(kBattCapMinMah - 1), uint16_t(kBattCapMaxMah + 1)}) {
    FakeGauge g;
    Bq27220 gauge(g);
    EXPECT_EQ(gauge.setCapacity(mah), GaugeCapResult::Invalid) << mah;
    EXPECT_EQ(g.bus_ops, 0) << mah;
  }
}

TEST(Bq27220Capacity, ResultNamesAreDistinct) {
  const GaugeCapResult all[] = {GaugeCapResult::Unchanged, GaugeCapResult::Written, GaugeCapResult::Invalid,
                                GaugeCapResult::BusError,  GaugeCapResult::Locked,  GaugeCapResult::Timeout,
                                GaugeCapResult::Mismatch};
  for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
    for (size_t j = i + 1; j < sizeof all / sizeof all[0]; j++)
      EXPECT_STRNE(gaugeCapResultName(all[i]), gaugeCapResultName(all[j]));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
