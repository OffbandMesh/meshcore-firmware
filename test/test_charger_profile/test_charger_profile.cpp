// #2145 (B1 #2561): the T-Deck Pro charge profile, encoded for the BQ25896.
// A wrong code or mask writes a charge current, target or input limit the
// owner didn't rule, or sets a bit that stops charging (HIZ, the charge
// enable) or loads the battery. A mismatch check that reads "fine" when it
// can't tell would leave the charger on whatever it reverted to.

#include <gtest/gtest.h>
#include <string.h>

#include "helpers/power/BatteryChips.h"
#include "helpers/power/Bq25896Profile.h"

using namespace offband::power;

namespace {

// The unit's own registers, as A1 (#2311) read them on tdeck-pro-1.
const uint8_t kA1[kChargerRegCount] = {0x7f, 0x06, 0x11, 0x1a, 0x20, 0x13, 0x5e, 0x9d, 0x03, 0x44, 0x73,
                                       0x5e, 0x00, 0x14, 0x00, 0x00, 0x00, 0x9a, 0x00, 0x10, 0x06};

// A register image holding `p`, as the charger would after the writes.
void holding(const ChargerProfile& p, uint8_t* regs) {
  memcpy(regs, kA1, kChargerRegCount);
  uint8_t v[kProfileRegCount];
  ASSERT_TRUE(encodeChargerProfile(p, v));
  for (size_t i = 0; i < kProfileRegCount; i++) regs[kProfileRegs[i]] = v[i];
}

}  // namespace

TEST(ChargerProfile, StockProfileIsValid) {
  EXPECT_TRUE(chargerProfileValid(kTDeckProChargerProfile));
}

TEST(ChargerProfile, EncodesAndDecodesBack) {
  uint8_t r[kChargerRegCount];
  holding(kTDeckProChargerProfile, r);
  const ChargerState s = decodeCharger(r, sizeof r);
  ASSERT_TRUE(s.valid);
  EXPECT_EQ(s.ilim_ma, 1000);
  EXPECT_EQ(s.sysmin_mv, 3300);
  EXPECT_EQ(s.ichg_ma, 512);
  EXPECT_EQ(s.iprechg_ma, 128);
  EXPECT_EQ(s.iterm_ma, 128);
  EXPECT_EQ(s.vreg_mv, 4208);
  EXPECT_EQ(s.watchdog_s, 0);
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, sizeof r), 0);
}

TEST(ChargerProfile, ExactBytes) {
  // Hand-encoded from the register map: 0x40|18, 0x10|3<<1, 8, 1<<4|1, 0x02|23<<2.
  uint8_t v[kProfileRegCount];
  ASSERT_TRUE(encodeChargerProfile(kTDeckProChargerProfile, v));
  const uint8_t want[kProfileRegCount] = {0x8D, 0x52, 0x16, 0x08, 0x11, 0x5E};
  for (size_t i = 0; i < kProfileRegCount; i++) EXPECT_EQ(v[i], want[i]) << "reg " << int(kProfileRegs[i]);
}

TEST(ChargerProfile, FixedBitsMatchA1ExceptTheWatchdog) {
  // Whole-register writes must not change anything A1 saw except the fields
  // and the watchdog: no HIZ, the ILIM pin still applies, charging on, OTG
  // off, termination and the safety timer on.
  EXPECT_EQ(kReg00Fixed, kA1[0x00] & 0xC0);
  EXPECT_EQ(kReg03Fixed, kA1[0x03] & ~0x0E);
  EXPECT_EQ(kReg04Fixed, kA1[0x04] & 0x80);
  EXPECT_EQ(kReg06Fixed, kA1[0x06] & 0x03);
  EXPECT_EQ(kReg07Fixed, kA1[0x07] & ~0x30);
  EXPECT_FALSE(kReg00Fixed & 0x80);  // HIZ off: input taken
  EXPECT_TRUE(kReg03Fixed & 0x10);   // charge enabled
  EXPECT_FALSE(kReg03Fixed & 0x80);  // battery load off
  EXPECT_FALSE(kReg03Fixed & 0x20);  // OTG off
  EXPECT_TRUE(kReg07Fixed & 0x80);   // termination on
}

TEST(ChargerProfile, WatchdogIsWrittenFirst) {
  // Host mode starts on the first write; with the watchdog off from that
  // write, the charger can't revert the rest partway through.
  EXPECT_EQ(kProfileRegs[0], 0x07);
}

TEST(ChargerProfile, A1RegistersMismatchTheFieldsThatDiffer) {
  // A1's unit: 3250 mA input, 3500 mV sysmin, 2048 mA charge, 256 mA
  // termination, 40 s watchdog. Pre-charge (128) and target (4208) match, and
  // so do the fixed bits.
  const uint8_t m = chargerProfileMismatch(kTDeckProChargerProfile, kA1, sizeof kA1);
  EXPECT_EQ(m, kProfIlim | kProfSysmin | kProfIchg | kProfIterm | kProfWatchdog);
}

TEST(ChargerProfile, OneRevertedFieldIsNamed) {
  uint8_t r[kChargerRegCount];
  holding(kTDeckProChargerProfile, r);
  r[0x04] = 0x20;  // back to 2048 mA
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, sizeof r), kProfIchg);
  r[0x07] |= 0x10;  // watchdog back on
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, sizeof r), kProfIchg | kProfWatchdog);
}

TEST(ChargerProfile, AChangedFixedBitIsCaught) {
  uint8_t r[kChargerRegCount];
  for (uint8_t bit : {uint8_t(0x80), uint8_t(0x40)}) {  // HIZ on, EN_ILIM off
    holding(kTDeckProChargerProfile, r);
    r[0x00] ^= bit;
    EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, sizeof r), kProfFixed) << int(bit);
  }
  holding(kTDeckProChargerProfile, r);
  r[0x03] &= ~0x10;  // charging disabled
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, sizeof r), kProfFixed);
  holding(kTDeckProChargerProfile, r);
  r[0x07] &= ~0x80;  // termination off
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, sizeof r), kProfFixed);
}

TEST(ChargerProfile, WdRstReadingBackIsNotAMismatch) {
  // REG03 b6 clears itself; whatever it reads must not trigger a rewrite.
  uint8_t r[kChargerRegCount];
  holding(kTDeckProChargerProfile, r);
  r[0x03] |= 0x40;
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, sizeof r), 0);
}

TEST(ChargerProfile, OffStepValuesAreRefusedNotRounded) {
  ChargerProfile p = kTDeckProChargerProfile;
  p.ichg_ma = 500;  // between 448 and 512
  EXPECT_FALSE(chargerProfileValid(p));
  p = kTDeckProChargerProfile;
  p.vreg_mv = 4200;  // between 4192 and 4208
  EXPECT_FALSE(chargerProfileValid(p));
  p = kTDeckProChargerProfile;
  p.ilim_ma = 1025;
  EXPECT_FALSE(chargerProfileValid(p));
}

TEST(ChargerProfile, OutOfRangeValuesAreRefused) {
  ChargerProfile p = kTDeckProChargerProfile;
  p.ichg_ma = 0;  // would stop charging
  EXPECT_FALSE(chargerProfileValid(p));
  p = kTDeckProChargerProfile;
  p.vreg_mv = 4608;  // the clamped top code: can't be told apart on read-back
  EXPECT_FALSE(chargerProfileValid(p));
  p = kTDeckProChargerProfile;
  p.sysmin_mv = 3800;
  EXPECT_FALSE(chargerProfileValid(p));
  p = kTDeckProChargerProfile;
  p.iterm_ma = 1088;
  EXPECT_FALSE(chargerProfileValid(p));
  p = kTDeckProChargerProfile;
  p.ilim_ma = 50;
  EXPECT_FALSE(chargerProfileValid(p));
}

TEST(ChargerProfile, RangeEndsAreAccepted) {
  const ChargerProfile lo = {100, 3000, 64, 64, 64, 3840};
  const ChargerProfile hi = {3250, 3700, 5056, 1024, 1024, 4592};
  EXPECT_TRUE(chargerProfileValid(lo));
  EXPECT_TRUE(chargerProfileValid(hi));
  uint8_t r[kChargerRegCount];
  holding(hi, r);
  const ChargerState s = decodeCharger(r, sizeof r);
  EXPECT_EQ(s.ilim_ma, 3250);
  EXPECT_EQ(s.ichg_ma, 5056);
  EXPECT_EQ(s.vreg_mv, 4592);
  EXPECT_EQ(chargerProfileMismatch(hi, r, sizeof r), 0);
  holding(lo, r);
  EXPECT_EQ(chargerProfileMismatch(lo, r, sizeof r), 0);
}

TEST(ChargerProfile, InvalidProfileWritesNothing) {
  ChargerProfile p = kTDeckProChargerProfile;
  p.ichg_ma = 500;
  uint8_t v[kProfileRegCount];
  memset(v, 0xAA, sizeof v);
  EXPECT_FALSE(encodeChargerProfile(p, v));
  for (uint8_t b : v) EXPECT_EQ(b, 0xAA);
}

TEST(ChargerProfile, MinVbatSelIsAFixedBit) {
  // REG03 b0 is fixed at 0, as A1 read it; a 1 there is a mismatch.
  uint8_t r[kChargerRegCount];
  holding(kTDeckProChargerProfile, r);
  r[0x03] |= 0x01;
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, sizeof r), kProfFixed);
}

TEST(ChargerProfile, CantTellReadsAsEverythingWrong) {
  // A failed or short read-back must never read as "held", at any length.
  uint8_t r[kChargerRegCount];
  holding(kTDeckProChargerProfile, r);
  for (size_t n = 0; n < kProfileSpan; n++)
    EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, n), kProfAll) << n;
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, r, kProfileSpan), 0);
  EXPECT_EQ(chargerProfileMismatch(kTDeckProChargerProfile, nullptr, kProfileSpan), kProfAll);
  ChargerProfile bad = kTDeckProChargerProfile;
  bad.ichg_ma = 500;
  EXPECT_EQ(chargerProfileMismatch(bad, kA1, sizeof kA1), kProfAll);
}

TEST(ChargerProfile, CorruptedReadsAreMismatches) {
  // A bus fault that returns all-zeros or all-ones must read as not held,
  // never as the profile.
  uint8_t zeros[kChargerRegCount] = {};
  uint8_t ones[kChargerRegCount];
  memset(ones, 0xFF, sizeof ones);
  EXPECT_NE(chargerProfileMismatch(kTDeckProChargerProfile, zeros, sizeof zeros), 0);
  EXPECT_NE(chargerProfileMismatch(kTDeckProChargerProfile, ones, sizeof ones), 0);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
