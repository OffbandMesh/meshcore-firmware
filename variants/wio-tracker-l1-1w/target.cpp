#include <Arduino.h>
#include "target.h"
#include <helpers/ArduinoHelpers.h>
#include <helpers/sensors/MicroNMEALocationProvider.h>

WioTrackerL1Board board;

RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, SPI);

WRAPPER_CLASS radio_driver(radio, board);

VolatileRTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);

#ifdef ENV_INCLUDE_GPS
MicroNMEALocationProvider nmea = MicroNMEALocationProvider(Serial1, &rtc_clock);
EnvironmentSensorManager sensors = EnvironmentSensorManager(nmea);
#else
EnvironmentSensorManager sensors = EnvironmentSensorManager();
#endif

#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true, false, false);
  // #2845: the pull-up flag is on, so begin() sets INPUT_PULLUP (these are active-low).
  // It is right with or without pull-ups on the board.
  MomentaryButton joystick_left(JOYSTICK_LEFT, 1000, true, true, false);
  MomentaryButton joystick_right(JOYSTICK_RIGHT, 1000, true, true, false);
  MomentaryButton back_btn(PIN_BACK_BTN, 1000, true, true, true);
  MomentaryButton joystick_up(JOYSTICK_UP, 1000, true, true, false);
  MomentaryButton joystick_down(JOYSTICK_DOWN, 1000, true, true, false);
#endif

#ifdef WIO_1W_DIAG
#include <SafeBoot.h>

static bool s_radio_ok = false;

void wio1w_diag_report(const char* when) {
  // EXT_CHRG_DETECT is the BQ25616 STAT line: LOW while charging.
  const int stat = digitalRead(EXT_CHRG_DETECT);
  Serial.printf("[1W] boot report (%s): LORA_PWR_EN=%d radio=%s safeboot_mv=%u batt_mv=%u charge=%s"
                " drive requested=%d applied=%d ceiling=%d\n",
                when, digitalRead(LORA_PWR_EN), s_radio_ok ? "OK" : "FAILED",
                (unsigned)SafeBoot::bootBattMilliVolts(), (unsigned)board.getBattMilliVolts(),
                stat == LOW ? "charging" : "not-charging",
                (int)radio.lastRequestedDrive(), (int)radio.lastAppliedDrive(), (int)radio.ceiling());
}

void wio1w_diag_tick() {
  static uint32_t next_ms = 15000;   // first repeat 15 s after boot, then every 10 min
  const uint32_t now = millis();
  if ((int32_t)(now - next_ms) >= 0) {
    // This runs in the watchdog feed. A host that holds the port open without
    // reading would make a full-length print wait, so a repeat is skipped (and
    // retried next pass) unless the USB buffer can take the whole line.
    if (Serial.availableForWrite() < 200) return;
    wio1w_diag_report(now < 60000 ? "15 s" : "periodic");
    next_ms = now + 600000;
  }
}

void WioTrackerL1Board::feedWatchdog() {
  NRF52BoardDCDC::feedWatchdog();
  wio1w_diag_tick();
}
#endif

bool radio_init() {
  rtc_clock.begin(Wire);

  // Power the SX1262 and the 1 W amplifier before talking to the radio (#2734).
  digitalWrite(LORA_PWR_EN, HIGH);
  delay(10);   // regulator soft-start and SX1262 power-on reset

  bool ok = radio.std_init(&SPI);
#ifdef WIO_1W_DIAG
  s_radio_ok = ok;
  wio1w_diag_report("radio init");
#endif
  return ok;
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}

