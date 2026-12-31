#include "UITask.h"
#include "helpers/ui/OffbandSplash.h"
#include <Arduino.h>
#include <helpers/TxtDataHelpers.h>
#include "../MyMesh.h"
#if defined(PIN_BUZZER) && defined(OFFBAND_UI_ORIG_TUNE_ENGINE)
  #include "../ToneEvents.h"
#endif
// #2769: this UI had no running cutoff, so a ui-orig companion on battery ran its cell flat.
// The handoff is the shared one (repeater, room server): the debounced rule, then a restart
// into SafeBoot's sleep, which decides when to start again.
#include <helpers/LowBattHandoff.h>

#define AUTO_OFF_MILLIS     15000   // 15 seconds
#define BOOT_SCREEN_MILLIS   3000   // 3 seconds

#if defined(PIN_STATUS_LED) || defined(PIN_STATUS_LED_R)
#define LED_ON_MILLIS     20
#define LED_ON_MSG_MILLIS 200
#define LED_CYCLE_MILLIS  4000
#endif

#if defined(PIN_STATUS_LED_R) && defined(PIN_STATUS_LED_G) && defined(PIN_STATUS_LED_B)
#define STATUS_LED_RGB 1
#ifndef LOW_BATT_MILLIVOLTS
#define LOW_BATT_MILLIVOLTS 3500
#endif
#endif

#ifndef USER_BTN_PRESSED
#define USER_BTN_PRESSED LOW
#endif

void UITask::begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs) {
  _display = display;
  _sensors = sensors;
  _auto_off = millis() + AUTO_OFF_MILLIS;
  clearMsgPreview();
  _node_prefs = node_prefs;
  if (_display != NULL) {
    _display->turnOn();
  }

  // The MeshCore base, shown on the home screen alongside the build date.
  // #2383: MESHCORE_VERSION is already just "vX.Y.Z", so the dash-strip below
  // is now a no-op kept for safety rather than the load-bearing step it was
  // when this read FIRMWARE_VERSION and that macro carried a commit hash.
  char *version = strdup(MESHCORE_VERSION);
  char *dash = strchr(version, '-');
  if (dash) {
    *dash = 0;
  }

  // v1.2.3 (1 Jan 2025)
  sprintf(_version_info, "%s (%s)", version, FIRMWARE_BUILD_DATE);

#ifdef PIN_BUZZER
  buzzer.begin();
  buzzer.quiet(_node_prefs->buzzer_quiet);
#ifdef OFFBAND_UI_ORIG_TUNE_ENGINE
  _tones.begin(&buzzer, the_mesh.dataStore(), _node_prefs);
#endif
  // #2855 (plan R2): the boot tune follows the alert output -- none under vibe only or off.
  if (_node_prefs->alert_output != offband::ALERT_OUTPUT_VIBE &&
      _node_prefs->alert_output != offband::ALERT_OUTPUT_OFF) {
    buzzer.startup();
  }
#endif

#ifdef HAS_DRV2605
  vibration.begin();   // #2855: never muted here; alert_output decides at notify()
#endif

  // Initialize digital button if available
#ifdef PIN_USER_BTN
  _userButton = new Button(PIN_USER_BTN, USER_BTN_PRESSED);
  _userButton->begin();
  
  // Set up digital button callbacks
  _userButton->onShortPress([this]() { handleButtonShortPress(); });
  _userButton->onDoublePress([this]() { handleButtonDoublePress(); });
  _userButton->onTriplePress([this]() { handleButtonTriplePress(); });
  _userButton->onQuadruplePress([this]() { handleButtonQuadruplePress(); });
  _userButton->onLongPress([this]() { handleButtonLongPress(); });
  _userButton->onAnyPress([this]() { handleButtonAnyPress(); });
#endif

  // Initialize analog button if available
#ifdef PIN_USER_BTN_ANA
  _userButtonAnalog = new Button(PIN_USER_BTN_ANA, USER_BTN_PRESSED, true, 20);
  _userButtonAnalog->begin();
  
  // Set up analog button callbacks
  _userButtonAnalog->onShortPress([this]() { handleButtonShortPress(); });
  _userButtonAnalog->onDoublePress([this]() { handleButtonDoublePress(); });
  _userButtonAnalog->onTriplePress([this]() { handleButtonTriplePress(); });
  _userButtonAnalog->onQuadruplePress([this]() { handleButtonQuadruplePress(); });
  _userButtonAnalog->onLongPress([this]() { handleButtonLongPress(); });
  _userButtonAnalog->onAnyPress([this]() { handleButtonAnyPress(); });
#endif
  ui_started_at = millis();
}

// #2855: the scope and the channel modes have already decided this alert happens, or
// notify() would not have been called. This decides how: sound, vibration, both or
// neither. Only a message arrival vibrates (#1419).
offband::AlertDelivery UITask::alertFor(UIEventType t) const {
  const bool arrival = t == UIEventType::contactMessage || t == UIEventType::channelMessage ||
                       t == UIEventType::roomMessage;
#ifdef PIN_BUZZER
  const bool has_sound = true;
#else
  const bool has_sound = false;
#endif
#ifdef HAS_DRV2605
  const bool has_motor = true;
#else
  const bool has_motor = false;
#endif
  const uint8_t output = _node_prefs ? _node_prefs->alert_output : offband::ALERT_OUTPUT_TUNE_VIBE;
  return offband::alertDelivery(output, arrival, has_sound, has_motor);
}

// Outside every sound guard, so a board with a motor and no buzzer still vibrates.
// `tone` is what the sound path did: the engine's result ("played", "busy", "quiet",
// "notfound"), "fixed" for a fixed melody, or "none" when nothing was asked of the buzzer.
// One line per alert carries the decision and what both drivers did with it (plan section 4).
void UITask::vibrateFor(UIEventType t, const offband::AlertDelivery& d, const char* tone) {
#ifdef HAS_DRV2605
  if (d.vibrate) {
    const DRV2605Vibration::Result r = vibration.trigger();
    MESH_DEBUG_PRINTLN("[alert] ev=%d out=%d sound=%d tone=%s vibe=1 motor=%s", (int)t,
                       _node_prefs ? (int)_node_prefs->alert_output : -1, (int)d.sound, tone,
                       DRV2605Vibration::resultName(r));
    return;
  }
#endif
  MESH_DEBUG_PRINTLN("[alert] ev=%d out=%d sound=%d tone=%s vibe=0", (int)t,
                     _node_prefs ? (int)_node_prefs->alert_output : -1, (int)d.sound, tone);
}

#if defined(PIN_BUZZER) && defined(OFFBAND_UI_ORIG_TUNE_ENGINE)
// #1957: the defaults in Tunes.h are the melodies below, so an unconfigured board sounds
// the same. What changes is that a client can now choose.
void UITask::notify(UIEventType t) {
  const offband::AlertDelivery d = alertFor(t);
  offband::ToneEvent ev;
  const char* tone = "none";
  if (d.sound && offband::toneEventFor(t, ev)) tone = offband::ToneEngine::playName(_tones.playEvent(ev));
  vibrateFor(t, d, tone);
}

void UITask::notifyChannel(uint8_t channel_idx) {
  const offband::AlertDelivery d = alertFor(UIEventType::channelMessage);
  const char* tone = "none";
  if (d.sound) {
    ChannelDetails ch;
    tone = offband::ToneEngine::playName(
        _tones.playChannel(the_mesh.getChannel(channel_idx, ch) ? ch.tune
                                                                : offband::kChannelTuneUnset));
  }
  vibrateFor(UIEventType::channelMessage, d, tone);
}

// #2085: reports whether the buzzer took the request. The engine already honors quiet and
// refuses a busy higher-priority tune, so nothing here repeats that.
bool UITask::playTriggerTune() {
  const offband::TonePlay r =
      _tones.playId(offband::kTuneTrigger, offband::TonePriority::Trigger);
  return r == offband::TonePlay::Played;
}
#else
void UITask::notify(UIEventType t) {
  const offband::AlertDelivery d = alertFor(t);
  const char* tone = "none";
#if defined(PIN_BUZZER)
if (d.sound) switch(t){
  case UIEventType::contactMessage:
    // gemini's pick
    buzzer.play("MsgRcv3:d=4,o=6,b=200:32e,32g,32b,16c7");
    tone = "fixed";
    break;
  case UIEventType::channelMessage:
    buzzer.play("kerplop:d=16,o=6,b=120:32g#,32c#");
    tone = "fixed";
    break;
  case UIEventType::ack:
    buzzer.play("ack:d=32,o=8,b=120:c");
    tone = "fixed";
    break;
  case UIEventType::roomMessage:
  case UIEventType::newContactMessage:
  case UIEventType::none:
  default:
    break;
}
#endif
  vibrateFor(t, d, tone);
//  Serial.print("DBG:  Alert user -> ");
//  Serial.println((int) t);
}
#endif

// #1960: message waiting on the heartbeat LED, on a board that sets its lit time. On nRF52
// the board owns that LED (#275), so the UI only says whether something is waiting.
static void showMessageWaiting(int msgcount) {
#if defined(NRF52_PLATFORM) && defined(OFFBAND_HEARTBEAT_MSG_ON_MS)
  board.setHeartbeatMessageWaiting(msgcount > 0);
#else
  (void)msgcount;
#endif
}

void UITask::msgRead(int msgcount) {
  _msgcount = msgcount;
  showMessageWaiting(msgcount);
  if (msgcount == 0) {
    clearMsgPreview();
  }
}

void UITask::clearMsgPreview() {
  _origin[0] = 0;
  _msg[0] = 0;
  _need_refresh = true;
}

void UITask::newMsg(uint8_t path_len, const char* from_name, const char* text, int msgcount) {
  _msgcount = msgcount;
  showMessageWaiting(msgcount);

  // #2855: no vibration here. newMsg() runs for every stored message, whatever the notify
  // scope said; the motor is reached only from notify(), through vibrateFor().

  if (path_len == 0xFF) {
    sprintf(_origin, "(F) %s", from_name);
  } else {
    sprintf(_origin, "(%d) %s", (uint32_t) path_len, from_name);
  }
  StrHelper::strncpy(_msg, text, sizeof(_msg));

  if (_display != NULL) {
    if (!_display->isOn() && !hasConnection()) {
      _display->turnOn();
    }
    if (_display->isOn()) {
    _auto_off = millis() + AUTO_OFF_MILLIS;  // extend the auto-off timer
    _need_refresh = true;
    }
  }
}

void UITask::renderBatteryIndicator(uint16_t batteryMilliVolts) {
  // Convert millivolts to percentage
#ifndef BATT_MIN_MILLIVOLTS
  #define BATT_MIN_MILLIVOLTS 3000
#endif
#ifndef BATT_MAX_MILLIVOLTS
  #define BATT_MAX_MILLIVOLTS 4200
#endif
  const int minMilliVolts = BATT_MIN_MILLIVOLTS;
  const int maxMilliVolts = BATT_MAX_MILLIVOLTS;
  int batteryPercentage = ((batteryMilliVolts - minMilliVolts) * 100) / (maxMilliVolts - minMilliVolts);
  if (batteryPercentage < 0) batteryPercentage = 0; // Clamp to 0%
  if (batteryPercentage > 100) batteryPercentage = 100; // Clamp to 100%

  // battery icon
  int iconWidth = 24;
  int iconHeight = 12;
  int iconX = _display->width() - iconWidth - 5; // Position the icon near the top-right corner
  int iconY = 0;
  _display->setColor(UIColor::primary_txt);

  // battery outline
  _display->drawRect(iconX, iconY, iconWidth, iconHeight);

  // battery "cap"
  _display->fillRect(iconX + iconWidth, iconY + (iconHeight / 4), 3, iconHeight / 2);

  // fill the battery based on the percentage
  int fillWidth = (batteryPercentage * (iconWidth - 4)) / 100;
  _display->fillRect(iconX + 2, iconY + 2, fillWidth, iconHeight - 4);
}

void UITask::renderCurrScreen() {
  if (_display == NULL) return;  // assert() ??

  char tmp[80];
  if (_alert[0]) {
    _display->setTextSize(1.4);
    uint16_t textWidth = _display->getTextWidth(_alert);
    _display->setCursor((_display->width() - textWidth) / 2, 22);
    _display->setColor(UIColor::warning_txt);
    _display->print(_alert);
    _alert[0] = 0;
    _need_refresh = true;
    return;
  } else if (_origin[0] && _msg[0]) { // message preview
    // render message preview
    _display->setCursor(0, 0);
    _display->setTextSize(1);
    _display->setColor(UIColor::primary_txt);
    _display->print(_node_prefs->node_name);

    _display->setCursor(0, 12);
    _display->setColor(UIColor::secondary_txt);
    _display->print(_origin);
    _display->setCursor(0, 24);
    _display->print(_msg);

    _display->setCursor(_display->width() - 28, 9);
    _display->setTextSize(2);
    _display->setColor(UIColor::primary_txt);
    sprintf(tmp, "%d", _msgcount);
    _display->print(tmp);
    _display->setColor(UIColor::secondary_txt); // last color will be kept on T114
  } else if ((millis() - ui_started_at) < BOOT_SCREEN_MILLIS) { // boot screen
    // #822: the one shared splash. _version_info is "<mc ver> (<build date>)";
    // the component takes the two apart rather than re-deriving them here.
    // #2383: MESHCORE_VERSION -- this field renders as "on MeshCore <v>".
    offband::SplashInfo si( nullptr, MESHCORE_VERSION, FIRMWARE_BUILD_DATE );
    offband::drawSplash(*_display, si);
  } else {  // home screen
    // node name
    _display->setCursor(0, 0);
    _display->setTextSize(1);
    _display->setColor(UIColor::primary_txt);
    _display->print(_node_prefs->node_name);

    // battery voltage
    renderBatteryIndicator(_board->getBattMilliVolts());

    // freq / sf
    _display->setCursor(0, 20);
    _display->setColor(UIColor::secondary_txt);
    sprintf(tmp, "FREQ: %06.3f SF%d", _node_prefs->freq, _node_prefs->sf);
    _display->print(tmp);

    // bw / cr
    _display->setCursor(0, 30);
    sprintf(tmp, "BW: %03.2f CR: %d", _node_prefs->bw, _node_prefs->cr);
    _display->print(tmp);

    // BT pin
    if (!_connected && the_mesh.getBLEPin() != 0) {
      _display->setColor(UIColor::warning_txt);
      _display->setTextSize(2);
      _display->setCursor(0, 43);
      sprintf(tmp, "Pin:%d", the_mesh.getBLEPin());
      _display->print(tmp);
      _display->setColor(UIColor::primary_txt);
    } else {
      _display->setColor(UIColor::primary_txt); 
    }
  }
  _need_refresh = false;
}

#ifdef STATUS_LED_RGB
// #2874: UITask writes none of the three pins. It asks NRF52Board's RGB driver for a color, and
// the driver dips it to dark in the heartbeat window, blinks plain green when no color is lit,
// and applies #2074's "LED off" in one place (owner, #2819). Writing the pins here took the
// heartbeat pin onto PWM and the blink never showed.
#if !defined(OFFBAND_RGB_STATUS_LED)
  #error "STATUS_LED_RGB needs NRF52Board's RGB driver (OFFBAND_RGB_STATUS_LED); see #2874"
#endif
static void statusLedSteady(uint8_t r, uint8_t g, uint8_t b) {
  board.setStatusLed(offband::LedRequest::steady(offband::LedRgb{r, g, b}));
}

static void statusLedFlash(uint8_t r, uint8_t g, uint8_t b, int ms) {
  board.setStatusLed(offband::LedRequest::flash(offband::LedRgb{r, g, b}, (uint16_t)ms));
}

static void statusLedNone() { board.setStatusLed(offband::LedRequest::none()); }

static void statusLedWheel(uint8_t pos) {   // smooth hue sweep, 0..255
  if (pos < 85) {
    statusLedSteady(255 - pos * 3, pos * 3, 0);
  } else if (pos < 170) {
    pos -= 85;
    statusLedSteady(0, 255 - pos * 3, pos * 3);
  } else {
    pos -= 170;
    statusLedSteady(pos * 3, 0, 255 - pos * 3);
  }
}
#endif

void UITask::userLedHandler() {
// #275 (P0): on nRF52 the green LED is the ungated heartbeat, driven from the main
// loop by NRF52Board::heartbeatTick(). UITask must NOT also write PIN_STATUS_LED or
// it would contend with (and, when the UI/loop stalls, silently kill) the heartbeat.
// ESP32 keeps its UI-driven status LED unchanged. The RGB branch below is upstream's
// (1.17.0); the guard rides on its #elif so both features coexist.
#ifdef STATUS_LED_RGB
  static bool booted = false;
  static bool flourish_active = false;
  static unsigned long flourish_until = 0;
  static int prev_msgcount = 0;
  static int state = 0;
  static unsigned long next_change = 0;
  static int last_increment = 0;
  static unsigned long next_batt_check = 0;
  static bool low_batt = false;

  unsigned long cur_time = millis();

  if (!booted) {   // color sweep on boot
    booted = true;
    flourish_until = cur_time + 1200;
    flourish_active = true;
  }
  if (_msgcount > prev_msgcount) {   // color sweep when a new message arrives
    flourish_until = cur_time + 800;
    flourish_active = true;
  }
  prev_msgcount = _msgcount;

  if (flourish_active) {
    if (cur_time < flourish_until) {
      statusLedWheel((cur_time % 1200) * 255 / 1200);
      return;
    }
    statusLedNone();
    flourish_active = false;
    state = 0;
    next_change = cur_time;
  }

  if (cur_time > next_batt_check) {   // battery reads are not free, keep them rare
    low_batt = _board->getBattMilliVolts() < LOW_BATT_MILLIVOLTS;
    next_batt_check = cur_time + 60000;
  }

#ifdef EXT_CHRG_DETECT
  // charge status display while docked (skipped when messages are waiting,
  // so the unread indication is never masked)
  static unsigned long next_pwr_check = 0;
  static bool ext_powered = false, ext_charging = false;
  if (cur_time > next_pwr_check) {
    ext_powered = _board->isExternalPowered();
    ext_charging = ext_powered && digitalRead(EXT_CHRG_DETECT) == LOW;
    next_pwr_check = cur_time + 1000;
  }
  if (ext_powered && _msgcount == 0) {
    if (ext_charging) {
      // amber breathing while charging
      int ph = cur_time % 2000;
      int v = ph < 1000 ? ph : 2000 - ph;
      uint8_t lvl = (uint8_t)(v * 255 / 1000);
      statusLedSteady(lvl, (uint8_t)(lvl * 35 / 100), 0);   // a zero level is still lit
    } else {
      statusLedSteady(0, 40, 0);   // dim solid green: charge complete
    }
    state = 0;
    next_change = cur_time;
    return;
  }
#endif

  if (cur_time > next_change) {
    if (state == 0) {
      state = 1;
      last_increment = (_msgcount > 0) ? LED_ON_MSG_MILLIS : LED_ON_MILLIS;
      next_change = cur_time + last_increment;
      // A flash, not a steady color: the driver holds one that would start inside a heartbeat
      // dip until the dip ends, then shows its full length (plan R5). The 4 s cycle is a whole
      // number of heartbeat periods, so without that a color could keep landing in the dip.
      if (low_batt) {
        statusLedFlash(255, 0, 0, last_increment);      // red: battery low
      } else if (_msgcount > 0) {
        statusLedFlash(255, 90, 0, last_increment);     // amber: unread messages
      } else if (_connected) {
        statusLedFlash(0, 0, 255, last_increment);      // blue: app connected
      } else {
        statusLedFlash(0, 255, 0, last_increment);      // green: heartbeat
      }
    } else {
      state = 0;
      next_change = cur_time + LED_CYCLE_MILLIS - last_increment;
      statusLedNone();   // ends no flash: the driver times the flash it was given
    }
  }
#elif defined(PIN_STATUS_LED) && !defined(NRF52_PLATFORM)
  static int state = 0;
  static int next_change = 0;
  static int last_increment = 0;

  int cur_time = millis();
  if (cur_time > next_change) {
    if (state == 0) {
      state = 1;
      if (_msgcount > 0) {
        last_increment = LED_ON_MSG_MILLIS;
      } else {
        last_increment = LED_ON_MILLIS;
      }
      next_change = cur_time + last_increment;
    } else {
      state = 0;
      next_change = cur_time + LED_CYCLE_MILLIS - last_increment;
    }
    // #2074: honors the operator's setting, same as every other LED in the tree.
    if (board.isLedEnabled()) digitalWrite(PIN_STATUS_LED, state == LED_STATE_ON);
  }
#endif
}

/* 
  hardware-agnostic pre-shutdown activity should be done here 
*/
void UITask::shutdown(bool restart){

  #ifdef PIN_BUZZER
  /* note: we have a choice here -
     we can do a blocking buzzer.loop() with non-deterministic consequences
     or we can set a flag and delay the shutdown for a couple of seconds
     while a non-blocking buzzer.loop() plays out in UITask::loop()
  */
  buzzer.shutdown();
  uint32_t buzzer_timer = millis(); // fail-safe shutdown
  while (buzzer.isPlaying() && (millis() - 2500) < buzzer_timer)
    buzzer.loop();

  #endif // PIN_BUZZER

  if (restart) {
    _board->reboot();
  } else {
    // Power off board including radio, display, GPS and components
    _board->powerOff();
  }
}

void UITask::loop() {
  #ifdef PIN_USER_BTN
    if (_userButton) {
      _userButton->update();
    }
  #endif
  #ifdef PIN_USER_BTN_ANA
    if (_userButtonAnalog) {
      _userButtonAnalog->update();
    }
  #endif
  userLedHandler();

#if defined(OFFBAND_LOW_BATT_HANDOFF)
  offband::lowBattHandoffTick(*_board);  // #2769: the running cutoff, handing off to SafeBoot
#endif

#ifdef PIN_BUZZER
  if (buzzer.isPlaying())  buzzer.loop();
#endif

  if (_display != NULL && _display->isOn()) {
    static bool _firstBoot = true;
    if(_firstBoot && (millis() - ui_started_at) >= BOOT_SCREEN_MILLIS) {
      _need_refresh = true;
      _firstBoot = false;
    }
    if (millis() >= _next_refresh && _need_refresh) {
      _display->startFrame();
      renderCurrScreen();
      _display->endFrame();

      _next_refresh = millis() + 1000;   // refresh every second
    }
#ifdef KEEP_DISPLAY_ON_USB
    // Opt-in: refresh the auto-off deadline while externally powered, so the
    // timer counts from the moment external power is removed. Off by default
    // because OLED panels burn in quickly; only enable for LCD targets or
    // where the display is replaceable.
    if (board.isExternalPowered()) {
      _auto_off = millis() + AUTO_OFF_MILLIS;
    }
#endif
    if (millis() > _auto_off) {
      _display->turnOff();
    }
  }
}

void UITask::handleButtonAnyPress() {
  MESH_DEBUG_PRINTLN("[btn] edge: a press was seen (count not yet resolved)");
  // called on any button press before other events, to wake up the display quickly
  // do not refresh the display here, as it may block the button handler
  if (_display != NULL) {
    _displayWasOn = _display->isOn();  // Track display state before any action
    if (!_displayWasOn) {
      _display->turnOn();
    }
    _auto_off = millis() + AUTO_OFF_MILLIS;   // extend auto-off timer
  }
}

void UITask::handleButtonShortPress() {
  if (_display != NULL) {
    // Display housekeeping is NOT an assignable action -- it is how the screen
    // behaves, not what the button "does". Runs regardless of the assignment.
    if (_displayWasOn) {
      if (_origin[0] && _msg[0]) {
        clearMsgPreview();
      } else {
        _need_refresh = true;
      }
    } else {
      _need_refresh = true; // display just turned on, so we need to refresh
    }
    // Note: Display turn-on and auto-off timer extension are handled by handleButtonAnyPress
  }
  // #509: single press is UNASSIGNED by default -- the owner requires it be opt-in,
  // never defaulted on. runButtonAction() no-ops on ACTION_NONE.
  runButtonAction(OFFBAND_UI_SEQ_SINGLE, _node_prefs->button_actions[OFFBAND_UI_SEQ_SINGLE]);
}

void UITask::handleButtonDoublePress() {
  runButtonAction(OFFBAND_UI_SEQ_DOUBLE, _node_prefs->button_actions[OFFBAND_UI_SEQ_DOUBLE]);
}

// #509: THE BUTTON-ACTION DISPATCH TABLE.
//
// Every press sequence resolves through here instead of doing a fixed thing, so a
// sequence can be reassigned from the client (0xC5 matrix SET) without touching any
// handler. Adding an action means adding one case; adding a device means reusing
// this whole block. Previously each handler hardcoded its own behaviour, which is
// what made the matrix unassignable.
//
// LONG PRESS IS DELIBERATELY ABSENT. It is the CLI-rescue / power-off escape hatch
// and must never be remappable, or a bad assignment could leave a board with no way
// back. handleButtonLongPress() keeps its fixed behaviour.
//
// Actions unsupported by the hardware no-op safely here; the 0xC5 SET path is what
// REFUSES them up front with a typed reason, so the client can say why.
static const char* seqName(uint8_t seq) {
  switch (seq) {
    case OFFBAND_UI_SEQ_SINGLE: return "SINGLE";
    case OFFBAND_UI_SEQ_DOUBLE: return "DOUBLE";
    case OFFBAND_UI_SEQ_TRIPLE: return "TRIPLE";
    case OFFBAND_UI_SEQ_QUAD:   return "QUAD";
    default:                    return "?";
  }
}
static const char* actionName(uint8_t a) {
  switch (a) {
    case OFFBAND_UI_ACTION_NONE:         return "NONE";
    case OFFBAND_UI_ACTION_ADVERT:       return "ADVERT";
    case OFFBAND_UI_ACTION_GPS_TOGGLE:   return "GPS_TOGGLE";
    case OFFBAND_UI_ACTION_CYCLE_SCOPE:  return "CYCLE_SCOPE";
    case OFFBAND_UI_ACTION_BATTERY_BEEP: return "BATTERY_BEEP";
    case OFFBAND_UI_ACTION_CYCLE_ALERT:  return "CYCLE_ALERT";
    default:                             return "?";
  }
}

void UITask::runButtonAction(uint8_t seq, uint8_t action) {
  // #509: ONE line naming the press sequence AND what it resolved to, in words.
  // "action=3 dispatched" could not answer the only question that matters when a
  // press appears to do nothing: was it even detected as a TRIPLE? Now it says so.
  MESH_DEBUG_PRINTLN("[btn] %s press -> %s (seq=%d action=%d)",
                     seqName(seq), actionName(action), (int)seq, (int)action);
  switch (action) {
    case OFFBAND_UI_ACTION_NONE:
      break;                       // unassigned -- the default for single press

    case OFFBAND_UI_ACTION_ADVERT:
      confirmAck();
      if (the_mesh.advert()) {
        MESH_DEBUG_PRINTLN("Advert sent!");
        sprintf(_alert, "Advert sent!");
      } else {
        MESH_DEBUG_PRINTLN("Advert failed!");
        sprintf(_alert, "Advert failed..");
      }
      _need_refresh = true;
      break;

    case OFFBAND_UI_ACTION_GPS_TOGGLE:
      if (_sensors != NULL) {
        int num = _sensors->getNumSettings();
        for (int i = 0; i < num; i++) {
          if (strcmp(_sensors->getSettingName(i), "gps") == 0) {
            if (strcmp(_sensors->getSettingValue(i), "1") == 0) {
              _sensors->setSettingValue("gps", "0");
              confirmAck();
              sprintf(_alert, "GPS: Disabled");
            } else {
              _sensors->setSettingValue("gps", "1");
              confirmAck();
              sprintf(_alert, "GPS: Enabled");
            }
            break;
          }
        }
      }
      _need_refresh = true;
      break;

    case OFFBAND_UI_ACTION_CYCLE_SCOPE:
      cycleNotifyScope();
      break;

    case OFFBAND_UI_ACTION_CYCLE_ALERT:
      cycleAlertOutput();
      break;

    case OFFBAND_UI_ACTION_BATTERY_BEEP:
      // Audible battery read for a screenless device: one chirp per 25%, so 4 chirps
      // is full and 1 is nearly flat. Countable without looking at anything.
      #ifdef PIN_BUZZER
      {
        uint16_t mv = getBattMilliVolts();
        int pct = ((int)mv - BATT_MIN_MILLIVOLTS) * 100 / (BATT_MAX_MILLIVOLTS - BATT_MIN_MILLIVOLTS);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        int chirps = (pct / 25) + 1;      // 1..5, never zero so "flat" is still audible
        if (chirps > 4) chirps = 4;
        // #2855 (plan R1): under vibe only the chirps become clicks, same count.
        if (!confirmByPulse((uint8_t)chirps)) {
          for (int i = 0; i < chirps; i++) {
            buzzer.play("bat:d=32,o=7,b=200:c");
            uint32_t t0 = millis();
            while (buzzer.isPlaying() && (millis() - t0) < 400) buzzer.loop();
            delay(90);
          }
        }
        sprintf(_alert, "Batt: %d%%", pct);
        _need_refresh = true;
      }
      #endif
      break;

    default:
      MESH_DEBUG_PRINTLN("UITask: unknown button action %d ignored", (int)action);
      break;
  }
}

// #2855 (plan R1): a button confirmation is not an alert. It sounds under every alert output
// except vibe only, where it becomes `pulses` short clicks instead, so every state change
// stays observable on a headless board (#509). Returns true when it pulsed, so the caller
// skips its sound.
bool UITask::confirmByPulse(uint8_t pulses) {
#ifdef HAS_DRV2605
  if (_node_prefs != NULL && _node_prefs->alert_output == offband::ALERT_OUTPUT_VIBE) {
    const DRV2605Vibration::Result r = vibration.pulse(pulses);
    MESH_DEBUG_PRINTLN("[alert] confirm pulses=%d motor=%s", (int)pulses,
                       DRV2605Vibration::resultName(r));
    return true;
  }
#else
  (void)pulses;
#endif
  return false;
}

// The advert and GPS confirmations, which used notify(ack). They no longer go through the
// alert decision, so Off does not silence them; on the tune engine they keep the client's
// chosen ack tune.
void UITask::confirmAck() {
  if (confirmByPulse(1)) return;
#if defined(PIN_BUZZER) && defined(OFFBAND_UI_ORIG_TUNE_ENGINE)
  _tones.playEvent(offband::ToneEvent::Ack);
#elif defined(PIN_BUZZER)
  buzzer.play("ack:d=32,o=8,b=120:c");
#endif
}

// #2855 (plan A4, absorbs #658): step the alert output 0 -> 1 -> 2 -> 3 -> 0, save it through
// the mesh's one setter, and confirm the value it landed on: value + 1 notes, or under vibe
// only, 3 clicks.
void UITask::cycleAlertOutput() {
  if (_node_prefs == NULL) return;
  const uint8_t now = the_mesh.setAlertOutput(offband::alertOutputNext(_node_prefs->alert_output));
  static const char* const kNames[] = {"TUNE+VIBE", "TUNE", "VIBE", "OFF"};
  MESH_DEBUG_PRINTLN("[btn] alert output -> %s (%d)", kNames[now & 3], (int)now);
  sprintf(_alert, "Alerts: %s", kNames[now & 3]);
  _need_refresh = true;
  if (confirmByPulse(now + 1)) return;
#ifdef PIN_BUZZER
  static const char* const kCues[] = {
      "alert0:d=32,o=7,b=180:c",
      "alert1:d=32,o=7,b=180:c,c",
      "alert2:d=32,o=7,b=180:c,c,c",
      "alert3:d=32,o=7,b=180:c,c,c,c",
  };
  buzzer.play(kCues[now & 3]);
#endif
}

// #510: cycle notification scope ALL -> SELF -> NONE -> ALL. Extracted from the
// triple-press handler so it can be ASSIGNED to any sequence, not just triple.
void UITask::cycleNotifyScope() {
  // #510: cycle notification scope ALL -> SELF -> NONE -> ALL.
  //
  // This replaces the old binary buzzer Off/On toggle, which had a real defect on a
  // screenless board: turning the buzzer OFF played no sound and wrote its status to
  // _alert, which renders nowhere under NullDisplayDriver. The success condition was
  // indistinguishable from a no-op, so the natural response was to press again -- which
  // turned it back on. Every state below is therefore announced AUDIBLY and distinctly.
  //
  // NONE is the hard case: the confirmation is the thing being disabled. It is announced
  // by playing its descending cue BEFORE the mute takes effect, then draining the buzzer
  // so the tone is not cut off mid-note.
  #ifdef PIN_BUZZER
    // #606: through the shared helper, not `(scope + 1) % COUNT`. COUNT grew to 4 when
    // Inherit was added, so the arithmetic that used to live here would have added a
    // fourth stop to the triple-press cycle -- a scope that does nothing until
    // per-channel modes are set. nextNotifyScope() is the one cycle, is host-tested, and
    // ui-new's badge control already calls it; ui-orig doing its own arithmetic was a
    // latent drift between the two.
    uint8_t scope = offband::nextNotifyScope(_node_prefs->notify_scope);
    _node_prefs->notify_scope = scope;

    switch (scope) {
      case NOTIFY_SCOPE_ALL:
        buzzer.quiet(false);
        // rising three-note: "everything is on"
        if (!confirmByPulse(3)) buzzer.play("scopeAll:d=32,o=6,b=180:c,e,g");
        sprintf(_alert, "Notify: ALL");
        break;
      case NOTIFY_SCOPE_SELF:
        buzzer.quiet(false);
        // single mid note: "only for me"
        if (!confirmByPulse(1)) buzzer.play("scopeSelf:d=16,o=6,b=180:e");
        sprintf(_alert, "Notify: SELF");
        break;
      case NOTIFY_SCOPE_NONE:
      default:
        // Announce BEFORE muting, else the cue never sounds. Drain it with a bounded
        // loop (same fail-safe shape as shutdown()) so the mute lands after the tone.
        buzzer.quiet(false);
        if (!confirmByPulse(2)) buzzer.play("scopeNone:d=32,o=6,b=180:g,e,c");
        {
          uint32_t drain_start = millis();
          while (buzzer.isPlaying() && (millis() - drain_start) < 1500) buzzer.loop();
        }
        buzzer.quiet(true);
        sprintf(_alert, "Notify: NONE");
        break;
    }

    // #510: log the RESULTING state, not just that a change happened. The tone tells
    // you something moved if you are listening; this tells you WHERE it landed, which
    // is the only durable record on a device with no screen.
    MESH_DEBUG_PRINTLN("[btn] notify scope -> %s (%d), buzzer quiet=%d",
                       scope == NOTIFY_SCOPE_ALL  ? "ALL"  :
                       scope == NOTIFY_SCOPE_SELF ? "SELF" : "NONE",
                       (int)scope, buzzer.isQuiet() ? 1 : 0);

    // Keep the low-level mute flag consistent with the scope so a reboot restores the
    // same audible behaviour: NONE persists as quiet, ALL/SELF persist as un-quiet and
    // let the per-message scope check decide.
    _node_prefs->buzzer_quiet = buzzer.isQuiet();
    the_mesh.savePrefs();
    _need_refresh = true;
#endif
}

void UITask::handleButtonTriplePress() {
  runButtonAction(OFFBAND_UI_SEQ_TRIPLE, _node_prefs->button_actions[OFFBAND_UI_SEQ_TRIPLE]);
}

void UITask::handleButtonQuadruplePress() {
  runButtonAction(OFFBAND_UI_SEQ_QUAD, _node_prefs->button_actions[OFFBAND_UI_SEQ_QUAD]);
}

void UITask::handleButtonLongPress() {
  MESH_DEBUG_PRINTLN("[btn] LONG press -> fixed (rescue/power-off, not assignable)");
  if (millis() - ui_started_at < 8000) {   // long press in first 8 seconds since startup -> CLI/rescue
    the_mesh.enterCLIRescue();
  } else {
    shutdown();
  }
}

// #510: apply the mute to the buzzer DRIVER, not just the pref. Without this a scope
// set over 0xC5 records the value and leaves the hardware muted until the next reboot.
void UITask::applyBuzzerMute(bool quiet) {
#ifdef PIN_BUZZER
  buzzer.quiet(quiet);
#else
  (void)quiet;
#endif
}
