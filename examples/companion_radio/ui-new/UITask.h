#pragma once

#include <MeshCore.h>
#include <helpers/ui/BatteryGauge.h>   // #1246
#include <helpers/ui/LowBattCutoff.h>  // #1667: the cutoff debounces
#include <helpers/ui/DisplayDriver.h>
#include <helpers/ui/UIScreen.h>
#include <helpers/SensorManager.h>
#include <helpers/MultiSerialInterface.h>
#include <Arduino.h>
#include <helpers/sensors/LPPDataHelpers.h>

#ifndef LED_STATE_ON
  #define LED_STATE_ON 1
#endif

#ifdef PIN_QCC_ACTIVITY_LED
  // #1367: the dispatcher -> UI traffic seam, needed here for the destructor's detach.
  #include <helpers/ui/LedActivity.h>
#endif

#ifdef PIN_BUZZER
  #include <helpers/ui/buzzer.h>
  #include "../ToneEngine.h"   // #1788: tables, event choices, slots -- the buzzer's, not ours
#endif
#ifdef PIN_VIBRATION
  #include <helpers/ui/GenericVibration.h>
#endif

#include "../AbstractUITask.h"
#include "../NodePrefs.h"

// #1788: switches named for what they serve, never for a product. OFFBAND_SCREEN_UI is the
// Offband screen set for a small display -- inbox, threads, Settings, Tones, Battery --
// which needs a display and nothing on a keyboard. UI_HAS_CARDKB is the keyboard itself:
// its driver and typed entry. The badge sets both today; keeping them apart is what lets
// an image without a keyboard keep everything that is not on the keyboard.
#if OFFBAND_SCREEN_UI
  #include <helpers/ui/MsgCompose.h>   // #1228
#endif
#if UI_HAS_CARDKB
  #include <helpers/ui/CardKbInput.h>
#endif
#include <helpers/ui/KeyNav.h>   // #2845: KeySource

class UITask : public AbstractUITask {
  DisplayDriver* _display;
  SensorManager* _sensors;
#ifdef PIN_BUZZER
  genericBuzzer buzzer;
  offband::ToneEngine _tones;   // #1788: every event plays through it
#endif
#ifdef PIN_VIBRATION
  GenericVibration vibration;
#endif
  unsigned long _next_refresh, _auto_off;
  NodePrefs* _node_prefs;
  char _alert[80];
  unsigned long _alert_expiry;
  int _msgcount;
  unsigned long ui_started_at, next_batt_chck;
  // #1246: the battery the screens show, averaged over readings taken on a cadence --
  // not once per redraw, which is what made the number move on its own.
  offband::BatteryAverage _batt;
  // #1667: how long the cell has been under AUTO_SHUTDOWN_MILLIVOLTS. The cutoff needs
  // the condition SUSTAINED, so the run has to outlive a single loop iteration.
  offband::LowBattCutoffState _low_batt;
  unsigned long _next_batt_read = 0;
  offband::FullPointLearner _full_learner;   // #1254: learns this cell's 100%
  int next_backlight_btn_check = 0;
  bool _always_on = false;   // #141: when true, never auto-blank the display
  uint8_t _disp_mode = 0;    // #542 B1: 0 auto, 1 always-on, 2 always-off (dark)
  int  _rotation = 0;            // #148: desired display rotation in degrees (0/180)
  bool _rotation_dirty = true;   // #148: rotation needs (re)applying on the next render
  bool _was_on = false;          // #148: display on/off edge, to re-apply rotation after a wake
#ifdef PIN_STATUS_LED
  int led_state = 0;
  int next_led_change = 0;
  int last_led_increment = 0;
#endif

#ifdef PIN_QCC_ACTIVITY_LED
  // #1367: the activity LED on P0.08 -- beside the display on the sponsor badge, over the
  // Q on the pyramid badge -- which #1366 freed by moving the heartbeat to P0.15. One LED
  // says one thing at a time, so the classes are a priority stack, highest first:
  //
  //   traffic    a packet decoded. Lit for as long as that packet occupied the air, so
  //              the indicator reports something real rather than a chosen duration.
  //   attention  unread messages, or a send that failed and has not been seen. A slow
  //              blink, because the screen sleeps and this is the only thing that can
  //              say "the badge wants you" while it is dark.
  //   idle       dark. Never solid-on, at any traffic level.
  //
  // Airtime is clamped because raw duration fails at both ends. At the conference preset
  // (500 kHz, SF7) a packet is about 20 ms, barely perceptible, so short packets get a
  // floor. On a slow preset a packet runs hundreds of milliseconds, and with no ceiling
  // a busy mesh would read as solid-on. The forced gap keeps consecutive packets legible
  // as separate blinks rather than merging into one.
  // The gap is sized by duty cycle, not by taste. The LED draws roughly 5-8 mA lit, so
  // the worst case is what matters: a saturated mesh where a flash starts the instant the
  // gap expires. At 60 ms on and a 40 ms gap that is a 100 ms period -- a 10 Hz strobe at
  // 60% duty, about 3.6-4.8 mA continuous, which is both a real drain on a badge's cell
  // and no longer informative, since the LED has stopped tracking the packet rate and is
  // simply saturated (adversarial review, #1367). At 190 ms the period is 250 ms: still
  // an obvious four-flashes-a-second "busy", at 24% duty and roughly 1.4 mA.
  //
  // For scale, the heartbeat this project already ships runs ~10% duty and is costed at
  // 0.2-0.5 mA (NRF52Board::startHeartbeat), so the idle case here -- 60 ms every 2500 ms,
  // 2.4%, about 150 uA -- is cheaper than something already accepted. It is the saturated
  // case that needed bounding.
  // The flash is CHOPPED, not held solid. A single decoded packet held solid reads as a
  // brief steady light, not as activity -- an Ethernet LED flutters because many small
  // packets arrive back to back, which LoRa never does: its packets are rare and long, so
  // one packet is one long blink by construction. Chopping inside the window gives the
  // flutter while keeping the honest part, that total on-time tracks airtime.
  //
  // 25 Hz, not faster. At 15/15 ms (33 Hz) the eye starts fusing the flicker into a dim
  // steady light, which is the thing being avoided; 20/20 is comfortably below that and
  // still reads as rapid.
  // And jittered. A fixed 25 Hz chop reads as a metronome -- obviously a timer, not
  // traffic. Varying each half-cycle makes it look like data arriving, which is what an
  // Ethernet LED's appeal actually is: its irregularity, not its rate. The jitter is
  // bounded so the floor below stays meaningful; worst case each cycle is
  // (on+off) +/- 2*kFlickerJitterMs.
  static const uint32_t kFlickerOnMs = 20;
  static const uint32_t kFlickerOffMs = 20;
  static const uint32_t kFlickerJitterMs = 8;    // +/- per half-cycle
  static const uint32_t kFlickerMinCycles = 5;   // owner: the floor is worth 5 flickers

  uint32_t _flicker_next = 0;    // when the current half-cycle ends
  uint32_t _flicker_rng = 0;     // local PRNG state, so nothing else's stream is disturbed

  // The floor is DERIVED, so it cannot drift away from the flicker rate it is expressed
  // in. A literal here would silently stop being five flickers the moment either half of
  // the cycle changed.
  static const uint32_t kTrafficMinMs = kFlickerMinCycles * (kFlickerOnMs + kFlickerOffMs);
  static const uint32_t kTrafficMaxMs = 400;    // above this it stops reading as one event
  static const uint32_t kTrafficGapMs = 190;    // forced dark; caps the saturated duty cycle

  static_assert(kTrafficMinMs < kTrafficMaxMs,
                "the traffic floor must leave room below the ceiling");
  static_assert(kTrafficMinMs >= kFlickerMinCycles * (kFlickerOnMs + kFlickerOffMs),
                "the shortest flash must still be worth kFlickerMinCycles flickers");
  static const uint32_t kAttentionOnMs = 60;    // the "you have mail" blink
  static const uint32_t kAttentionPeriodMs = 2500;

  volatile uint32_t _traffic_pending_ms = 0;    // set from the dispatcher, read on the tick
  uint32_t _traffic_until = 0;                  // when the current traffic flash ends
  uint32_t _traffic_gap_until = 0;              // earliest the next flash may start
  uint32_t _attention_phase = 0;                // start of the current attention period
  bool _activity_lit = false;                   // what the pin is currently driven to

  void activityLedHandler();
  void setActivityLed(bool on);
  static void onTrafficDecoded(uint32_t airtime_ms);   // the registered sink
  static UITask* _activity_owner;                      // the instance the sink feeds
#endif

#ifdef PIN_USER_BTN_ANA
  unsigned long _analogue_pin_read_millis = millis();
#endif
#if UI_HAS_CARDKB
  CardKbInput _kbd;   // #1205: an optional CardKB-compatible keyboard on Wire
  uint8_t _last_kbd_raw = 0;      // #1207: the keyboard's last byte, for the key test
  int  _last_btn_event = 0;       // #1207: SW1's last gesture, recorded before any handler
#endif
  // #2845: where the key being dispatched came from. Replaces #1207's keyboard-or-not flag,
  // which made every joystick key look like the badge's single button.
  keynav::KeySource _key_source = keynav::KeySource::Unset;

  // #973: these are initialized so that "not allocated yet" and "allocation failed"
  // are the same, checkable value rather than an indeterminate one. They were raw
  // uninitialized members assigned from an unchecked `new` in begin(), and
  // setCurrScreen() compares a candidate against every one of them.
  //
  // `curr` itself was NOT part of that hazard -- the constructor body already sets
  // `curr = NULL`, and begin() assigns every screen before the first setCurrScreen().
  // The in-class initializer below is belt and braces, not a bug fix. Said plainly
  // because an earlier version of this comment claimed the render guard was reading
  // an indeterminate `curr`, and that was wrong.
  UIScreen* splash = nullptr;
  UIScreen* home = nullptr;
  UIScreen* msg_preview = nullptr;
#ifdef QCC_BADGE_SELFTEST
  UIScreen* self_test = nullptr;
#endif
#if defined(QCC_BADGE_SELFTEST) && UI_HAS_CARDKB
  UIScreen* key_test = nullptr;
#endif
#if OFFBAND_SCREEN_UI
  UIScreen* thread = nullptr;     // #1230: one conversation, with compose
  UIScreen* tools = nullptr;      // #1230: the device pages Home used to hold
  UIScreen* contacts = nullptr;   // #1231
  UIScreen* nearby = nullptr;     // #1234
  UIScreen* status = nullptr;     // #1231
  UIScreen* settings = nullptr;   // #1233
  UIScreen* zones = nullptr;      // #1233: the time zone picker
  UIScreen* gps = nullptr;        // #1235
  UIScreen* battery = nullptr;    // #1254
  uint32_t _cycle_at = 0;   // #1231: when SW1 last moved along the cycle
  UIScreen* _list_focus = nullptr;   // #1989: the list SW1 drives, or none: the screens
#endif
#if OFFBAND_SCREEN_UI && defined(PIN_BUZZER)
  // #1421: Settings -> Tones -> a tune. The screens and a buzzer, and nothing on a
  // keyboard: they navigate by button (#1788 -- this used to require UI_HAS_CARDKB).
  UIScreen* tones = nullptr;        // the six events
  UIScreen* tone_picker = nullptr;  // the tunes, for one event
  UIScreen* custom_tunes = nullptr; // #1476: the eight custom slots
#if UI_HAS_CARDKB
  UIScreen* rtttl_edit = nullptr;   // #1477: typing one slot's tune -- typed entry, the keyboard's
#endif
  // Which event the picker is editing. Held here rather than passed into the screen so
  // the picker can be a plain UIScreen like the others.
  offband::ToneEvent _tone_picking = offband::ToneEvent::ContactMessage;
  // #1525: which channel slot the picker is editing, or -1 when it is editing an event.
  // One screen serves both, so this is the mode flag as well as the subject.
  int _tone_picking_channel = -1;
  int _tone_picking_convo = -1;   // the conversation to return to, in conversation mode
#endif
  UIScreen* curr = nullptr;

  // #973: set when any screen's `new` returned null during begin(). Kept so the
  // condition is inspectable after the fact, not only in whatever log was being
  // captured at boot -- the whole point of this issue is that a UI that cannot
  // render must never look identical to a healthy one.
  bool _screen_alloc_failed = false;

  void userLedHandler();

  // #1245: how long the display waits before blanking. `autoOffSecs` is the preference,
  // or the board's compiled AUTO_OFF_MILLIS where none is set; `autoOffMillis` is what
  // the timer adds. A board with no Screen off row never sets the preference and so
  // keeps exactly the timeout it was compiled with.
  unsigned long autoOffMillis() const;

  // Button action handlers
  char checkDisplayOn(char c);
  char handleLongPress(char c);
  char handleDoubleClick(char c);
  char handleTripleClick(char c);

  void setCurrScreen(UIScreen* c);

public:

  UITask(mesh::MainBoard* board, MultiSerialInterface* serial) : AbstractUITask(board, serial), _display(NULL), _sensors(NULL) {
    next_batt_chck = _next_refresh = 0;
    ui_started_at = 0;
    curr = NULL;
  }
#ifdef PIN_QCC_ACTIVITY_LED
  // #1367: detach before going away. The dispatcher holds a function pointer that reaches
  // this instance through `_activity_owner`; left dangling, the next decoded packet would
  // call through freed memory. Today this UI is a singleton that outlives everything, so
  // the destructor should never run -- which is exactly why leaving the hazard in place
  // would be the kind of thing nobody notices until a board does construct one twice.
  // Guarded on identity so a second instance's teardown cannot unhook a live first one.
  ~UITask() {
    if (_activity_owner == this) {
      offband::setLedActivitySink(nullptr);
      _activity_owner = nullptr;
    }
  }
#endif
  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs);

  // #1245: the Screen off row reads this and cycles it. Setting it applies at once --
  // the timer already running is re-based on the new value, so picking a longer one
  // does not leave the screen about to blank on the old.
  uint16_t autoOffSecs() const;
  void setAutoOffSecs(uint16_t secs);

  // #1246: the battery as the screens should show it -- an average across readings
  // rather than whatever the ADC said at the instant of a redraw. `getBattMilliVolts()`
  // is still the raw read, and is what the low-battery shutdown acts on.
  uint16_t smoothedBattMilliVolts() const;

  // #1254: where 100% is on this cell -- the learned or pinned value, or the board's
  // compiled BATT_MAX_MILLIVOLTS while nothing is known. `battFullIsUserSet` says which
  // of the two ways it got there; clearing it hands the cell back to auto-learn.
  uint16_t battFullMilliVolts() const;
  bool battFullIsUserSet() const;
  // The Calibrate action. False when the reading is not a plausible full cell -- the
  // caller says so rather than the value being dropped quietly.
  bool setBattFullMilliVolts(uint16_t mv);
  void clearBattFullMilliVolts();            // Back to auto

  void gotoHomeScreen() { setCurrScreen(home); }
#ifdef QCC_BADGE_SELFTEST
  void gotoSelfTest();
#endif
#if defined(QCC_BADGE_SELFTEST) && UI_HAS_CARDKB
  void gotoKeyTest();
#endif
#if OFFBAND_SCREEN_UI
  // #1230: a conversation's thread; `first_key` is typed into its compose line.
  void gotoThread(int convo, char first_key = 0);
  void gotoTools();   // #1230
  // #1231: SW1's tap moves Messages -> Contacts -> Nearby (#1234) -> Status and round;
  // `step` is 1 or -1. A breadcrumb shows where you are for 2 s after each move
  // (design 1f).
  void cycle(int step);
  int cyclePos() const;   // 0 Messages, 1 Contacts, 2 Nearby, 3 Status
  // #1989: without a keyboard the focus is on the screens or in a list. On the screens no
  // row is highlighted and the breadcrumb stays up, so it is plain which one SW1 drives.
  bool breadcrumbShown() const { return breadcrumbHeld() || (_cycle_at != 0 && millis() - _cycle_at < 2000); }
  bool breadcrumbHeld() const;   // on a list screen, with the focus on the screens
  // A held breadcrumb never goes, so only a fading one needs the 250 ms redraw.
  bool breadcrumbFading() const { return breadcrumbShown() && !breadcrumbHeld(); }
  // The focus belongs to the list it was entered on: a conversation opened from elsewhere
  // and closed back to Messages must not land in Messages' list.
  bool listFocused() const {
    return hasKeyboard() || hasArrowPad() || (_list_focus != nullptr && _list_focus == curr);
  }
  void enterList() { _list_focus = curr; }
  void leaveList() { _list_focus = nullptr; }
  void gotoStatus();
  void gotoSettings();   // #1233: from Status, or Fn+S from anywhere (design 3a)
  void gotoZones();      // #1233
  void gotoGps();        // #1235: from Settings' GPS row
  void gotoBattery();    // #1254: from Settings' Battery row
#if defined(PIN_BUZZER)
  void gotoTones();                                   // #1421: from Settings' Tones row
  void gotoTonePicker(offband::ToneEvent e);          // #1421: from a Tones row
  // #1525: the same picker, editing one conversation's tune. From Right in a thread.
  // `convo` is remembered so both Enter and Esc return to the conversation it was
  // opened from -- with its draft, which ThreadScreen keeps per conversation.
  void gotoTonePickerForChannel(uint8_t channel_idx, int convo);
  // Where the picker goes when it is finished: the conversation it came from, or the
  // Tones screen. One place decides, so Enter and Esc cannot disagree.
  void leaveTonePicker();
  void gotoCustomTunes();                             // #1476: from Tones' Custom row
#if UI_HAS_CARDKB
  void gotoRtttlEdit(uint8_t slot_index);             // #1477: from a Custom row
#endif
  offband::ToneEvent tonePickerEvent() const { return _tone_picking; }
  // #1525: the channel the picker is editing, or -1 for an event. The picker shows its
  // Default row, names the conversation in its title, and writes the channel record
  // instead of a pref, when this is not -1.
  int tonePickerChannel() const { return _tone_picking_channel; }
#endif
  // The Status screen under another title, as cycle position `pos`: the inbox's empty state.
  int renderStatusAs(DisplayDriver& d, const char* title, int pos);
  // #1788: what the screens ask about the keyboard. Without UI_HAS_CARDKB in the image the
  // answers are the ones a badge with no keyboard plugged in already gives, so the screens
  // need no second code path.
#if UI_HAS_CARDKB
  bool hasKeyboard() const { return _kbd.isPresent(); }
  uint8_t lastKeyboardRaw() const { return _last_kbd_raw; }
  int lastButtonEvent() const { return _last_btn_event; }
#else
  bool hasKeyboard() const { return false; }
  uint8_t lastKeyboardRaw() const { return 0; }
  int lastButtonEvent() const { return 0; }
#endif
  // #2845: the source of the key being dispatched, and what it means to a screen.
  keynav::KeySource keySource() const { return _key_source; }
  // Whether the key may type (only a keyboard's may). Also "not a held physical button",
  // which is what Settings' shutdown gate asks.
  bool inputFromKeyboard() const { return keynav::types(_key_source); }
  // Whether the key drives the screens through the badge's one-button model (listTap()
  // and SW1's taps), rather than as arrow keys that move a highlight directly.
  bool buttonModel() const { return !keynav::movesHighlight(_key_source); }
  // Whether the board has arrow keys of its own (a 5-way joystick), so a list's highlight
  // is always live, as it is with a keyboard fitted.
  bool hasArrowPad() const;
#endif

#if defined(PIN_BUZZER)
  // #1788: the tune surface, on any board with a buzzer -- delegated to the engine, which
  // is also what a client reaches through toneEngine().
  offband::ToneEngine* toneEngine() override { return &_tones; }
  // #1477: play a string the caller has already staged in the playback buffer. Preview
  // priority, so auditioning what is being typed can never cut off a notification.
  offband::TonePlay playStagedTune(const char* staged) { return _tones.playStaged(staged); }
  // #1422: plays any tune by id, including the un-listed one the remote trigger names.
  // It honors the quiet pref and the hardware MUTE, and does nothing for an id this build
  // cannot resolve.
  offband::TonePlay playTuneById(uint8_t id, offband::TonePriority priority) {
    return _tones.playId(id, priority);
  }
  // The override of the trigger seam. Names the un-listed id and asks for it at Trigger
  // priority, which is what stops the next arriving message cutting it off: the payload is
  // far longer than any notification, so under Event priority a busy channel truncates it
  // on every badge in the room (#1608). Whether a board ever calls it is MyMesh's
  // OFFBAND_TUNE_TRIGGER, not this.
  //
  // Reports whether the buzzer took the request, which is not the same as audible: the
  // QCC badge's MUTE slide switch is in series with BZ1 and no software can see it.
  bool playTriggerTune() override;
  // #1422: stops whatever is sounding. The other half of the trigger seam.
  void stopTune() { _tones.stop(); }
  // Auditions a tune: low priority, and the result says WHY nothing played. NotFound is
  // folded into Played -- see ToneEngine::preview.
  offband::TonePlay previewTune(uint8_t id) { return _tones.preview(id); }
#endif
  void showAlert(const char* text, int duration_millis);
  int  getMsgCount() const { return _msgcount; }
  bool hasDisplay() const { return _display != NULL; }
  bool isButtonPressed() const;

  bool isBuzzerQuiet() { 
#ifdef PIN_BUZZER
    return buzzer.isQuiet();
#else
    return true;
#endif
  }

  void toggleBuzzer();
  bool getGPSState();
  void toggleGPS();

  // #141: display always-on toggle (set via `display always on/off` over the _sys CLI).
  // #542 B1: reconciled onto the tristate — setAlwaysOn(on) == setDisplayMode(on ? 1 : 0).
  void setAlwaysOn(bool on);
  // #542 B1: OLED mode. 0 auto (on, blanks after timeout), 1 always-on, 2 always-off (dark).
  void setDisplayMode(uint8_t mode) override;

  // #148: request a display rotation (deg 0/180); applied at the next render cycle.
  // #1990: now an AbstractUITask override, so the 0xC5 0x19 handler can reach it.
  void requestRotation(uint8_t deg) override;

  // #148: does the live display driver implement a verified runtime rotation?
  bool displaySupportsRotation() const override;

  // #1990: what the display is currently set to, in degrees. The 0x19 echo is built
  // from this, so it must report the applied value and not the requested one.
  uint8_t displayRotation() const override { return (uint8_t)_rotation; }

  // from AbstractUITask
  void msgRead(int msgcount) override;
  void newMsg(uint8_t path_len, const char* from_name, const char* text, int msgcount) override;
  void notifyIntro(const char* name, uint8_t held) override;   // #2495
  void notify(UIEventType t = UIEventType::none) override;
  // #1524: a channel message, with the channel. Declared for all three ui-new
  // configurations and branched inside, rather than guarded here: the #1478 lesson was
  // that a header guard which does not match where the members live fails on the envs
  // you did not build.
  void notifyChannel(uint8_t channel_idx) override;
  void applyBuzzerMute(bool quiet) override;
#if defined(PIN_BUZZER)
  // #1478: abandon a push in flight. The badge's own editor calls this when it saves,
  // so a chunked push that was already under way cannot later commit over what the
  // person just typed.
  //
  // #1788: the slots, the push and their file I/O are a BUZZER feature now, on every
  // ui-new board with one -- heltec_rc32 and WioTrackerL1 among them, which #1478 had
  // deliberately left out. The owner's ruling (2026-10-25): a capability is switched by
  // the hardware that serves it, not by being a badge. Cost on those boards: the push
  // buffer and the playback stage, ~480 bytes of RAM.
  void cancelTuneSlotPush() { _tones.cancelPush(); }
#endif
#if OFFBAND_SCREEN_UI
  // #1788: the screen settings a client can reach. The rules are the screens' own --
  // text sizes and Screen off steps from BadgeLayout.h, every zone the picker lists, the
  // Battery screen's two actions -- so the client and the screen cannot disagree.
  bool clientScreenSettings(ScreenSettings& out) override;
  bool clientSetTextSize(bool message, uint8_t size) override;
  bool clientSetScreenOff(uint16_t secs) override;
  bool clientSetTimeZone(uint8_t tz) override;
  uint8_t clientPinBattFull() override;
  bool clientClearBattFull() override;
#endif
  void loop() override;

  // #1075: `cause` names why on the [shutdown] line, so a capture that ends
  // here says what happened: user, low-battery.
  void shutdown(bool restart = false, const char* cause = "user");
};
