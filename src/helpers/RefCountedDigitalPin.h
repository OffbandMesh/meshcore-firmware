#pragma once

#include <Arduino.h>

class RefCountedDigitalPin {
  uint8_t _pin;
  int8_t _claims = 0;
  uint8_t _active = 0;
public:
  RefCountedDigitalPin(uint8_t pin,uint8_t active=HIGH): _pin(pin), _active(active) { }
  virtual ~RefCountedDigitalPin() = default;

  void begin() {
    pinMode(_pin, OUTPUT);
    digitalWrite(_pin, !_active);  // initial state
  }

  // Offband #2359: virtual so a board whose power needs more than one pin write can
  // run its own sequence. The T-Deck Pro's GPS shares a pad with the log line, and
  // TDeckProGpsPower detaches and holds both pads before it cuts the supply. Every
  // other user gets exactly the behavior below.
  virtual void claim() {
    _claims++;
    if (_claims > 0) {
      digitalWrite(_pin, _active);
    }
  }

  virtual void release() {
    if (_claims == 0) return; // avoid negative _claims

    _claims--;
    if (_claims == 0) {
      digitalWrite(_pin, !_active);
    }
  }

  // Offband #2359: whether the supply is on. GpsEnabledRule.h reads it.
  virtual bool isOn() const { return _claims > 0; }
};
