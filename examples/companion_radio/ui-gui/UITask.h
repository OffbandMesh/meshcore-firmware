#pragma once

// The on-device GUI's UI task (Feature #1313). GUI envs compile this in place
// of ui-new/UITask, with the same surface main.cpp drives, so main.cpp needs
// no GUI-specific code.
//
// Epic A brought up the panel, LVGL, input, power and themes; Epic D adds the
// screens (GuiShell): the status bar, Home, Lock, and the chat screens.

#include <helpers/ContactInfo.h>
#include <helpers/FixedEventQueue.h>
#include <helpers/SensorManager.h>
#include <helpers/gui/GuiTheme.h>
#include <helpers/gui/GuiViews.h>
#include <helpers/gui/InputMap.h>
#include <helpers/gui/InputTiming.h>
#include <helpers/ui/BatteryGauge.h>
#include <helpers/ui/LowBattCutoff.h>   // #1667: the cutoff debounces
#include <helpers/ui/DisplayDriver.h>

#include "../AbstractUITask.h"
#include "../NodePrefs.h"
#include "BootScreen.h"
#include "Screens.h"

#ifdef PIN_BUZZER
  #include <helpers/ui/buzzer.h>
  #include <helpers/ui/Tunes.h>   // #2086: the trigger plays a builtin by id
  #include "../ToneEngine.h"      // #2614: every event plays through the shared engine
#endif

class UITask : public AbstractUITask, public ShellModel {
public:
  UITask(mesh::MainBoard* board, MultiSerialInterface* serial) : AbstractUITask(board, serial) {}

  void begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs);

  void setAlwaysOn(bool on) { _always_on = on; }
  bool displaySupportsRotation() const { return false; }  // Epic H
  void requestRotation(uint8_t deg) { (void)deg; }

  void msgRead(int msgcount) override;
  void newMsg(uint8_t path_len, const char* from_name, const char* text, int msgcount) override;
  // Epic Z: noted here, offered to the shell on the next loop pass (the banner).
  void messageStored(uint32_t seq, bool mentions_self) override {
    _banner_seq = seq;
    _banner_mention = mentions_self;
  }
  // Epic Z Z4 (#2633): a sender's first held message. MyMesh plays the DM sound beside
  // this call; here the banner is noted for the next loop pass, as messageStored's is.
  void notifyIntro(const char* name, uint8_t held) override {
    (void)held;
    if (name) snprintf(_banner_intro, sizeof _banner_intro, "%s", name);
  }
  void notify(UIEventType t = UIEventType::none) override;
  void applyBuzzerMute(bool quiet) override;
  // Epic Y (#2632): Settings › Experimental, on every GUI board, buzzer or not (owner,
  // "All GUI boards"). Outside the PIN_BUZZER block on purpose: inside it, a board
  // without a buzzer kept the default conferenceOn() of true and had no switch.
  bool conferenceOn() const override;
  bool hasConferenceSwitch() const override { return true; }   // #2642
  bool setConferenceFromApp(bool on, uint8_t* joined, uint8_t* already, uint8_t* skipped) override;
#ifdef PIN_BUZZER
  // #2086: the trigger seam, at Trigger priority so the next arriving message cannot cut it
  // off. Whether a board ever calls it is MyMesh's OFFBAND_TUNE_TRIGGER, not this.
  bool playTriggerTune() override;
  // #2614: a channel message, resolved against its channel's own tune (#1523). Whether it
  // alerts at all was decided in MyMesh before this is called.
  void notifyChannel(uint8_t channel_idx) override;
  // #2614: the client reaches the tune table, event tunes, slots and auditions through this;
  // MyMesh offers tunes (OFFBAND_CAP2_TUNES) only when it is non-null.
  offband::ToneEngine* toneEngine() override { return &_tones; }
#endif
  void loop() override;

  // ShellModel: what the screens read and do.
  const offband::gui::MsgStore& store() override;
  offband::gui::NotifyMode threadMode(int thread) override;
  void threadOpened(int thread) override;
  void routeMeta(int thread, char* out, size_t n) override;
  int zone() override { return _prefs ? _prefs->ui_tz : 0; }
  void setZone(int index) override;
  int gpsZone() override;
  size_t sensorReadings(offband::gui::SensorReading* out, size_t max) override;
  int sensorCount() override;
  const char* sensorName(uint8_t channel) override;
  bool gpsLines(char* fix, size_t fn, char* alt, size_t an, char* next, size_t nn) override;
  bool gpsLiveFix() override;
  uint32_t utcNow() override;
  void sendAdvert() override;
  void loraPopover() override { openLoraPopover(); }
  size_t composeBudget(int thread) override;
  const char* cannedText(int i) override;
  size_t recentSenders(int thread, const char** out, size_t max) override;
  bool sendText(int thread, const char* text, size_t len) override;
  uint8_t dmAttempt(uint32_t seq) override;
  void resend(uint32_t seq) override;
  void setThreadMode(int thread, offband::gui::NotifyMode m) override;
  const char* nodeName() override { return _prefs ? _prefs->node_name : ""; }
  const offband::gui::NodeRow* nodeRows(size_t* total) override;
  uint8_t radioSf() override { return _prefs && _prefs->sf ? _prefs->sf : 12; }
  bool nodeDetail(const uint8_t* key, NodeDetail* out) override;
  void detailOpened(const uint8_t* key) override;
  bool startNodeAct(const uint8_t* key, NodeAct a, const char* password) override;
  void nodeActState(NodeAct a, ActView* out) override;
  const char* savedPassword(const uint8_t* key) override;
  int openDm(const uint8_t* key) override;
  size_t introRequests(IntroReq* out, size_t max) override;   // Epic Z Z4
  bool acceptIntro(const uint8_t* key) override;
  void declineIntro(const uint8_t* key) override;
  bool ownPos(offband::gui::GeoPos* out) override;
  offband::gui::RadioValues radioValues() override;
  int8_t txMax() override;
  bool saveRadio(const offband::gui::RadioValues& v) override;
  void setupSummary(SetPage page, char* out, size_t n) override;
  offband::gui::GuiPrefs& guiPrefs() override;
  void prefsChanged() override;
  void savePrefsNow() override;
  bool pressCaughtInRefresh() override;   // #2430
  offband::gui::NodeSettings nodeSettings() override;
  void setNodeSettings(const offband::gui::NodeSettings& s) override;
  void radioStats(offband::gui::RadioStats* out) override;
  const uint8_t* selfKey() override;
  uint16_t screenOffSecs() override;
  void setScreenOffSecs(uint16_t secs) override;
  bool buzzerOn() override;
  void setBuzzerOn(bool on) override;
#ifdef PIN_BUZZER
  // Settings › Sounds and a channel's Sound (#2616), through the shared tune engine.
  bool tunesOn() override { return true; }
  int listTunes(uint8_t* ids, int max) override;
  void tuneLabel(uint8_t id, char* out, size_t n) override;
  uint8_t eventTune(offband::ToneEvent ev) override;
  bool setEventTune(offband::ToneEvent ev, uint8_t id) override;
  void previewTune(uint8_t id) override;
  void stopTune() override;
  bool channelTune(int thread, uint8_t* stored) override;
  bool setChannelTune(int thread, uint8_t stored) override;
#endif
  void deviceInfo(DeviceInfo* out) override;
  void setBleOn(bool on) override;
  bool setBlePin(uint32_t pin) override;
  void setWifiOn(bool on) override;
#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  void wifiListOpen() override;
  void wifiListClose() override;
  void wifiLookAgain() override;
  offband::WifiLook wifiLook() override;
  const offband::WifiNetworkList* wifiNetworks() override;
  void wifiPick(const char* ssid, const char* password) override;
  void wifiPickCancel() override;
  offband::WifiPick wifiPicked() override;
  offband::WifiJoinFail wifiPickFail() override;
  bool wifiPickSaved() override;
  bool wifiSave(const char* ssid, const char* password) override;
  bool wifiForget() override;
#endif
  bool setFullMv(uint16_t mv) override;
  void learnFullAgain() override;
  bool setBatteryCapacity(uint16_t mah) override;
  bool setLogLevel(int index) override;
  bool advertNow() override;
  bool syncTimeFromGps() override;
  void reboot() override;
  uint16_t deleteAllPaths() override;
  int channelSlots(offband::gui::ChannelSlot* out, int max) override;
  StickyKeys stickyKeys() override;   // Epic Q (#1740)
  StickyKeys holdSymbols() override;
  bool altPicksReply() override;
  uint8_t latchedMods() override;
  bool conferenceSwitch() override;   // Epic Y (#2632)
  void setConferenceSwitch(bool on, offband::gui::ConferenceResult* out) override;
  int addChannel(int slot, const char* name, const uint8_t key[offband::gui::kChannelKeyLen]) override;
  void newChannelKey(uint8_t out[offband::gui::kChannelKeyLen]) override;
  bool channelOf(int thread, uint8_t key[offband::gui::kChannelKeyLen], bool* is_private) override;
  bool leaveChannel(int thread) override;
  bool channelHeld(const uint8_t key[offband::gui::kChannelKeyLen]) override;
#ifdef PIN_SD_CS
  bool sdSlot() override { return true; }
  void sdView(SdView* out) override;
  bool sdFormat() override;
  // A copy still running after this long shows the notice (mockup 6). Two
  // seconds: shorter than anyone waits wondering, longer than a quick catch-up.
  static constexpr uint32_t kSdNoticeMs = 2000;
#endif

private:
  void fillNodeRow(const ContactInfo& ci, offband::gui::NodeRow& r, uint8_t* key_copy, uint32_t now, bool clock_ok);
  void pollNodeActs(uint32_t now);
  void loadPasswords();
  void savePasswords();
  void pollButtons(uint32_t now);
  void pollKeys(uint32_t now);   // the T-Deck's keyboard and trackball (J4 #1727)
  void pollTouchLate(uint32_t now);
#ifdef OFFBAND_BENCH_SOAK
  void pollSoak(uint32_t now);   // #2674 E1
#endif
  void attachTouch();
  void logTouchProbe();
  void logTouchInfo();   // the CST66xx's info block, once the driver is up (#2110)
  void handle(offband::gui::InputEvent ev, uint32_t now);
  void applyScreen(offband::gui::ScreenState s);
  void toggleBuzzer();
  bool buzzerQuiet();
  uint32_t idleMs(uint32_t now) const;
  uint8_t litPercent() const;   // Display › Brightness
  uint32_t dimMs() const;       // Display › Dim after; 0 never
  bool clock12h() const;        // Display › Clock
  void pollNewNodes(uint32_t now);   // Messages & alerts › New node discovered
  StatusReadings statusReadings(uint32_t now);
  void homeData(HomeData* d);
  void lockData(LockData* d);
  void openLoraPopover();
  int channelSlot(int thread);   // the channel slot behind a channel thread, or -1
  bool sendDirect(int thread, const char* text, uint32_t timestamp, uint8_t attempt, uint32_t* timeout_ms);
  void pollDmRetries(uint32_t now);
  bool gpsEnabled() const;
  uint8_t battPercent() const;
  void lowBatteryShutdown(uint16_t mv);   // doesn't return
#if defined(OFFBAND_CUTOFF_TO_SAFEBOOT)
  uint32_t paintLowBatteryScreen(uint16_t mv);   // #2648
#endif
  void savePending();                     // idle-saved prefs and passwords, now
  offband::gui::BootFacts bootFacts();    // what setup left behind (G6)

#ifdef PIN_BUZZER
  genericBuzzer _buzzer;
  offband::ToneEngine _tones;   // #2614: every tune event plays through it
#endif
  uint32_t _started_at = 0;

  DisplayDriver* _display = nullptr;
  SensorManager* _sensors = nullptr;
  NodePrefs* _prefs = nullptr;
  bool _gui_ok = false;
  bool _touch_ok = false;
  uint32_t _touch_probed = 0;       // the last late look for the touch chip
  bool _kb_ok = false;              // a T-Deck keyboard is answering
  uint32_t _kb_polled = 0;
  // Epic Q (#1740): the keyboard mode last logged and the latches last shown,
  // so a change is logged once and the compose marks redraw only on a change.
  uint8_t _kb_mode_seen = 0xFF;
  uint8_t _kb_latch_seen = 0;
  bool _kb_mode_relogged = false;
  void applyStickyKeys();
  StickyKeys rawKeyFeature(uint8_t setting);
  uint8_t _track_carry[4] = {};     // trackball pulses short of a step, per direction
#ifdef OFFBAND_GUI_PERF
  // Diag builds (#1727): one roll's edges and steps, logged once it stops.
  uint32_t _tb_edges[4] = {}, _tb_rises[4] = {}, _tb_steps[4] = {};
  uint32_t _tb_first = 0, _tb_last = 0;
#endif
  bool _always_on = false;
  bool _pocket_locked = false;  // USR long hold: off, and only USR wakes it
  bool _prefs_dirty = false;    // a GUI pref changed; saved when the device is idle
  bool _wifi_off_after_restart = false;   // #2117: Wi-Fi was on before an unclean reset
  int _unread = 0;
  uint32_t _banner_seq = 0;      // Epic Z: the newest stored message not yet offered; 0: none
  bool _banner_mention = false;  // its mention match
  char _banner_intro[32] = "";   // Epic Z Z4: a request's sender not yet offered; "": none

  GuiShell _shell;
  BootScreen _boot;
  uint32_t _next_boot_rows = 0;
  offband::gui::DmRetry _dm[8];   // DMs sent from the device, awaiting their ACK
  offband::gui::NodeRow* _node_rows = nullptr;   // MAX_CONTACTS rows, in PSRAM (Epic E)
  uint8_t (*_node_keys)[32] = nullptr;           // the rows' keys, copied
  // The open detail's actions (E4): one node at a time; results last until
  // another detail opens.
  struct NodeActRun {
    ActView view;
    uint32_t started;    // millis
    uint32_t deadline;   // millis; Failed ("No reply") after it
    uint32_t tag;        // Trace: the reply carries it
  };
  NodeActRun _acts[size_t(NodeAct::Count)] = {};
  uint8_t _act_key[32] = {};
  char _login_pw[offband::gui::kPasswordLen] = {};   // the one in flight, kept if it works
  offband::gui::PasswordBook _passwords;             // owner pick a: plain, per node, on this device
  bool _passwords_loaded = false;
  bool _passwords_dirty = false;                     // saved when idle (#1472)
  offband::gui::AdvertButton _advert;
  offband::BatteryAverage _batt;
  // #1667: the low-battery cutoff needs the low condition SUSTAINED, so the run has
  // to outlive a single loop iteration.
  offband::LowBattCutoffState _low_batt;
  offband::FullPointLearner _full_learner;   // #1254: where this cell's 100% is (Power, G5)
  uint32_t _next_batt_read = 0;
  uint32_t _next_batt_check = 0;   // low-voltage shutdown, every 8 s
  uint32_t _next_status = 0;
  uint32_t _next_screen = 0;
  bool _gps_was_on = false;
  uint32_t _gps_on_at = 0;   // when GPS was last turned on: where seeking starts

  offband::gui::ButtonTracker _usr;
  offband::gui::ClickCounter _usr_clicks;
  offband::gui::ButtonTracker _aux;
  // Buttons pressed while the e-paper panel refreshed, for after it (#2674
  // D2), each with its own time.
  struct ButtonPress {
    offband::gui::InputEvent ev;
    uint32_t at;
  };
  offband::FixedEventQueue<ButtonPress, 8> _held_buttons;
  void button(offband::gui::InputEvent ev, uint32_t now);
  uint32_t _last_input = 0;
  offband::gui::ScreenState _screen = offband::gui::ScreenState::On;
  offband::gui::ThemeId _theme = offband::gui::kDefaultTheme;
  offband::gui::Look _look = offband::gui::kDefaultLook;
  uint32_t _accent_shown = offband::gui::kDefaultAccentRgb;
  uint16_t _rotation = 0;   // Display › Rotation as applied (Epic H)
  // Epic M: the sensors' last reading, taken at most every 5 s.
  static constexpr size_t kSensMax = 24;
  offband::gui::SensorReading _sens[kSensMax] = {};
  size_t _sens_n = 0;
  uint32_t _sens_at = 0;   // millis() of the last reading; 0 = never
  void refreshSensors();
  uint8_t climateChannel();
  int _contacts_seen = -1;   // contacts last counted; -1 before the first count
};
