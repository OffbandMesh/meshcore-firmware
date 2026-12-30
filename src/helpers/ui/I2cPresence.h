#pragma once

#include <Arduino.h>
#include <Wire.h>

// Whether an optional I2C keyboard is there, and when to look for it again.
// Shared by the badge's CardKB (CardKbInput, #1204), the T-Deck's keyboard and
// the T-Deck Pro's (#2861). An absent keyboard costs one address probe every
// kReprobeMillis, which also finds one that is plugged in or boots late.
class I2cPresence {
public:
  static constexpr unsigned long kReprobeMillis = 2000;

  explicit I2cPresence(uint8_t address) : _address(address) {}

  bool present() const { return _present; }

  // Looks now: present if the address answers.
  bool probe(TwoWire& wire) {
    wire.beginTransmission(_address);
    _present = (wire.endTransmission() == 0);
    return _present;
  }

  // A read got no answer: absent until a probe finds it again.
  void lost(unsigned long now) {
    _present = false;
    _next_probe = now + kReprobeMillis;
  }

  // Whether to look again now. True at most once per kReprobeMillis, and never
  // while present.
  bool due(unsigned long now) {
    if (_present || (long)(now - _next_probe) < 0) return false;
    _next_probe = now + kReprobeMillis;
    return true;
  }

private:
  uint8_t _address;
  bool _present = false;
  unsigned long _next_probe = 0;
};
