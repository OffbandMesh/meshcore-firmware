#pragma once
// #2761 (A9): one rule for every path that saves a TX power setting.
//
// Owner ruling 5 on #2592 (2026-12-26): a request above a board's own maximum is
// saved at that maximum and answered OK, on the app command and the CLI, on every
// board. Ruling 6: the CLI says so, "OK - capped at N". A request below -9 is
// saved as -9 the same way. Before this, the companion rejected an over-maximum
// request and the CLI saved any integer unchecked, so a Station G2 or W12
// repeater applied whatever `set tx` was given.
//
// The maximum is the board's MAX_LORA_TX_POWER, from its build flags. Where a
// board sets none, kBoardTxPowerMax keeps the range CommonCLI's prefs load has
// always used (30), so those boards' ranges don't change. The CLI, the KISS
// modem and the terminal chat use it. The companion passes its own MyMesh.h
// maximum, which falls back to LORA_TX_POWER as before.
//
// Pure and Arduino-free: host-tested in test/test_tx_power_limit.

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace offband {

constexpr int kTxPowerMin = -9;

#ifdef MAX_LORA_TX_POWER
constexpr int kBoardTxPowerMax = MAX_LORA_TX_POWER;
#else
constexpr int kBoardTxPowerMax = 30;   // the range CommonCLI's prefs load has always used
#endif

struct TxPowerLimited {
  int8_t value;   // what to save and apply
  bool capped;    // true when value differs from the request
};

// The value to save for a request, and whether it had to be limited. `requested`
// is wide so an out-of-range CLI number (atoi) is limited, not truncated first.
inline TxPowerLimited limitTxPower(long requested, int max_dbm) {
  if (requested > max_dbm) return { (int8_t)max_dbm, true };
  if (requested < kTxPowerMin) return { (int8_t)kTxPowerMin, true };
  return { (int8_t)requested, false };
}

// What RadioLibWrapper::setTxPower() hands the radio (#2761, A9). Every role's
// runtime power change ends there, so the board maximum holds even on a save
// path that never called limitTxPower(), including one added later. Signed all
// the way: a negative setting stays negative and is never wrapped into a high one.
inline int8_t radioTxPower(int dbm) { return limitTxPower(dbm, kBoardTxPowerMax).value; }

// The CLI reply for a `set tx` (ruling 6). It always starts with "OK", because
// clients read a reply starting with "OK" as success; firmware already sends
// "OK - interval rounded to %d" the same way. `reply` holds at least 32 bytes.
inline void formatTxReply(char* reply, const TxPowerLimited& tx) {
  if (tx.capped) snprintf(reply, 32, "OK - capped at %d", (int)tx.value);
  else strcpy(reply, "OK");
}

}  // namespace offband
