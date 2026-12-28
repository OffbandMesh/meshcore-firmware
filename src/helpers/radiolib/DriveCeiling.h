#pragma once

// A hard ceiling on SX1262 drive, enforced inside the radio class (#2734).
//
// Every TX-power change in this firmware ends at the radio's virtual
// setOutputPower(int8_t): RadioLib's SX1262::begin() applies the boot drive
// through it, and RadioLibWrapper::setTxPower() calls it through PhysicalLayer*
// for every runtime change. Clamping in an override of that one virtual covers
// boot and every caller, including ones added later, without touching the
// save paths. Boards with an external amplifier use it so that no setting can
// overdrive the amplifier.
//
// Pure and header-only so the clamp and the dispatch are host-tested
// (test/test_drive_ceiling).

#include <stdint.h>

namespace offband {

// The SX1262's lowest drive in high-power mode. RadioLib rejects anything below.
constexpr int8_t kSx1262MinDrive = -9;

constexpr int8_t clampDrive(int8_t requested, int8_t ceiling) {
  return requested > ceiling ? ceiling
       : requested < kSx1262MinDrive ? kSx1262MinDrive
       : requested;
}

// Wraps a radio class whose setOutputPower(int8_t) is virtual. The override
// hides the base's other setOutputPower overloads on purpose, so nothing can
// reach the chip through this type without passing the clamp.
template <class Base, int8_t Ceiling>
class DriveCeilingRadio : public Base {
  static_assert(Ceiling >= kSx1262MinDrive, "drive ceiling below the chip's minimum");

  int8_t _last_requested = 0;
  int8_t _last_applied = 0;

public:
  using Base::Base;

  static constexpr int8_t ceiling() { return Ceiling; }

  int16_t setOutputPower(int8_t power) override {
    _last_requested = power;
    _last_applied = clampDrive(power, Ceiling);
    return Base::setOutputPower(_last_applied);
  }

  int8_t lastRequestedDrive() const { return _last_requested; }
  int8_t lastAppliedDrive() const { return _last_applied; }
};

}  // namespace offband
