#pragma once

// One battery chip on I2C, a fuel gauge or a charger: reads and writes that start
// at a register or command byte. An interface, so the code that talks to a chip is
// host-tested against a simulated one. PowerChipWire.h is the hardware's.

#include <stddef.h>
#include <stdint.h>

namespace offband {
namespace power {

class PowerChipBus {
public:
  virtual ~PowerChipBus() {}
  // n bytes from register `reg`. False on a NACK or a short read.
  virtual bool read(uint8_t reg, uint8_t* out, size_t n) = 0;
  // n bytes written from register `reg`. False on a NACK.
  virtual bool write(uint8_t reg, const uint8_t* data, size_t n) = 0;
  virtual void delayMs(uint32_t ms) = 0;
};

}  // namespace power
}  // namespace offband
