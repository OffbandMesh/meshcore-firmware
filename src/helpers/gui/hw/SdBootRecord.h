#pragma once

// #2165: every boot leaves a record on the TF card, so a reboot in the field,
// with no computer there to read the USB console, can be read at home by
// pulling the card.
//
// /sd/offband-boot.log. When the card first works after a boot, one block:
//   the boot count and reset reason,
//   the previous boot's CrashLog ring, when it survived the reset,
//   this boot's ring so far (the [boot] line with prev_boot_lasted, SafeBoot).
// Then one line a minute: uptime, battery and heap. A power loss or brown-out
// clears the retained ring, so those lines are what's left from just before.
//
// At 4 MB it becomes offband-boot.old.log. The file is closed after every
// write, so a pulled card or a dead battery loses at most the line in flight.

#include <stdint.h>

class SdBootRecord {
public:
  // Call from the loop while the card is mounted and working.
  void tick(uint32_t now_ms);
  // The latest battery reading, for the minute line. 0 = not known yet.
  void noteBattery(uint16_t millivolts) { _batt_mv = millivolts; }

private:
  uint32_t _last = 0;
  uint16_t _batt_mv = 0;
  bool _boot_written = false;
};
