#pragma once
// #1918 (Epic W #1891): the Wi-Fi memory probe's script. A diag image runs it
// once after boot, with BLE up, and logs internal RAM after every step, to
// measure what Wi-Fi costs on the GUI boards before the coex design is fixed.
//
// Two ways of turning Wi-Fi off are measured, because the design depends on
// which one leaves the heap intact:
// - Phase A, full teardown: each cycle initializes and starts Wi-Fi, scans,
//   then stops AND deinitializes it (Arduino's WiFi.mode(WIFI_OFF)).
// - Phase B, init once: Wi-Fi is initialized once, each cycle only starts,
//   scans and stops it, and it is deinitialized once at the end.
//
// The script is data, apart from the radio, so the host tests can check that
// every bring-up has its teardown and the probe always ends with Wi-Fi off.

#include <stdint.h>

namespace offband {

enum class WifiProbeStep : uint8_t {
  Baseline,   // nothing done: the reading every later one is compared against
  Up,         // A: WiFi.mode(WIFI_STA), which initializes and starts Wi-Fi
  Scan,       // a full scan, so the RX buffers are actually used
  Off,        // A: WiFi.mode(WIFI_OFF), which stops and deinitializes it
  Init,       // B: once, initialize and start, then stop (leaves it initialized)
  Start,      // B: esp_wifi_start()
  Stop,       // B: esp_wifi_stop()
  Deinit,     // B: once, at the end: start, then WiFi.mode(WIFI_OFF)
  Done,
};

inline const char* wifiProbeStepName(WifiProbeStep s) {
  switch (s) {
    case WifiProbeStep::Baseline: return "baseline";
    case WifiProbeStep::Up:       return "up";
    case WifiProbeStep::Scan:     return "scan";
    case WifiProbeStep::Off:      return "off";
    case WifiProbeStep::Init:     return "init";
    case WifiProbeStep::Start:    return "start";
    case WifiProbeStep::Stop:     return "stop";
    case WifiProbeStep::Deinit:   return "deinit";
    case WifiProbeStep::Done:     return "done";
  }
  return "?";
}

struct WifiProbeAt {
  WifiProbeStep step;
  uint8_t phase;     // 'A' or 'B', 0 for baseline and done
  uint16_t cycle;    // 1-based within its phase, 0 outside a cycle
};

// Step `i` of the script, for `cycles` cycles per phase.
//   baseline | A: (up scan off) x cycles | B: init, (start scan stop) x cycles, deinit | done
inline WifiProbeAt wifiProbeStepAt(uint32_t i, uint16_t cycles) {
  if (i == 0) return {WifiProbeStep::Baseline, 0, 0};
  i -= 1;
  const uint32_t a_len = 3u * cycles;
  if (i < a_len) {
    static const WifiProbeStep kA[3] = {WifiProbeStep::Up, WifiProbeStep::Scan, WifiProbeStep::Off};
    return {kA[i % 3], 'A', (uint16_t)(i / 3 + 1)};
  }
  i -= a_len;
  if (i == 0) return {WifiProbeStep::Init, 'B', 0};
  i -= 1;
  const uint32_t b_len = 3u * cycles;
  if (i < b_len) {
    static const WifiProbeStep kB[3] = {WifiProbeStep::Start, WifiProbeStep::Scan, WifiProbeStep::Stop};
    return {kB[i % 3], 'B', (uint16_t)(i / 3 + 1)};
  }
  i -= b_len;
  if (i == 0) return {WifiProbeStep::Deinit, 'B', 0};
  return {WifiProbeStep::Done, 0, 0};
}

// #1924: the second script, which finds how little memory a first start needs.
// A failed start loses memory until reboot, so each level gets its own boot. Each
// holds internal RAM down to that many KB free; level 0 holds nothing, which reads
// Wi-Fi's peak use. The first failure ends the ladder. The last stage connects to
// an access point and serves a TCP client.
constexpr uint16_t kWifiFloorLevelsKb[] = {0, 90, 80, 70, 60, 50, 45, 40};
constexpr uint8_t kWifiFloorAssociate = sizeof(kWifiFloorLevelsKb) / sizeof(kWifiFloorLevelsKb[0]);
constexpr uint8_t kWifiFloorDone = kWifiFloorAssociate + 1;

inline uint8_t wifiFloorNextStage(uint8_t stage, bool started) {
  if (stage >= kWifiFloorAssociate) return kWifiFloorDone;
  return started ? stage + 1 : kWifiFloorAssociate;
}

// #2925: the session-only build runs the same session once per entry, each in its own
// boot. The entry is the largest request in bytes that plain malloc() keeps in internal
// RAM. 4096 is the framework's own setting; the lower one moves network buffers of about
// 1.4 KB to PSRAM. Each runs twice, so one odd burst of traffic can't decide the result.
constexpr uint32_t kWifiSessionInternalMaxB[] = {4096, 512, 4096, 512};
constexpr uint32_t kWifiSessionCount = sizeof(kWifiSessionInternalMaxB) / sizeof(kWifiSessionInternalMaxB[0]);

// The pass number is kept in memory that survives a restart, so it may be garbage.
constexpr uint32_t wifiSessionInternalMaxB(uint32_t pass) {
  return pass < kWifiSessionCount ? kWifiSessionInternalMaxB[pass] : kWifiSessionInternalMaxB[0];
}
constexpr bool wifiSessionHasNext(uint32_t pass) { return pass < kWifiSessionCount - 1; }

}  // namespace offband
