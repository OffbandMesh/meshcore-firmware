#pragma once

#define RADIOLIB_STATIC_ONLY 1
#include <RadioLib.h>
#include <helpers/radiolib/RadioLibWrappers.h>
#include <WioTrackerL1Board.h>
#include <helpers/radiolib/CustomSX1262Wrapper.h>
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
  // set (ui-new UITask::loop()), so the E-ink L1, which builds from this folder without
  // it, keeps its input as it was.
  extern MomentaryButton joystick_up;
  extern MomentaryButton joystick_down;
  #if OFFBAND_SCREEN_UI
    #define UI_JOYSTICK_5WAY 1
  #endif
#endif

bool radio_init();
mesh::LocalIdentity radio_new_identity();

