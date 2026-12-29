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
  // It is right with or without pull-ups on the board, and the UI calls begin() on these
  // only with UI_JOYSTICK_5WAY, so the E-ink build from this folder is unaffected.
  MomentaryButton joystick_left(JOYSTICK_LEFT, 1000, true, true, false);
  MomentaryButton joystick_right(JOYSTICK_RIGHT, 1000, true, true, false);
  MomentaryButton back_btn(PIN_BACK_BTN, 1000, true, true, true);
  MomentaryButton joystick_up(JOYSTICK_UP, 1000, true, true, false);
  MomentaryButton joystick_down(JOYSTICK_DOWN, 1000, true, true, false);
#endif

bool radio_init() {
  rtc_clock.begin(Wire);

  return radio.std_init(&SPI);
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}

