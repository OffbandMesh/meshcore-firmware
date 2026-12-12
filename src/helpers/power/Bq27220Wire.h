#pragma once

// The BQ27220's bus on an Arduino TwoWire (#2144, A2 #2312). Callers keep it
// on the board Wire in the loop task, the same task and bus as touch and the
// keyboard (plan row 3): never from an interrupt or another task.

#include <Arduino.h>
#include <Wire.h>

#include "Bq27220.h"

namespace offband {
namespace power {

class Bq27220WireBus : public GaugeBus {
public:
  explicit Bq27220WireBus(TwoWire& wire, uint8_t addr = kGaugeAddr) : _wire(wire), _addr(addr) {}

  bool read(uint8_t cmd, uint8_t* out, size_t n) override {
    _wire.beginTransmission(_addr);
    _wire.write(cmd);
    if (_wire.endTransmission(false) != 0) return false;
    if (size_t(_wire.requestFrom(int(_addr), int(n))) != n) return false;
    for (size_t i = 0; i < n; i++) out[i] = uint8_t(_wire.read());
    return true;
  }

  bool write(uint8_t cmd, const uint8_t* data, size_t n) override {
    _wire.beginTransmission(_addr);
    _wire.write(cmd);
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
