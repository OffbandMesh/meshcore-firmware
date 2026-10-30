// #1918 (Epic W #1891): the Wi-Fi memory probe. See WifiProbe.h and WifiProbePlan.h.
#if defined(ESP32) && defined(OFFBAND_WIFI_PROBE)

#include "WifiProbe.h"

#include <Arduino.h>
#include <WiFi.h>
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

}  // namespace

void wifiProbeTick(uint32_t now_ms) {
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
