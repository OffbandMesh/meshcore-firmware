#pragma once

// Settings › Connectivity's Wi-Fi rows and the status-bar Wi-Fi icon (#2117,
// Epic W #1891; owner-approved mockups W1-W4, epic-w-wifi-mockups.html,
// 2026-11-11). Pure, so the words and the boot rule are host-tested.

#include <stdint.h>

#include <helpers/WifiLifecycle.h>

namespace offband {
namespace gui {

// What the stored switch means at boot. Owner, 2026-11-11: the switch survives
// a reboot, but a board that reset uncleanly with Wi-Fi on comes back with it
// off, so a crash Wi-Fi caused can't repeat on every boot.
struct WifiBoot {
  bool on;                  // start Wi-Fi
  bool off_after_restart;   // turned off by this rule; say so until the switch is touched
};

inline WifiBoot wifiAtBoot(bool stored_on, bool unclean_reset) {
  if (!stored_on) return {false, false};
  if (unclean_reset) return {false, true};
  return {true, false};
}

// Hidden when off, dim while connecting, signal color when connected. On but
// down for a reason (mockup W4) shows no icon: nothing is connected or trying.
// `wanted`: the switch is on, or a job has Wi-Fi up (#2955).
enum class WifiIcon : uint8_t { Hidden, Connecting, Connected };

inline WifiIcon wifiIcon(bool wanted, WifiState state) {
  if (!wanted) return WifiIcon::Hidden;
  if (state == WifiState::Up) return WifiIcon::Connected;
  if (state == WifiState::Associating) return WifiIcon::Connecting;
  return WifiIcon::Hidden;
}

// The switch row's hint: what the radio is doing, not what was asked. `warn`
// is set for the amber reasons. `job`: a job wants Wi-Fi, so with the switch off the radio
// is on all the same, and this says so (#2955).
inline const char* wifiHint(bool on, bool job, WifiState state, WifiOffReason reason, bool off_after_restart,
                            bool* warn) {
  bool w = false;
  const char* s;
  if (!on && !job) {
    w = off_after_restart;
    s = off_after_restart ? "Off after a restart" : "Off";
  } else if (state == WifiState::Up) {
    s = on ? "Connected" : "On for a download";
  } else if (state == WifiState::Associating) {
    s = "Connecting…";
  } else {
    // Off, Draining or Ready while wanted on: the reason it is down, if one is kept.
    w = true;
    switch (reason) {
      case WifiOffReason::NoCredentials: s = "No network set"; break;
      case WifiOffReason::NoMemory: s = "Not enough memory"; break;
      case WifiOffReason::StartFailed: s = "Couldn't start, turn off and on"; break;
      case WifiOffReason::AssociateTimeout: s = "Network not found"; break;
      case WifiOffReason::BadPassword: s = "Couldn't join. Check the password."; break;
      case WifiOffReason::Dropped: s = "Network dropped"; break;
      case WifiOffReason::None:
      default:
        // About to join, before the first start or between networks: not a fault.
        w = false;
        s = "Connecting…";
        break;
    }
  }
  if (warn) *warn = w;
  return s;
}

}  // namespace gui
}  // namespace offband
