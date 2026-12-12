// #2144 (A1 #2311): the T-Deck Pro's battery chips decoded from raw bytes.
// A wrong offset or step reports the wrong charge current, target or input
// limit, and the §9 choice 3 ruling would be made on a number the charger
// never held. A missed "not converted" case reads a stopped ADC as 2304 mV.

#include <gtest/gtest.h>
#include <string.h>

#include "helpers/power/BatteryChips.h"

using namespace offband::power;

namespace {

// LilyGo's factory profile (plan row 5), encoded by hand from the register
// layout: 1000 mA input, 3300 mV minimum system, 512 mA fast charge, 128 mA
// pre-charge and termination, 4208 mV target, watchdog off.
void lilygoProfile(uint8_t* r) {
  memset(r, 0, kChargerRegCount);
  r[0x00] = 0x40 | 18;          // EN_ILIM, (1000 - 100) / 50
  r[0x02] = 0x40;               // ADC continuous
  r[0x03] = 0x10 | (3 << 1);    // charge enabled, (3300 - 3000) / 100
  r[0x04] = 8;                  // 512 / 64
  r[0x05] = (1 << 4) | 1;       // (128 - 64) / 64 each
  r[0x06] = 23 << 2;            // (4208 - 3840) / 16
  r[0x07] = 0x80;               // termination on, watchdog off
}

}  // namespace

TEST(Charger, LilygoProfileDecodes) {
  uint8_t r[kChargerRegCount];
  lilygoProfile(r);
  const ChargerState s = decodeCharger(r, sizeof r);
  ASSERT_TRUE(s.valid);
  EXPECT_EQ(s.ilim_ma, 1000);
  EXPECT_EQ(s.sysmin_mv, 3300);
  EXPECT_EQ(s.ichg_ma, 512);
  EXPECT_EQ(s.iprechg_ma, 128);
  EXPECT_EQ(s.iterm_ma, 128);
  EXPECT_EQ(s.vreg_mv, 4208);
  EXPECT_EQ(s.watchdog_s, 0);
  EXPECT_TRUE(s.chg_enabled);
  EXPECT_TRUE(s.term_enabled);
  EXPECT_TRUE(s.adc_continuous);
  EXPECT_FALSE(s.hiz);
  EXPECT_FALSE(s.otg);
  EXPECT_FALSE(s.batfet_disabled);
  EXPECT_TRUE(s.ilim_pin);   // the profile sets EN_ILIM
}

TEST(Charger, IlimPinBitIsReportedApartFromTheRegisterLimit) {
  uint8_t r[kChargerRegCount] = {};
  r[0x00] = 18;               // 1000 mA, EN_ILIM clear
  ChargerState s = decodeCharger(r, sizeof r);
  EXPECT_FALSE(s.ilim_pin);
  EXPECT_EQ(s.ilim_ma, 1000);
  r[0x00] = 0x40 | 18;        // the same limit with the pin also applied
  s = decodeCharger(r, sizeof r);
  EXPECT_TRUE(s.ilim_pin);
  EXPECT_EQ(s.ilim_ma, 1000);
}

TEST(Charger, PartNumberRegisterIsKeptRaw) {
  uint8_t r[kChargerRegCount] = {};
  r[0x14] = 0x02;
  EXPECT_EQ(decodeCharger(r, sizeof r).reg14, 0x02);
  r[0x14] = 0xA5;
  EXPECT_EQ(decodeCharger(r, sizeof r).reg14, 0xA5);
}

TEST(Charger, ShortReadIsInvalid) {
  uint8_t r[kChargerRegCount];
  lilygoProfile(r);
  EXPECT_FALSE(decodeCharger(r, kChargerRegCount - 1).valid);
  EXPECT_FALSE(decodeCharger(nullptr, kChargerRegCount).valid);
}

TEST(Charger, WatchdogEncodings) {
  uint8_t r[kChargerRegCount] = {};
  const uint8_t want[4] = {0, 40, 80, 160};
  for (uint8_t c = 0; c < 4; c++) {
    r[0x07] = uint8_t(c << 4);
    EXPECT_EQ(decodeCharger(r, sizeof r).watchdog_s, want[c]) << "code " << int(c);
  }
}

TEST(Charger, ChargeTargetClampsAboveTheTopCode) {
  uint8_t r[kChargerRegCount] = {};
  r[0x06] = 0x30 << 2;
  EXPECT_EQ(decodeCharger(r, sizeof r).vreg_mv, 3840 + 0x30 * 16);   // 4608, the top step
  r[0x06] = 0x3F << 2;
  EXPECT_EQ(decodeCharger(r, sizeof r).vreg_mv, 4608);                // reserved codes clamp
}

TEST(Charger, StatusFieldsAndFlags) {
  uint8_t r[kChargerRegCount] = {};
  r[0x0B] = (1 << 5) | (2 << 3) | 0x04;   // usb-sdp, fast charge, power good
  r[0x0C] = 0x10;                         // a charge fault
  r[0x09] = 0x20;                         // BATFET off
  r[0x00] = 0x80;                         // HIZ
  r[0x03] = 0x20;                         // OTG on
  const ChargerState s = decodeCharger(r, sizeof r);
  EXPECT_EQ(s.vbus_stat, 1);
  EXPECT_STREQ(chargerVbusName(s.vbus_stat), "usb-sdp");
  EXPECT_EQ(s.chrg_stat, 2);
  EXPECT_STREQ(chargerChrgName(s.chrg_stat), "fast");
  EXPECT_TRUE(s.power_good);
  EXPECT_EQ(s.faults, 0x10);
  EXPECT_TRUE(s.batfet_disabled);
  EXPECT_TRUE(s.hiz);
  EXPECT_TRUE(s.otg);
  EXPECT_FALSE(s.chg_enabled);
}

TEST(Charger, AdcReadings) {
  uint8_t r[kChargerRegCount] = {};
  r[0x0E] = 0x80 | 85;    // THERM_STAT set, 2304 + 85 * 20 = 4004 mV
  r[0x0F] = 90;           // 2304 + 1800 = 4104 mV
  r[0x11] = 0x80 | 24;    // attached, 2600 + 2400 = 5000 mV
  r[0x12] = 10;           // 500 mA
  const ChargerState s = decodeCharger(r, sizeof r);
  EXPECT_EQ(s.batv_mv, 4004);   // the THERM_STAT bit is not part of the reading
  EXPECT_EQ(s.sysv_mv, 4104);
  EXPECT_TRUE(s.vbus_gd);
  EXPECT_EQ(s.vbusv_mv, 5000);
  EXPECT_EQ(s.ichgr_ma, 500);
}

TEST(Charger, UnconvertedAdcReadsZeroNotTheBase) {
  uint8_t r[kChargerRegCount] = {};
  r[0x0E] = 0x80;   // only THERM_STAT: no conversion
  const ChargerState s = decodeCharger(r, sizeof r);
  EXPECT_EQ(s.batv_mv, 0);
  EXPECT_EQ(s.sysv_mv, 0);
}

TEST(Charger, VbusVoltageNeedsTheAttachBit) {
  uint8_t r[kChargerRegCount] = {};
  r[0x11] = 24;     // a stale value with VBUS_GD clear
  const ChargerState s = decodeCharger(r, sizeof r);
  EXPECT_FALSE(s.vbus_gd);
  EXPECT_EQ(s.vbusv_mv, 0);
}

TEST(Gauge, OperationStatusSealedAndInitialized) {
  const GaugeOpStatus s = decodeGaugeOpStatus(0x0026);   // SEC=3, INITCOMP
  EXPECT_EQ(s.sec, 3);
  EXPECT_STREQ(gaugeSecName(s.sec), "sealed");
  EXPECT_TRUE(s.initcomp);
  EXPECT_FALSE(s.cfgupdate);
  EXPECT_FALSE(s.calmd);
  EXPECT_FALSE(s.edv2);
  EXPECT_FALSE(s.vdq);
  EXPECT_FALSE(s.smth);
  EXPECT_FALSE(s.btpint);
}

TEST(Gauge, OperationStatusEachRemainingBit) {
  EXPECT_TRUE(decodeGaugeOpStatus(0x0001).calmd);
  EXPECT_TRUE(decodeGaugeOpStatus(0x0008).edv2);
  EXPECT_TRUE(decodeGaugeOpStatus(0x0010).vdq);
  EXPECT_TRUE(decodeGaugeOpStatus(0x0040).smth);
  EXPECT_TRUE(decodeGaugeOpStatus(0x0080).btpint);
  // Each bit alone sets only its own field.
  const GaugeOpStatus s = decodeGaugeOpStatus(0x0040);
  EXPECT_FALSE(s.edv2);
  EXPECT_FALSE(s.vdq);
  EXPECT_FALSE(s.btpint);
  EXPECT_FALSE(s.initcomp);
  EXPECT_EQ(s.sec, 0);
}

TEST(Gauge, OperationStatusNotInitializedOrInConfigUpdate) {
  const GaugeOpStatus a = decodeGaugeOpStatus(0x0004);   // SEC=2, no INITCOMP
  EXPECT_FALSE(a.initcomp);
  EXPECT_STREQ(gaugeSecName(a.sec), "unsealed");
  const GaugeOpStatus b = decodeGaugeOpStatus(0x0420);   // INITCOMP and CFGUPDATE
  EXPECT_TRUE(b.cfgupdate);
  EXPECT_STREQ(gaugeSecName(b.sec), "?");
}

TEST(Gauge, BatteryStatusBits) {
  const GaugeBattStatus s = decodeGaugeBattStatus(0x0209);   // DSG, BATTPRES, FC
  EXPECT_TRUE(s.dsg);
  EXPECT_TRUE(s.battpres);
  EXPECT_TRUE(s.fc);
  EXPECT_FALSE(s.fd);
  EXPECT_FALSE(s.sysdwn);
  const GaugeBattStatus z = decodeGaugeBattStatus(0x8002);   // FD, SYSDWN
  EXPECT_TRUE(z.fd);
  EXPECT_TRUE(z.sysdwn);
  EXPECT_FALSE(z.battpres);
}

TEST(Gauge, LittleEndianWordsAndTemperature) {
  const uint8_t v[2] = {0xAC, 0x0F};   // 4012 mV
  EXPECT_EQ(le16(v), 4012);
  const uint8_t i[2] = {0x85, 0xFF};   // -123 mA
  EXPECT_EQ(int16_t(le16(i)), -123);
  EXPECT_EQ(gaugeDeciCelsius(2982), 250);    // 298.2 K = 25.0 C
  EXPECT_EQ(gaugeDeciCelsius(2700), -32);    // below zero stays signed
}

// #2313: external power is REG0B's power-good bit, and nothing else in the byte.
TEST(Charger, PowerGoodIsBitTwoOnly) {
  EXPECT_TRUE(chargerPowerGood(0x04));
  EXPECT_TRUE(chargerPowerGood(0x5C));    // VBUS CDP, fast charge, power good
  EXPECT_FALSE(chargerPowerGood(0x00));
  EXPECT_FALSE(chargerPowerGood(0xFB));   // every bit but power good
}

// #2313: the board's read interval. A missing first read, or a millis() wrap,
// must not stall the reading at its last value.
TEST(ReadDue, FirstReadIsAlwaysDue) { EXPECT_TRUE(readDue(false, 123, 123, 5000)); }

TEST(ReadDue, WaitsThePeriod) {
  EXPECT_FALSE(readDue(true, 1000, 1000, 5000));
  EXPECT_FALSE(readDue(true, 1000, 5999, 5000));
  EXPECT_TRUE(readDue(true, 1000, 6000, 5000));
}

TEST(ReadDue, SurvivesMillisWrap) {
  EXPECT_FALSE(readDue(true, 0xFFFFF000u, 0xFFFFFF00u, 5000));
  EXPECT_TRUE(readDue(true, 0xFFFFF000u, 0x00000400u, 5000));   // 5120 ms on, across the wrap
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
