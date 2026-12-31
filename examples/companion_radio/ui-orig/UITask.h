#pragma once

#include <MeshCore.h>
#include <helpers/ui/DisplayDriver.h>
#include <helpers/SensorManager.h>
#include <stddef.h>

#ifdef PIN_BUZZER
  #include <helpers/ui/buzzer.h>
#endif

#include "../AbstractUITask.h"
#include "../NodePrefs.h"
#include <helpers/ui/AlertOutput.h>

#include "Button.h"

// #1957: opt-in per variant, so a board on this UI keeps its fixed melodies, and advertises
// no tune controls, until someone has checked it can take the engine.
#if defined(PIN_BUZZER) && defined(OFFBAND_UI_ORIG_TUNE_ENGINE)
  #include "../ToneEngine.h"
#endif

#ifdef HAS_DRV2605
  #include <helpers/ui/DRV2605Vibration.h>
#endif

class UITask : public AbstractUITask {
  DisplayDriver* _display;
  SensorManager* _sensors;
#ifdef PIN_BUZZER
  genericBuzzer buzzer;
#endif
#if defined(PIN_BUZZER) && defined(OFFBAND_UI_ORIG_TUNE_ENGINE)
  offband::ToneEngine _tones;
#endif
#ifdef HAS_DRV2605
  DRV2605Vibration vibration;
#endif
  unsigned long _next_refresh, _auto_off;
  NodePrefs* _node_prefs;
  char _version_info[32];
  char _origin[62];
  char _msg[80];
  char _alert[80];
  int _msgcount;
  bool _need_refresh = true;
  bool _displayWasOn = false;  // Track display state before button press
  unsigned long ui_started_at;

  // Button handlers
#ifdef PIN_USER_BTN
  Button* _userButton = nullptr;
#endif
#ifdef PIN_USER_BTN_ANA
  Button* _userButtonAnalog = nullptr;
#endif

  // #2855: how this alert is delivered (helpers/ui/AlertOutput.h), and the motor half of
  // it. Every alert reaches the motor through vibrateFor(), never from newMsg(): the scope
  // decides whether notify() is called at all, so vibration follows it.
  offband::AlertDelivery alertFor(UIEventType t) const;
  void vibrateFor(UIEventType t, const offband::AlertDelivery& d, const char* tone);
  // #2855 (plan R1): button confirmations, which are not alerts.
  bool confirmByPulse(uint8_t pulses);
  void confirmAck();

  void renderCurrScreen();
  void userLedHandler();
  void renderBatteryIndicator(uint16_t batteryMilliVolts);
  
  // Button action handlers
  void handleButtonAnyPress();
  void handleButtonShortPress();
  void handleButtonDoublePress();
  void handleButtonTriplePress();
  void handleButtonQuadruplePress();
  void handleButtonLongPress();

 
public:

  UITask(mesh::MainBoard* board, MultiSerialInterface* serial) : AbstractUITask(board, serial), _display(NULL), _sensors(NULL) {
      _next_refresh = 0;
      ui_started_at = 0;
  }
  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs);

  bool hasDisplay() const { return _display != NULL; }
  void clearMsgPreview();

  // from AbstractUITask
  void msgRead(int msgcount) override;
  void newMsg(uint8_t path_len, const char* from_name, const char* text, int msgcount) override;
  void notify(UIEventType t = UIEventType::none) override;
#if defined(PIN_BUZZER) && defined(OFFBAND_UI_ORIG_TUNE_ENGINE)
  void notifyChannel(uint8_t channel_idx) override;
  offband::ToneEngine* toneEngine() override { return &_tones; }
  // #2085: the trigger seam, through the same engine and at the same priority as ui-new's
  // override, so the payload is not cut off by the next arriving message. Whether a board
  // ever calls it is MyMesh's OFFBAND_TUNE_TRIGGER, not this.
  bool playTriggerTune() override;
#endif
  void applyBuzzerMute(bool quiet) override;
  // #2855: ui-orig reads alert_output in alertFor(); the setting means something only with
  // both outputs.
  bool hasAlertOutput() const override {
#if defined(PIN_BUZZER) && defined(HAS_DRV2605)
    return true;
#else
    return false;
#endif
  }
  // #509: button-action dispatch. Every press sequence resolves through
  // runButtonAction() against the stored matrix, so a sequence can be reassigned
  // from the client without editing a handler.
  void runButtonAction(uint8_t seq, uint8_t action);
  void cycleNotifyScope();
  void cycleAlertOutput();   // #2855
  void loop() override;

  void shutdown(bool restart = false);
};
