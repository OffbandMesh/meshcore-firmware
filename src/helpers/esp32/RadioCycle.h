#pragma once
// #2944 (Epic W #1891), bench images only: turns Bluetooth and Wi-Fi off and on in both
// orders, on a running radio, and logs the memory each step settled at. It also runs a job
// that asks for Wi-Fi (#2955), with the switch off and again with it on. Built with
// -D OFFBAND_RADIO_CYCLE. It stops after OFFBAND_RADIO_CYCLE_ROUNDS with both on, so the
// same image can then be tested by hand. It doesn't start after a crash, so a fault it
// finds can't restart the radio over and over. Nothing it does is stored.
//
// It also logs the largest single block of internal RAM that Bluetooth asks for as it
// starts, and that Wi-Fi asks for from its start until it is connected, which their memory
// rules need (BleStartGuard.h, WifiStartGuard.h). The heap has no hook for that in this
// framework build, so the linker routes its calls through the wrappers below. Add:
// -Wl,--wrap=heap_caps_malloc,--wrap=heap_caps_calloc,--wrap=heap_caps_malloc_prefer

#if defined(ESP32) && defined(OFFBAND_RADIO_CYCLE)

#include <esp_heap_caps.h>
#include <esp_attr.h>
#include <esp_system.h>
#include <soc/soc.h>
#include <stdarg.h>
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
// Every task's requests while it is on, so the figure can be too high but not too low.
struct AllocWatch {
  volatile bool on = false;
  volatile uint32_t calls = 0, largest = 0, failed = 0;
  // Always inlined into the wrappers, which are in IRAM: an IRAM_ATTR member of a class
  // defined in a header doesn't link here.
  __attribute__((always_inline)) inline void note(const void* p, uint32_t size) {
    if (!on) return;
    const uint32_t at = (uint32_t)p;
    if (p && (at < SOC_DRAM_LOW || at >= SOC_DRAM_HIGH)) return;   // PSRAM
    calls = calls + 1;
    if (!p) failed = failed + 1;
    if (size > largest) largest = size;
  }
  void begin() {
    calls = largest = failed = 0;
    on = true;
  }
  void end(const char* what) {
    on = false;
    mesh_log_line(MLOG_BOOT, "[cycle] %s asked: largest single=%u requests=%u failed=%u\n", what, (unsigned)largest,
                  (unsigned)calls, (unsigned)failed);
  }
};
static DRAM_ATTR AllocWatch g_alloc_watch;   // main.cpp is the only file that includes this
}  // namespace offband

extern "C" {
void* __real_heap_caps_malloc(size_t size, uint32_t caps);
void* __real_heap_caps_calloc(size_t n, size_t size, uint32_t caps);
void* IRAM_ATTR __wrap_heap_caps_malloc(size_t size, uint32_t caps) {
  void* p = __real_heap_caps_malloc(size, caps);
  offband::g_alloc_watch.note(p, size);
  return p;
}
void* IRAM_ATTR __wrap_heap_caps_calloc(size_t n, size_t size, uint32_t caps) {
  void* p = __real_heap_caps_calloc(n, size, caps);
  offband::g_alloc_watch.note(p, n * size);
  return p;
}
// Tries each set of capabilities in turn, as the real one does.
void* IRAM_ATTR __wrap_heap_caps_malloc_prefer(size_t size, size_t num, ...) {
  void* p = nullptr;
  va_list caps;
  va_start(caps, num);
  while (num-- && !p) p = __real_heap_caps_malloc(size, va_arg(caps, uint32_t));
  va_end(caps);
  offband::g_alloc_watch.note(p, size);
  return p;
}
}

namespace offband {

inline void radioCycleTick(MultiSerialInterface& ifaces, WifiLink& link, uint32_t now_ms) {
  // Each step says what it turned, so the memory on the next line is that step's.
  enum Step : uint8_t { BleOff, BleOn, WifiOff, WifiOn, JobBegin, JobEnd };
  static const char* const kNames[] = {"ble-off", "ble-on", "wifi-off", "wifi-on", "job-begin", "job-end"};
  static const Step kSteps[] = {BleOff, BleOn, WifiOff, JobBegin, JobEnd, BleOff, BleOn, WifiOn, JobBegin, JobEnd};
  constexpr uint8_t kStepCount = sizeof(kSteps) / sizeof(kSteps[0]);
  static uint32_t s_next_ms = OFFBAND_RADIO_CYCLE_START_MS;
  static uint32_t s_round = 1;
  static uint8_t s_step = 0;
  static const char* s_last = "start";
  static bool s_wifi_starting = false;   // the watch is on, until it is connected or the step ends

  const bool due = (int32_t)(now_ms - s_next_ms) >= 0;
  if (s_wifi_starting && (due || link.state() == WifiState::Up)) {
    s_wifi_starting = false;
    g_alloc_watch.end(link.state() == WifiState::Up ? "wifi start" : "wifi start (not connected)");
  }
  if (s_round > OFFBAND_RADIO_CYCLE_ROUNDS + 1 || !due) return;
  if (s_round == 1 && s_step == 0) {
    const esp_reset_reason_t why = esp_reset_reason();
    if (why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT) {
      mesh_log_line(MLOG_BOOT, "[cycle] not started: the last reset was a crash (%d)\n", (int)why);
      s_round = OFFBAND_RADIO_CYCLE_ROUNDS + 2;
      return;
    }
  }
  mesh_log_line(MLOG_BOOT, "[cycle] settled after=%s ble=%d app=%d wifi=%s job=%u fail=%u int free=%u largest=%u\n",
                s_last, (int)ifaces.isBluetoothEnabled(), (int)ifaces.isConnected(), wifiStateName(link.state()),
                (unsigned)link.jobState(), (unsigned)link.jobFail(),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  if (s_round > OFFBAND_RADIO_CYCLE_ROUNDS) {
    mesh_log_line(MLOG_BOOT, "[cycle] finished rounds=%u\n", (unsigned)OFFBAND_RADIO_CYCLE_ROUNDS);
    s_round++;
    return;
  }

  s_last = kNames[kSteps[s_step]];
  if ((kSteps[s_step] == WifiOn || kSteps[s_step] == JobBegin) && link.state() == WifiState::Off) {
    s_wifi_starting = true;
    g_alloc_watch.begin();
  }
  mesh_log_line(MLOG_BOOT, "[cycle] round=%lu step=%u %s\n", (unsigned long)s_round, (unsigned)s_step, s_last);
  switch (kSteps[s_step]) {
    case BleOff:
      ifaces.disableBluetooth();
      break;
    case BleOn:
      g_alloc_watch.begin();
      ifaces.enableBluetooth();
      g_alloc_watch.end("ble start");
      break;
    case WifiOff:
      link.setMode(WifiMode::Off);
      break;
    case WifiOn:
      link.setMode(WifiMode::AlwaysOn);
      break;
    case JobBegin:
      link.beginJob("bench");
      break;
    case JobEnd:
      link.endJob();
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
