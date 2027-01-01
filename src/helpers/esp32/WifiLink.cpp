// #1942 (Epic W #1891): Wi-Fi on and off on a running GUI board. See WifiLink.h.
#if defined(ESP32) && defined(OFFBAND_WIFI_LINK)

#include "WifiLink.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_coexist.h>
#include <esp_heap_caps.h>
#include <esp_wifi.h>
#include <string.h>

#include <MeshLog.h>
#include <helpers/config/WifiStore.h>
#include <helpers/wifi_telemetry/WifiStationLog.h>

#include "SerialWifiInterface.h"

namespace offband {

namespace {

constexpr uint8_t kScanTries = 5;
constexpr uint32_t kScanRetryMs = 500;

// The whole buffer is written, so no part of an older password stays behind a shorter one.
void setText(char* out, size_t n, const char* s) {
  memset(out, 0, n);
  strncpy(out, s ? s : "", n - 1);
}

// What this radio can join: the framework asks for WPA2 or better when there's a password.
WifiLock lockOf(wifi_auth_mode_t auth) {
  switch (auth) {
    case WIFI_AUTH_OPEN:
      return WifiLock::Open;
    case WIFI_AUTH_WPA2_PSK:
    case WIFI_AUTH_WPA_WPA2_PSK:
    case WIFI_AUTH_WPA3_PSK:
    case WIFI_AUTH_WPA2_WPA3_PSK:
    case WIFI_AUTH_WPA3_EXT_PSK:
    case WIFI_AUTH_WPA3_EXT_PSK_MIXED_MODE:
      return WifiLock::Password;
    case WIFI_AUTH_WPA2_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA_ENTERPRISE:
      return WifiLock::Username;
    default:
      return WifiLock::Unsupported;
  }
}

}  // namespace

void WifiLink::setCredentials(const char* ssid, const char* password) {
  setText(_ssid, sizeof _ssid, ssid);
  setText(_password, sizeof _password, password);
}

bool WifiLink::loadStored() {
  char ssid[sizeof _ssid], password[sizeof _password];
  const bool have = WifiStore::network(ssid, sizeof ssid, password, sizeof password);
  if (have) setCredentials(ssid, password);
  memset(password, 0, sizeof password);
  mesh_log_line(MLOG_BOOT, "[wifi] stored network: %s\n", have ? "yes" : "none");
  return have;
}

void WifiLink::setMode(WifiMode mode) {
  _mode = mode;
  if (mode != WifiMode::Off || !_job.wants()) return;
  _job.stop(WifiJoinFail::SwitchedOff);
  logJob("failed");
}

// ---------------------------------------------------------------- on demand

bool WifiLink::beginJob(const char* name) {
  if (!_job.begin()) return false;
  _job_name = name;
  logJob("begin");
  return true;
}

void WifiLink::endJob() {
  if (_job.state == WifiJobState::None) return;
  logJob("end");
  _job.end();
}

void WifiLink::logJob(const char* what) {
  mesh_log_line(MLOG_BOOT, "[wifi] job %s %s why=%u switch=%u state=%s int free=%u largest=%u\n", _job_name, what,
                (unsigned)_job.fail, (unsigned)_mode, wifiStateName(_life.state),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

// ---------------------------------------------------------------- the network list

void WifiLink::openList() {
  if (!_found) {
    _found = static_cast<WifiNetworkList*>(
        heap_caps_malloc_prefer(sizeof(WifiNetworkList), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_8BIT));
  }
  if (!_found) {
    _look = WifiLook::NoMemory;
    log("list-no-memory", -1);
    return;
  }
  _found->clear();
  lookAgain();
}

void WifiLink::closeList() {
  cancelPick();
  _pick = WifiPick::None;
  stopScan();
  heap_caps_free(_found);
  _found = nullptr;
  _look = WifiLook::Closed;
}

void WifiLink::lookAgain() {
  if (!_found) return openList();
  _look = WifiLook::Looking;
  _scan_wanted = true;
  _scan_fails = 0;
  _scan_at = millis();
}

void WifiLink::stopScan() {
  if (_scanning) {
    esp_wifi_scan_stop();
    WiFi.scanDelete();
  }
  _scanning = _scan_wanted = false;
}

void WifiLink::pick(const char* ssid, const char* password) {
  setText(_try_ssid, sizeof _try_ssid, ssid);
  setText(_try_password, sizeof _try_password, password);
  _trying = _try_ssid[0] != 0;
  _on_other = false;   // so a try already under way isn't taken for this one, and is left first
  _joins = 0;
  _refusal = 0;
  _pick = _trying ? WifiPick::Joining : WifiPick::None;
  _pick_fail = WifiJoinFail::None;
  _pick_saved = false;
}

void WifiLink::cancelPick() {
  _trying = false;
  if (_pick == WifiPick::Joining) _pick = WifiPick::None;
  memset(_try_password, 0, sizeof _try_password);
}

void WifiLink::failPick(WifiJoinFail why) {
  if (!_trying) return;
  cancelPick();
  _pick = WifiPick::Failed;
  _pick_fail = why;
  mesh_log_line(MLOG_BOOT, "[wifi] picked network failed why=%u refusal=%u joins=%u\n", (unsigned)why,
                (unsigned)_refusal, (unsigned)_joins);
}

// The picked network is up, so it becomes the saved one, and Wi-Fi is on from here.
void WifiLink::keepPicked() {
  setCredentials(_try_ssid, _try_password);
  const WifiStoreResult net = WifiStore::putNetwork(_ssid, _password);
  const WifiStoreResult on = WifiStore::putEnabled(true);
  _pick_saved = net == WifiStoreResult::Ok && on == WifiStoreResult::Ok;
  _mode = WifiMode::AlwaysOn;
  _on_other = false;
  cancelPick();
  _pick = WifiPick::Joined;
  mesh_log_line(MLOG_BOOT, "[wifi] picked network joined, stored network=%u switch=%u\n", (unsigned)net, (unsigned)on);
}

bool WifiLink::save(const char* ssid, const char* password) {
  const WifiStoreResult r = WifiStore::putNetwork(ssid, password);
  mesh_log_line(MLOG_BOOT, "[wifi] network saved without joining, stored=%u\n", (unsigned)r);
  if (r != WifiStoreResult::Ok) return false;
  setCredentials(ssid, password);
  cancelPick();
  _pick = WifiPick::None;
  if (_life.state == WifiState::Associating || _life.state == WifiState::Up) _on_other = true;
  return true;
}

bool WifiLink::forget() {
  const WifiEraseResult r = WifiStore::erase(true);
  const bool ok = r.ok();
  mesh_log_line(MLOG_BOOT, "[wifi] network forgotten opened=%u pwd-kept=%u ssid-kept=%u\n", (unsigned)r.opened,
                (unsigned)r.pwd_kept, (unsigned)r.ssid_kept);
  if (!ok) return false;
  if (WifiStore::putEnabled(false) != WifiStoreResult::Ok) log("switch-not-stored", -1);
  setCredentials("", "");
  setMode(WifiMode::Off);
  return true;
}

bool WifiLink::address(char* out, size_t n) const {
  if (!out || n == 0) return false;
  out[0] = '\0';
  if (!_serving) return false;
  const IPAddress ip = WiFi.localIP();
  snprintf(out, n, "%u.%u.%u.%u:%u", unsigned(ip[0]), unsigned(ip[1]), unsigned(ip[2]), unsigned(ip[3]),
           unsigned(_port));
  return true;
}

void WifiLink::log(const char* what, int result) {
  mesh_log_line(MLOG_BOOT,
                "[wifi] %s result=%d state=%s reason=%s switch=%u job=%u int free=%u min=%u largest=%u\n",
                what, result, wifiStateName(_life.state), wifiOffReasonName(_life.reason), (unsigned)_mode,
                (unsigned)_job.wants(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

void WifiLink::tick(uint32_t now_ms) {
  wifiStationLogDrain();   // first, so the driver's reason comes before our own line about it
  WifiInputs in;
  in.wanted = wanted();
  in.job_asking = _job.asking();
  in.has_credentials = _ssid[0] != 0;
  in.phase_elapsed_ms = now_ms - _phase_ms;
  in.start_failed = _start_failed;
  in.started_before = _started_before;
  in.associated = _life.state != WifiState::Off && WiFi.status() == WL_CONNECTED && !wifiStationDown();
  in.looking = _found != nullptr;
  in.scan_busy = _scan_wanted || _scanning;
  in.trying = _trying;
  in.on_other = _on_other;
  const uint8_t refusal = wifiStationLastRefusal();
  in.join_refused = _life.state == WifiState::Associating && refusal != 0;
  if (in.join_refused && _on_other) _refusal = refusal;
  in.password_refused = in.join_refused && !_on_other && _password[0] != 0 &&
                        wifiJoinFail(WifiOffReason::None, refusal) == WifiJoinFail::Password;
  in.joins = _joins;
  // Walking the heap costs time, so only when the machine will decide on it.
  if (wifiNeedsMemoryReading(_life, in)) {
    in.internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    in.internal_largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
  }

  const WifiStep step = wifiLifecycleTick(_life, in);
  _life = step.next;
  if (step.phase_changed) _phase_ms = now_ms;
  perform(step.action, now_ms);
  serveApps(wifiServesApps(_mode, _life.state));   // after perform(), which can turn the switch on
  const WifiJobState was = _job.state;
  _job.follow(step, refusal);
  if (_job.state != was) {
    logJob(_job.state == WifiJobState::Ready    ? "ready"
           : _job.state == WifiJobState::Failed ? "failed"
                                                : "waiting");
  }
  scanTick(now_ms);
}

// The switch can turn on while a job already has Wi-Fi up, so this follows both.
void WifiLink::serveApps(bool on) {
  if (!on) _serve_failed = false;
  if (on == _serving) return;
  if (!on) {
    _serving = false;
    return _iface.stop();
  }
  if (_serve_failed && millis() - _serve_ms < kServeRetryMs) return;
  _serve_ms = millis();
  _serving = _iface.start(_port);   // address() shows nothing until it is
  _serve_failed = !_serving;
  if (!_serving) return log("listen-failed", _port);
  mesh_log_line(MLOG_BOOT, "[wifi] listening port=%u rssi=%d\n", (unsigned)_port, (int)WiFi.RSSI());
}

// The radio is on and the machine chose to join: the picked network, or the saved one.
void WifiLink::beginJoin() {
  if (_life.state != WifiState::Associating) return;
  wifiStationLogJoining();   // each join is its own line in the log, with its own refusal
  _on_other = _trying;
  if (_joins < 255) _joins++;
  WiFi.begin(_trying ? _try_ssid : _ssid, _trying ? _try_password : _password);
  log(_trying ? "join-picked" : "join", _joins);
}

void WifiLink::leaveNetwork() {
  wifiStationLogLeaving();
  serveApps(false);   // before the network goes, so the client is closed properly
  _on_other = false;
  _joins = 0;
  WiFi.disconnect();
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
      log("start", 0);
      _joins = 0;
      beginJoin();   // nothing yet if the network list is only looking
      return;

    case WifiAction::Join:
      beginJoin();
      return;

    case WifiAction::Leave:
      leaveNetwork();
      log("leave", 0);
      return;

    case WifiAction::GiveUp:
      failPick(wifiJoinFail(WifiOffReason::None, _refusal));
      leaveNetwork();
      log("gave-up", 0);
      return;

    case WifiAction::Connected:
      if (_on_other) keepPicked();
      log("up", 0);
      return;

    case WifiAction::BeginDrain:
      if (_scanning) {
        esp_wifi_scan_stop();   // or it could still be running when the radio is turned off
        WiFi.scanDelete();
        _scanning = false;
      }
      leaveNetwork();
      log("drain", 0);
      return;

    case WifiAction::Shutdown: {
      WiFi.scanDelete();
      _scanning = false;
      if (_life.reason == WifiOffReason::StartFailed) dropAsked();
      const bool ok = WiFi.mode(WIFI_OFF);
      heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);   // the framework's own limit
      log("off", ok ? 0 : -1);
      return;
    }

    case WifiAction::Refuse:
      dropAsked();
      log("refused", 0);
      return;
  }
}

// Wi-Fi couldn't start, so what the network list asked for is answered now. Without this
// the machine would refuse the same request on every pass.
void WifiLink::dropAsked() {
  failPick(wifiJoinFail(_life.reason, 0));
  if (_look != WifiLook::Looking) return;
  _scan_wanted = false;
  _look = _life.reason == WifiOffReason::NoMemory ? WifiLook::NoMemory : WifiLook::StartFailed;
}

void WifiLink::scanTick(uint32_t now_ms) {
  if (_life.state != WifiState::Up && _life.state != WifiState::Ready) return;   // a scan with Wi-Fi off would start it
  int16_t n;
  if (_scanning) {
    n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    log("scan", n);
    _scanning = false;
  } else {
    if (!_scan_wanted || int32_t(now_ms - _scan_at) < 0) return;
    _scan_wanted = false;
    n = WiFi.scanNetworks(true, true);   // async: returns at once
    log("scan-start", n);
    _scanning = n == WIFI_SCAN_RUNNING;
    if (_scanning) return;
  }
  keepScan(n);
  WiFi.scanDelete();
}

// A finished scan, or one that didn't start or finish (n < 0). The driver can refuse one
// just after it leaves a network, so the list asks again before it says so.
void WifiLink::keepScan(int16_t n) {
  if (_look != WifiLook::Looking || !_found) return;
  if (n < 0) {
    if (++_scan_fails < kScanTries) {
      _scan_wanted = true;
      _scan_at = millis() + kScanRetryMs;
    } else {
      _look = WifiLook::Failed;
    }
    return;
  }
  _found->clear();
  for (int16_t i = 0; i < n; i++) {
    const wifi_ap_record_t* ap = static_cast<const wifi_ap_record_t*>(WiFi.getScanInfoByIndex(i));
    if (ap) _found->add(reinterpret_cast<const char*>(ap->ssid), ap->rssi, lockOf(ap->authmode));
  }
  _look = WifiLook::Done;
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
