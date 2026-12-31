#pragma once
// #2944 (Epic W #1891), bench images only: turns Bluetooth and Wi-Fi off and on in both
// orders, on a running radio, and logs the memory each step settled at. Built with
// -D OFFBAND_RADIO_CYCLE. It stops after OFFBAND_RADIO_CYCLE_ROUNDS with both on, so the
// same image can then be tested by hand. It doesn't start after a crash, so a fault it
// finds can't restart the radio over and over. Nothing it does is stored.

#if defined(ESP32) && defined(OFFBAND_RADIO_CYCLE)

#include <esp_heap_caps.h>
#include <esp_system.h>
#include <stdint.h>

#include <MeshLog.h>
#include <helpers/MultiSerialInterface.h>

#include "WifiLink.h"

#ifndef OFFBAND_RADIO_CYCLE_START_MS
  #define OFFBAND_RADIO_CYCLE_START_MS 120000   // after the phone has reconnected and synced
#endif
#ifndef OFFBAND_RADIO_CYCLE_STEP_MS
  #define OFFBAND_RADIO_CYCLE_STEP_MS 15000
#endif
#ifndef OFFBAND_RADIO_CYCLE_ROUNDS
  #define OFFBAND_RADIO_CYCLE_ROUNDS 20
#endif

namespace offband {

inline void radioCycleTick(MultiSerialInterface& ifaces, WifiLink& link, uint32_t now_ms) {
  // Each step says what it turned, so the memory on the next line is that step's.
  static const char* const kSteps[] = {"ble-off", "ble-on", "wifi-off", "ble-off", "ble-on", "wifi-on"};
  constexpr uint8_t kStepCount = sizeof(kSteps) / sizeof(kSteps[0]);
  static uint32_t s_next_ms = OFFBAND_RADIO_CYCLE_START_MS;
  static uint32_t s_round = 1;
  static uint8_t s_step = 0;
  static const char* s_last = "start";

  if (s_round > OFFBAND_RADIO_CYCLE_ROUNDS + 1 || (int32_t)(now_ms - s_next_ms) < 0) return;
  if (s_round == 1 && s_step == 0) {
    const esp_reset_reason_t why = esp_reset_reason();
    if (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT) {
      mesh_log_line(MLOG_BOOT, "[cycle] not started: the last reset was a crash (%d)\n", (int)why);
      s_round = OFFBAND_RADIO_CYCLE_ROUNDS + 2;
      return;
    }
  }
  mesh_log_line(MLOG_BOOT, "[cycle] settled after=%s ble=%d phone=%d wifi=%s int free=%u largest=%u\n", s_last,
                (int)ifaces.isBluetoothEnabled(), (int)ifaces.isConnected(), wifiStateName(link.state()),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  if (s_round > OFFBAND_RADIO_CYCLE_ROUNDS) {
    mesh_log_line(MLOG_BOOT, "[cycle] finished rounds=%u\n", (unsigned)OFFBAND_RADIO_CYCLE_ROUNDS);
    s_round++;
    return;
  }

  s_last = kSteps[s_step];
  mesh_log_line(MLOG_BOOT, "[cycle] round=%lu step=%u %s\n", (unsigned long)s_round, (unsigned)s_step, s_last);
  switch (s_step) {
    case 0:
    case 3:
      ifaces.disableBluetooth();
      break;
    case 1:
    case 4:
      ifaces.enableBluetooth();
      break;
    case 2:
      link.setMode(WifiMode::Off);
      break;
    default:
      link.setMode(WifiMode::AlwaysOn);
      break;
  }
  if (++s_step == kStepCount) {
    s_step = 0;
    s_round++;
  }
  s_next_ms = now_ms + OFFBAND_RADIO_CYCLE_STEP_MS;
}

}  // namespace offband

#endif
