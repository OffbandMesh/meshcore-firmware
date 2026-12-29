#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <WioTrackerL1Board.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
#include <helpers/radiolib/DriveCeiling.h>

// The 1W's radio class: CustomSX1262 behind a hard raw-drive stop (#2734, #2598).
// Every raw drive, at boot and at runtime, passes through setOutputPower() here,
// so nothing above the ceiling can reach the chip whatever the caller.
#ifndef WIO_1W_DRIVE_CEILING
  #error "WIO_1W_DRIVE_CEILING must be set by the env: there is no safe default for a 1 W amplifier"
#endif
// Seeed's Wio-SX1262-1W datasheet recommends a setting of 12 at most and warns
// of damage risk above 15. A release build never stops higher than 12.
static_assert(WIO_1W_DRIVE_CEILING <= 12, "1W raw-drive stop above Seeed's recommended maximum");

class Wio1WRadio : public offband::DriveCeilingRadio<CustomSX1262, WIO_1W_DRIVE_CEILING> {
  using Base = offband::DriveCeilingRadio<CustomSX1262, WIO_1W_DRIVE_CEILING>;
public:
  using Base::Base;
  int16_t setOutputPower(int8_t power) override {
    int16_t status = Base::setOutputPower(power);
#ifdef WIO_1W_DIAG
    // Diag builds: every change, so a tester can see the drive the chip actually got.
    Serial.printf("[1W] drive requested=%d applied=%d ceiling=%d status=%d\n",
                  (int)lastRequestedDrive(), (int)lastAppliedDrive(), (int)ceiling(), (int)status);
#endif
    return status;
  }
};

// Diag builds (A3): the boot report, printed at radio init and again from the
// main loop 15 s after boot and every 10 min, because the first lines go out
// before USB enumerates. Compiles to nothing in release builds.
#ifdef WIO_1W_DIAG
void wio1w_diag_report(const char* when);
void wio1w_diag_tick();
#endif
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
  // #2845: the joystick's up and down. The UI reads all five ways only with the screen
  // set (ui-new UITask::loop()).
  extern MomentaryButton joystick_up;
  extern MomentaryButton joystick_down;
  #if OFFBAND_SCREEN_UI
    #define UI_JOYSTICK_5WAY 1
  #endif
#endif

bool radio_init();
mesh::LocalIdentity radio_new_identity();

