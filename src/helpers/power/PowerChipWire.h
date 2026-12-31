#pragma once

// A battery chip on an Arduino TwoWire (#2144): the T-Deck Pro's BQ27220 gauge
// and BQ25896 charger, each at its own address. Every transfer to either goes
// through here, SafeBoot's included. Callers keep it on the board Wire in the
// loop task, the same task and bus as touch and the keyboard (plan row 3): never
// from an interrupt or another task. It never starts the bus.

#include <Arduino.h>
#include <Wire.h>

#include "PowerChipBus.h"

namespace offband {
namespace power {

class PowerChipWire : public PowerChipBus {
public:
  PowerChipWire(TwoWire& wire, uint8_t addr) : _wire(wire), _addr(addr) {}

  bool read(uint8_t reg, uint8_t* out, size_t n) override {
    _wire.beginTransmission(_addr);
    _wire.write(reg);
    if (_wire.endTransmission(false) != 0) return false;
    if (size_t(_wire.requestFrom(int(_addr), int(n))) != n) return false;
    for (size_t i = 0; i < n; i++) out[i] = uint8_t(_wire.read());
    return true;
  }

  bool write(uint8_t reg, const uint8_t* data, size_t n) override {
    _wire.beginTransmission(_addr);
    _wire.write(reg);
    _wire.write(data, n);
    return _wire.endTransmission() == 0;
  }

  void delayMs(uint32_t ms) override { delay(ms); }

private:
  TwoWire& _wire;
  uint8_t _addr;
};

}  // namespace power
}  // namespace offband
