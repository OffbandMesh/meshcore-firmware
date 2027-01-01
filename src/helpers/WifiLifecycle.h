#pragma once
// #1942 (Epic W #1891): Wi-Fi on and off on a running GUI board, beside BLE, with no
// reboot. The decisions live here, with no Arduino types, so the host tests can drive
// every path. The ESP32 side (helpers/esp32/WifiLink.cpp) gathers the inputs and
// performs the action this returns.
//
// From the readings on #1924:
// - A start is refused before it is tried when memory is short (WifiStartGuard.h),
//   because a failed start keeps about 4 KB until reboot.
// - Off is a full shutdown, WiFi.mode(WIFI_OFF). esp_wifi_stop alone frees almost nothing.
// - A 1 s pause before the shutdown took "timeout when WiFi un-init" from 6 of 6 to 0 of 6.
//   The pause is a state, so the main loop keeps running through it.
// - A drop is a full teardown and a fresh start, which is what lets Wi-Fi associate
//   again with BLE up.
//
// Choosing a network on the radio (#2117) adds two things. The network list can have the
// radio on without joining (Ready), so it can look around with no network set. And a
// network picked there is tried before it replaces the saved one, so a mistyped password
// can't lose the one that works.

#include <stddef.h>
#include <stdint.h>

#include "WifiStartGuard.h"

namespace offband {

// The Wi-Fi switch. On demand isn't a setting: a job (WifiJob.h) has Wi-Fi up whatever this says.
enum class WifiMode : uint8_t {
  Off,
  AlwaysOn,
};

enum class WifiState : uint8_t {
  Off,
  Associating,   // started, waiting for the access point
  Up,            // associated; the TCP server listens if the switch is on
  Draining,      // server and client closed, pausing before the shutdown
  Ready,         // radio on, on no network: the network list is open
};

// Why Wi-Fi is off. Kept until Wi-Fi is no longer wanted, so the GUI can say why.
enum class WifiOffReason : uint8_t {
  None,               // off because nothing wants it
  NoCredentials,
  NoMemory,           // refused before trying
  StartFailed,        // WiFi.mode(WIFI_STA) returned false
  AssociateTimeout,
  Dropped,            // the access point went away
  BadPassword,        // as AssociateTimeout, and the network had refused the password
};

enum class WifiAction : uint8_t {
  None,
  Start,        // WiFi.mode(WIFI_STA), then WiFi.begin() if the next state is Associating
  Join,         // WiFi.begin(), with the radio already on
  Leave,        // off this network, the radio staying on
  GiveUp,       // Leave, and the network being tried didn't work
  Connected,    // the network can be used
  BeginDrain,   // close the server and the client, disconnect
  Shutdown,     // WiFi.mode(WIFI_OFF)
  Refuse,       // report the refusal; nothing is started
};

constexpr uint32_t kWifiAssociateTimeoutMs = 30000;
constexpr uint32_t kWifiShutdownPauseMs = 1000;
// Before trying again after a refusal, a timeout or a drop. A start that failed is not
// tried again until Wi-Fi is turned off and on, so a broken driver can't loop.
constexpr uint32_t kWifiRetryMs = 30000;
// Between leaving one network and joining another.
constexpr uint32_t kWifiLeavePauseMs = 250;
// A network being tried gets this many goes before the person waiting is told it failed.
// One refusal can be a passing one; a wrong password is refused every time.
constexpr uint8_t kWifiTryJoins = 3;

// Constructors rather than default member initializers: the ESP32 toolchain is C++11,
// where those stop a struct being brace-initialized.
struct WifiLife {
  WifiState state;
  WifiOffReason reason;
  constexpr WifiLife(WifiState s = WifiState::Off, WifiOffReason r = WifiOffReason::None)
      : state(s), reason(r) {}
};

struct WifiInputs {
  bool wanted = false;
  bool has_credentials = false;
  uint32_t internal_free = 0;       // read only when a start is being considered
  uint32_t internal_largest = 0;
  bool start_failed = false;        // the last Start's WiFi.mode(WIFI_STA) returned false
  bool associated = false;
  uint32_t phase_elapsed_ms = 0;    // since the last tick that set phase_changed
  bool started_before = false;      // a start has worked since boot, so its one-time memory is already taken
  bool looking = false;             // the network list is open
  bool scan_busy = false;           // a scan is asked for or running
  bool trying = false;              // a network was picked and hasn't worked or failed yet
  bool on_other = false;            // Associating or Up: with a network that isn't the saved one
  bool join_refused = false;        // Associating: the network turned this join away
  bool password_refused = false;    // Associating, with the saved network: that refusal was of the password
  uint8_t joins = 0;                // Associating: joins so far with that network
  bool job_asking = false;          // a job is waiting for its first connection (WifiJob.h)
};

struct WifiStep {
  WifiLife next;
  WifiAction action = WifiAction::None;
  bool phase_changed = false;
};

constexpr bool wifiWanted(WifiMode mode, bool job_wants) { return mode == WifiMode::AlwaysOn || job_wants; }

// Anything that needs the radio on.
inline bool wifiUsed(const WifiInputs& in) { return in.wanted || in.looking || in.trying; }

// Someone is at the network list waiting for an answer, so no retry pause applies. The
// caller drops the request when it is refused, so this can't refuse over and over.
inline bool wifiAsked(const WifiInputs& in) { return in.trying || (in.looking && in.scan_busy); }

// A job that just asked is tried at once. It fails on that one answer, so it can't ask over
// and over either.
inline bool wifiRetryWaiting(WifiOffReason reason, const WifiInputs& in) {
  if (in.job_asking) return false;
  const bool waits = reason == WifiOffReason::NoMemory || reason == WifiOffReason::AssociateTimeout ||
                     reason == WifiOffReason::BadPassword || reason == WifiOffReason::Dropped;
  return waits && in.phase_elapsed_ms < kWifiRetryMs;
}

// Off, and wanted or asked for: whether this tick may decide to start or refuse.
inline bool wifiOffMayDecide(const WifiLife& cur, const WifiInputs& in) {
  // A failed start waits for Wi-Fi to be turned off and on.
  if (cur.reason == WifiOffReason::StartFailed) return false;
  if (wifiAsked(in)) return true;
  if (!in.wanted) return false;   // the list is open with nothing asked for
  // Already refused for it: go as soon as credentials arrive, and stay quiet until then.
  // A job asking is refused again, so that it hears.
  if (cur.reason == WifiOffReason::NoCredentials && !in.has_credentials && !in.job_asking) return false;
  return !wifiRetryWaiting(cur.reason, in);
}

// The radio is on and on no network: whether to join one now. A scan the list asked for
// goes first, because the driver can't scan while it is joining.
inline bool wifiJoinDue(WifiOffReason reason, const WifiInputs& in) {
  if (wifiAsked(in) && in.scan_busy) return false;
  if (in.trying) return true;
  return in.wanted && in.has_credentials && !wifiRetryWaiting(reason, in);
}

// True when this tick will use the heap readings, so the caller walks the heap only then
// and not on every pass of the loop. Needs every input but the readings themselves.
inline bool wifiNeedsMemoryReading(const WifiLife& cur, const WifiInputs& in) {
  return cur.state == WifiState::Off && (in.has_credentials || wifiAsked(in)) && wifiOffMayDecide(cur, in);
}

inline WifiStep wifiLifecycleTick(const WifiLife& cur, const WifiInputs& in) {
  WifiStep out;
  out.next = cur;

  auto drain = [&](WifiOffReason why) {
    out.next = {WifiState::Draining, why};
    out.action = WifiAction::BeginDrain;
    out.phase_changed = true;
  };

  auto leave = [&](WifiAction how, WifiOffReason why) {
    out.next = {WifiState::Ready, why};
    out.action = how;
    out.phase_changed = true;
  };
  // Shut down anyway: the driver may be half initialized.
  auto startFailed = [&]() {
    out.next = {WifiState::Off, WifiOffReason::StartFailed};
    out.action = WifiAction::Shutdown;
    out.phase_changed = true;
  };

  switch (cur.state) {
    case WifiState::Off: {
      if (!wifiUsed(in)) {
        out.next.reason = WifiOffReason::None;
        return out;
      }
      if (!wifiOffMayDecide(cur, in)) {
        // It won't be tried, so whoever is waiting is told now.
        if (wifiAsked(in)) out.action = WifiAction::Refuse;
        return out;
      }
      out.phase_changed = true;
      if (!in.has_credentials && !wifiAsked(in)) {
        out.next.reason = WifiOffReason::NoCredentials;
        out.action = WifiAction::Refuse;
      } else if (!wifiStartHasMemory(in.internal_free, in.internal_largest, in.started_before)) {
        out.next.reason = WifiOffReason::NoMemory;
        out.action = WifiAction::Refuse;
      } else {
        const bool join = wifiJoinDue(WifiOffReason::None, in);
        out.next = {join ? WifiState::Associating : WifiState::Ready, WifiOffReason::None};
        out.action = WifiAction::Start;
      }
      return out;
    }

    case WifiState::Ready:
      if (in.start_failed) {
        startFailed();
      } else if (!wifiUsed(in)) {
        drain(WifiOffReason::None);
      } else if (!in.looking && !in.trying && !wifiJoinDue(cur.reason, in)) {
        // The list closed with nothing to join yet: don't leave the radio idling.
        drain(in.has_credentials ? cur.reason : WifiOffReason::NoCredentials);
      } else if (!in.associated && in.phase_elapsed_ms >= kWifiLeavePauseMs && wifiJoinDue(cur.reason, in)) {
        out.next = {WifiState::Associating, WifiOffReason::None};
        out.action = WifiAction::Join;
        out.phase_changed = true;
      }
      return out;

    case WifiState::Associating: {
      // Whether this join is still the one asked for.
      const bool current = in.on_other ? in.trying : in.wanted && !in.trying;
      if (in.start_failed) {
        startFailed();
      } else if (!wifiUsed(in)) {
        drain(WifiOffReason::None);
      } else if (!current) {
        leave(WifiAction::Leave, WifiOffReason::None);
      } else if (in.associated) {
        out.next.state = WifiState::Up;
        out.action = WifiAction::Connected;
        out.phase_changed = true;
      } else if (in.on_other && in.join_refused) {
        if (in.joins < kWifiTryJoins) out.action = WifiAction::Join;   // on the same clock
        else leave(WifiAction::GiveUp, WifiOffReason::None);
      } else if (in.phase_elapsed_ms >= kWifiAssociateTimeoutMs) {
        const WifiOffReason why = in.password_refused ? WifiOffReason::BadPassword : WifiOffReason::AssociateTimeout;
        if (in.on_other) leave(WifiAction::GiveUp, WifiOffReason::None);
        else if (in.looking) leave(WifiAction::Leave, why);
        else drain(why);
      } else if (!in.on_other && in.looking && in.scan_busy) {
        leave(WifiAction::Leave, WifiOffReason::None);   // look first, then join
      }
      return out;
    }

    case WifiState::Up:
      if (!wifiUsed(in)) {
        drain(WifiOffReason::None);
      } else if (in.trying ? !in.scan_busy : !in.wanted || in.on_other) {
        leave(WifiAction::Leave, WifiOffReason::None);
      } else if (!in.associated) {
        if (in.looking || in.trying) leave(WifiAction::Leave, WifiOffReason::Dropped);
        else drain(WifiOffReason::Dropped);
      }
      return out;

    case WifiState::Draining:
      // Finished even if Wi-Fi is wanted again: Off then starts it cleanly.
      if (in.phase_elapsed_ms >= kWifiShutdownPauseMs) {
        out.next.state = WifiState::Off;
        out.action = WifiAction::Shutdown;
        out.phase_changed = true;
      }
      return out;
  }
  return out;
}

constexpr const char* wifiStateName(WifiState s) {
  return s == WifiState::Off           ? "off"
         : s == WifiState::Associating ? "associating"
         : s == WifiState::Up          ? "up"
         : s == WifiState::Draining    ? "draining"
                                       : "ready";
}

constexpr const char* wifiOffReasonName(WifiOffReason r) {
  return r == WifiOffReason::None               ? "none"
         : r == WifiOffReason::NoCredentials    ? "no-credentials"
         : r == WifiOffReason::NoMemory         ? "no-memory"
         : r == WifiOffReason::StartFailed      ? "start-failed"
         : r == WifiOffReason::AssociateTimeout ? "associate-timeout"
         : r == WifiOffReason::BadPassword      ? "bad-password"
                                                : "dropped";
}

// One frame on its way to a TCP client, sent without blocking. A slow client takes it
// a piece at a time, and one that takes nothing for kWifiClientStallMs is dropped, so
// it can't hold the mesh or the GUI.
constexpr uint32_t kWifiClientStallMs = 10000;

struct TcpSendCursor {
  size_t total;
  size_t sent;
  uint32_t last_progress_ms;
  constexpr TcpSendCursor(size_t t = 0, size_t s = 0, uint32_t ms = 0) : total(t), sent(s), last_progress_ms(ms) {}
};

constexpr bool tcpSendDone(const TcpSendCursor& c) { return c.sent >= c.total; }

// `n` is what send() returned: bytes taken, 0, or negative. `would_block` is true when
// a negative result was EAGAIN, which only means the socket buffer is full.
// Returns false when the client should be dropped.
inline bool tcpSendAdvance(TcpSendCursor& c, long n, bool would_block, uint32_t now_ms) {
  if (n > 0) {
    c.sent += (size_t)n > c.total - c.sent ? c.total - c.sent : (size_t)n;
    c.last_progress_ms = now_ms;
    return true;
  }
  if (n < 0 && !would_block) return false;
  return now_ms - c.last_progress_ms < kWifiClientStallMs;
}

}  // namespace offband
