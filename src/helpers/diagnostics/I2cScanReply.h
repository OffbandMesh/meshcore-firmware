#pragma once

// #1055: the reply to the `i2cscan` console command. Kept out of CommonCLI so the
// text the operator reads can be tested on the host: no Wire, no Arduino.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace offband {

// The longest tail the reply can end with, " +255 more (caplog)", without its NUL.
constexpr size_t kI2cScanReplyTailMax = 19;

// One listed address, " 0xNN".
constexpr size_t kI2cScanReplyEntryLen = 5;

// Writes the `i2cscan` reply into `reply`, never more than `cap` bytes including the
// terminating NUL.
//
// `found` holds the first `stored` addresses that answered; `total` is how many
// answered in all. `total` larger than `stored` means the caller's array filled up.
// The reply lists as many addresses as fit and then says how many it left out, so a
// short reply never reads as a complete one. Room for that tail is reserved before
// any address is listed, which is what guarantees it can always be written.
inline void formatI2cScanReply(char* reply, size_t cap, const uint8_t* found,
                               uint8_t stored, uint8_t total) {
  if (reply == nullptr || cap == 0) return;
  if (total == 0) {
    snprintf(reply, cap, "i2cscan: no device responded (0x08-0x77)");
    return;
  }
  if (found == nullptr) stored = 0;
  if (stored > total) stored = total;

  const int head = snprintf(reply, cap, "i2cscan: %u found:", (unsigned)total);
  if (head < 0) {
    reply[0] = 0;
    return;
  }
  size_t pos = (size_t)head < cap ? (size_t)head : cap - 1;

  uint8_t shown = 0;
  while (shown < stored &&
         pos + kI2cScanReplyEntryLen + kI2cScanReplyTailMax + 1 <= cap) {
    snprintf(reply + pos, cap - pos, " 0x%02X", found[shown]);
    pos += kI2cScanReplyEntryLen;
    shown++;
  }
  if (shown < total && pos + kI2cScanReplyTailMax + 1 <= cap) {
    snprintf(reply + pos, cap - pos, " +%u more (caplog)", (unsigned)(total - shown));
  }
}

}  // namespace offband
