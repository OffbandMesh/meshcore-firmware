#pragma once

// The T-Deck Pro's BQ25896 charge profile (#2145, B1 #2561): the settings our
// firmware writes to the charger at boot, and the checks that keep them there.
//
// A1 (#2311) found the charger programmed for a 2048 mA fast charge on the
// 1400 mAh cell, about 1.5 C, with its 40 s watchdog running; the gauge then
// measured up to +2,243 mA and 45.5 C during a charge. The profile below is
// LilyGo's own for this cell (plan row 5), the plan's §9 choice 3 (b).
//
// Pure: nothing here touches a bus. The caller writes the bytes
// encodeChargerProfile() returns and hands read-back bytes to
// chargerProfileMismatch().
//
// Every register the profile touches is written WHOLE, from known values, not
// read-modified-written. A read-modify-write copies back whatever the read
// returned: one corrupted read (0x00 or 0xFF) would clear the charge enable,
// set HIZ (no input) or turn the battery load on. The bits the profile doesn't
// set from its fields hold the values A1 read on the unit, with the watchdog
// off; each is named below.
//
// Field layout as in BatteryChips.h's decodeCharger(), which A1 checked against
// the unit's registers.

#include <stddef.h>
#include <stdint.h>

namespace offband {
namespace power {

struct ChargerProfile {
  uint16_t ilim_ma;     // REG00 b5:0, 100 + 50/LSB, 100..3250
  uint16_t sysmin_mv;   // REG03 b3:1, 3000 + 100/LSB, 3000..3700
  uint16_t ichg_ma;     // REG04 b6:0, 64/LSB, 64..5056 (0 would stop charging)
  uint16_t iprechg_ma;  // REG05 b7:4, 64 + 64/LSB, 64..1024
  uint16_t iterm_ma;    // REG05 b3:0, 64 + 64/LSB, 64..1024
  uint16_t vreg_mv;     // REG06 b7:2, 3840 + 16/LSB, 3840..4592
  // The watchdog (REG07 b5:4) is always written off. With it running, the
  // charger drops every host setting back to its defaults 40 s after the last
  // write, so no profile would hold.
};

// Plan §9 choice 3 (b): LilyGo's profile for this cell.
constexpr ChargerProfile kTDeckProChargerProfile = {
    1000,  // input limit, mA
    3300,  // minimum system voltage, mV
    512,   // fast charge, mA
    128,   // pre-charge, mA
    128,   // termination, mA
    4208,  // charge target, mV
};

// The bits around the fields, each fixed. A1's unit read the same values
// (REG00 0x7f, REG03 0x1a, REG04 0x20, REG06 0x5e, REG07 0x9d) apart from the
// watchdog, which this writes off.
constexpr uint8_t kReg00Fixed = 0x40;  // EN_HIZ 0 (take input), EN_ILIM 1 (the ILIM pin's limit applies too)
constexpr uint8_t kReg03Fixed = 0x10;  // BAT_LOADEN 0, WD_RST 0, OTG 0, CHG_CONFIG 1 (charge), MIN_VBAT_SEL 0
constexpr uint8_t kReg04Fixed = 0x00;  // EN_PUMPX 0
constexpr uint8_t kReg06Fixed = 0x02;  // BATLOWV 1 (3.0 V pre-charge to fast), VRECHG 0 (100 mV)
constexpr uint8_t kReg07Fixed = 0x8D;  // EN_TERM 1, STAT_DIS 0, WATCHDOG 00, EN_TIMER 1,
                                       // CHG_TIMER 10 (12 h), JEITA_ISET 1
// REG03 b6, WD_RST, clears itself, so a read never shows it.
constexpr uint8_t kReg03ReadMask = 0xBF;

// The registers the profile writes, watchdog first: once REG07 is written the
// charger is in host mode, and with the watchdog already off it can't revert
// the rest of the profile partway through.
constexpr uint8_t kProfileRegs[] = {0x07, 0x00, 0x03, 0x04, 0x05, 0x06};
constexpr size_t kProfileRegCount = sizeof(kProfileRegs);
// REG00..REG07 holds every profile register.
constexpr size_t kProfileSpan = 0x08;

// One bit per field, for logging which ones didn't take. kProfFixed is any of
// the fixed bits above.
enum : uint8_t {
  kProfIlim = 0x01,
  kProfSysmin = 0x02,
  kProfIchg = 0x04,
  kProfIprechg = 0x08,
  kProfIterm = 0x10,
  kProfVreg = 0x20,
  kProfWatchdog = 0x40,
  kProfFixed = 0x80,
};
constexpr uint8_t kProfAll = 0xFF;

namespace detail {
// The register code for `v`, or -1 when `v` isn't exactly on a step inside
// [lo, hi]. Never rounds: a ruled value the chip can't hold is refused, not
// quietly moved to its neighbor.
inline int stepCode(uint16_t v, uint16_t lo, uint16_t hi, uint16_t base, uint16_t step) {
  if (v < lo || v > hi || (v - base) % step) return -1;
  return (v - base) / step;
}
inline int ilimCode(uint16_t v) { return stepCode(v, 100, 3250, 100, 50); }
inline int sysminCode(uint16_t v) { return stepCode(v, 3000, 3700, 3000, 100); }
inline int ichgCode(uint16_t v) { return stepCode(v, 64, 5056, 0, 64); }
inline int iprechgCode(uint16_t v) { return stepCode(v, 64, 1024, 64, 64); }
inline int itermCode(uint16_t v) { return stepCode(v, 64, 1024, 64, 64); }
// 4608 is left out: codes 0x30..0x3F all read as 4608, so a target there
// couldn't be told apart from a chip that clamped some other code to it.
inline int vregCode(uint16_t v) { return stepCode(v, 3840, 4592, 3840, 16); }
}  // namespace detail

inline bool chargerProfileValid(const ChargerProfile& p) {
  using namespace detail;
  return ilimCode(p.ilim_ma) >= 0 && sysminCode(p.sysmin_mv) >= 0 && ichgCode(p.ichg_ma) >= 0 &&
         iprechgCode(p.iprechg_ma) >= 0 && itermCode(p.iterm_ma) >= 0 && vregCode(p.vreg_mv) >= 0;
}

// The values to write for kProfileRegs, in that order. False, with `out`
// untouched, for an invalid profile.
inline bool encodeChargerProfile(const ChargerProfile& p, uint8_t out[kProfileRegCount]) {
  using namespace detail;
  if (!chargerProfileValid(p)) return false;
  const uint8_t v[kProfileRegCount] = {
      kReg07Fixed,
      uint8_t(kReg00Fixed | ilimCode(p.ilim_ma)),
      uint8_t(kReg03Fixed | (sysminCode(p.sysmin_mv) << 1)),
      uint8_t(kReg04Fixed | ichgCode(p.ichg_ma)),
      uint8_t((iprechgCode(p.iprechg_ma) << 4) | itermCode(p.iterm_ma)),
      uint8_t(kReg06Fixed | (vregCode(p.vreg_mv) << 2)),
  };
  for (size_t i = 0; i < kProfileRegCount; i++) out[i] = v[i];
  return true;
}

// Which parts of REG00..REG07 (`regs`) differ from the profile: 0 when the
// charger holds it. Too few bytes, or an invalid profile, reads as everything
// wrong, so a caller never mistakes "can't tell" for "held".
inline uint8_t chargerProfileMismatch(const ChargerProfile& p, const uint8_t* regs, size_t n) {
  uint8_t want[kProfileRegCount];
  if (!regs || n < kProfileSpan || !encodeChargerProfile(p, want)) return kProfAll;
  const uint8_t w07 = want[0], w00 = want[1], w03 = want[2], w04 = want[3], w05 = want[4], w06 = want[5];
  uint8_t m = 0;
  if ((regs[0x00] ^ w00) & 0x3F) m |= kProfIlim;
  if ((regs[0x03] ^ w03) & 0x0E) m |= kProfSysmin;
  if ((regs[0x04] ^ w04) & 0x7F) m |= kProfIchg;
  if ((regs[0x05] ^ w05) & 0xF0) m |= kProfIprechg;
  if ((regs[0x05] ^ w05) & 0x0F) m |= kProfIterm;
  if ((regs[0x06] ^ w06) & 0xFC) m |= kProfVreg;
  if ((regs[0x07] ^ w07) & 0x30) m |= kProfWatchdog;
  if (((regs[0x00] ^ w00) & 0xC0) || ((regs[0x03] ^ w03) & kReg03ReadMask & ~0x0E) ||
      ((regs[0x04] ^ w04) & 0x80) || ((regs[0x06] ^ w06) & 0x03) || ((regs[0x07] ^ w07) & ~0x30))
    m |= kProfFixed;
  return m;
}

}  // namespace power
}  // namespace offband
