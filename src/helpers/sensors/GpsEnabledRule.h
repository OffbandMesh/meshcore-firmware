#pragma once

// Offband #2359: what a GPS provider reports from isEnabled().
//
// A board with an enable pin answers from the pin, as before. A board with no enable
// pin used to answer "enabled" unconditionally. That stays the answer when the board
// also passes no power object. When it does pass one (the T-Deck Pro, whose module is
// powered through a sequenced power object rather than a bare pin), the power object
// knows the real state, so it answers.
//
// Every board that passed a power object before #2359 also has an enable pin, so the
// pin branch keeps their answer. test_shared_pad_gps_power pins all three branches.

#include <helpers/RefCountedDigitalPin.h>

namespace offband {

inline bool gpsEnabledRule(int pin_en, int pin_en_level, int en_active,
                           const RefCountedDigitalPin* power) {
  if (pin_en != -1) return pin_en_level == en_active;
  if (power != nullptr) return power->isOn();
  return true;
}

}  // namespace offband
