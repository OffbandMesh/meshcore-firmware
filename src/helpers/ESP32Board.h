#pragma once

#include <MeshCore.h>
#include <Arduino.h>
#include "../SafeBoot.h"   // #2310: getResetReason() names the reset behind a SafeBoot hold

#ifndef USER_BTN_PRESSED
#define USER_BTN_PRESSED LOW
#endif

#if defined(ESP_PLATFORM)

#include <rom/rtc.h>
#include <sys/time.h>
#include <Wire.h>
#include "soc/rtc.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp32/WdtIdleMask.h"
#include <driver/rtc_io.h>

class ESP32Board : public mesh::MainBoard {
protected:
  uint8_t startup_reason;
  bool inhibit_sleep = false;
  bool _wdt_started = false;   // #446: runtime task watchdog armed
  static inline portMUX_TYPE sleepMux = portMUX_INITIALIZER_UNLOCKED;

public:
  void begin() {
    // for future use, sub-classes SHOULD call this from their begin()
    startup_reason = BD_STARTUP_NORMAL;    

  #ifdef ESP32_CPU_FREQ
    setCpuFrequencyMhz(ESP32_CPU_FREQ);
  #endif

  #ifdef PIN_VBAT_READ
    // battery read support
    pinMode(PIN_VBAT_READ, INPUT);
   #if ESP_ARDUINO_VERSION_MAJOR < 3
    // adcAttachPin() was REMOVED in Arduino-ESP32 3.x and does not exist in that
    // core at all. It was needed on the 2.x core that [esp32_base] pinned until
    // #2302 moved every ESP32 env to pioarduino 55.03.311 (core 3.3.11). On 3.x
    // the symbol is absent and analogRead()/analogReadMilliVolts() bind the pin
    // themselves, so the call is both unavailable and unnecessary. The guard is
    // kept so the code still builds on a 2.x core.
    //
    // This stayed latent because no C6 variant defined PIN_VBAT_READ: xiao_c6,
    // lilygo_tlora_c6, m5stack_unit_c6l and meshsmith_photon_esp32c6 all lack a
    // battery divider. heltec_rcc6 is the first C6 board here that has one, and
    // it failed to compile on this line (#806).
    //
    // Guard on the core version, not the chip -- the split is the core, and any
    // future variant on the newer platform hits this regardless of which SoC.
    adcAttachPin(PIN_VBAT_READ);
   #endif
  #endif

  #ifdef P_LORA_TX_LED
    pinMode(P_LORA_TX_LED, OUTPUT);
    digitalWrite(P_LORA_TX_LED, LOW);
  #endif

  #if defined(PIN_BOARD_SDA) && defined(PIN_BOARD_SCL)
   #if PIN_BOARD_SDA >= 0 && PIN_BOARD_SCL >= 0
    Wire.begin(PIN_BOARD_SDA, PIN_BOARD_SCL);
   #endif
  #else
    Wire.begin();
  #endif    
  }

  // Temperature from ESP32 MCU
  float getMCUTemperature() override {
    uint32_t raw = 0;

    // To get and average the temperature so it is more accurate, especially in low temperature
    for (int i = 0; i < 4; i++) {
      raw += temperatureRead();
    }

    return raw / 4;
  }

  virtual void powerOff() override;
  void enterDeepSleep(uint32_t secs);

  uint32_t getIRQGpio() override {
#ifdef P_LORA_DIO_1
    return P_LORA_DIO_1; // default for SX1262
#else
    // #1927: an ESP-NOW board meshes over WiFi and has no LoRa radio, so its
    // variant defines no P_LORA_* pins. MeshCore's base class already has the
    // answer for that case -- `return -1; // not supported` -- and this override
    // discarded it, so every ESP-NOW env failed to compile from 2026-02-13.
    return -1;
#endif
  }

  // #446: runtime watchdog via the ESP-IDF Task WDT. startWatchdog() once after
  // begin(); feedWatchdog() from the MAIN LOOP each iteration, so a hung loop
  // trips it -> panic-reset (esp_reset_reason() == ESP_RST_TASK_WDT next boot).
  // The Arduino core pre-inits the TWDT (panic on) but only watches the idle
  // task(s); we (re)apply our timeout and subscribe the loop task.
  void startWatchdog(uint32_t timeout_secs) override {
    // #2297: start the old-partition-table watch here, not in begin(). Every role
    // calls startWatchdog() from setup() (check_wdt_guard.py enforces it), while
    // board subclasses don't all call ESP32Board::begin(). It runs once.
    armOldTableWatch();
    if (_wdt_started) return;
    esp_err_t err;
#if ESP_IDF_VERSION_MAJOR >= 5
    // #2480: every core's idle task except the loop's own. "Every core" starved IDLE1
    // under the loop task and reset healthy dual-core boards. Single-core is unchanged.
    esp_task_wdt_config_t cfg = {};
    cfg.timeout_ms     = timeout_secs * 1000;
    // The loop task's pinned core (startWatchdog() runs from setup(), in the loop task);
    // tskNO_AFFINITY becomes -1, "not pinned".
    const BaseType_t loop_affinity = xTaskGetCoreID(NULL);
    const int loop_core = (loop_affinity == tskNO_AFFINITY) ? -1 : (int)loop_affinity;
    cfg.idle_core_mask = offband::esp32::wdtIdleCoreMask(portNUM_PROCESSORS, loop_core);
    cfg.trigger_panic  = true;                            // reset on timeout
    err = esp_task_wdt_init(&cfg);
    if (err == ESP_ERR_INVALID_STATE) {
      err = esp_task_wdt_reconfigure(&cfg);   // already inited by the Arduino core
    }
#else
    // IDF 4.x: init-or-update. When the TWDT is already initialized this updates
    // the timeout + panic config in place (per esp_task_wdt.h).
    err = esp_task_wdt_init(timeout_secs, true);
#endif
    // Degrade gracefully: if configuration failed (e.g. ESP_ERR_NO_MEM), leave the
    // watchdog DISARMED rather than falsely reporting it armed. Not ESP_ERROR_CHECK()
    // -- that aborts on error, which would turn a reliability primitive into a crash.
    if (err != ESP_OK) {
      MESH_DEBUG_PRINTLN("WDT: init failed (err=%d); NOT armed", (int)err);
      return;
    }
    // Subscribe the current (main loop) task. ESP_ERR_INVALID_ARG == already
    // subscribed by the Arduino core, which is fine; any other error is a failure.
    err = esp_task_wdt_add(NULL);
    if (err != ESP_OK && err != ESP_ERR_INVALID_ARG) {
      MESH_DEBUG_PRINTLN("WDT: loop-task subscribe failed (err=%d); NOT armed", (int)err);
      return;
    }
    _wdt_started = true;
  }

  void feedWatchdog() override {
    if (_wdt_started) esp_task_wdt_reset();
  }

  bool isWatchdogArmed() const override { return _wdt_started; }   // #1159

  void sleep(uint32_t secs) override {
    // #446: feed on the way into (light) sleep so a long sleep window is not
    // mistaken for a hung loop.
    if (_wdt_started) esp_task_wdt_reset();
    // Skip if not allow to sleep
    if (inhibit_sleep) {
      delay(1); // Give MCU to OTA to run
      return;
    }

#ifndef P_LORA_DIO_1
    // #1927: this board has no LoRa radio, so there is no IRQ pin to wake on and
    // everything below would be configuring an invalid GPIO. It sleeps on the
    // timer alone; with no timer either, nothing would wake it, so it yields.
    //
    // Compile-time rather than a check on getIRQGpio()'s -1, because that method
    // is virtual: the comparison would not fold on a board that HAS a radio, and
    // this function's generated code must stay exactly as it was there. Measured
    // on Heltec_v3_repeater -- ESP32Board.cpp.o is byte-identical with this form
    // and differs with the runtime one.
    if (secs == 0) { delay(1); return; }
    esp_sleep_enable_timer_wakeup(secs * 1000000ULL);
    esp_light_sleep_start();
    return;
#endif

    // Set GPIO wakeup
    gpio_num_t wakeupPin = (gpio_num_t)getIRQGpio();

    // Configure timer wakeup
    if (secs > 0) {
      esp_sleep_enable_timer_wakeup(secs * 1000000ULL); // Wake up periodically to do scheduled jobs
    }

    // Disable CPU interrupt servicing
    portENTER_CRITICAL(&sleepMux);

    // Skip sleep if there is a LoRa packet
    if (gpio_get_level(wakeupPin) == HIGH) {
      portEXIT_CRITICAL(&sleepMux);
      delay(1);
      return;
    }

    // Configure GPIO wakeup
    esp_sleep_enable_gpio_wakeup();
    gpio_wakeup_enable((gpio_num_t)wakeupPin, GPIO_INTR_HIGH_LEVEL); // Wake up when receiving a LoRa packet

    // MCU enters light sleep
    esp_light_sleep_start();

    // Avoid ISR flood during wakeup due to HIGH LEVEL interrupt
    gpio_wakeup_disable(wakeupPin);
    gpio_set_intr_type(wakeupPin, GPIO_INTR_POSEDGE);

    // Enable CPU interrupt servicing
    portEXIT_CRITICAL(&sleepMux);
  }

  uint8_t getStartupReason() const override { return startup_reason; }

// #2074: the TX LED becomes user-controllable. `ledDark()` is the single off-action for this
// board shape, and BOTH onAfterTransmit() and setLedEnabled(false) go through it -- so the
// "off" a user asks for is byte-identical to the "off" the transmit hook already performs,
// and the two cannot drift. Note the two branches below disagree on what dark IS, which is
// exactly why this is a function and not a hardcoded LOW.
#if defined(P_LORA_TX_LED)
  bool canControlLed() const override { return true; }
  bool setLedEnabled(bool on) override {
    _led_enabled = on;
    // #2075: deliberately does NOT darken here, and that is load-bearing for the ~34 board
    // classes that override onBeforeTransmit() and inherit this setter. A TX LED is only lit
    // DURING a transmit, so suppressing the on-write is enough -- the class's own
    // onAfterTransmit() darkens it microseconds later with ITS own polarity. Darkening from
    // here would have to pick a level, and the level is not the same on all of them: HIGH-on,
    // LOW-on, LED_STATE_ON, a neopixel and an I2C expander all appear in that set. A
    // hardcoded LOW here would LIGHT the active-low boards.
    return true;
  }
  void onBeforeTransmit() override {
    if (_led_enabled) digitalWrite(P_LORA_TX_LED, HIGH);   // turn TX LED on
  }
  void onAfterTransmit() override {
    ledDark();
  }
#elif defined(P_LORA_TX_NEOPIXEL_LED)
  #define NEOPIXEL_BRIGHTNESS    64  // white brightness (max 255)

  bool canControlLed() const override { return true; }
  bool setLedEnabled(bool on) override {
    _led_enabled = on;
    if (!on) ledDark();
    return true;
  }
  void onBeforeTransmit() override {
    // turn TX neopixel on (White)
    if (_led_enabled) neopixelWrite(P_LORA_TX_NEOPIXEL_LED, NEOPIXEL_BRIGHTNESS, NEOPIXEL_BRIGHTNESS, NEOPIXEL_BRIGHTNESS);
  }
  void onAfterTransmit() override {
    ledDark();
  }
#endif

// #2074: a THIRD case on ESP32 -- boards whose only LED is PIN_STATUS_LED, with no TX LED
// and no neopixel. Those (xiao_s3, xiao_s3_wio) have their status LED written by the UI, not
// by any board class, so this reports the capability and holds the flag while
// ui-new/UITask.cpp honors it. Without this they would be the only boards with an LED and no
// way to switch it off, which is not a hardware limit -- just a gap.
#if !defined(P_LORA_TX_LED) && !defined(P_LORA_TX_NEOPIXEL_LED) && defined(PIN_STATUS_LED) \
    && !defined(OFFBAND_LED_NOT_DISABLEABLE)
  bool canControlLed() const override { return true; }
  bool setLedEnabled(bool on) override {
    _led_enabled = on;
    // The UI's writer darkens it on its next tick (ui-new/UITask.cpp honors this flag).
    // Deliberately NOT written here: this LED's off level is the variant's LED_STATE_ON,
    // which is not in scope in this header -- xiao_s3's user LED is LOW=on, so any level
    // hardcoded here would be wrong on some board. The owner of the writes owns the level.
    return true;
  }
#endif

private:
#if defined(P_LORA_TX_LED)
  void ledDark() { digitalWrite(P_LORA_TX_LED, LOW); }          // active-high on this board
#elif defined(P_LORA_TX_NEOPIXEL_LED)
  void ledDark() { neopixelWrite(P_LORA_TX_NEOPIXEL_LED, 0, 0, 0); }   // not a pin level
#endif

public:

  uint16_t getBattMilliVolts() override {
    #ifdef PIN_VBAT_READ
    analogReadResolution(12);

    uint32_t raw = 0;
    for (int i = 0; i < 4; i++) {
      raw += analogReadMilliVolts(PIN_VBAT_READ);
    }
    raw = raw / 4;

    return (2 * raw);
  #else
    return 0;  // not supported
  #endif
  }

  const char* getManufacturerName() const override {
    return "Generic ESP32";
  }

  // Offband (#193): wireless-antenna-switch capability. Default = no switch;
  // boards with an antenna-select RF switch (e.g. MeshSmith Photon) override these.
  virtual bool hasWirelessAntennaSwitch() const { return false; }
  virtual bool getWirelessAntennaExternal(bool& external) const { return false; }
  virtual bool setWirelessAntennaExternal(bool external) { return false; }

  void reboot() override {
    esp_restart();
  }

  bool startOTAUpdate(const char* id, char reply[]) override;

  // D4 / issue #58: STA-mode OTA. Uses the already-connected STA WiFi
  // (caller's responsibility to ensure WiFi is up) and binds an
  // AsyncElegantOTA server to the device's STA IP. Returns false if WiFi
  // is not in a usable STA state.
  // password is used for HTTP Basic Auth on the /update endpoint.
  bool startOTAUpdateOverSTA(const char* id, const char* password, char reply[]) override;

  // D5/D6: stop the OTA server (if running) and release resources.
  // No-op if not currently running.
  void stopOTAUpdate() override;

  // D5: query whether the OTA server is currently running and where.
  // buf is filled with a human-readable status string. Returns true if running.
  bool getOTAStatus(char* buf, size_t buflen) override;

  // D9 / issue #63: app-level rollback safety. Layers on top of arduino-esp32's
  // built-in bootloader rollback (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=1) by
  // adding an NVS-tracked boot counter for the "alive but silently broken"
  // failure mode that bootloader rollback can't catch (because the app doesn't
  // actually crash). See ESP32Board.cpp for the full lifecycle comment.
  void beginBootSafety() override;
  void markBootValid() override;
  bool isBootValidationPending() const override;
  // #1570: this boot's place in the count as beginBootSafety() took it
  // (markBootValid() zeroes the stored one later), and the swap threshold.
  uint8_t safeBootAttempt() const;
  uint8_t safeBootLimit() const;

  // Epic E (#64) / E1 #65: persistent SAFETY event log retrieval.
  // The append side is internal (safety_log_append in ESP32Board.cpp); these
  // getters expose it to the admin CLI (E4 #68) and to anything else that
  // needs to inspect the on-device forensic record.
  void getSafetyLog(char* buf, size_t buflen) override;
  void getSafetyState(char* buf, size_t buflen) override;
  // E3 #67: external entry point so non-board code (main.cpp wifi_telemetry_loop
  // OTA detector) can log without exposing the file-static safety_log_append.
  void appendSafetyEvent(uint8_t type, const char* detail) override;
  // E8 #72: enumerate app partitions + their states. Used to disambiguate
  // OTA boot-state mysteries that safety state (which only reports the running
  // partition) cannot answer.
  void getPartitionsInfo(char* buf, size_t buflen) override;
  // #2297: whether the running partition table is the one this build expects.
  void getPartitionTableState(char* buf, size_t buflen) override;
  // #2297: on a 4 MB unit still on its old table, start a small task that logs
  // the warning at 15 s and every 60 s. Once per boot; a no-op otherwise.
  static void armOldTableWatch();
  // E10 #74: dump N newest events, newest-first. Needed when the reply buffer
  // is too small to show the full oldest-first log AND we care about the
  // newest events (e.g., current boot's state-value detail from E9).
  void getSafetyLogTail(char* buf, size_t buflen, uint8_t max_events) override;

  void setInhibitSleep(bool inhibit) {
    inhibit_sleep = inhibit;
  }

  uint32_t getResetReason() const override {
    // #2310: after a SafeBoot hold the chip reports only SafeBoot's last sleep.
    // The reset that started the hold is the one every consumer should name.
    const int held = SafeBoot::heldResetReason();
    return held >= 0 ? (uint32_t)held : (uint32_t)esp_reset_reason();
  }

  // #1075: defined in ESP32Board.cpp, from the shared table in
  // diagnostics/ResetReason.h. It used to be a second switch that stopped at
  // ESP_RST_SDIO, so a code this table names printed "Unknown reset reason"
  // here while the CrashLog line named it correctly.
  const char* getResetReasonString(uint32_t reason) override;
};

class ESP32RTCClock : public mesh::RTCClock {
public:
  ESP32RTCClock() { }
  void begin() {
    esp_reset_reason_t reason = esp_reset_reason();
    if (reason == ESP_RST_POWERON) {
      // start with some date/time in the recent past
      struct timeval tv;
      tv.tv_sec = 1715770351;  // 15 May 2024, 8:50pm
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);
  }
  }
  uint32_t getCurrentTime() override {
    time_t _now;
    time(&_now);
    return _now;
  }
  void setCurrentTime(uint32_t time) override {
    struct timeval tv;
    tv.tv_sec = time;
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);
  }
};

#endif
