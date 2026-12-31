#pragma once

// Diag builds: the log, copied to the SD card once a second while a card is
// working, so a tester with no serial console can hand the log over by
// pulling the card (T-Deck bench, #1730). It reads MeshLog's capture ring
// with its own cursor, so it takes nothing from the client's log download.
//
// #2165: each boot starts with its [reset] line and the previous boot's crash
// log, so a reboot away from a computer can be read at home. After a power loss
// or brown-out no crash log survives, and the last [mem] lines, which carry the
// battery, are what's left from just before.
//
// /sd/offband-diag.log; at 4 MB it becomes offband-diag.old.log and a new
// one starts, so a card never fills with logs.

#include <stdint.h>

class SdDiagLog {
public:
  // Call from the loop while the card is mounted and working.
  void tick(uint32_t now_ms);

private:
  uint64_t _cursor = 0;
  uint32_t _last = 0;
  bool _started = false;
};
