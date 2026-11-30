#include <Arduino.h>
#include "target.h"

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
