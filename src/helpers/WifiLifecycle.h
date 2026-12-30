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

#include <stddef.h>
#include <stdint.h>

#include "WifiStartGuard.h"

namespace offband {

enum class WifiMode : uint8_t {
  Off,
  OnDemand,   // up while a job holds it, such as a map download
  AlwaysOn,
};

enum class WifiState : uint8_t {
  Off,
  Associating,   // started, waiting for the access point
  Up,            // associated, TCP server listening
  Draining,      // server and client closed, pausing before the shutdown
};

// Why Wi-Fi is off. Kept until Wi-Fi is no longer wanted, so the GUI can say why.
enum class WifiOffReason : uint8_t {
  None,               // off because nothing wants it
  NoCredentials,
  NoMemory,           // refused before trying
  StartFailed,        // WiFi.mode(WIFI_STA) returned false
  AssociateTimeout,
  Dropped,            // the access point went away
};

enum class WifiAction : uint8_t {
  None,
  Start,        // WiFi.mode(WIFI_STA), then WiFi.begin()
  Listen,       // start the TCP server
  BeginDrain,   // close the server and the client, disconnect
  Shutdown,     // WiFi.mode(WIFI_OFF)
  Refuse,       // report the refusal; nothing is started
};

constexpr uint32_t kWifiAssociateTimeoutMs = 30000;
constexpr uint32_t kWifiShutdownPauseMs = 1000;
// Before trying again after a refusal, a timeout or a drop. A start that failed is not
// tried again until Wi-Fi is turned off and on, so a broken driver can't loop.
constexpr uint32_t kWifiRetryMs = 30000;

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
};

struct WifiStep {
  WifiLife next;
  WifiAction action = WifiAction::None;
  bool phase_changed = false;
};

constexpr bool wifiWanted(WifiMode mode, uint8_t demand_holds) {
  return mode == WifiMode::AlwaysOn || (mode == WifiMode::OnDemand && demand_holds > 0);
}

// Off, and wanted: whether this tick may decide to start or refuse.
inline bool wifiOffMayDecide(const WifiLife& cur, const WifiInputs& in) {
  // A failed start waits for Wi-Fi to be turned off and on.
  if (cur.reason == WifiOffReason::StartFailed) return false;
  // Already refused for it: go as soon as credentials arrive, and stay quiet until then.
  if (cur.reason == WifiOffReason::NoCredentials && !in.has_credentials) return false;
  const bool waiting = cur.reason == WifiOffReason::NoMemory ||
                       cur.reason == WifiOffReason::AssociateTimeout ||
                       cur.reason == WifiOffReason::Dropped;
  return !(waiting && in.phase_elapsed_ms < kWifiRetryMs);
}

// True when this tick will use the heap readings, so the caller walks the heap only then
// and not on every pass of the loop. Needs wanted, has_credentials and phase_elapsed_ms.
inline bool wifiNeedsMemoryReading(const WifiLife& cur, const WifiInputs& in) {
  return cur.state == WifiState::Off && in.wanted && in.has_credentials && wifiOffMayDecide(cur, in);
}

inline WifiStep wifiLifecycleTick(const WifiLife& cur, const WifiInputs& in) {
  WifiStep out;
  out.next = cur;

  auto drain = [&](WifiOffReason why) {
    out.next = {WifiState::Draining, why};
    out.action = WifiAction::BeginDrain;
    out.phase_changed = true;
  };

  switch (cur.state) {
    case WifiState::Off: {
      if (!in.wanted) {
        out.next.reason = WifiOffReason::None;
        return out;
      }
      if (!wifiOffMayDecide(cur, in)) return out;
      out.phase_changed = true;
      if (!in.has_credentials) {
        out.next.reason = WifiOffReason::NoCredentials;
        out.action = WifiAction::Refuse;
      } else if (!wifiStartHasMemory(in.internal_free, in.internal_largest, in.started_before)) {
        out.next.reason = WifiOffReason::NoMemory;
        out.action = WifiAction::Refuse;
      } else {
        out.next = {WifiState::Associating, WifiOffReason::None};
        out.action = WifiAction::Start;
      }
      return out;
    }

    case WifiState::Associating:
      if (in.start_failed) {
        // Shut down anyway: the driver may be half initialized.
        out.next = {WifiState::Off, WifiOffReason::StartFailed};
        out.action = WifiAction::Shutdown;
        out.phase_changed = true;
      } else if (!in.wanted) {
        drain(WifiOffReason::None);
      } else if (in.associated) {
        out.next.state = WifiState::Up;
        out.action = WifiAction::Listen;
        out.phase_changed = true;
      } else if (in.phase_elapsed_ms >= kWifiAssociateTimeoutMs) {
        drain(WifiOffReason::AssociateTimeout);
      }
      return out;

    case WifiState::Up:
      if (!in.wanted) {
        drain(WifiOffReason::None);
      } else if (!in.associated) {
        drain(WifiOffReason::Dropped);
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
                                       : "draining";
}

constexpr const char* wifiOffReasonName(WifiOffReason r) {
  return r == WifiOffReason::None               ? "none"
         : r == WifiOffReason::NoCredentials    ? "no-credentials"
         : r == WifiOffReason::NoMemory         ? "no-memory"
         : r == WifiOffReason::StartFailed      ? "start-failed"
         : r == WifiOffReason::AssociateTimeout ? "associate-timeout"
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
