#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <WioTrackerL1Board.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/radiolib/DriveCeiling.h>

// The 1W's radio class: CustomSX1262 behind a hard drive ceiling (#2734). Every
// drive change, at boot and at runtime, passes through setOutputPower() here.
#ifndef WIO_1W_DRIVE_CEILING
  #error "WIO_1W_DRIVE_CEILING must be set by the env: there is no safe default for a 1 W amplifier"
#endif
static_assert(LORA_TX_POWER <= WIO_1W_DRIVE_CEILING, "1W boot drive above the drive ceiling");

class Wio1WRadio : public offband::DriveCeilingRadio<CustomSX1262, WIO_1W_DRIVE_CEILING> {
  using Base = offband::DriveCeilingRadio<CustomSX1262, WIO_1W_DRIVE_CEILING>;
public:
  using Base::Base;
  int16_t setOutputPower(int8_t power) override {
    int16_t status = Base::setOutputPower(power);
    // Printed on every change so the bench can see the drive the chip actually got.
    Serial.printf("[1W] drive requested=%d applied=%d ceiling=%d status=%d\n",
                  (int)lastRequestedDrive(), (int)lastAppliedDrive(), (int)ceiling(), (int)status);
    return status;
  }
};
#include <helpers/AutoDiscoverRTCClock.h>
#include <helpers/ArduinoHelpers.h>
#include <helpers/sensors/EnvironmentSensorManager.h>
#ifdef DISPLAY_CLASS
  #if defined(WIO_TRACKER_L1_EINK)
    #include <helpers/ui/GxEPDDisplay.h>
  #else
    #include <helpers/ui/SH1106Display.h>
  #endif
  #include <helpers/ui/MomentaryButton.h>
#endif
#include <helpers/sensors/EnvironmentSensorManager.h>

extern WioTrackerL1Board board;
extern WRAPPER_CLASS radio_driver;
extern AutoDiscoverRTCClock rtc_clock;
extern EnvironmentSensorManager sensors;
#ifdef DISPLAY_CLASS
  extern DISPLAY_CLASS display;
  extern MomentaryButton user_btn;
  extern MomentaryButton joystick_left;
  extern MomentaryButton joystick_right;
  extern MomentaryButton back_btn;
#endif

bool radio_init();
mesh::LocalIdentity radio_new_identity();

