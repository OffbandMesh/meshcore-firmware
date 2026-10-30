// #1918 (Epic W #1891): the Wi-Fi memory probe. See WifiProbe.h and WifiProbePlan.h.
#if defined(ESP32) && defined(OFFBAND_WIFI_PROBE)

#include "WifiProbe.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_wifi.h>

#include <MeshLog.h>
#include <helpers/WifiProbePlan.h>

#ifndef OFFBAND_WIFI_PROBE_START_MS
  #define OFFBAND_WIFI_PROBE_START_MS 90000   // after the phone has reconnected
#endif
#ifndef OFFBAND_WIFI_PROBE_STEP_MS
  #define OFFBAND_WIFI_PROBE_STEP_MS 3000
#endif
#ifndef OFFBAND_WIFI_PROBE_CYCLES
  #define OFFBAND_WIFI_PROBE_CYCLES 20
#endif

namespace offband {

namespace {

uint32_t s_index = 0;
uint32_t s_next_ms = OFFBAND_WIFI_PROBE_START_MS;
bool s_done = false;

// Runs one step. Returns an esp_err_t, or for a scan the number of networks.
int runStep(WifiProbeStep step) {
  switch (step) {
    case WifiProbeStep::Baseline:
      return 0;
    case WifiProbeStep::Up:
      return WiFi.mode(WIFI_STA) ? 0 : -1;
    case WifiProbeStep::Scan:
      return WiFi.scanNetworks(false, true);
    case WifiProbeStep::Off:
      return WiFi.mode(WIFI_OFF) ? 0 : -1;
    case WifiProbeStep::Init:
      if (!WiFi.mode(WIFI_STA)) return -1;
      return esp_wifi_stop();
    case WifiProbeStep::Start:
      return esp_wifi_start();
    case WifiProbeStep::Stop:
      WiFi.scanDelete();
      return esp_wifi_stop();
    case WifiProbeStep::Deinit: {
      // Arduino still believes Wi-Fi is started: restart it so its own off
      // path (stop, then deinit) runs from the state it expects.
      const int err = esp_wifi_start();
      if (!WiFi.mode(WIFI_OFF)) return -1;
      return err;
    }
    case WifiProbeStep::Done:
      return 0;
  }
  return -1;
}

#ifdef OFFBAND_WIFI_PROBE_FLOOR
// #1924: how little memory a first start needs, then association and a TCP client.
// The stage survives esp_restart. Reflashing, or a power cycle, starts it again.
RTC_NOINIT_ATTR uint32_t s_floor_magic;
RTC_NOINIT_ATTR uint32_t s_floor_stage;
constexpr uint32_t kFloorMagic = 0x57463234;
constexpr uint16_t kTcpPort = 5000;
constexpr uint32_t kAssociateMs = 30000;
constexpr uint32_t kServeMs = 150000;
constexpr uint32_t kLogMs = 5000;
constexpr uint32_t kRebootAfterMs = 10000;

void floorLog(const char* what, int result) {
  mesh_log_line(MLOG_BOOT, "[wifiprobe] floor stage=%lu %s result=%d int free=%u min=%u largest=%u psram free=%u\n",
                (unsigned long)s_floor_stage, what, result,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

// One level: hold internal RAM down to `kb` free, then a first start and a scan.
bool floorRunLevel(uint16_t kb) {
  void* ballast[12] = {};
  if (kb) {
    const size_t target = (size_t)kb * 1024;
    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    for (int i = 0; i < 12; i++) {
      const size_t have = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
      if (have <= target + 256) break;
      size_t take = have - target;
      const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
      if (take > largest) take = largest;
      ballast[i] = heap_caps_malloc(take, caps);
      if (!ballast[i]) break;
    }
  }
  floorLog("held", kb);
  const bool up = WiFi.mode(WIFI_STA);
  floorLog("up", up ? 0 : -1);
  int scan = -1;
  if (up) {
    scan = WiFi.scanNetworks(false, true);
    floorLog("scan", scan);
    WiFi.scanDelete();
  }
  WiFi.mode(WIFI_OFF);
  floorLog("off", 0);
  for (void* b : ballast) heap_caps_free(b);
  floorLog("released", 0);
  return up && scan >= 0;
}

enum class AssocState { Begin, Connecting, Serving, GentleOff, Finished };
AssocState s_assoc = AssocState::Begin;
uint32_t s_assoc_since = 0;
uint32_t s_assoc_log = 0;
WiFiServer s_server(kTcpPort);
WiFiClient s_client;
uint8_t s_tx[256];

// Association, then a client, then the shutdown error with the driver left to
// settle between stop and deinit.
void floorAssociateTick(uint32_t now_ms) {
  switch (s_assoc) {
    case AssocState::Begin:
      s_assoc = WiFi.mode(WIFI_STA) ? AssocState::Connecting : AssocState::GentleOff;
      if (s_assoc == AssocState::Connecting) WiFi.begin(OFFBAND_WIFI_PROBE_SSID, OFFBAND_WIFI_PROBE_PASS);
      floorLog("assoc-begin", s_assoc == AssocState::Connecting ? 0 : -1);
      s_assoc_since = now_ms;
      return;
    case AssocState::Connecting:
      if (WiFi.status() == WL_CONNECTED) {
        floorLog("associated", (int)(now_ms - s_assoc_since));
        mesh_log_line(MLOG_BOOT, "[wifiprobe] floor ip=%s port=%u rssi=%d\n", WiFi.localIP().toString().c_str(),
                      (unsigned)kTcpPort, (int)WiFi.RSSI());
        s_server.begin();
        floorLog("listening", 0);
        s_assoc = AssocState::Serving;
        s_assoc_since = s_assoc_log = now_ms;
      } else if (now_ms - s_assoc_since > kAssociateMs) {
        floorLog("assoc-timeout", (int)WiFi.status());
        s_assoc = AssocState::GentleOff;
      }
      return;
    case AssocState::Serving:
      if (!s_client || !s_client.connected()) {
        WiFiClient next = s_server.available();
        if (next) {
          s_client = next;
          s_client.setNoDelay(true);
          floorLog("client-connected", 0);
        }
      } else if (s_client.availableForWrite() >= (int)sizeof(s_tx)) {
        s_client.write(s_tx, sizeof(s_tx));   // exercises the TX path, as frames to a client would
      }
      if (now_ms - s_assoc_log >= kLogMs) {
        floorLog("serving", s_client && s_client.connected() ? 1 : 0);
        s_assoc_log = now_ms;
      }
      if (now_ms - s_assoc_since >= kServeMs) {
        s_client.stop();
        s_server.end();
        floorLog("served", 0);
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        floorLog("off-after-assoc", 0);
        s_assoc = AssocState::GentleOff;
      }
      return;
    case AssocState::GentleOff: {
      const bool up = WiFi.mode(WIFI_STA);
      const int scan = up ? WiFi.scanNetworks(false, true) : -1;
      WiFi.scanDelete();
      const int stop = up ? esp_wifi_stop() : -1;
      floorLog("gentle-stop", stop);
      delay(1000);
      floorLog("gentle-settled", scan);
      if (up) {
        esp_wifi_start();   // Arduino's own off path expects a started driver
        delay(1000);
      }
      WiFi.mode(WIFI_OFF);
      floorLog("gentle-off", 0);
      s_assoc = AssocState::Finished;
      return;
    }
    case AssocState::Finished:
      return;
  }
}

void floorTick(uint32_t now_ms, bool may_reboot) {
  static bool s_ran = false;
  static uint32_t s_ran_ms = 0;
  if (now_ms < OFFBAND_WIFI_PROBE_START_MS) return;
  if (s_floor_magic != kFloorMagic) {
    s_floor_magic = kFloorMagic;
    s_floor_stage = 0;
  }
  if (s_floor_stage >= kWifiFloorDone) return;

  if (s_floor_stage == kWifiFloorAssociate) {
    floorAssociateTick(now_ms);
    if (s_assoc == AssocState::Finished) {
      s_floor_stage = wifiFloorNextStage(s_floor_stage, true);
      floorLog("done", 0);
    }
    return;
  }
  if (!s_ran) {
    s_ran = true;
    const bool started = floorRunLevel(kWifiFloorLevelsKb[s_floor_stage]);
    floorLog(started ? "level-ok" : "level-failed", kWifiFloorLevelsKb[s_floor_stage]);
    s_floor_stage = wifiFloorNextStage(s_floor_stage, started);
    s_ran_ms = millis();
    return;
  }
  if (may_reboot && millis() - s_ran_ms >= kRebootAfterMs) esp_restart();
}
#endif  // OFFBAND_WIFI_PROBE_FLOOR

}  // namespace

void wifiProbeTick(uint32_t now_ms, bool may_reboot) {
#ifdef OFFBAND_WIFI_PROBE_FLOOR
  floorTick(now_ms, may_reboot);
  return;
#endif
  (void)may_reboot;
  if (s_done || (int32_t)(now_ms - s_next_ms) < 0) return;

  const WifiProbeAt at = wifiProbeStepAt(s_index++, OFFBAND_WIFI_PROBE_CYCLES);
  const uint32_t t0 = millis();
  const int result = runStep(at.step);
  const uint32_t took = millis() - t0;

  mesh_log_line(MLOG_BOOT,
                "[wifiprobe] phase=%c cyc=%u step=%s result=%d ms=%lu int free=%u min=%u largest=%u "
                "psram free=%u\n",
                at.phase ? (char)at.phase : '-', (unsigned)at.cycle, wifiProbeStepName(at.step), result,
                (unsigned long)took,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));

  if (at.step == WifiProbeStep::Done) s_done = true;
  s_next_ms = millis() + OFFBAND_WIFI_PROBE_STEP_MS;
}

}  // namespace offband

#endif
