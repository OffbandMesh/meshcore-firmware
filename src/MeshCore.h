#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>   // snprintf in getPartitionTableState's default (#2297)
#include <math.h>

#define MAX_HASH_SIZE        8
#define PUB_KEY_SIZE        32
#define PRV_KEY_SIZE        64
#define SEED_SIZE           32
#define SIGNATURE_SIZE      64
#define MAX_ADVERT_DATA_SIZE  32
#define CIPHER_KEY_SIZE     16
#define CIPHER_BLOCK_SIZE   16

// V1
#define CIPHER_MAC_SIZE      2
#define PATH_HASH_SIZE       1

#define MAX_PACKET_PAYLOAD  184
#define MAX_GROUP_DATA_LENGTH  (MAX_PACKET_PAYLOAD - CIPHER_BLOCK_SIZE - 3)
#define MAX_PATH_SIZE        64
#define MAX_TRANS_UNIT      255

#include "MeshLog.h"
#include "helpers/LedEnable.h"   // #2074: what a board may report about its LED

// MESH_DEBUG_PRINTLN is now fully RUNTIME (#411). It routes into the serial-capture
// sink, which captures to the ring AND mirrors to the live serial console wherever
// the console is not the framed protocol line -- all gated by the client-settable
// caplog enable + level (`caplog start [level]`). The old compile-time MESH_DEBUG
// serial print is RETIRED: turn debug on at runtime from the client, no rebuild.
// The g_meshLogEnabled guard keeps a disabled node at a single flag test (the
// arguments are not evaluated), so this is free when debug is off.
#if ARDUINO
  #include <Arduino.h>
#endif
#define MESH_DEBUG_PRINTLN(F, ...) do { \
    if (g_meshLogEnabled) mesh_log_line(MLOG_DEBUG, "DEBUG: " F "\n", ##__VA_ARGS__); \
  } while (0)
// MESH_DEBUG_PRINT (partial fragments) is niche and not line-oriented, so it stays
// compile-gated on MESH_DEBUG -- dev builds only.
#if MESH_DEBUG && ARDUINO
  #define MESH_DEBUG_PRINT(F, ...) Serial.printf("DEBUG: " F, ##__VA_ARGS__)
#else
  #define MESH_DEBUG_PRINT(...) {}
#endif

#if BRIDGE_DEBUG && ARDUINO
#define BRIDGE_DEBUG_PRINTLN(F, ...) Serial.printf("%s BRIDGE: " F, getLogDateTime(), ##__VA_ARGS__)
#else
#define BRIDGE_DEBUG_PRINTLN(...) {}
#endif

namespace mesh {

#define  BD_STARTUP_NORMAL     0  // getStartupReason() codes
#define  BD_STARTUP_RX_PACKET  1

// Epic E (#64) / E1 #65: SafetyEventType codes for the persistent
// on-device safety/diagnostic event log. Boards that implement the
// persistent log (currently ESP32Board) accept these codes via
// MainBoard::appendSafetyEvent(). Cross-board API: values are stable.
enum SafetyEventType : uint8_t {
  EVT_NONE             = 0,  // empty slot marker; never appended directly
  EVT_BOOT_INC         = 1,  // boot counter incremented at beginBootSafety
  EVT_BOOT_THRESHOLD   = 2,  // counter exceeded threshold (rollback failed/rejected)
  EVT_BOOT_ROLLBACK    = 3,  // app-level rollback succeeded, about to restart
  EVT_BOOT_PENDING     = 4,  // running partition is PENDING_VERIFY (post-OTA)
  EVT_BOOT_VALID       = 5,  // markBootValid succeeded
  EVT_BOOT_VALID_FAIL  = 6,  // markBootValid failed (esp_ota_mark error)
  EVT_OTA_START        = 7,  // OTA upload first chunk observed
  EVT_OTA_PROGRESS     = 8,  // OTA upload progress milestone
  EVT_OTA_RESTART      = 9,  // OTA-triggered reset about to fire (or just fired)
  EVT_NVS_FAIL         = 10, // nvs_open or commit failed in safety codepath
  EVT_REMOTE_CMD_ACCEPTED = 11, // MQTT remote command accepted (auth+rate-limit passed); issue #86
  EVT_REMOTE_CMD_REJECTED = 12, // MQTT remote command rejected (auth fail, rate limit, etc.); issue #86
  // Prefs migration (#627/#631). These MUST go to the persistent safety log, not
  // to MESH_DEBUG_PRINTLN: the migration runs inside loadPrefs(), i.e. BEFORE the
  // caplog enable is known, so a debug line there is unconditionally discarded on
  // a fresh boot. A one-shot, irreversible-looking data migration that leaves no
  // record is exactly the silent failure this log exists to prevent.
  EVT_PREFS_MIGRATED      = 13, // legacy record migrated to /prefs.json (detail: layout+len)
  EVT_PREFS_REFUSED       = 14, // layout undetermined -- FAIL CLOSED, booted on defaults
  EVT_PREFS_SAVE_FAIL     = 15, // migration read OK but /prefs.json write failed; will retry next boot
};

// #1083: one timeout for every role's startWatchdog() call. An env with a
// proven long blocking path in loop() raises it with -D WDT_TIMEOUT_SECS=n;
// nothing is excluded by platform.
#ifndef WDT_TIMEOUT_SECS
  #define WDT_TIMEOUT_SECS 30
#endif

// Bench-only self-hang, so the runtime watchdog can be proven on roles that
// have no console verb -- a companion talks to the app, not to a CLI, so
// `wdt hang` (#1159) never reaches it. Compiled only when the env defines
// WDT_TEST_HANG_AFTER_MS; a release image carries none of this. Each role's
// loop() calls wdtTestHangTick() right after board.feedWatchdog(), so the hang
// starts from a fed state and the trip lands at the full timeout.
inline bool wdtTestHangDue(uint32_t now_ms) {
#if defined(WDT_TEST_HANG_AFTER_MS)
  return now_ms >= (uint32_t)(WDT_TEST_HANG_AFTER_MS);
#else
  (void)now_ms;
  return false;
#endif
}

inline void wdtTestHangTick() {
#if defined(WDT_TEST_HANG_AFTER_MS) && ARDUINO
  if (wdtTestHangDue(millis())) {
    // Straight to the console: nothing prints `reply` for us, and we do not return.
    Serial.printf("wdt: self-hang at %lu ms (WDT_TEST_HANG_AFTER_MS) -- expect a TASK_WDT reset in %u s\n",
                  (unsigned long)millis(), (unsigned)WDT_TIMEOUT_SECS);
    Serial.flush();
    for (;;) { }
  }
#endif
}

class MainBoard {
public:
  virtual uint16_t getBattMilliVolts() = 0;
  virtual float getMCUTemperature() { return NAN; }
  virtual bool setAdcMultiplier(float multiplier) { return false; };
  virtual float getAdcMultiplier() const { return 0.0f; }
  virtual const char* getManufacturerName() const = 0;
  virtual void onBeforeTransmit() { }
  virtual void onAfterTransmit() { }
  virtual void reboot() = 0;
  virtual void powerOff() { /* no op */ }
  // Called by example setup() functions to signal that boot is complete.
  // Boards may override to stop a boot-indicator LED sequence or similar.
  // Default no-op: boards that don't care need not implement anything.
  virtual void onBootComplete() { /* no op */ }
  virtual uint32_t getIRQGpio() { return -1; } // not supported. Returns DIO1 (SX1262) and DIO0 (SX127x)
  virtual void sleep(uint32_t secs)  { /* no op */ }
  virtual uint32_t getGpio() { return 0; }
  virtual void setGpio(uint32_t values) {}
  virtual uint8_t getStartupReason() const = 0;
  virtual bool getBootloaderVersion(char* version, size_t max_len) { return false; }
  virtual bool startOTAUpdate(const char* id, char reply[]) { return false; }   // not supported (AP-mode OTA)

  // STA-mode OTA: uses existing connected WiFi instead of starting an AP.
  // Requires caller to have brought WiFi up (e.g., via persistent-mode admin command).
  // password is used for HTTP Basic Auth on the /update endpoint.
  virtual bool startOTAUpdateOverSTA(const char* id, const char* password, char reply[]) { return false; }
  // Stop any running OTA server (AP-mode or STA-mode). No-op if not running.
  virtual void stopOTAUpdate() { /* no-op */ }
  // Query OTA running state; fills buf with human-readable status. Returns true if running.
  virtual bool getOTAStatus(char* buf, size_t buflen) {
    if (buf && buflen > 0) buf[0] = 0;
    return false;
  }

  // Power management interface (boards with power management override these)
  virtual bool isExternalPowered() { return false; }
  // #2731: the charger has external power and charging enabled, but has stayed
  // idle (not charging, not done) for a sustained time: a battery it can't charge.
  // Boards that can't tell answer false.
  virtual bool isChargeBlocked() { return false; }
  virtual uint16_t getBootVoltage() { return 0; }
  virtual uint32_t getResetReason() const { return 0; }
  virtual const char* getResetReasonString(uint32_t reason) { return "Not available"; }
  virtual uint8_t getShutdownReason() const { return 0; }
  virtual const char* getShutdownReasonString(uint8_t reason) { return "Not available"; }

  // #2312: the fitted cell's capacity, for a board with a fuel gauge that
  // needs it. getStockBatteryCapacity() is the cell the board ships with, in
  // mAh; 0 means the board takes no capacity, so the setting is hidden and
  // never applied. setBatteryCapacity() returns true once the gauge holds
  // `mah`, whether it was written now or already held it.
  virtual uint16_t getStockBatteryCapacity() const { return 0; }
  virtual bool setBatteryCapacity(uint16_t mah) { (void)mah; return false; }
  // #2313: a fuel gauge's own state of charge, 0-100, or -1 when the board has
  // none or its reading isn't usable. The device's screens then fall back to
  // their voltage curve. The companion protocol still carries millivolts only.
  virtual int getBattPercent() { return -1; }

  // Runtime watchdog (#446 / mirrors nRF52 #257). startWatchdog() once after
  // begin(); feedWatchdog() from the MAIN LOOP each iteration, so a hung loop
  // trips it -> auto-reset. Default no-op; boards with a runtime watchdog
  // (nRF52, ESP32) override these.
  virtual void startWatchdog(uint32_t timeout_secs) { (void)timeout_secs; }
  virtual void feedWatchdog() { }
  // #1159: what the board actually did, for the `wdt` console verb. A build
  // flag can say a watchdog is configured; only the board knows whether
  // startWatchdog() succeeded. Boards without one report false.
  virtual bool isWatchdogArmed() const { return false; }

  // External LoRa FEM LNA control (boards with a controllable FEM override these).
  // Default: not supported (boards without an external FEM, or without a controllable LNA path).
  virtual bool setLoRaFemLnaEnabled(bool enable) { return false; }
  virtual bool canControlLoRaFemLna() const { return false; }
  virtual bool isLoRaFemLnaEnabled() const { return false; }

protected:
  // #2074: one home for the enable flag, so the base classes that gate their own transmit
  // hooks do not each keep a private copy that can drift from what isLedEnabled() reports.
  //
  // A board that CANNOT control its LED never writes this -- the default setLedEnabled()
  // below returns false without touching it -- so isLedEnabled() keeps answering true,
  // which is the truth: the LED is behaving normally. That matters because a caller that
  // discards the return value would otherwise record a setting nothing applied and then
  // report the LED as off while it is visibly lit.
  bool _led_enabled = true;

public:
  // Status/traffic indicator LED control (boards with a controllable LED override these).
  // Default: not supported. #542.
  //
  // #2074, for anyone overriding these: "off" is NOT `digitalWrite(pin, LOW)`. The three
  // shapes in this tree disagree on what dark means -- ESP32Board's GPIO branch is
  // active-high, STM32Board and TBeamBoard are active-LOW ("invert pin for SX1276"), and
  // ESP32Board's neopixel branch needs a zero-pixel write. Drive dark with the SAME action
  // your onAfterTransmit() already uses, so the two can never disagree.
  virtual bool setLedEnabled(bool /*on*/) { return false; }
  virtual bool canControlLed() const { return false; }
  // Gated on the capability, not on the request: a board that cannot control its LED reports
  // it ENABLED whatever was asked, because the LED is behaving normally. "Not controllable"
  // is not "off". Rule and reasoning in helpers/LedEnable.h, host-tested there.
  virtual bool isLedEnabled() const {
    return offband::ledEnabledReport(canControlLed(), _led_enabled);
  }

  // D9 / issue #63: app-level boot rollback safety. Boards with ESP-IDF
  // rollback APIs override these. Default no-op for non-ESP32 boards.
  // beginBootSafety()    - call EARLY in setup(); increments NVS boot counter
  //                        and rolls back to the other partition if threshold
  //                        is exceeded. Also detects PENDING_VERIFY state so
  //                        the app knows whether the bootloader is waiting on
  //                        a markBootValid() call.
  // markBootValid()      - call from loop() after a healthy uptime window;
  //                        resets the counter and (if pending) confirms the
  //                        partition so the bootloader stops considering rollback.
  // isBootValidationPending() - true if the bootloader has us in PENDING_VERIFY.
  virtual void beginBootSafety() { /* no-op */ }
  virtual void markBootValid() { /* no-op */ }
  virtual bool isBootValidationPending() const { return false; }

  // Epic E (#64) / E1 #65: persistent on-device safety/diagnostic logging.
  // Fixes an error-visibility defect found during D7 (#61) test:
  // D9 SAFETY and OTA events were emitted only via Serial.println, lost if no
  // monitor attached or if monitor dropped on USB re-enumeration. These getters
  // expose the NVS-backed event ring buffer + current snapshot. Default no-op
  // on boards without persistent storage; ESP32 overrides format real data.
  // Each getter writes a NUL-terminated human-readable string into buf, truncating
  // (with "..." marker) if buflen is exceeded.
  virtual void getSafetyLog(char* buf, size_t buflen) {
    if (buf && buflen > 0) buf[0] = 0;
  }
  virtual void getSafetyState(char* buf, size_t buflen) {
    if (buf && buflen > 0) buf[0] = 0;
  }

  // Epic E / E3 #67: append an event to the persistent log. Type is a
  // SafetyEventType value; detail is a free-form NUL-terminated string
  // (truncated to ~27 chars by the implementation). Best-effort: callers
  // do not need to check return because logging failure must never bring
  // down the calling path. Default no-op for boards without persistent
  // storage.
  virtual void appendSafetyEvent(uint8_t type, const char* detail) {
    (void)type; (void)detail;
  }

  // Epic E / E8 #72: dump per-partition state for OTA diagnostic visibility.
  // Driver: E7 (#71) needed full otadata visibility (state of BOTH OTA
  // partitions, not just the running one) to resolve why a post-OTA boot
  // didn't show PENDING_VERIFY despite both compile units having rollback
  // support. Default no-op for boards without partition support.
  virtual void getPartitionsInfo(char* buf, size_t buflen) {
    if (buf && buflen > 0) buf[0] = 0;
  }

  // #2297: whether the running partition table is the one this build was made
  // for. Only the 4 MB ESP32 boards set an expectation (offband_4MB.csv); every
  // other board answers that it has none.
  virtual void getPartitionTableState(char* buf, size_t buflen) {
    if (buf && buflen > 0) snprintf(buf, buflen, "table: not available on this board");
  }

  // Epic E / E10 #74: dump the N newest safety events, newest-first.
  // Pairs with getSafetyLog (oldest-first). Used when the buffer-size budget
  // forces us to choose: the OLDEST events are forensic history (already
  // observed); the NEWEST events are the diagnostic for the current boot.
  // Default no-op for boards without persistent storage.
  virtual void getSafetyLogTail(char* buf, size_t buflen, uint8_t max_events) {
    if (buf && buflen > 0) buf[0] = 0;
    (void)max_events;
  }
};

/**
 * An abstraction of the device's Realtime Clock.
*/
class RTCClock {
  uint32_t last_unique;
protected:
  RTCClock() { last_unique = 0; }

public:
  /**
   * \returns  the current time. in UNIX epoch seconds.
  */
  virtual uint32_t getCurrentTime() = 0;

  /**
   * \param time  current time in UNIX epoch seconds.
  */
  virtual void setCurrentTime(uint32_t time) = 0;

  /**
   * override in classes that need to periodically update internal state
   */
  virtual void tick() { /* no op */}

  uint32_t getCurrentTimeUnique() {
    uint32_t t = getCurrentTime();
    if (t <= last_unique) {
      return ++last_unique;
    }
    return last_unique = t;
  }
};

}
