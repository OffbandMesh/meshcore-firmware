#pragma once
// Wi-Fi on demand (#2955, Epic W #1891): one job, such as a map download, asks for Wi-Fi
// and gives it back. Pure, so it is host-tested; helpers/esp32/WifiLink.cpp feeds it each
// step of the lifecycle.
//
// - It works whatever the Wi-Fi switch says, and never changes the switch.
// - A job that can't get its first connection fails once and stops wanting Wi-Fi. With the
//   switch off, Wi-Fi then stays off: nothing is retried behind the person's back.
// - Once it has been ready, a drop is retried as it is for the switch, so a download can
//   resume. Whoever holds the job decides how long to wait.

#include <stdint.h>

#include "WifiLifecycle.h"
#include "WifiNetworks.h"

namespace offband {

enum class WifiJobState : uint8_t { None, Waiting, Ready, Failed };

struct WifiJob {
  WifiJobState state;
  WifiJoinFail fail;
  bool was_ready;
  constexpr WifiJob() : state(WifiJobState::None), fail(WifiJoinFail::None), was_ready(false) {}

  bool wants() const { return state == WifiJobState::Waiting || state == WifiJobState::Ready; }
  // Still waiting for its first connection: WifiInputs::job_asking.
  bool asking() const { return state == WifiJobState::Waiting && !was_ready; }

  // False if there is one already, a failed one included, until end().
  bool begin() {
    if (state != WifiJobState::None) return false;
    state = WifiJobState::Waiting;
    return true;
  }
  void end() { *this = WifiJob(); }
  void stop(WifiJoinFail why) {
    if (!wants()) return;
    state = WifiJobState::Failed;
    fail = why;
  }

  // After every lifecycle step. `refusal` is the driver's last disconnect code for this join.
  void follow(const WifiStep& step, uint8_t refusal) {
    if (!wants()) return;
    if (step.next.state == WifiState::Up) {
      state = WifiJobState::Ready;
      was_ready = true;
      return;
    }
    const bool first = !was_ready;
    state = WifiJobState::Waiting;
    const WifiOffReason why = step.next.reason;
    // Neither of these is tried again by itself, so waiting would never end.
    if (step.next.state == WifiState::Off && why == WifiOffReason::StartFailed) return stop(WifiJoinFail::StartFailed);
    if (step.action == WifiAction::Refuse && why == WifiOffReason::NoCredentials) return stop(WifiJoinFail::NoNetwork);
    if (!first) return;
    // Judged on the step that decided it: a reason kept from before this job isn't its own.
    const bool refused = step.action == WifiAction::Refuse && why == WifiOffReason::NoMemory;
    const bool timed_out = (step.action == WifiAction::BeginDrain || step.action == WifiAction::Leave) &&
                           (why == WifiOffReason::AssociateTimeout || why == WifiOffReason::BadPassword);
    if (refused || timed_out) stop(wifiJoinFail(why, refusal));
  }
};

// Apps may connect only while the switch is on: Wi-Fi up for a job alone doesn't open the port.
constexpr bool wifiServesApps(WifiMode mode, WifiState state) {
  return mode == WifiMode::AlwaysOn && state == WifiState::Up;
}

}  // namespace offband
