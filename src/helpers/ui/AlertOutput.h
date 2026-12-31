#pragma once

// #2855: how an alert is delivered -- sound, vibration, both or neither.
//
// The notify scope and the channel modes decide WHETHER an alert happens: the mesh layer
// calls notify() / notifyChannel() only for an alert they allow. This rule decides HOW,
// from the device-level alert-output setting and the board's hardware. It never decides
// whether, so Off changes nothing else: scope, channel modes and tunes keep their values.
//
// Pure and host-tested (test/test_alert_output). UI-agnostic: it takes plain flags rather
// than UIEventType, so any UI family can adopt it.

#include <stdint.h>

namespace offband {

// The setting's wire and storage values (0xC5 ALERT_GET/SET, prefs key "alert_out").
enum : uint8_t {
  ALERT_OUTPUT_TUNE_VIBE = 0,   // default
  ALERT_OUTPUT_TUNE      = 1,
  ALERT_OUTPUT_VIBE      = 2,
  ALERT_OUTPUT_OFF       = 3,
  ALERT_OUTPUT_COUNT     = 4,
};

inline bool alertOutputValid(uint8_t v) { return v < ALERT_OUTPUT_COUNT; }

// The cycle the button action steps through: 0 -> 1 -> 2 -> 3 -> 0. Out of range restarts.
inline uint8_t alertOutputNext(uint8_t v) {
  return alertOutputValid(v) ? (uint8_t)((v + 1) % ALERT_OUTPUT_COUNT) : ALERT_OUTPUT_TUNE_VIBE;
}

struct AlertDelivery {
  bool sound;
  bool vibrate;
};

// output:     the stored setting; out of range reads as the default.
// is_arrival: a message arrived (contact, channel or room message). Only arrivals vibrate:
//             never a new contact, an ack or a sent message (#1419).
// has_sound / has_motor: what the board has. A missing output is never chosen.
inline AlertDelivery alertDelivery(uint8_t output, bool is_arrival, bool has_sound,
                                   bool has_motor) {
  if (!alertOutputValid(output)) output = ALERT_OUTPUT_TUNE_VIBE;
  const bool want_sound = output == ALERT_OUTPUT_TUNE_VIBE || output == ALERT_OUTPUT_TUNE;
  const bool want_vibe  = output == ALERT_OUTPUT_TUNE_VIBE || output == ALERT_OUTPUT_VIBE;
  AlertDelivery d;
  d.sound   = want_sound && has_sound;
  d.vibrate = want_vibe && has_motor && is_arrival;
  return d;
}

}  // namespace offband
