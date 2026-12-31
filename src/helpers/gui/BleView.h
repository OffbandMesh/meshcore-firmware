#pragma once

// Settings › Connectivity's Bluetooth row (#2944, Epic W #1891). Pure, so the words
// are host-tested, as WifiView.h's are.

#include <helpers/BleStartGuard.h>

namespace offband {
namespace gui {

// The switch row's hint. `warn` is set for the amber reasons: it was turned on and
// didn't come on.
inline const char* bleHint(bool on, BleOffReason reason, bool* warn) {
  bool w = false;
  const char* s;
  if (on) {
    s = "For the phone app";
  } else if (reason == BleOffReason::None) {
    s = "On again after a reboot";
  } else {
    w = true;
    s = reason == BleOffReason::NoMemory ? "Not enough memory" : "Couldn't start";
  }
  if (warn) *warn = w;
  return s;
}

}  // namespace gui
}  // namespace offband
