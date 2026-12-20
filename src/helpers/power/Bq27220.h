#pragma once

// The BQ27220 fuel gauge (#2144, A2 #2312): the reading, and the one setting
// we write, the capacity of the fitted cell.
//
// The bus is an interface, so the whole command sequence, including the
// capacity write, is host-tested against a simulated gauge (test_bq27220).
// The ESP32 build hands it the board Wire (Bq27220Wire.h).
//
// What is written, and only when the gauge's capacity differs from the
// target (owner's ruling 2026-12-12 on #2144, plan §9 choice 2): the Design
// Capacity and Full Charge Capacity of CEDV profile 1, in CONFIG UPDATE mode.
// Nothing else in the data memory is touched and the gauge is never reset.
// A gauge found sealed is unsealed with TI's default keys for the write and
// sealed again after it; one found unsealed is left unsealed.
//
// Command codes, subcommands, keys and data-memory addresses are TI's
// documented ones, cross-checked against LilyGo's T-Deck Pro tree
// (lib/BQ27220/bq27220_def.h, bq27220_data_memory.h, branch HD-V2-250915).
// The write sequence follows the same documented steps as LilyGo's
// parameterCheck(); no code is taken from it.

#include <stddef.h>
#include <stdint.h>

#include "../SafeBootWake.h"
#include "BatteryCapacity.h"
#include "BatteryChips.h"

namespace offband {
namespace power {

// ---- Commands beyond BatteryChips.h's standard set ---------------------------

constexpr uint8_t kGaugeMacSubclass = 0x3E;   // data-memory address, then its data at 0x40
constexpr uint8_t kGaugeMacSum = 0x60;        // checksum, then length at 0x61

constexpr uint16_t kGaugeCtlSealed = 0x0030;
constexpr uint16_t kGaugeCtlEnterCfgUpdate = 0x0090;
constexpr uint16_t kGaugeCtlExitCfgUpdateReinit = 0x0091;
constexpr uint16_t kGaugeUnsealKey1 = 0x0414;
constexpr uint16_t kGaugeUnsealKey2 = 0x3672;

constexpr uint8_t kGaugeSecSealed = 3;
constexpr uint8_t kGaugeSecUnsealed = 2;
constexpr uint8_t kGaugeSecFull = 1;

// CEDV profile 1, two bytes each, stored big-endian.
constexpr uint16_t kDmFullChargeCapacity = 0x929D;
constexpr uint16_t kDmDesignCapacity = 0x929F;

// A plausible cell voltage. The floor is SafeBoot's, so a reading the boot
// gate ignores is never one the runtime cutoff acts on (plan, A2). The
// ceiling is above any 1S charge target (the BQ25896's highest is 4608 mV).
constexpr uint16_t kGaugeMaxPlausibleMv = 5000;

inline bool gaugeMvPlausible(uint16_t mv) {
  return offband::safeBootReadingIsPlausible(mv) && mv <= kGaugeMaxPlausibleMv;
}

// The data-memory checksum: 0xFF minus the low byte of the sum of the
// address and data bytes, as written to the chip.
inline uint8_t dmChecksum(const uint8_t* bytes, size_t n) {
  uint8_t sum = 0;
  for (size_t i = 0; i < n; i++) sum = uint8_t(sum + bytes[i]);
  return uint8_t(0xFF - sum);
}

// One two-byte data-memory value as written at 0x3E: the address low byte
// first, then the value high byte first.
inline void dmWriteFrame(uint16_t addr, uint16_t value, uint8_t out[4]) {
  out[0] = uint8_t(addr & 0xFF);
  out[1] = uint8_t(addr >> 8);
  out[2] = uint8_t(value >> 8);
  out[3] = uint8_t(value & 0xFF);
}

// The length the chip wants at 0x61: address, data, checksum and length.
constexpr uint8_t kDmWriteLen16 = 2 + 2 + 1 + 1;

// ---- The bus -----------------------------------------------------------------

class GaugeBus {
public:
  virtual ~GaugeBus() {}
  // n bytes from command `cmd`. False on a NACK or a short read.
  virtual bool read(uint8_t cmd, uint8_t* out, size_t n) = 0;
  // n bytes written from command `cmd`. False on a NACK.
  virtual bool write(uint8_t cmd, const uint8_t* data, size_t n) = 0;
  virtual void delayMs(uint32_t ms) = 0;
};

// ---- The reading ---------------------------------------------------------------

struct GaugeReading {
  bool valid;          // every field below was read and is usable
  uint16_t mv;         // 0 when not valid: "no reading", never "empty"
  int16_t ma;          // + while charging
  int16_t avg_ma;
  uint16_t soc;        // %
  uint16_t rem_mah;
  uint16_t fcc_mah;
  uint16_t design_mah;
  uint16_t op;         // OperationStatus, raw
  uint16_t bst;        // BatteryStatus, raw
};

// Whether a set of raw words is a reading to act on. Each rule names a way
// the gauge's numbers stop meaning what they say.
inline bool gaugeReadingUsable(uint16_t mv, uint16_t soc, uint16_t op) {
  const GaugeOpStatus o = decodeGaugeOpStatus(op);
  if (!o.initcomp) return false;   // still initializing: its numbers are placeholders
  if (o.cfgupdate) return false;   // in CONFIG UPDATE: gauging is suspended
  if (soc > 100) return false;     // not a percentage: a bus or decode fault
  return gaugeMvPlausible(mv);
}

// What setCapacity() did. Logged by name.
enum class GaugeCapResult : uint8_t {
  Unchanged,   // the gauge already held it: nothing written
  Written,     // written and read back
  Invalid,     // the target is outside the setting's range: nothing written
  BusError,    // a read or write failed
  Locked,      // sealed, and TI's default keys didn't unseal it
  Timeout,     // CONFIG UPDATE wasn't entered or left in time
  Mismatch,    // written, but the read-back differs
};

inline const char* gaugeCapResultName(GaugeCapResult r) {
  switch (r) {
    case GaugeCapResult::Unchanged: return "unchanged";
    case GaugeCapResult::Written: return "written";
    case GaugeCapResult::Invalid: return "invalid";
    case GaugeCapResult::BusError: return "bus-error";
    case GaugeCapResult::Locked: return "locked";
    case GaugeCapResult::Timeout: return "timeout";
    case GaugeCapResult::Mismatch: return "mismatch";
  }
  return "?";
}

// ---- The driver ------------------------------------------------------------------

class Bq27220 {
public:
  // How long CONFIG UPDATE gets to start or finish, and how often it is
  // polled. TI gives about 1 s for each; LilyGo's library allows 2 s.
  static constexpr uint32_t kCfgTimeoutMs = 2000;
  static constexpr uint32_t kCfgPollMs = 10;

  explicit Bq27220(GaugeBus& bus) : _bus(bus) {}

  bool word(uint8_t cmd, uint16_t* out) {
    uint8_t b[2];
    if (!_bus.read(cmd, b, 2)) return false;
    *out = le16(b);
    return true;
  }

  bool control(uint16_t sub) {
    const uint8_t b[2] = {uint8_t(sub & 0xFF), uint8_t(sub >> 8)};
    return _bus.write(kGaugeControl, b, 2);
  }

  // The documented DEVICE_NUMBER query: 0x0220 on a BQ27220.
  bool identify(uint16_t* dev) {
    if (!control(kGaugeCtlDeviceNumber)) return false;
    _bus.delayMs(2);   // the answer is ready about 1 ms after the query
    return word(kGaugeMacData, dev);
  }

  // Every field, or nothing: a failed or implausible read is "no reading",
  // with mv 0, so getBattMilliVolts() reports 0 (plan row 6).
  bool read(GaugeReading* r) {
    *r = GaugeReading{};
    uint16_t mv = 0, ma = 0, avg = 0, soc = 0, rem = 0, fcc = 0, des = 0, op = 0, bst = 0;
    const bool ok = word(kGaugeOperationStatus, &op) && word(kGaugeVoltage, &mv) && word(kGaugeCurrent, &ma) &&
                    word(kGaugeAverageCurrent, &avg) && word(kGaugeStateOfCharge, &soc) &&
                    word(kGaugeRemaining, &rem) && word(kGaugeFullCharge, &fcc) &&
                    word(kGaugeDesignCapacity, &des) && word(kGaugeBatteryStatus, &bst);
    if (!ok || !gaugeReadingUsable(mv, soc, op)) return false;
    r->valid = true;
    r->mv = mv;
    r->ma = int16_t(ma);
    r->avg_ma = int16_t(avg);
    r->soc = soc;
    r->rem_mah = rem;
    r->fcc_mah = fcc;
    r->design_mah = des;
    r->op = op;
    r->bst = bst;
    return true;
  }

  // Puts `mah` in the gauge's Design Capacity and Full Charge Capacity, only
  // if its Design Capacity differs. Writing resets what the gauge has learned
  // about the cell, which is why an unchanged value is never rewritten.
  GaugeCapResult setCapacity(uint16_t mah) {
    if (!batteryCapacityValid(mah)) return GaugeCapResult::Invalid;
    uint16_t des = 0, op = 0;
    if (!word(kGaugeDesignCapacity, &des) || !word(kGaugeOperationStatus, &op)) return GaugeCapResult::BusError;
    if (des == mah) return GaugeCapResult::Unchanged;

    const bool was_sealed = decodeGaugeOpStatus(op).sec == kGaugeSecSealed;
    if (was_sealed) {
      if (!control(kGaugeUnsealKey1)) return GaugeCapResult::BusError;
      _bus.delayMs(5);
      if (!control(kGaugeUnsealKey2)) return GaugeCapResult::BusError;
      _bus.delayMs(5);
      if (!word(kGaugeOperationStatus, &op)) return GaugeCapResult::BusError;
      const uint8_t sec = decodeGaugeOpStatus(op).sec;
      if (sec != kGaugeSecUnsealed && sec != kGaugeSecFull) return GaugeCapResult::Locked;
    }

    GaugeCapResult res = writeCapacityInCfgUpdate(mah);
    if (was_sealed && !control(kGaugeCtlSealed) && res == GaugeCapResult::Written) res = GaugeCapResult::BusError;
    if (res != GaugeCapResult::Written) return res;

    uint16_t back = 0;
    if (!word(kGaugeDesignCapacity, &back)) return GaugeCapResult::BusError;
    return back == mah ? GaugeCapResult::Written : GaugeCapResult::Mismatch;
  }

private:
  GaugeBus& _bus;

  // Polls OperationStatus until CFGUPDATE reads `want`.
  bool waitCfgUpdate(bool want) {
    for (uint32_t t = 0; t <= kCfgTimeoutMs; t += kCfgPollMs) {
      uint16_t op = 0;
      if (word(kGaugeOperationStatus, &op) && decodeGaugeOpStatus(op).cfgupdate == want) return true;
      _bus.delayMs(kCfgPollMs);
    }
    return false;
  }

  bool writeDm16(uint16_t addr, uint16_t value) {
    uint8_t f[4];
    dmWriteFrame(addr, value, f);
    if (!_bus.write(kGaugeMacSubclass, f, sizeof f)) return false;
    _bus.delayMs(1);   // the chip drops a second write that follows too closely
    const uint8_t sum[2] = {dmChecksum(f, sizeof f), kDmWriteLen16};
    if (!_bus.write(kGaugeMacSum, sum, sizeof sum)) return false;
    _bus.delayMs(10);   // the chip commits the value on the length byte
    return true;
  }

  // Enters CONFIG UPDATE, writes both values, and leaves with a re-init so
  // the gauge takes them up. Leaving is attempted whenever entering was, so
  // a failed write never strands the gauge with gauging suspended.
  GaugeCapResult writeCapacityInCfgUpdate(uint16_t mah) {
    if (!control(kGaugeCtlEnterCfgUpdate)) return GaugeCapResult::BusError;
    GaugeCapResult res = GaugeCapResult::Written;
    if (!waitCfgUpdate(true)) {
      res = GaugeCapResult::Timeout;
    } else if (!writeDm16(kDmDesignCapacity, mah) || !writeDm16(kDmFullChargeCapacity, mah)) {
      res = GaugeCapResult::BusError;
    }
    if (!control(kGaugeCtlExitCfgUpdateReinit)) return GaugeCapResult::BusError;
    if (!waitCfgUpdate(false)) return GaugeCapResult::Timeout;
    return res;
  }
};

// #2564: SafeBoot's battery source on a board whose cell voltage comes from this gauge.
// The voltage of a full, usable reading, or 0 ("no reading"): the same rule the running
// cutoff reads through getBattMilliVolts(), so the two never disagree.
//
// A gauge that answers but is still initializing (INITCOMP clear, for about a second after
// the cell is connected) is waited for, up to `init_wait_ms`. Without the wait, a cold
// power-up on a flat cell would read as "no reading" and boot straight past the gate. A
// gauge that doesn't answer at all, or is in CONFIG UPDATE, is "no reading" at once.
constexpr uint32_t kGaugeBootInitWaitMs = 2000;   // TI gives about 1 s; LilyGo's library 2 s
constexpr uint32_t kGaugeBootPollMs = 50;

inline uint16_t gaugeBootMillivolts(Bq27220& g, GaugeBus& bus, uint32_t init_wait_ms) {
  for (uint32_t waited = 0;; waited += kGaugeBootPollMs) {
    GaugeReading r;
    if (g.read(&r)) return r.mv;
    uint16_t op = 0;
    if (!g.word(kGaugeOperationStatus, &op)) return 0;   // not answering
    const GaugeOpStatus o = decodeGaugeOpStatus(op);
    if (o.initcomp || o.cfgupdate || waited >= init_wait_ms) return 0;
    bus.delayMs(kGaugeBootPollMs);
  }
}

}  // namespace power
}  // namespace offband
