#pragma once
// #1942 (Epic W #1891): Wi-Fi on and off on a running GUI board, beside BLE. The only
// place a GUI build starts Wi-Fi, and it starts it only through the memory rule
// (scripts/check_wifi_start_guard.py holds that). The decisions are in
// helpers/WifiLifecycle.h; this gathers the inputs and does what it returns.
#if defined(ESP32) && defined(OFFBAND_WIFI_LINK)

#include <stddef.h>
#include <stdint.h>

#include <helpers/WifiJob.h>
#include <helpers/WifiLifecycle.h>
#include <helpers/WifiNetworks.h>

class SerialWifiInterface;

namespace offband {

class WifiLink {
public:
  WifiLink(SerialWifiInterface& iface, uint16_t port) : _iface(iface), _port(port) {}

  // Copied, not stored. The password is never logged.
  void setCredentials(const char* ssid, const char* password);
  // The network this radio remembers (config/WifiStore.h). At boot; false if there is none.
  bool loadStored();

  // The Wi-Fi switch. Off means off: it stops a job too.
  void setMode(WifiMode mode);
  WifiMode mode() const { return _mode; }

  // On demand (#2955): Wi-Fi for one job, whatever the switch says. Poll jobState() after
  // beginJob(); a drop goes back to Waiting. endJob() when done, cancelled or failed, and
  // with the switch off Wi-Fi then shuts down. `name` is for the log and must be a literal.
  // False if another job has it, and then endJob() isn't the caller's to call.
  bool beginJob(const char* name);
  void endJob();
  WifiJobState jobState() const { return _job.state; }
  WifiJoinFail jobFail() const { return _job.fail; }

  // The switch is on or a job has it: whether Wi-Fi is meant to be up.
  bool wanted() const { return wifiWanted(_mode, _job.wants()); }

  // A scan in the background, once Wi-Fi is up. A blocking scan holds the loop about 3.4 s.
  void requestScan() { _scan_wanted = true; }

  void tick(uint32_t now_ms);

  WifiState state() const { return _life.state; }
  WifiOffReason offReason() const { return _life.reason; }

  // For Settings › Connectivity (#2117). The network's name; never the password.
  const char* ssid() const { return _ssid; }
  // "10.0.0.42:5000" while apps can connect; false and empty otherwise.
  bool address(char* out, size_t n) const;

  // The network list (#2117). While it is open the radio is on, joined or not, and the
  // results are held; closing it frees them and gives up a network still being tried.
  void openList();
  void closeList();
  void lookAgain();
  WifiLook look() const { return _look; }
  const WifiNetworkList* networks() const { return _found; }   // null when the list is closed

  // Tries a network, open if the password is empty. One that connects replaces the saved
  // one and turns Wi-Fi on; one that doesn't leaves the saved one as it was.
  void pick(const char* ssid, const char* password);
  void cancelPick();
  WifiPick picked() const { return _pick; }
  WifiJoinFail pickFail() const { return _pick_fail; }
  bool pickSaved() const { return _pick_saved; }   // Joined: false if storing it failed
  // Stores a network without having joined it, for one that isn't in range. The switch
  // stays as it is. False if it wasn't stored, and then nothing changed.
  bool save(const char* ssid, const char* password);
  // Erases the network and its password and turns Wi-Fi off. False if either is still
  // stored, and then Wi-Fi stays as it was.
  bool forget();

private:
  void perform(WifiAction action, uint32_t now_ms);
  void beginJoin();
  void leaveNetwork();
  void serveApps(bool on);
  void logJob(const char* what);
  void keepPicked();
  void failPick(WifiJoinFail why);
  void dropAsked();
  void scanTick(uint32_t now_ms);
  void keepScan(int16_t n);
  void stopScan();
  void log(const char* what, int result);

  SerialWifiInterface& _iface;
  uint16_t _port;
  WifiMode _mode = WifiMode::Off;
  WifiJob _job;
  const char* _job_name = "";
  bool _serving = false;          // the TCP server is listening
  bool _serve_failed = false;     // it couldn't open at _serve_ms
  uint32_t _serve_ms = 0;
  static constexpr uint32_t kServeRetryMs = 5000;
  WifiLife _life;
  uint32_t _phase_ms = 0;
  bool _start_failed = false;
  bool _started_before = false;   // since boot
  bool _scan_wanted = false;
  bool _scanning = false;
  uint8_t _scan_fails = 0;        // in a row, for the scan being asked for
  uint32_t _scan_at = 0;          // when to try that scan again
  char _ssid[kWifiSsidMax + 1] = {};
  char _password[kWifiPasswordMax + 1] = {};

  WifiNetworkList* _found = nullptr;
  WifiLook _look = WifiLook::Closed;
  bool _trying = false;
  bool _on_other = false;
  uint8_t _joins = 0;
  uint8_t _refusal = 0;           // the picked network's last, across its joins
  WifiPick _pick = WifiPick::None;
  WifiJoinFail _pick_fail = WifiJoinFail::None;
  bool _pick_saved = false;
  char _try_ssid[kWifiSsidMax + 1] = {};
  char _try_password[kWifiPasswordMax + 1] = {};
};

// Diag images only: turns Wi-Fi on and off on a timer, so the bench can run cycle after
// cycle with a phone connected, and holds memory back on some cycles so a capture shows
// a start being refused.
#ifdef OFFBAND_WIFI_LINK_CYCLE
void wifiLinkCycleTick(WifiLink& link, uint32_t now_ms);
#endif

}  // namespace offband

#endif
