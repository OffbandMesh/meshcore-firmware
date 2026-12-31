// #2948: what the nRF52 flash driver knows about writes that didn't reach flash.
#pragma once

#include <stdint.h>

namespace offband {

struct Nrf52FlashFaults {
  uint32_t failed_flushes;   // a page could not be written; it stays in memory for a retry
  uint32_t refused_writes;   // data the driver could not accept, so it is lost
  bool page_waiting;         // a page that failed to write is still only in memory
};

Nrf52FlashFaults nrf52FlashFaults();

}  // namespace offband
