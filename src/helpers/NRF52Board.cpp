#if defined(NRF52_PLATFORM)
#include "NRF52Board.h"
#include "ui/HeartbeatCadence.h"   // #1960
#include <target.h>
#ifdef OFFBAND_RGB_LED_DIAG
#include <MeshLog.h>               // #2874: the driver's [led] counter line
#endif

#include <bluefruit.h>
#include <nrf_soc.h>
#if __has_include(<nrf_wdt.h>)
#include <nrf_wdt.h>     // #257: hardware watchdog HAL (same dep SafeBoot.cpp uses)
#endif

// #275 heartbeat cadence, overridable per variant. Defaults are the solar car
// companion's ~1 Hz; see src/helpers/ui/HeartbeatCadence.h for why these sit just under
// a 100 ms wake boundary and what goes wrong if an override does not.
#ifndef OFFBAND_HEARTBEAT_ON_MS
  #define OFFBAND_HEARTBEAT_ON_MS 90
#endif
#ifndef OFFBAND_HEARTBEAT_OFF_MS
  #define OFFBAND_HEARTBEAT_OFF_MS 890
#endif
// #1960: 0 means no message-waiting blink, which is every board that doesn't set it.
#ifndef OFFBAND_HEARTBEAT_MSG_ON_MS
  #define OFFBAND_HEARTBEAT_MSG_ON_MS 0
#endif

static BLEDfu bledfu;

static void connect_callback(uint16_t conn_handle) {
  (void)conn_handle;
  MESH_DEBUG_PRINTLN("BLE client connected");
}

static void disconnect_callback(uint16_t conn_handle, uint8_t reason) {
  (void)conn_handle;
  (void)reason;

  MESH_DEBUG_PRINTLN("BLE client disconnected");
}

void NRF52Board::begin() {
  startup_reason = BD_STARTUP_NORMAL;
}

// --- Hardware watchdog (#257) ----------------------------------------------
// Direct-register WDT (matches this file's NRF_*-> style). Once started the WDT
// cannot be stopped or reconfigured; CONFIG.SLEEP=Run keeps it counting while
// the CPU sleeps in sleep()/__WFE. Fed ONLY from the main loop (+ at sleep
// entry) so a hung loop trips it -> NVIC reset with RESETREAS=DOG ("Watchdog"),
// surfaced on the next boot banner. See OffbandMesh/meshcore-firmware#257.
void NRF52Board::startWatchdog(uint32_t timeout_secs) {
#if __has_include(<nrf_wdt.h>)
  if (nrf_wdt_started(NRF_WDT)) { _wdt_started = true; return; }  // already running -> just feed it
  if (timeout_secs == 0) timeout_secs = 30;
  // SLEEP=Run: keep counting during __WFE sleep. HALT=Pause (default 0): don't
  // fire while a debugger has the core halted.
  NRF_WDT->CONFIG = (WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos);
  NRF_WDT->CRV    = (timeout_secs * 32768UL) - 1UL;   // timeout = (CRV + 1) / 32768 s
  NRF_WDT->RREN   = WDT_RREN_RR0_Msk;                 // enable reload register 0
  NRF_WDT->TASKS_START = 1;                           // start (irreversible)
  _wdt_started = true;
#endif
}

void NRF52Board::feedWatchdog() {
#if __has_include(<nrf_wdt.h>)
  if (_wdt_started) nrf_wdt_reload_request_set(NRF_WDT, NRF_WDT_RR0);
#endif
}

// --- True, ungated green-LED heartbeat (#275, P0) --------------------------
// The green LED MUST blink as long as the main loop runs -- not gated by UI,
// display, connection, traffic, or the power-save nap. Two parts:
//   (1) heartbeatTick() toggles the LED from the MAIN LOOP (loop-driven, so a
//       hung loop freezes the LED and the WDT trips -- the blink IS liveness);
//   (2) a repeating SoftwareTimer whose RTC1 interrupt pulls the loop out of
//       sd_app_evt_wait() so the loop cycles ~10 Hz even when fully idle.
// The same wake also guarantees the loop-fed watchdog (#257) is serviced on an
// idle node, so the nap can't starve the feed into a false-positive reset.
// Rationale + why NOT raw NRF_RTC/NRF_TIMER (SoftDevice owns TIMER0, FreeRTOS
// owns RTC1): docs/superpowers/plans/2026-07-03-275-nrf52-heartbeat-fix.md +
// docs/llm-consultations/2026-07-03-275-nrf52-wake-heartbeat-gemini-gemini-2.5-pro.log
static void loop_wake_cb(TimerHandle_t) {
  // Empty on purpose: the WAKE is the point. The loop (not this callback)
  // toggles the LED + feeds the WDT, so a genuine loop hang still shows.
}

void NRF52Board::startHeartbeat() {
  if (_hb_started) return;
#ifdef PIN_STATUS_LED
#ifdef OFFBAND_RGB_STATUS_LED
  // #2874: all three pins on PWM from the start, on every role, so the heartbeat pin is never
  // driven by digitalWrite on one path and PWM on another.
  _rgb.begin();
#else
  pinMode(PIN_STATUS_LED, OUTPUT);
  digitalWrite(PIN_STATUS_LED, !LED_STATE_ON);   // start off
#endif
  _hb_on = false;
  _hb_next_ms = millis();
#endif
  // 100 ms repeating RTC1 wake -> loop runs ~10 Hz even when idle. Chosen so the
  // LED-on window can be short (~one wake period) for a low-duty blip -- the car
  // companion is a SOLAR node (see HARDWARE.md), so power efficiency is required.
  // Member (not file-static) so it's owned by the board instance (Gemini #275 CRITICAL).
  _hb_wake_timer.begin(100, loop_wake_cb);
  _hb_wake_timer.start();
  _hb_started = true;
}

void NRF52Board::heartbeatTick() {
#ifdef PIN_STATUS_LED
  if (!_hb_started) return;
  uint32_t now = millis();
  if ((int32_t)(now - _hb_next_ms) >= 0) {
    _hb_on = !_hb_on;
    // #2074: the human can switch this indicator off, which is what the setting is for.
    // The TICK still runs and the phase bookkeeping still advances, so #275's property is
    // untouched: while the LED is on it is still loop-driven, so a hung loop still freezes
    // it and the blink still cannot lie about liveness. Switching it off removes a light,
    // not a liveness mechanism -- feedWatchdog() is called from the main loop in
    // examples/companion_radio/main.cpp and never touches an LED, and the 100 ms RTC1 wake
    // that keeps an idle loop cycling has an empty callback. #275 forbids this LED being
    // gated by INCIDENTAL state -- UI, display, connection, the power-save nap, traffic --
    // and a deliberate request from the operator is none of those.
#if defined(OFFBAND_RGB_STATUS_LED)
    // #2874: the driver writes the pins, below, on every pass -- not only on an edge, because a
    // breathing color changes between heartbeat edges.
#elif defined(OFFBAND_LED_NOT_DISABLEABLE)
    // This board opted out of LED control (owner decision in its variant), so it also
    // never reports the capability and nothing can have set the flag. Written
    // unconditionally so the opt-out cannot be defeated by a stray write to the flag.
    digitalWrite(PIN_STATUS_LED, _hb_on ? LED_STATE_ON : !LED_STATE_ON);
#else
    if (_led_enabled) digitalWrite(PIN_STATUS_LED, _hb_on ? LED_STATE_ON : !LED_STATE_ON);
#endif
    // #275 Option A: ~1 Hz low-duty blip. on ~100 ms (rounds up to the next 100 ms
    // wake) / off ~900 ms => ~10% duty (~0.2-0.5 mA) instead of ~50%. Both values sit
    // just under a 100 ms wake boundary so the edge lands on the following wake.
    //
    // OVERRIDABLE PER VARIANT, because 1 Hz was sized for the solar car companion -- a
    // sealed node with no screen, where the blip is the only liveness signal. The QCC
    // badge puts the same pin on three bright LEDs worn on a person and has a display to
    // show a wedged loop, so it slows its own cadence rather than this default moving
    // under the board it was written for. The arithmetic and the wake-boundary rule are
    // host-tested in test/test_heartbeat_cadence; keep any override a hair UNDER a
    // boundary (4890, not 4900) or the observed gap starts depending on jitter.
    _hb_next_ms = now + (_hb_on ? offband::heartbeatOnMs(_hb_msg_waiting, OFFBAND_HEARTBEAT_ON_MS,
                                                         OFFBAND_HEARTBEAT_MSG_ON_MS)
                                : OFFBAND_HEARTBEAT_OFF_MS);
  }
#ifdef OFFBAND_RGB_STATUS_LED
  // #2874: the heartbeat window is _hb_on. The driver dips a lit status color to dark in it, or
  // blinks plain green when no color is lit. Loop-driven like the rest of this tick, so a hung
  // loop freezes the LED. #2074's switch is applied by the driver, in one place.
#ifdef OFFBAND_LED_NOT_DISABLEABLE
  _rgb.render(now, _hb_on, true);
#else
  _rgb.render(now, _hb_on, _led_enabled);
#endif
#ifdef OFFBAND_RGB_LED_DIAG
  // Bench evidence for plan section 4: the case is sealed and the agent can't see the LED, so the
  // capture shows the driver running before the owner is asked to look.
  if (_rgb_diag_ms == 0 || (uint32_t)(now - _rgb_diag_ms) >= 10000UL) {
    _rgb_diag_ms = now;
    const offband::RgbLedCounters c = _rgb.counters();
    mesh_log_line(MLOG_BOOT, "[led] frames=%lu dips=%lu flashes=%lu deferred=%lu released=%d en=%d\n",
                  (unsigned long)c.frames, (unsigned long)c.dips, (unsigned long)c.flashes,
                  (unsigned long)c.deferred, c.released ? 1 : 0, _led_enabled ? 1 : 0);
  }
#endif
#endif
#endif
}

#ifdef NRF52_POWER_MANAGEMENT
#include "nrf.h"

// Power Management global variables
uint32_t g_nrf52_reset_reason = 0;     // Reset/Startup reason
uint8_t g_nrf52_shutdown_reason = 0;   // Shutdown reason

// Early constructor - runs before SystemInit() clears the registers
// Priority 101 ensures this runs before SystemInit (102) and before
// any C++ static constructors (default 65535)
static void __attribute__((constructor(101))) nrf52_early_reset_capture() {
  g_nrf52_reset_reason = NRF_POWER->RESETREAS;
  g_nrf52_shutdown_reason = NRF_POWER->GPREGRET2;
}

void NRF52Board::initPowerMgr() {
  // Copy early-captured register values
  reset_reason = g_nrf52_reset_reason;
  shutdown_reason = g_nrf52_shutdown_reason;
  boot_voltage_mv = 0;  // Will be set by checkBootVoltage()

  // Clear registers for next boot
  // Note: At this point SoftDevice may or may not be enabled
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);
  if (sd_enabled) {
    sd_power_reset_reason_clr(0xFFFFFFFF);
    sd_power_gpregret_clr(1, 0xFF);
  } else {
    NRF_POWER->RESETREAS = 0xFFFFFFFF;  // Write 1s to clear
    NRF_POWER->GPREGRET2 = 0;
  }

  // Log reset/shutdown info
  if (shutdown_reason != SHUTDOWN_REASON_NONE) {
    MESH_DEBUG_PRINTLN("PWRMGT: Reset = %s (0x%lX); Shutdown = %s (0x%02X)",
      getResetReasonString(reset_reason), (unsigned long)reset_reason,
      getShutdownReasonString(shutdown_reason), shutdown_reason);
  } else {
    MESH_DEBUG_PRINTLN("PWRMGT: Reset = %s (0x%lX)",
      getResetReasonString(reset_reason), (unsigned long)reset_reason);
  }
}

const char* NRF52Board::getResetReasonString(uint32_t reason) {
  if (reason & POWER_RESETREAS_RESETPIN_Msk) return "Reset Pin";
  if (reason & POWER_RESETREAS_DOG_Msk) return "Watchdog";
  if (reason & POWER_RESETREAS_SREQ_Msk) return "Soft Reset";
  if (reason & POWER_RESETREAS_LOCKUP_Msk) return "CPU Lockup";
  #ifdef POWER_RESETREAS_LPCOMP_Msk
    if (reason & POWER_RESETREAS_LPCOMP_Msk) return "Wake from LPCOMP";
  #endif
  #ifdef POWER_RESETREAS_VBUS_Msk
    if (reason & POWER_RESETREAS_VBUS_Msk) return "Wake from VBUS";
  #endif
  #ifdef POWER_RESETREAS_OFF_Msk
    if (reason & POWER_RESETREAS_OFF_Msk) return "Wake from GPIO";
  #endif
  #ifdef POWER_RESETREAS_DIF_Msk
    if (reason & POWER_RESETREAS_DIF_Msk) return "Debug Interface";
  #endif
  return "Cold Boot";
}

const char* NRF52Board::getShutdownReasonString(uint8_t reason) {
  // SafeBoot owns bit 7 of GPREGRET2 (see src/SafeBoot.cpp, Path A
  // coexistence). When set, this byte is SafeBoot backoff state, not a
  // MeshCore shutdown code. Cleanup of this dual-ownership is tracked
  // as Strycher/LoRa#144 (F12).
  if (reason & 0x80) return "SafeBoot Backoff";
  switch (reason) {
    case SHUTDOWN_REASON_LOW_VOLTAGE:  return "Low Voltage";
    case SHUTDOWN_REASON_USER:         return "User Request";
    case SHUTDOWN_REASON_BOOT_PROTECT: return "Boot Protection";
  }
  return "Unknown";
}

bool NRF52Board::checkBootVoltage(const PowerMgtConfig* config) {
  initPowerMgr();

  // Read boot voltage
  boot_voltage_mv = getBattMilliVolts();
  
  if (config->voltage_bootlock == 0) return true;  // Protection disabled

  // Skip check if externally powered
  if (isExternalPowered()) {
    MESH_DEBUG_PRINTLN("PWRMGT: Boot check skipped (external power)");
    boot_voltage_mv = getBattMilliVolts();
    return true;
  }

  MESH_DEBUG_PRINTLN("PWRMGT: Boot voltage = %u mV (threshold = %u mV)",
      boot_voltage_mv, config->voltage_bootlock);

  // Only trigger shutdown if reading is valid (>1000mV) AND below threshold
  // This prevents spurious shutdowns on ADC glitches or uninitialized reads
  if (boot_voltage_mv > 1000 && boot_voltage_mv < config->voltage_bootlock) {
    MESH_DEBUG_PRINTLN("PWRMGT: Boot voltage too low - entering protective shutdown");

    initiateShutdown(SHUTDOWN_REASON_BOOT_PROTECT);
    return false;  // Should never reach this
  }

  return true;
}

void NRF52Board::initiateShutdown(uint8_t reason) {
  enterSystemOff(reason);
}

void NRF52Board::enterSystemOff(uint8_t reason) {
  MESH_DEBUG_PRINTLN("PWRMGT: Entering SYSTEMOFF (%s)", getShutdownReasonString(reason));
  releaseStatusLed();   // #2874: off PWM, dark, before the pins freeze for SYSTEM_OFF

  // Record shutdown reason in GPREGRET2
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);
  if (sd_enabled) {
    sd_power_gpregret_clr(1, 0xFF);
    sd_power_gpregret_set(1, reason);
  } else {
    NRF_POWER->GPREGRET2 = reason;
  }

  // Flush serial buffers
  Serial.flush();
  delay(100);

  // Enter SYSTEMOFF
  if (sd_enabled) {
    uint32_t err = sd_power_system_off();
    if (err == NRF_ERROR_SOFTDEVICE_NOT_ENABLED) {  //SoftDevice not enabled
      sd_enabled = 0;
    }
  }

  if (!sd_enabled) {
    // SoftDevice not available; write directly to POWER->SYSTEMOFF
    NRF_POWER->SYSTEMOFF = POWER_SYSTEMOFF_SYSTEMOFF_Enter;
  }

  // If we get here, something went wrong. Reset to recover.
  NVIC_SystemReset();
}

void NRF52Board::configureVoltageWake(uint8_t ain_channel, uint8_t refsel) {
  // LPCOMP is not managed by SoftDevice - direct register access required
  // Halt and disable before reconfiguration
  NRF_LPCOMP->TASKS_STOP = 1;
  NRF_LPCOMP->ENABLE = LPCOMP_ENABLE_ENABLE_Disabled;

  // Select analog input (AIN0-7 maps to PSEL 0-7)
  NRF_LPCOMP->PSEL = ((uint32_t)ain_channel << LPCOMP_PSEL_PSEL_Pos) & LPCOMP_PSEL_PSEL_Msk;

  // Reference: REFSEL (0-6=1/8..7/8, 7=ARef, 8-15=1/16..15/16)
  NRF_LPCOMP->REFSEL = ((uint32_t)refsel << LPCOMP_REFSEL_REFSEL_Pos) & LPCOMP_REFSEL_REFSEL_Msk;

  // Detect UP events (voltage rises above threshold for battery recovery)
  NRF_LPCOMP->ANADETECT = LPCOMP_ANADETECT_ANADETECT_Up;

  // Enable 50mV hysteresis for noise immunity
  NRF_LPCOMP->HYST = LPCOMP_HYST_HYST_Hyst50mV;

  // Clear stale events/interrupts before enabling wake
  NRF_LPCOMP->EVENTS_READY = 0;
  NRF_LPCOMP->EVENTS_DOWN = 0;
  NRF_LPCOMP->EVENTS_UP = 0;
  NRF_LPCOMP->EVENTS_CROSS = 0;

  NRF_LPCOMP->INTENCLR = 0xFFFFFFFF;
  NRF_LPCOMP->INTENSET = LPCOMP_INTENSET_UP_Msk;

  // Enable LPCOMP
  NRF_LPCOMP->ENABLE = LPCOMP_ENABLE_ENABLE_Enabled;
  NRF_LPCOMP->TASKS_START = 1;

  // Wait for comparator to settle before entering SYSTEMOFF
  for (uint8_t i = 0; i < 20 && !NRF_LPCOMP->EVENTS_READY; i++) {
    delayMicroseconds(50);
  }

  if (refsel == 7) {
    MESH_DEBUG_PRINTLN("PWRMGT: LPCOMP wake configured (AIN%d, ref=ARef)", ain_channel);
  } else if (refsel <= 6) {
    MESH_DEBUG_PRINTLN("PWRMGT: LPCOMP wake configured (AIN%d, ref=%d/8 VDD)",
      ain_channel, refsel + 1);
  } else {
    uint8_t ref_num = (uint8_t)((refsel - 8) * 2 + 1);
    MESH_DEBUG_PRINTLN("PWRMGT: LPCOMP wake configured (AIN%d, ref=%d/16 VDD)",
      ain_channel, ref_num);
  }

  // Configure VBUS (USB power) wake alongside LPCOMP. Behaviour unchanged --
  // this is the same block, extracted so a board can arm USB wake on its own.
  configureUsbWake();
}

// Arm USB-attach wake from SYSTEMOFF. Exiting SYSTEMOFF is a reset, so plugging
// in restarts the node and the new boot reports RESETREAS accordingly.
void NRF52Board::configureUsbWake() {
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);
  if (sd_enabled) {
    sd_power_usbdetected_enable(1);
  } else {
    NRF_POWER->EVENTS_USBDETECTED = 0;
    NRF_POWER->INTENSET = POWER_INTENSET_USBDETECTED_Msk;
  }

  MESH_DEBUG_PRINTLN("PWRMGT: VBUS wake configured");
}
#endif

void NRF52BoardDCDC::begin() {
  NRF52Board::begin();

  // Enable DC/DC converter for improved power efficiency
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);
  if (sd_enabled) {
    sd_power_dcdc_mode_set(NRF_POWER_DCDC_ENABLE);
  } else {
    NRF_POWER->DCDCEN = 1;
  }
}

bool NRF52Board::isExternalPowered() {
  // Check if SoftDevice is enabled before using its API
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);

  if (sd_enabled) {
    uint32_t usb_status;
    sd_power_usbregstatus_get(&usb_status);
    return (usb_status & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
  } else {
    return (NRF_POWER->USBREGSTATUS & POWER_USBREGSTATUS_VBUSDETECT_Msk) != 0;
  }
}

void NRF52Board::sleep(uint32_t secs) {
  feedWatchdog();  // #257: refresh at sleep entry; only a truly stuck (no-wake) sleep can then trip the WDT

  // Clear FPU interrupt flags to avoid insomnia
  // see errata 87 for details https://docs.nordicsemi.com/bundle/errata_nRF52840_Rev3/page/ERR/nRF52840/Rev3/latest/anomaly_840_87.html
  #if (__FPU_USED == 1)
  __set_FPSCR(__get_FPSCR() & ~(0x0000009F)); 
  (void) __get_FPSCR();
  NVIC_ClearPendingIRQ(FPU_IRQn);
  #endif

  // On nRF52, we use event-driven sleep instead of timed sleep
  // The 'secs' parameter is ignored - we wake on any interrupt
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);

  if (sd_enabled) {
    // first call processes pending softdevice events, second call sleeps.
    sd_app_evt_wait();
    sd_app_evt_wait();
  } else {
    // softdevice is disabled, use raw WFE
    __SEV();
    __WFE();
    __WFE();
  }
}

// Temperature from NRF52 MCU
float NRF52Board::getMCUTemperature() {
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);
  if (sd_enabled) {
    uint32_t err_code;
    int32_t temp;
    err_code = sd_temp_get(&temp);
    if (err_code == NRF_SUCCESS) {
      return (float)temp * 0.25f;
    } else {
      return NAN;
    }
  } else {
    NRF_TEMP->TASKS_START = 1; // Start temperature measurement

    long startTime = millis();
    while (NRF_TEMP->EVENTS_DATARDY == 0) { // Wait for completion. Should complete in 50us
      if(millis() - startTime > 5) {  // To wait 5ms just in case
        NRF_TEMP->TASKS_STOP = 1;
        return NAN;
      }
    }
  }

  NRF_TEMP->EVENTS_DATARDY = 0; // Clear event flag

  int32_t temp = NRF_TEMP->TEMP; // In 0.25 *C units
  NRF_TEMP->TASKS_STOP = 1;

  return temp * 0.25f; // Convert to *C
}

void NRF52Board::shutdownPeripherals() {
  // Power off the display if any
#ifdef DISPLAY_CLASS
  if (display.isOn()) {
    display.turnOff();
  }
#endif
  // Prep LoRa radio for power down
  #ifdef P_LORA_RESET
    digitalWrite(P_LORA_RESET, HIGH);  // preload OUT latch so pinMode can't glitch NRESET low
    pinMode(P_LORA_RESET, OUTPUT);
    digitalWrite(P_LORA_RESET, LOW);   // deliberate hardware reset (datasheet: >=100us)
    delayMicroseconds(200);
    digitalWrite(P_LORA_RESET, HIGH);
  #endif
  #if defined(P_LORA_SCLK) && defined(P_LORA_MISO) && defined(P_LORA_MOSI)
    SPI.setPins(P_LORA_MISO, P_LORA_SCLK, P_LORA_MOSI);
    SPI.begin(); // SPI may not be started on some shutdown paths, need it to shut down radio
  #endif
  #ifdef P_LORA_BUSY
    pinMode(P_LORA_BUSY, INPUT);
    uint32_t started_at = millis();
    while (digitalRead(P_LORA_BUSY) && millis() - started_at < 10) {} //wait for radio to be ready
  #endif
  #ifdef P_LORA_NSS
    pinMode(P_LORA_NSS, OUTPUT);
    digitalWrite(P_LORA_NSS, HIGH);
  #endif
  // Power off LoRa
  radio_driver.powerOff();

  // Keep LoRa inactive during deepsleep
  #ifdef P_LORA_NSS
    digitalWrite(P_LORA_NSS, HIGH);
  #endif

  // Power off GPS if any
  if(sensors.getLocationProvider() != NULL) {
    sensors.getLocationProvider()->stop();
  }

  // Flush serial buffers
  Serial.flush();
  delay(100);
}

void NRF52Board::powerOff() {
  releaseStatusLed();   // #2874: off PWM, dark, before the pins freeze for SYSTEM_OFF
  shutdownPeripherals();

  // Enter SYSTEMOFF
  uint8_t sd_enabled = 0;
  sd_softdevice_is_enabled(&sd_enabled);
  if (sd_enabled) { // SoftDevice is enabled
    sd_power_system_off();
  } else { // SoftDevice is not enable
    NRF_POWER->SYSTEMOFF = POWER_SYSTEMOFF_SYSTEMOFF_Enter;
  }
}

bool NRF52Board::getBootloaderVersion(char* out, size_t max_len) {
    static const char BOOTLOADER_MARKER[] = "UF2 Bootloader ";
    const uint8_t* flash = (const uint8_t*)0x000FB000; // earliest known info.txt location is 0xFB90B, latest is 0xFCC4B

    for (uint32_t i = 0; i < 0x3000 - (sizeof(BOOTLOADER_MARKER) - 1); i++) {
        if (memcmp(&flash[i], BOOTLOADER_MARKER, sizeof(BOOTLOADER_MARKER) - 1) == 0) {
            const char* ver = (const char*)&flash[i + sizeof(BOOTLOADER_MARKER) - 1];
            size_t len = 0;
            while (len < max_len - 1 && ver[len] != '\0' && ver[len] != ' ' && ver[len] != '\n' && ver[len] != '\r') {
                out[len] = ver[len];
                len++;
            }
            out[len] = '\0';
            return len > 0; // bootloader string is non-empty
        }
    }
    return false;
}

bool NRF52Board::startOTAUpdate(const char *id, char reply[]) {
  // Config the peripheral connection with maximum bandwidth
  // more SRAM required by SoftDevice
  // Note: All config***() function must be called before begin()
  Bluefruit.configPrphBandwidth(BANDWIDTH_MAX);
  Bluefruit.configPrphConn(92, BLE_GAP_EVENT_LENGTH_MIN, 16, 16);

  if (!Bluefruit.begin(1, 0)) return false;

  // Set max power. Accepted values are: -40, -30, -20, -16, -12, -8, -4, 0, 4
  Bluefruit.setTxPower(4);
  // Set the BLE device name
  Bluefruit.setName(ota_name);

  Bluefruit.Periph.setConnectCallback(connect_callback);
  Bluefruit.Periph.setDisconnectCallback(disconnect_callback);

  // To be consistent OTA DFU should be added first if it exists
  bledfu.begin();

  // Set up and start advertising
  // Advertising packet
  Bluefruit.Advertising.addFlags(BLE_GAP_ADV_FLAGS_LE_ONLY_GENERAL_DISC_MODE);
  Bluefruit.Advertising.addTxPower();
  Bluefruit.Advertising.addName();

  /* Start Advertising
    - Enable auto advertising if disconnected
    - Interval:  fast mode = 20 ms, slow mode = 152.5 ms
    - Timeout for fast mode is 30 seconds
    - Start(timeout) with timeout = 0 will advertise forever (until connected)

    For recommended advertising interval
    https://developer.apple.com/library/content/qa/qa1931/_index.html
  */
  Bluefruit.Advertising.restartOnDisconnect(true);
  Bluefruit.Advertising.setInterval(32, 244); // in unit of 0.625 ms
  Bluefruit.Advertising.setFastTimeout(30);   // number of seconds in fast mode
  Bluefruit.Advertising.start(0);             // 0 = Don't stop advertising after n seconds

  uint8_t mac_addr[6];
  memset(mac_addr, 0, sizeof(mac_addr));
  Bluefruit.getAddr(mac_addr);
  sprintf(reply, "OK - mac: %02X:%02X:%02X:%02X:%02X:%02X", mac_addr[5], mac_addr[4], mac_addr[3],
          mac_addr[2], mac_addr[1], mac_addr[0]);

  return true;
}
#endif
