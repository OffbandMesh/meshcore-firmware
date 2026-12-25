#include <Arduino.h>
#include "target.h"

// #2362: the GPS wiring, checked by the compiler itself. A define can reach this build
// from places no config reader sees (an extra_script's CPPDEFINES, a response file, a
// forced -include), so check_tdeck_gps_power.py also requires these guards to be here.
#if defined(PIN_GPS_RX)
#error "T-Deck Pro: PIN_GPS_RX must not be defined. It is the module's RX, GPIO43, the boot ROM's and the log mirror's TX (#2358, plan P6)."
#endif
#if !defined(ENV_INCLUDE_GPS) || ENV_INCLUDE_GPS != 1
#error "T-Deck Pro: ENV_INCLUDE_GPS must be 1 (#2362)."
#endif
#if !defined(PIN_GPS_TX) || PIN_GPS_TX != 44
#error "T-Deck Pro: PIN_GPS_TX must be 44, the module's TX into UART1 RX (#2358)."
#endif
#if !defined(GPS_BAUD_RATE) || GPS_BAUD_RATE != 38400
#error "T-Deck Pro: GPS_BAUD_RATE must be 38400, the module's factory rate (#2351)."
#endif
#if !defined(PERSISTANT_GPS)
#error "T-Deck Pro: PERSISTANT_GPS must be defined, or every boot cuts the GPS power (#2359)."
#endif
#if !defined(OFFBAND_GPS_POWER_SAVE)
#error "T-Deck Pro: OFFBAND_GPS_POWER_SAVE must be defined, so the GPS row offers Power save (#2361)."
#endif
#if !defined(DEFAULT_GPS_ENABLED) || DEFAULT_GPS_ENABLED != 1
#error "T-Deck Pro: DEFAULT_GPS_ENABLED must be 1, so a fresh install starts On (#2360)."
#endif
#if !defined(OFFBAND_GPS_PROBE_ATTEMPT_MS) || OFFBAND_GPS_PROBE_ATTEMPT_MS != 180000
#error "T-Deck Pro: OFFBAND_GPS_PROBE_ATTEMPT_MS must be 180000, or a Power save retry ends before a cold start can fix (#2627)."
#endif
#if !defined(OFFBAND_GPS_PROGRESS_CAP_MS) || OFFBAND_GPS_PROGRESS_CAP_MS != 300000
#error "T-Deck Pro: OFFBAND_GPS_PROGRESS_CAP_MS must be 300000, so a try that is acquiring runs on (#2627)."
#endif

TDeckProBoard board;

// The radio and the e-paper panel are on the same SPI pins, and a pin routes
// to one SPI peripheral at a time. So the radio uses the panel driver's own
// SPIClass (FSPI; GxEPDDisplay.cpp, or EinkPanel.cpp in the GUI build) rather
// than a second one: whichever of the two begins it first, the other's
// begin() returns early and both share one bus.
extern SPIClass SPI1;
RADIO_CLASS radio = new Module(P_LORA_NSS, P_LORA_DIO_1, P_LORA_RESET, P_LORA_BUSY, SPI1);

WRAPPER_CLASS radio_driver(radio, board);

ESP32RTCClock fallback_clock;
AutoDiscoverRTCClock rtc_clock(fallback_clock);
#if ENV_INCLUDE_GPS
// #2358: the MIA-M10Q on UART1, input only (RX GPIO44; plan §3.1).
//
// No enable pin is given to the provider (pin_en = -1), and that is deliberate.
// Its constructor drives pin_en during static init, before board.begin() and
// while GPIO43 (the log line, which also feeds the module's RX) is driven, and
// its stop() would cut GPS_EN with GPIO43 still attached. The module must never
// see a driven pin while it is unpowered (MIA-M10Q data sheet, hardware backup).
// #2359: the power goes through board.gps_power instead, the provider's power
// object, which sequences the pads around GPS_EN. scripts/check_tdeck_gps_power.py
// fails the build line if this ever passes an enable pin.
MicroNMEALocationProvider nmea(Serial1, &rtc_clock, GPS_RESET, -1, &board.gps_power);
EnvironmentSensorManager sensors(nmea);
#else
EnvironmentSensorManager sensors;
#endif

#ifdef DISPLAY_CLASS
  DISPLAY_CLASS display;
  MomentaryButton user_btn(PIN_USER_BTN, 1000, true);
#endif

bool radio_init() {
  fallback_clock.begin();
  rtc_clock.begin(Wire);
  return radio.std_init(&SPI1);
}

mesh::LocalIdentity radio_new_identity() {
  RadioNoiseListener rng(radio);
  return mesh::LocalIdentity(&rng);  // create new random identity
}
