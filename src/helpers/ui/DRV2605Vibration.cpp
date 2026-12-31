#ifdef HAS_DRV2605

#include "DRV2605Vibration.h"
#include <Wire.h>

void DRV2605Vibration::begin() {
#ifdef PIN_DRV_EN
  pinMode(PIN_DRV_EN, OUTPUT);
  digitalWrite(PIN_DRV_EN, HIGH);   // power up the haptic driver
  delay(10);
#endif
  if (!drv.begin(&Wire)) {
    return;   // no haptic driver found, stay silent
  }
#ifdef DRV2605_USE_LRA
  // LRA mode: 4x brake factor, medium loop gain, back-EMF gain 2
  drv.writeRegister8(DRV2605_REG_FEEDBACK, 0xB6);
#endif
  drv.selectLibrary(1);
  drv.setMode(DRV2605_MODE_INTTRIG);
  _ready = true;
}

DRV2605Vibration::Result DRV2605Vibration::trigger(bool force) {
  if (!_ready) return NotReady;
  if (_quiet) return Quiet;
  unsigned long now = millis();
  if (!force && _last_trigger != 0 && now - _last_trigger < VIBRATION_TIMEOUT) return Cooldown;
  _last_trigger = now;
  drv.setWaveform(0, DRV2605_EFFECT);
  // #2855: a wait is MSB-set, in 10 ms units. The 0 that stood here is the sequence
  // terminator, so every alert played one pulse and slot 2 never ran.
  drv.setWaveform(1, 0x80 | 10);   // pause, 100 ms
  drv.setWaveform(2, DRV2605_EFFECT);
  drv.setWaveform(3, 0);   // end of sequence
  drv.go();
  return Fired;
}

DRV2605Vibration::Result DRV2605Vibration::pulse(uint8_t count) {
  if (!_ready) return NotReady;
  if (_quiet) return Quiet;
  if (count < 1) count = 1;
  if (count > 4) count = 4;   // 8 sequence slots: click, gap, ... and the terminator
  uint8_t slot = 0;
  for (uint8_t i = 0; i < count; i++) {
    if (i > 0) drv.setWaveform(slot++, 0x80 | 25);   // MSB set = wait, in 10 ms: 250 ms
    drv.setWaveform(slot++, 1);                       // effect 1: strong click
  }
  drv.setWaveform(slot, 0);   // end of sequence
  drv.go();
  return Fired;
}

void DRV2605Vibration::loop() {
}

bool DRV2605Vibration::isVibrating() {
  return false;   // effects are short, treat as instantaneous
}

void DRV2605Vibration::stop() {
  if (_ready) drv.stop();
}

#endif // ifdef HAS_DRV2605
