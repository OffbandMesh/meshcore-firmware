// #2948: did a saved file really reach storage?
//
// File::close() returns nothing, and on nRF52 the framework reports success for a flash
// write that failed. So a save starts one of these before it opens the file and asks it
// after closing. Other platforms have nothing to add to the write's own result.
#pragma once

#if defined(NRF52_PLATFORM)
#include "nrf52/Nrf52FlashDriver.h"
#endif

namespace offband {

class SaveCheck {
public:
#if defined(NRF52_PLATFORM)
  SaveCheck() : _refused(nrf52FlashFaults().refused_writes) {}

  // Any task's failure counts: storage that is failing can't be trusted with this file.
  bool reachedFlash() const {
    const Nrf52FlashFaults now = nrf52FlashFaults();
    return !now.page_waiting && now.refused_writes == _refused;
  }

private:
  uint32_t _refused;
#else
  bool reachedFlash() const { return true; }
#endif
};

}  // namespace offband
