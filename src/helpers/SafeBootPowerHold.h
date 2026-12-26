#pragma once

// #2649: board power enables that SafeBoot drives off and holds through its ESP32 sleep.
//
// SafeBoot runs before board.begin(), so a board's power enables are whatever the reset left
// them. On the ESP32-S3, GPIO39-42 are the JTAG pads and come out of reset with the chip's
// own pull-up on; the T-Deck Pro has the GPS (39), the A7682E modem (41) and the keyboard
// backlight (42) on them, all active high. And the ESP32 does not keep an output level
// through deep sleep unless the pad is held. On 2026-12-26 (D1, #2568) the T-Deck Pro, asleep
// in SafeBoot, took power-on resets about 1.8 s into each sleep, and one sleep left the
// board unpowered: its UART TX went from driven high to driven low and the 240 s timer
// never fired. The runtime cutoff's sleep, which follows board.begin() turning those loads
// off, kept the board powered for hours.
//
// A variant lists its active-high power enables in SAFEBOOT_HOLD_OFF_PINS. SafeBoot drives
// them low at entry, and before a refusal's sleep drives them low again and holds them, so
// nothing those pins power can come on while the board is held.

#include <stddef.h>
#include <stdio.h>

namespace offband {

// The highest GPIO number any ESP32 has is 48 (S3). Anything else is a typo in the list,
// and -1 is the usual "no such pin".
constexpr bool safeBootHoldPinUsable(long pin) { return pin >= 0 && pin <= 48; }

// The log line's pin list, "GPIO41=1 GPIO42=0", from the pins and the levels read before
// they were driven off. Writes at most `n` bytes, always terminated when n > 0. Returns
// the buffer. A pin that cannot be held prints as "GPIO<n>=skip".
inline char* formatHoldPins(char* buf, size_t n, const int* pins, const int* levels, size_t count) {
  if (buf == nullptr || n == 0) return buf;
  buf[0] = '\0';
  size_t used = 0;
  for (size_t i = 0; i < count && used + 1 < n; i++) {
    int w;
    if (safeBootHoldPinUsable(pins[i])) {
      w = snprintf(buf + used, n - used, "%sGPIO%d=%d", i ? " " : "", pins[i], levels[i]);
    } else {
      w = snprintf(buf + used, n - used, "%sGPIO%d=skip", i ? " " : "", pins[i]);
    }
    if (w < 0) break;
    used += (size_t)w;
    if (used >= n) {
      used = n - 1;
      break;
    }
  }
  buf[used] = '\0';
  return buf;
}

}  // namespace offband
