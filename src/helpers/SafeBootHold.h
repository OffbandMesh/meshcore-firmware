#pragma once
// #2310: which reset started a SafeBoot hold, carried across the hold's sleeps.
//
// When SafeBoot refuses a boot, the board deep-sleeps and tries again. Every later
// boot of the hold reads "woke from deep sleep" from the chip, so the reset that
// caused the hold -- a brownout, a watchdog -- was lost by the time a boot went
// through, and every consumer reported the sleep instead (the WR8, 2026-11-27).
//
// The reason is kept in SafeBoot's spare RTC-retained word. These rules decide what
// that word holds. Pure and Arduino-free: tested natively in test_safeboot_wake.

#include <stdint.h>

namespace offband {

// Bit 31 marks the word as holding a reason; the low byte is the reason code.
// A zeroed word (fresh state, cold power-on) therefore holds none.
constexpr uint32_t kSafeBootHeldValid = 0x80000000u;
constexpr uint32_t kSafeBootHeldCodeMask = 0xFFu;

// The word to store when SafeBoot is about to sleep.
//   word            what the retained word held before this sleep
//   attempts_before how many sleeps of this hold had already happened
//   reason_now      this boot's reset reason, as the chip reports it
//
// The first sleep of a hold records the reason that started it. Later sleeps keep
// it, because their own reason is only SafeBoot's previous sleep.
inline uint32_t safeBootHoldOnSleep(uint32_t word, uint16_t attempts_before, uint32_t reason_now) {
  if (attempts_before == 0 || !(word & kSafeBootHeldValid)) {
    return kSafeBootHeldValid | (reason_now & kSafeBootHeldCodeMask);
  }
  return word;
}

// On the boot that goes through: the reason that started the hold, or -1 when the
// boot was not held (no sleeps, or a word that holds none).
inline int safeBootHeldReason(uint32_t word, uint16_t attempts) {
  if (attempts == 0 || !(word & kSafeBootHeldValid)) return -1;
  return int(word & kSafeBootHeldCodeMask);
}

}  // namespace offband
