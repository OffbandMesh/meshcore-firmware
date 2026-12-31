#pragma once

#ifdef HAS_DRV2605

#include <Arduino.h>
#include <Adafruit_DRV2605.h>

/*
 * Vibration control class for boards where the motor is behind a
 * DRV2605 haptic driver on I2C (e.g. Seeed SenseCAP MeshTracker X1).
 * Same interface as GenericVibration.
 */

#ifndef VIBRATION_TIMEOUT
#define VIBRATION_TIMEOUT 5000 // cooldown between vibrations
#endif

#ifndef DRV2605_EFFECT
#define DRV2605_EFFECT 16   // "1000 ms alert" from the DRV2605 effect library
#endif

class DRV2605Vibration {
public:
  // #2855: what trigger() did, so a diag build can log it. On a sealed unit the log is
  // the only way to tell "the motor was never asked" from "asked, and suppressed".
  enum Result : uint8_t { Fired, NotReady, Quiet, Cooldown };
  static const char* resultName(Result r) {
    switch (r) {
      case Fired:    return "fired";
      case NotReady: return "driver not ready";
      case Quiet:    return "quiet";
      case Cooldown: return "cooldown";
    }
    return "?";
  }

  void begin();       // power up and init the DRV2605
  Result trigger(bool force = false);   // trigger vibration; force skips the cooldown
  // #2855 (plan R1): `count` short clicks, 1-4, for a button confirmation on a board set to
  // vibe only. A confirmation is not an alert: no cooldown, and the quiet flag is honored.
  Result pulse(uint8_t count);
  void loop();        // no-op, the DRV2605 plays effects autonomously
  bool isVibrating();
  void stop();        // stop vibration immediately
  void quiet(bool q) { _quiet = q; }
  bool isQuiet() const { return _quiet; }

private:
  Adafruit_DRV2605 drv;
  bool _ready = false;
  bool _quiet = false;
  unsigned long _last_trigger = 0;
};

#endif // ifdef HAS_DRV2605
