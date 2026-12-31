// #1942 (Epic W #1891): Wi-Fi on and off on a running GUI board. See WifiLink.h.
#if defined(ESP32) && defined(OFFBAND_WIFI_LINK)

#include "WifiLink.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_coexist.h>
#include <esp_heap_caps.h>
#include <string.h>

#include <MeshLog.h>
#include <helpers/wifi_telemetry/WifiStationLog.h>

#include "SerialWifiInterface.h"

namespace offband {

void WifiLink::setCredentials(const char* ssid, const char* password) {
  strncpy(_ssid, ssid ? ssid : "", sizeof(_ssid) - 1);
  strncpy(_password, password ? password : "", sizeof(_password) - 1);
}

bool WifiLink::address(char* out, size_t n) const {
  if (!out || n == 0) return false;
  out[0] = '\0';
  if (_life.state != WifiState::Up) return false;
  const IPAddress ip = WiFi.localIP();
  snprintf(out, n, "%u.%u.%u.%u:%u", unsigned(ip[0]), unsigned(ip[1]), unsigned(ip[2]), unsigned(ip[3]),
           unsigned(_port));
  return true;
}

void WifiLink::log(const char* what, int result) {
  mesh_log_line(MLOG_BOOT,
                "[wifi] %s result=%d state=%s reason=%s mode=%u holds=%u int free=%u min=%u largest=%u\n",
                what, result, wifiStateName(_life.state), wifiOffReasonName(_life.reason), (unsigned)_mode,
                (unsigned)_holds, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

void WifiLink::tick(uint32_t now_ms) {
  wifiStationLogDrain();   // first, so the driver's reason comes before our own line about it
  WifiInputs in;
  in.wanted = wifiWanted(_mode, _holds);
  in.has_credentials = _ssid[0] != 0;
  in.phase_elapsed_ms = now_ms - _phase_ms;
  in.start_failed = _start_failed;
  in.started_before = _started_before;
  in.associated = _life.state != WifiState::Off && WiFi.status() == WL_CONNECTED;
  // Walking the heap costs time, so only when the machine will decide on it.
  if (wifiNeedsMemoryReading(_life, in)) {
    in.internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    in.internal_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  }

  const WifiStep step = wifiLifecycleTick(_life, in);
  _life = step.next;
  if (step.phase_changed) _phase_ms = now_ms;
  perform(step.action, now_ms);
  scanTick();
}

void WifiLink::perform(WifiAction action, uint32_t now_ms) {
  (void)now_ms;
  switch (action) {
    case WifiAction::None:
      return;

    case WifiAction::Start:
      _start_failed = false;
      heap_caps_malloc_extmem_enable(kWifiMallocInternalMaxB);   // until Shutdown
      wifiStationLogJoining();   // #1981: every join, drop and refusal by the network, with its reason
      // The observer's setting (WifiBootstrap::begin()): Bluetooth and Wi-Fi share one
      // radio, and neither may starve the other. Set before the radio starts.
      if (esp_coex_preference_set(ESP_COEX_PREFER_BALANCE) != ESP_OK) log("coex-balance-failed", -1);
      WiFi.persistent(false);   // no flash write on every start: the credentials are ours
      if (!WiFi.mode(WIFI_STA)) {
        _start_failed = true;   // the machine shuts down and reports it on the next tick
        log("start-failed", -1);
        return;
      }
      _started_before = true;
      WiFi.setAutoReconnect(false);   // a drop is a full teardown, done by the machine
      WiFi.begin(_ssid, _password);
      log("start", 0);
      return;

    case WifiAction::Listen:
      _iface.start(_port);
      mesh_log_line(MLOG_BOOT, "[wifi] listening port=%u rssi=%d\n", (unsigned)_port, (int)WiFi.RSSI());
      log("up", 0);
      return;

    case WifiAction::BeginDrain:
      wifiStationLogLeaving();
      _iface.stop();
      if (_scanning) {
        WiFi.scanDelete();
        _scanning = false;
      }
      WiFi.disconnect();
      log("drain", 0);
      return;

    case WifiAction::Shutdown: {
      WiFi.scanDelete();
      _scanning = false;
      const bool ok = WiFi.mode(WIFI_OFF);
      heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);   // the framework's own limit
      log("off", ok ? 0 : -1);
      return;
    }

    case WifiAction::Refuse:
      log("refused", 0);
      return;
  }
}

void WifiLink::scanTick() {
  if (_life.state != WifiState::Up) return;   // a scan with Wi-Fi off would start it
  if (_scanning) {
    const int16_t n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    log("scan", n);
    WiFi.scanDelete();
    _scanning = false;
  } else if (_scan_wanted) {
    _scan_wanted = false;
    const int16_t r = WiFi.scanNetworks(true, true);   // async: returns at once
    _scanning = r == WIFI_SCAN_RUNNING;
    log("scan-start", r);
  }
}

#ifdef OFFBAND_WIFI_LINK_CYCLE

#ifndef OFFBAND_WIFI_LINK_CYCLE_START_MS
  #define OFFBAND_WIFI_LINK_CYCLE_START_MS 90000   // after the phone has reconnected
#endif
#ifndef OFFBAND_WIFI_LINK_CYCLE_ON_MS
  #define OFFBAND_WIFI_LINK_CYCLE_ON_MS 90000
#endif
#ifndef OFFBAND_WIFI_LINK_CYCLE_OFF_MS
  #define OFFBAND_WIFI_LINK_CYCLE_OFF_MS 20000
#endif
#ifndef OFFBAND_WIFI_LINK_CYCLE_REFUSE_EVERY
  #define OFFBAND_WIFI_LINK_CYCLE_REFUSE_EVERY 5
#endif

namespace {

uint32_t s_next_ms = OFFBAND_WIFI_LINK_CYCLE_START_MS;
uint32_t s_on_since = 0;
uint32_t s_cycle = 0;
bool s_on = false;
void* s_ballast[12] = {};
bool s_holding = false;

// Holds internal RAM down to 8 KB under the lower minimum, so the next start is refused.
void holdBallast() {
  const size_t target = kWifiLaterStartMinFreeB - 8192;
  const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  for (int i = 0; i < 12; i++) {
    const size_t have = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (have <= target + 256) break;
    size_t take = have - target;
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    if (take > largest) take = largest;
    s_ballast[i] = heap_caps_malloc(take, caps);
    if (!s_ballast[i]) break;
  }
  s_holding = true;
}

void releaseBallast() {
  for (void*& b : s_ballast) {
    heap_caps_free(b);
    b = nullptr;
  }
  s_holding = false;
}

void turnOff(WifiLink& link, uint32_t now_ms, const char* why) {
  if (s_holding) releaseBallast();
  link.setMode(WifiMode::Off);
  s_on = false;
  s_next_ms = now_ms + OFFBAND_WIFI_LINK_CYCLE_OFF_MS;
  mesh_log_line(MLOG_BOOT, "[wifi] cycle=%lu end %s\n", (unsigned long)s_cycle, why);
}

}  // namespace

void wifiLinkCycleTick(WifiLink& link, uint32_t now_ms) {
  if (!s_on) {
    if ((int32_t)(now_ms - s_next_ms) < 0) return;
    s_cycle++;
    const bool refuse = s_cycle % OFFBAND_WIFI_LINK_CYCLE_REFUSE_EVERY == 0;
    if (refuse) holdBallast();
    mesh_log_line(MLOG_BOOT, "[wifi] cycle=%lu begin%s\n", (unsigned long)s_cycle, refuse ? " ballast" : "");
    link.setMode(WifiMode::AlwaysOn);
    link.requestScan();
    s_on = true;
    s_on_since = now_ms;
    return;
  }
  if (s_holding) {
    if (link.offReason() == WifiOffReason::NoMemory) {
      turnOff(link, now_ms, "refused-as-planned");
    } else if (link.state() != WifiState::Off) {
      turnOff(link, now_ms, "started-despite-ballast");   // the rule did not hold
    }
    return;
  }
  if (now_ms - s_on_since >= OFFBAND_WIFI_LINK_CYCLE_ON_MS) {
    turnOff(link, now_ms, link.state() == WifiState::Up ? "was-up" : wifiStateName(link.state()));
  }
}

#endif  // OFFBAND_WIFI_LINK_CYCLE

}  // namespace offband

#endif
