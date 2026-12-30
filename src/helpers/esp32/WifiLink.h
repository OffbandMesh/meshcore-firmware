#pragma once
// #1942 (Epic W #1891): Wi-Fi on and off on a running GUI board, beside BLE. The only
// place a GUI build starts Wi-Fi, and it starts it only through the memory rule
// (scripts/check_wifi_start_guard.py holds that). The decisions are in
// helpers/WifiLifecycle.h; this gathers the inputs and does what it returns.
#if defined(ESP32) && defined(OFFBAND_WIFI_LINK)

#include <stddef.h>
#include <stdint.h>

#include <helpers/WifiLifecycle.h>

class SerialWifiInterface;

namespace offband {

class WifiLink {
public:
  WifiLink(SerialWifiInterface& iface, uint16_t port) : _iface(iface), _port(port) {}

  // Copied. The password is never logged.
  void setCredentials(const char* ssid, const char* password);

  void setMode(WifiMode mode) { _mode = mode; }
  WifiMode mode() const { return _mode; }

  // On demand: Wi-Fi stays up while anything holds it.
  void hold() { if (_holds < 255) _holds++; }
  void release() { if (_holds > 0) _holds--; }

  // A scan in the background, once Wi-Fi is up. A blocking scan holds the loop about 3.4 s.
  void requestScan() { _scan_wanted = true; }

  void tick(uint32_t now_ms);

  WifiState state() const { return _life.state; }
  WifiOffReason offReason() const { return _life.reason; }

  // For Settings › Connectivity (#2117). The network's name; never the password.
  const char* ssid() const { return _ssid; }
  // "10.0.0.42:5000" while up; false and empty otherwise.
  bool address(char* out, size_t n) const;

private:
  void perform(WifiAction action, uint32_t now_ms);
  void scanTick();
  void log(const char* what, int result);

  SerialWifiInterface& _iface;
  uint16_t _port;
  WifiMode _mode = WifiMode::Off;
  uint8_t _holds = 0;
  WifiLife _life;
  uint32_t _phase_ms = 0;
  bool _start_failed = false;
  bool _started_before = false;   // since boot
  bool _scan_wanted = false;
  bool _scanning = false;
  char _ssid[33] = {};
  char _password[65] = {};
};

// Diag images only: turns Wi-Fi on and off on a timer, so the bench can run cycle after
// cycle with a phone connected, and holds memory back on some cycles so a capture shows
// a start being refused.
#ifdef OFFBAND_WIFI_LINK_CYCLE
void wifiLinkCycleTick(WifiLink& link, uint32_t now_ms);
#endif

}  // namespace offband

#endif
