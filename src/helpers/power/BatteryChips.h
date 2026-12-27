#pragma once

// The T-Deck Pro's battery chips, decoded from their raw bytes (#2144, A1
// #2311): the BQ27220 fuel gauge and the BQ25896 charger. Everything here is
// pure, so it is host-tested (test_battery_chips) and has no bus of its own:
// the caller does the I2C reads and hands the bytes over.
//
// Register addresses, bit positions, offsets and steps are from TI's
// documented layout for each chip, cross-checked against the field
// definitions in LilyGo's T-Deck Pro tree (lib/BQ27220/bq27220.h,
// lib/XPowersLib REG/BQ25896Constants.h, branch HD-V2-250915). No code is
// taken from either.
//
// Read-only by design (plan row 4, §9 choice 2): nothing here builds a write
// to either chip's settings. Every read writes a register pointer first, as
// I2C reads do. Beyond that, the probe's only write is the gauge's documented
// DEVICE_NUMBER query to its Control register, which changes no configuration;
// see kGaugeCtlDeviceNumber.

#include <stddef.h>
#include <stdint.h>

namespace offband {
namespace power {

// ---- BQ27220 fuel gauge (I2C 0x55) -----------------------------------------

constexpr uint8_t kGaugeAddr = 0x55;
constexpr uint16_t kGaugeDeviceNumber = 0x0220;

// Standard commands: each reads two bytes, low byte first.
constexpr uint8_t kGaugeControl = 0x00;
constexpr uint8_t kGaugeTemperature = 0x06;    // 0.1 K
constexpr uint8_t kGaugeVoltage = 0x08;        // mV
constexpr uint8_t kGaugeBatteryStatus = 0x0A;
constexpr uint8_t kGaugeCurrent = 0x0C;        // mA, signed, + while charging
constexpr uint8_t kGaugeRemaining = 0x10;      // mAh
constexpr uint8_t kGaugeFullCharge = 0x12;     // mAh
constexpr uint8_t kGaugeAverageCurrent = 0x14; // mA, signed
constexpr uint8_t kGaugeStateOfCharge = 0x2C;  // %
constexpr uint8_t kGaugeOperationStatus = 0x3A;
constexpr uint8_t kGaugeDesignCapacity = 0x3C; // mAh
constexpr uint8_t kGaugeMacData = 0x40;        // a Control subcommand's result

// A query, not a setting: written to kGaugeControl, its answer is then read
// from kGaugeMacData after about 1 ms.
constexpr uint16_t kGaugeCtlDeviceNumber = 0x0001;

inline uint16_t le16(const uint8_t* b) { return uint16_t(b[0] | (uint16_t(b[1]) << 8)); }

// OperationStatus (0x3A). SEC is the seal state: 3 sealed, 2 unsealed,
// 1 full access, 0 not a state the chip reports.
struct GaugeOpStatus {
  bool calmd;
  uint8_t sec;
  bool edv2;
  bool vdq;
  bool initcomp;   // the gauge has finished initializing
  bool smth;
  bool btpint;
  bool cfgupdate;  // in CONFIG UPDATE mode: its readings aren't normal
};

inline GaugeOpStatus decodeGaugeOpStatus(uint16_t v) {
  GaugeOpStatus s;
  s.calmd = v & 0x0001;
  s.sec = uint8_t((v >> 1) & 0x03);
  s.edv2 = v & 0x0008;
  s.vdq = v & 0x0010;
  s.initcomp = v & 0x0020;
  s.smth = v & 0x0040;
  s.btpint = v & 0x0080;
  s.cfgupdate = v & 0x0400;
  return s;
}

inline const char* gaugeSecName(uint8_t sec) {
  switch (sec) {
    case 3: return "sealed";
    case 2: return "unsealed";
    case 1: return "full";
    default: return "?";
  }
}

// BatteryStatus (0x0A), the bits the probe reports.
struct GaugeBattStatus {
  bool dsg;       // discharging (or relaxing)
  bool sysdwn;    // the gauge says the system should shut down
  bool battpres;  // a battery is present
  bool fc;        // full charge
  bool fd;        // full discharge
};

inline GaugeBattStatus decodeGaugeBattStatus(uint16_t v) {
  GaugeBattStatus s;
  s.dsg = v & 0x0001;
  s.sysdwn = v & 0x0002;
  s.battpres = v & 0x0008;
  s.fc = v & 0x0200;
  s.fd = v & 0x8000;
  return s;
}

// 0.1 K to tenths of a degree C.
inline int16_t gaugeDeciCelsius(uint16_t deci_kelvin) { return int16_t(int32_t(deci_kelvin) - 2732); }

// ---- BQ25896 charger (I2C 0x6B) ---------------------------------------------

constexpr uint8_t kChargerAddr = 0x6B;
constexpr size_t kChargerRegCount = 0x15;   // REG00..REG14

struct ChargerState {
  bool valid;            // false: too few registers to decode
  // Settings
  bool hiz;              // REG00 b7: input high-impedance (USB not used)
  bool ilim_pin;         // REG00 b6 EN_ILIM: the ILIM pin's limit also applies,
                         // and the lower of it and ilim_ma wins
  uint16_t ilim_ma;      // REG00 b5:0, 100 + 50/LSB: the register's limit
  bool adc_continuous;   // REG02 b6: the ADC converts every second
  bool chg_enabled;      // REG03 b4
  bool otg;              // REG03 b5: boost (OTG) on
  uint16_t sysmin_mv;    // REG03 b3:1, 3000 + 100/LSB
  uint16_t ichg_ma;      // REG04 b6:0, 64/LSB
  uint16_t iprechg_ma;   // REG05 b7:4, 64 + 64/LSB
  uint16_t iterm_ma;     // REG05 b3:0, 64 + 64/LSB
  uint16_t vreg_mv;      // REG06 b7:2, 3840 + 16/LSB, top codes clamp to 4608
  bool term_enabled;     // REG07 b7
  uint8_t watchdog_s;    // REG07 b5:4: 0 off, 40, 80, 160
  bool batfet_disabled;  // REG09 b5: the battery is disconnected
  // Status
  uint8_t vbus_stat;     // REG0B b7:5
  uint8_t chrg_stat;     // REG0B b4:3: 0 none, 1 pre-charge, 2 fast, 3 done
  bool power_good;       // REG0B b2
  uint8_t faults;        // REG0C, raw: 0 is no fault
  // ADC (0 when the ADC hasn't converted)
  uint16_t batv_mv;      // REG0E b6:0, 2304 + 20/LSB
  uint16_t sysv_mv;      // REG0F b6:0, 2304 + 20/LSB
  bool vbus_gd;          // REG11 b7: VBUS attached
  uint16_t vbusv_mv;     // REG11 b6:0, 2600 + 100/LSB, only when vbus_gd
  uint16_t ichgr_ma;     // REG12 b6:0, 50/LSB
  uint8_t reg14;         // part number and revision, raw
};

inline uint16_t chargerAdcMv(uint8_t raw, uint16_t base, uint16_t step) {
  const uint8_t v = raw & 0x7F;
  return v ? uint16_t(base + v * step) : 0;
}

inline ChargerState decodeCharger(const uint8_t* r, size_t n) {
  ChargerState s = {};
  if (!r || n < kChargerRegCount) return s;
  s.valid = true;
  s.hiz = r[0x00] & 0x80;
  s.ilim_pin = r[0x00] & 0x40;
  s.ilim_ma = uint16_t(100 + (r[0x00] & 0x3F) * 50);
  s.adc_continuous = r[0x02] & 0x40;
  s.otg = r[0x03] & 0x20;
  s.chg_enabled = r[0x03] & 0x10;
  s.sysmin_mv = uint16_t(3000 + ((r[0x03] >> 1) & 0x07) * 100);
  s.ichg_ma = uint16_t((r[0x04] & 0x7F) * 64);
  s.iprechg_ma = uint16_t(64 + ((r[0x05] >> 4) & 0x0F) * 64);
  s.iterm_ma = uint16_t(64 + (r[0x05] & 0x0F) * 64);
  const uint8_t vreg = (r[0x06] >> 2) & 0x3F;
  s.vreg_mv = vreg > 0x30 ? 4608 : uint16_t(3840 + vreg * 16);
  s.term_enabled = r[0x07] & 0x80;
  static const uint8_t kWd[4] = {0, 40, 80, 160};
  s.watchdog_s = kWd[(r[0x07] >> 4) & 0x03];
  s.batfet_disabled = r[0x09] & 0x20;
  s.vbus_stat = (r[0x0B] >> 5) & 0x07;
  s.chrg_stat = (r[0x0B] >> 3) & 0x03;
  s.power_good = r[0x0B] & 0x04;
  s.faults = r[0x0C];
  s.batv_mv = chargerAdcMv(r[0x0E], 2304, 20);
  s.sysv_mv = chargerAdcMv(r[0x0F], 2304, 20);
  s.vbus_gd = r[0x11] & 0x80;
  s.vbusv_mv = s.vbus_gd ? chargerAdcMv(r[0x11], 2600, 100) : 0;
  s.ichgr_ma = uint16_t((r[0x12] & 0x7F) * 50);
  s.reg14 = r[0x14];
  return s;
}

// REG0B, the system status byte: power good (bit 2). The board's
// external-power signal (#2313): A1 saw it agree with VBUS_GD in all 3,152
// samples, and as a status bit it doesn't wait on the charger's ADC.
constexpr uint8_t kChargerRegStatus = 0x0B;
inline bool chargerPowerGood(uint8_t reg0b) { return reg0b & 0x04; }

// #2563: the external-power answer after one charger read. A failed read keeps the
// last answer, so one NACK while on USB doesn't read as "on battery". But only for
// kChargerStaleReads failures in a row: after that the answer is "on battery", since
// "external" stops the low-battery cutoff, and a charger that never answers again
// must not leave the cell with no cutoff at all. On USB the cell reads high, so the
// cutoff has nothing to act on.
constexpr uint8_t kChargerStaleReads = 3;

inline bool externalAfterRead(bool ok, uint8_t reg0b, bool last, uint8_t& fails) {
  if (ok) {
    fails = 0;
    return chargerPowerGood(reg0b);
  }
  if (fails < kChargerStaleReads) fails++;
  return fails >= kChargerStaleReads ? false : last;
}

// Whether a cached reading is old enough to read again: always when there
// is none yet. Unsigned subtraction, so millis() wrapping doesn't stall it.
inline bool readDue(bool have, uint32_t last_ms, uint32_t now_ms, uint32_t period_ms) {
  return !have || uint32_t(now_ms - last_ms) >= period_ms;
}

// The names follow XPowersLib's BusStatus order. Not every code is checked
// against this exact part, so the probe logs the raw code beside the name and
// the code is what counts.
inline const char* chargerVbusName(uint8_t v) {
  static const char* const k[8] = {"none", "usb-sdp", "usb-cdp", "usb-dcp",
                                   "hvdcp", "unknown-adapter", "nonstd-adapter", "otg"};
  return k[v & 0x07];
}

inline const char* chargerChrgName(uint8_t v) {
  static const char* const k[4] = {"none", "pre", "fast", "done"};
  return k[v & 0x03];
}

// --- #2731: a charger with power that won't charge -------------------------
//
// 2026-12-27: a T-Deck Pro on USB read power-good, charging enabled, not
// high-impedance and "not charging" on every read for minutes, with 0 mA into the
// cell. A loose ground in the battery connector, and nothing on the board said so.

// Power-good (REG0B bit 2), charging enabled (REG03 bit 4), not high-impedance
// (REG00 bit 7), and charge status "not charging" (REG0B bits 4:3 = 00). Pre-charge,
// fast charge and done are all fine; so is no input power.
inline bool chargerIdleWithPower(uint8_t reg00, uint8_t reg03, uint8_t reg0b) {
  return chargerPowerGood(reg0b) && (reg03 & 0x10) && !(reg00 & 0x80) && ((reg0b >> 3) & 0x03) == 0;
}

// How long the idle state must hold before it counts. After a plug-in the charger
// detects the input and starts within a few seconds; a minute leaves wide margin.
constexpr uint32_t kChargeBlockSustainMs = 60000;

struct ChargeBlockState {
  bool idle = false;       // the last good read was idle with power
  uint32_t since_ms = 0;   // when that run of idle reads started
  bool blocked = false;    // it has held for the sustain time
};

enum class ChargeBlockEvent : uint8_t { None, Started, Cleared };

// One charger read into the detector. A failed read changes nothing: it neither
// starts nor clears the warning, nor restarts the clock. Any good read that isn't
// idle clears it at once. Unsigned subtraction, so millis() wrapping is harmless.
inline ChargeBlockEvent chargeBlockFeed(ChargeBlockState& s, bool read_ok, bool idle_now, uint32_t now_ms,
                                        uint32_t sustain_ms = kChargeBlockSustainMs) {
  if (!read_ok) return ChargeBlockEvent::None;
  if (!idle_now) {
    const bool was = s.blocked;
    s.idle = false;
    s.blocked = false;
    return was ? ChargeBlockEvent::Cleared : ChargeBlockEvent::None;
  }
  if (!s.idle) {
    s.idle = true;
    s.since_ms = now_ms;
  }
  if (!s.blocked && uint32_t(now_ms - s.since_ms) >= sustain_ms) {
    s.blocked = true;
    return ChargeBlockEvent::Started;
  }
  return ChargeBlockEvent::None;
}

// REG0C, the fault register, for the log. It latches: the first read after a
// fault reports it, a second read reports the present state.
constexpr uint8_t kChargerRegFault = 0x0C;
constexpr uint8_t kChargerRegTs = 0x10;

inline const char* chargerChrgFaultName(uint8_t reg0c) {
  static const char* const k[4] = {"normal", "input", "thermal-shutdown", "safety-timer"};
  return k[(reg0c >> 4) & 0x03];
}

// NTC_FAULT, REG0C bits 2:0, buck mode.
inline const char* chargerNtcName(uint8_t reg0c) {
  switch (reg0c & 0x07) {
    case 0: return "normal";
    case 2: return "warm";
    case 3: return "cool";
    case 5: return "cold";
    case 6: return "hot";
    default: return "unknown";
  }
}

// REG10 TSPCT: the TS pin as a share of REGN, 21% + code x 0.465%, in tenths of a
// percent. Pinned at the top (0x7f, 80.1%) the charger is reading the thermistor
// as cold or not there at all.
inline uint16_t chargerTsPermille(uint8_t reg10) {
  return uint16_t(210 + ((reg10 & 0x7F) * 465u + 50u) / 100u);
}

}  // namespace power
}  // namespace offband
