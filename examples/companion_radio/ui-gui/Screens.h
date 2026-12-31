#pragma once

// The GUI's screens (#1497, PLAN.md §3 D3): the shell (status bar, content,
// tab bar), Home and Lock. Design of record: ObScreen.dc.html (240x320) and
// the owner-approved gap mockups.
//
// Input arrives as Actions (InputMap): Next and Prev move the focus, Open
// presses the focused item, Back returns toward Home. Touch presses items
// directly. On Lock, USR or a swipe up unlocks.

#include <lvgl.h>
#include <stdint.h>

#include <helpers/WifiNetworks.h>
#include <helpers/gui/BleView.h>
#include <helpers/gui/ChannelAdd.h>
#include <helpers/gui/GuiLayout.h>
#include <helpers/gui/GuiPrefs.h>
#include <helpers/gui/GuiSounds.h>
#include <helpers/gui/ConferenceJoin.h>   // Epic Y (#2632): Settings › Experimental
#include <helpers/gui/GuiTheme.h>
#include <helpers/gui/GuiViews.h>
#include <helpers/gui/InputMap.h>
#include <helpers/gui/KeyInput.h>
#include <helpers/gui/Mention.h>
#include <helpers/gui/NodeViews.h>
#include <helpers/gui/TabStrip.h>
#include <helpers/gui/RadarViews.h>
#include <helpers/gui/SensorViews.h>
#include <helpers/gui/SettingsViews.h>
#include <helpers/gui/WifiView.h>

#include "StatusBar.h"

// The shell's tabs, in the bar's order (Epic Z, #2633): one list, host-tested
// in TabStrip.h. A new tab is one more entry there.
using Tab = offband::gui::ShellTab;
constexpr uint8_t kTabCount = uint8_t(Tab::Count);

struct HomeCell {
  char value[16];
  char sub[48];
};

struct HomeData {
  char name[32];
  char key[24];
  HomeCell cells[6];   // Radio, Heard, Unread, GPS, Battery, Airtime
  // Epic M (owner pick 5a): a sensor was found, so the last cell is the
  // consolidated reading ("SENSORS") and a tap opens Setup › Sensors.
  bool sensors;
};

// What a lit lock screen updates each second. Nothing from a message: the
// lock screen shows no text, sender or count (#2218). An e-paper lock screen
// draws none of this either (kLockStatic, Screens.cpp).
struct LockData {
  char clock[12];   // "21:07", or "9:07 PM" (12-hour)
  char sub[64];
  char zone[40];    // "UTC · set a time zone in Display", or the zone's name (#1610)
  bool zone_unset;  // drawn in amber
};

// A node as its detail screen shows it (E4).
struct NodeDetail {
  offband::gui::NodeRow row;   // name, kind, path, heard, SNR, unread (row.key -> key below)
  uint8_t key[32];
  int16_t rssi;                // last heard, when row.snr_known
  char path[80];               // "path: You › Hilltop-2 › Wren"; empty with no route
  bool can_trace;              // a route is known
};

// A message request as DMs lists it (Epic Z, mockup 5): the sender's signed name, or
// "intro-" and the key's first six hex digits; their key; how many messages wait.
struct IntroReq {
  uint8_t key[32];
  char name[32];
  uint8_t held;
};

// The detail's actions (mockups 2-6) and how each stands.
enum class NodeAct : uint8_t { Ping, Trace, Login, Share, Count };
struct ActView {
  enum State : uint8_t { Idle, Busy, Ok, Failed } state;
  uint32_t rtt_ms;           // Ping, Trace: round trip when Ok
  bool login_refused;        // Login Failed: the node answered no (else: no reply)
  uint8_t body[176];         // Ping: the status reply; Trace: the trace reply
  uint8_t len;
  uint32_t done_ms;          // when it finished (Share's "Shared ✓" lasts 2 s)
};

// Setup's pages, in the drawn list's order (Blocked is Contacts, owner pick
// a, 2026-10-17).
enum class SetPage : uint8_t {
  Node, Radio, Stats, Sensors, Sd, Privacy, Contacts, Msg, Display, Conn, Power, Actions, Debug,
  Experimental,   // Epic Y (#2632): before About (owner-approved mockup 1)
  About, Count,
  Theme = 0x40,   // Display › Theme (not in the list)
  Sounds = 0x41,  // Messages › Sounds (#2616, not in the list)
  Network = 0x42, // Connectivity › Network (#2117, not in the list)
  List = 0xFF
};

// Connectivity, Power, Debug and About (G5): what the device reads now.
struct DeviceInfo {
  bool ble_on, phone;                    // Bluetooth on; a phone connected
  offband::BleOffReason ble_reason;      // #2944: why it didn't come on
  uint32_t pin_stored, pin_active;       // pinText()
  uint16_t batt_mv;
  int batt_pct;
  uint16_t full_mv;                      // in effect: learned, pinned, or the board's
  bool full_pinned;
  uint16_t cap_stock;                    // #2312: the stock cell, mAh; 0: the board takes no capacity
  uint16_t cap_mah;                      // the capacity in effect: set here, or the stock cell's
  bool cap_set;                          // set here, not the stock cell
  uint16_t shutdown_mv;                  // 0: none in this build
  uint8_t log_index;                     // logName()
  uint8_t boot_attempt, boot_limit;      // SafeBoot; limit 0: none here
  uint32_t reset_code;                   // resetName()
  char offband[24], meshcore[16], build[32], model[40];
  uint16_t msgs, msgs_cap, contacts, contacts_max;
  // Wi-Fi (Epic W #2117): only on builds with the Wi-Fi link.
  bool wifi_built, wifi_on, wifi_off_after_restart;
  bool wifi_job;        // the switch is off and a job has Wi-Fi (#2955)
  offband::WifiState wifi_state;
  offband::WifiOffReason wifi_reason;
  char wifi_ssid[33];
  char wifi_addr[24];   // "10.0.0.42:5000" while apps can connect, else empty
};

// Settings -> SD card (Epic I, I9 #1705; owner-approved mockups 3 and 4).
struct SdView {
  offband::gui::SdState state;
  bool usage_ok;            // the volume answered
  uint64_t total, free_bytes;
  uint32_t on_card;         // messages the archive holds
  uint16_t waiting;         // card out: messages that copy when it's back
  char card[28];            // "31.9 GB · FAT32", "" if not working
};

// What the screens need from the rest of the firmware. UITask implements it,
// so the screens stay free of the mesh.
class ShellModel {
public:
  virtual const offband::gui::MsgStore& store() = 0;
  virtual offband::gui::NotifyMode threadMode(int thread) = 0;   // All for DMs and rooms
  virtual void threadOpened(int thread) = 0;                     // mark it read
  virtual void routeMeta(int thread, char* out, size_t n) = 0;   // the header's route line
  virtual int zone() = 0;                                        // TimeZones.h index
  virtual void setZone(int index) = 0;                           // saved with the prefs
  virtual int gpsZone() = 0;                                     // the kept position's zone; 0 without
  virtual bool gpsLiveFix() = 0;                                 // GPS on, with a fix now
  virtual uint32_t utcNow() = 0;                                 // the device clock, Unix seconds
  virtual void sendAdvert() = 0;
  virtual void loraPopover() = 0;
  // Compose (D5)
  virtual size_t composeBudget(int thread) = 0;              // bytes a message may carry
  virtual const char* cannedText(int i) = 0;                 // chip i (0..3), "" if none
  // A channel's senders heard since boot, by full name, newest first: the
  // mentions Compose offers (#2234). Valid until the next message arrives.
  virtual size_t recentSenders(int thread, const char** out, size_t max) {
    (void)thread;
    (void)out;
    (void)max;
    return 0;
  }
  virtual bool sendText(int thread, const char* text, size_t len) = 0;
  virtual uint8_t dmAttempt(uint32_t seq) = 0;               // the try in flight, 0 if none
  virtual void resend(uint32_t seq) = 0;                     // a failed DM, again
  // Notifications (D6)
  virtual void setThreadMode(int thread, offband::gui::NotifyMode m) = 0;   // channels only
  virtual const char* nodeName() = 0;
  // Nodes (Epic E): every contact as a list row, rebuilt on each call; the
  // array stays valid until the next call. *total = contacts held.
  virtual const offband::gui::NodeRow* nodeRows(size_t* total) = 0;
  virtual uint8_t radioSf() = 0;   // for signal bars: the margin over this SF's floor
  // Node detail (E4).
  virtual bool nodeDetail(const uint8_t* key, NodeDetail* out) = 0;    // false if gone
  // A detail opened: the actions start Idle (results last until you leave).
  virtual void detailOpened(const uint8_t* key) = 0;
  virtual bool startNodeAct(const uint8_t* key, NodeAct a, const char* password) = 0;
  virtual void nodeActState(NodeAct a, ActView* out) = 0;
  virtual const char* savedPassword(const uint8_t* key) = 0;          // null if none
  virtual int openDm(const uint8_t* key) = 0;                         // its thread, -1 if none
  // Message requests (Epic Z, #2633 Z4): someone who doesn't know this radio's contacts
  // wrote, and their messages wait for an answer. The client's list, accept and decline.
  // Accept is false when the contact list can't take them: the request then stays.
  virtual size_t introRequests(IntroReq* out, size_t max) { (void)out; (void)max; return 0; }
  virtual bool acceptIntro(const uint8_t* key) { (void)key; return false; }
  virtual void declineIntro(const uint8_t* key) { (void)key; }
  // Map (Epic F): this device's position, false if it has none.
  virtual bool ownPos(offband::gui::GeoPos* out) = 0;
  // Setup (Epic G): the radio as set, this board's TX ceiling, and a save
  // (false if refused); the list's value column for a page.
  virtual offband::gui::RadioValues radioValues() = 0;
  virtual int8_t txMax() = 0;
  virtual bool saveRadio(const offband::gui::RadioValues& v) = 0;
  virtual void setupSummary(SetPage page, char* out, size_t n) = 0;
  // The GUI's own settings, read and written in place; prefsChanged() saves
  // them when the device is idle and applies the Display ones at once.
  virtual offband::gui::GuiPrefs& guiPrefs() = 0;
  virtual void prefsChanged() = 0;
  // Leaving a Settings page: write pending changes now (owner pick a,
  // 2026-10-17), not only when the device is next idle.
  virtual void savePrefsNow() = 0;
  virtual uint16_t screenOffSecs() = 0;   // as it takes effect
  virtual void setScreenOffSecs(uint16_t secs) = 0;
  virtual bool buzzerOn() = 0;            // Alert with: Buzzer, or Silent
  virtual void setBuzzerOn(bool on) = 0;
  // Settings › Sounds and a channel's Sound (#2616). A board without the tune engine
  // answers false to tunesOn() and keeps "Alert with"; the rest are then never called.
  virtual bool tunesOn() { return false; }
  virtual int listTunes(uint8_t* ids, int max) { (void)ids; (void)max; return 0; }   // listTuneIds
  virtual void tuneLabel(uint8_t id, char* out, size_t n) { (void)id; if (n) out[0] = '\0'; }
  virtual uint8_t eventTune(offband::ToneEvent ev) { (void)ev; return offband::kTuneSilent; }   // what plays
  virtual bool setEventTune(offband::ToneEvent ev, uint8_t id) { (void)ev; (void)id; return false; }   // saves
  virtual void previewTune(uint8_t id) { (void)id; }   // the sheet's audition, as the cursor moves
  virtual void stopTune() {}
  // A channel thread's stored tune byte (id + 1; 0 Default), and its writer.
  virtual bool channelTune(int thread, uint8_t* stored) { (void)thread; (void)stored; return false; }
  virtual bool setChannelTune(int thread, uint8_t stored) { (void)thread; (void)stored; return false; }
  // #2430: the press now acting was made during an e-paper refresh and replayed after
  // it, onto whatever the refresh drew. The GPS picker ignores such a press.
  virtual bool pressCaughtInRefresh() { return false; }
  // Node, Privacy, Contacts (G4): applied at once, saved on leaving the page.
  virtual offband::gui::NodeSettings nodeSettings() = 0;
  virtual void setNodeSettings(const offband::gui::NodeSettings& s) = 0;
  virtual void radioStats(offband::gui::RadioStats* out) = 0;
  // Epic M (#1661): the radio's own sensors. Readings as querySensors()
  // gives the phone, at most 5 s old; the sensor names by LPP channel; and
  // the GPS section's two lines (false when there's no GPS in the build).
  virtual size_t sensorReadings(offband::gui::SensorReading* out, size_t max) = 0;
  virtual int sensorCount() = 0;
  virtual const char* sensorName(uint8_t channel) = 0;
  // #2430: `next` is when Power save tries again ("in 42m"), empty when nothing waits.
  virtual bool gpsLines(char* fix, size_t fn, char* alt, size_t an, char* next, size_t nn) = 0;
  virtual const uint8_t* selfKey() = 0;   // 32 bytes
  // Connectivity, Power, Debug, About (G5).
  virtual void deviceInfo(DeviceInfo* out) = 0;
  virtual void setBleOn(bool on) = 0;            // until the next boot
  virtual bool setBlePin(uint32_t pin) = 0;      // 0: a new one each boot; used from the next pairing
  virtual void setWifiOn(bool on) { (void)on; }   // live, and stored (#2117)
  // Choosing a Wi-Fi network (#2117). The defaults are a build with no Wi-Fi. While the
  // list is open the radio is on; closing it gives up a network still being tried. A
  // network that joins becomes the saved one and turns Wi-Fi on; one that doesn't leaves
  // the saved one alone.
  virtual void wifiListOpen() {}
  virtual void wifiListClose() {}
  virtual void wifiLookAgain() {}
  virtual offband::WifiLook wifiLook() { return offband::WifiLook::Closed; }
  virtual const offband::WifiNetworkList* wifiNetworks() { return nullptr; }   // null while closed
  virtual void wifiPick(const char* ssid, const char* password) { (void)ssid; (void)password; }
  virtual void wifiPickCancel() {}
  virtual offband::WifiPick wifiPicked() { return offband::WifiPick::None; }
  virtual offband::WifiJoinFail wifiPickFail() { return offband::WifiJoinFail::None; }
  virtual bool wifiPickSaved() { return false; }   // Joined, and stored for the next boot
  virtual bool wifiSave(const char* ssid, const char* password) { (void)ssid; (void)password; return false; }
  virtual bool wifiForget() { return false; }      // false: it's still stored, and nothing changed
  virtual bool setFullMv(uint16_t mv) = 0;       // pins it; false outside the learner's band
  virtual void learnFullAgain() = 0;             // drops it; the next full charge teaches it
  // #2312: the fitted cell's capacity, mAh, saved and given to the gauge now; 0 goes
  // back to the stock cell. False if it isn't in range or the gauge didn't take it.
  virtual bool setBatteryCapacity(uint16_t mah) { (void)mah; return false; }
  virtual bool setLogLevel(int index) = 0;       // logName(); false if not saved
  // Actions (G5): each false if it didn't happen.
  virtual bool advertNow() = 0;                  // zero-hop
  virtual bool syncTimeFromGps() = 0;            // false: no GPS time to take
  virtual void reboot() = 0;                     // saves first; doesn't return
  virtual uint16_t deleteAllPaths() = 0;         // contacts sent back to flood
  // SD card (Epic I): only boards with a slot list the page.
  virtual bool sdSlot() { return false; }
  virtual void sdView(SdView* out) { *out = SdView{}; }
  virtual bool sdFormat() { return false; }   // erases the card; flash is untouched
  // Channels (Epic R #1743). Slots fills `out` with the radio's channel table
  // and returns its size. Add goes through the app's own path, so a new
  // channel gets its notification default, tune and Chats thread; it returns
  // the chat's thread, or -1 if the slot couldn't be written.
  virtual int channelSlots(offband::gui::ChannelSlot* out, int max) = 0;
  virtual int addChannel(int slot, const char* name, const uint8_t key[offband::gui::kChannelKeyLen]) = 0;
  virtual void newChannelKey(uint8_t out[offband::gui::kChannelKeyLen]) = 0;
  // A channel thread's slot and key, and whether it's private (neither Public
  // nor a hashtag, so its key is a secret worth showing). False if the radio
  // no longer holds it.
  virtual bool channelOf(int thread, uint8_t key[offband::gui::kChannelKeyLen], bool* is_private) = 0;
  // Clears the radio's slot for this channel and marks its chat read. The
  // thread stays in the store (messages point at it by index), and Chats hides
  // a channel the radio no longer holds; rejoining finds the same chat.
  virtual bool leaveChannel(int thread) = 0;
  virtual bool channelHeld(const uint8_t key[offband::gui::kChannelKeyLen]) = 0;
  // Settings › Experimental (Epic Y #2632). The Queen City Con switch, saved with the
  // GUI's settings. Turning it on joins the conference channels that are missing and
  // reports what happened; turning it off removes nothing and reports zeros. The
  // defaults are a build with no switch: never on, nothing joined.
  virtual bool conferenceSwitch() { return false; }
  virtual void setConferenceSwitch(bool on, offband::gui::ConferenceResult* out) {
    (void)on;
    if (out) *out = offband::gui::ConferenceResult{};
  }
  // Display › Keyboard (Epic Q #1740). Absent: no keyboard that can do sticky
  // keys answered, and the section is hidden. Off / On: the setting. Refused:
  // it's on, but the keyboard's firmware has no raw mode, so typing is as
  // before and the row says so. The defaults are a board without one.
  enum class StickyKeys : uint8_t { Absent, Off, On, Refused };
  virtual StickyKeys stickyKeys() { return StickyKeys::Absent; }
  // Hold a key for its symbol, in the same four states (Off / On its own
  // setting, Absent and Refused the keyboard's).
  virtual StickyKeys holdSymbols() { return StickyKeys::Absent; }
  // Alt with 1-4 picks a canned reply on this keyboard right now, so Compose
  // numbers the reply buttons (owner, 2026-12-31, #2866).
  virtual bool altPicksReply() { return false; }
  // The modifiers waiting for the next key, for the compose foot line: bit
  // 0 Shift, 1 Sym, 2 Alt latched for one key; bits 4, 5, 6 the same locked.
  // A held modifier is not shown: the finger on it says it already.
  virtual uint8_t latchedMods() { return 0; }
  virtual ~ShellModel() {}
};

class GuiShell {
public:
  void begin(const offband::gui::ThemeTokens& t, offband::gui::Look look, ShellModel* model);
  void setTheme(const offband::gui::ThemeTokens& t, offband::gui::Look look);
  // The layout class (Epic H): set before the first build, and again when
  // Rotation changes; rebuilds.
  void setLayout(const offband::gui::Layout& l);
  const offband::gui::Layout& layout() const { return _lay; }

  // Lock, over whatever is open; unlocking returns to it. Anything on the top
  // layer goes too, so nothing of the screen below shows through (#2218).
  void showLock();
  void showTab(Tab tab);
  bool locked() const { return _locked; }
  // The SD copy notice (Epic I, mockup 6): shown while `show`, with its
  // progress; UITask decides when a copy is long enough to need it.
  void sdNotice(bool show, uint16_t done, uint16_t total);
  // The banner (Epic Z, mockup 9): a message just stored as `seq` raises it
  // when bannerFor() says so, unless the lock screen, Compose or a text field
  // is up, or its conversation is already open. Tapping it, or Open while it
  // shows, opens the conversation under its tab. bannerTick() takes it down.
  void offerBanner(uint32_t seq, bool mentions_self, uint32_t now);
  // A message request's banner (mockup 10): "{name}", "wants to message you", View. Once
  // per sender (MyMesh's notifyIntro decides that). View goes to DMs with that request's
  // row in focus. The same refusals as offerBanner's.
  void offerRequestBanner(const char* name, uint32_t now);
  // Reads the request list again; a change redraws DMs' badge, and the DMs list when it
  // shows. UITask calls it each pass; it reads the model at most every kReqPollMs unless
  // something here changed the list.
  void requestsTick(uint32_t now);
  void bannerTick(uint32_t now);
  bool bannerShown() const { return _banner != nullptr; }
  Tab tab() const { return _tab; }
  bool composing() const { return _composing; }
  // USR steps through something here (the letter wheel, a keyboard's key
  // cursor, a conversation's scroll): each click is one step, at once.
  bool stepping() const {
    if (_locked || _sheet != Sheet::None) return false;
    if (_composing || _login || chanTyping()) return true;
    if (_searching && _tab == Tab::Nodes) return _search_wheel || _search_kb;
    if (_tab == Tab::Map && !_detail) return true;   // USR selects the next node
    if (_tab == Tab::Setup && _ss != SetSheet::None) return true;   // a sheet's cursor or stepper
    return threadTab() && _thread >= 0;
  }
  // Chat (channels) and DMs (people and rooms) each list threads and open a
  // conversation in place (Epic Z). The tab a thread of this kind lives under.
  static bool isThreadTab(Tab t) { return t == Tab::Chat || t == Tab::Dms; }
  bool threadTab() const { return isThreadTab(_tab); }
  static Tab tabFor(offband::gui::ThreadKind kind) {
    return kind == offband::gui::ThreadKind::Channel ? Tab::Chat : Tab::Dms;
  }
  // Compose for a thread (from a conversation); leaving returns to it.
  void openCompose(int thread);

  // A physical keyboard's key (the T-Deck, J4 #1727). True when an open text
  // field took it; false leaves it to the caller as an action. A message
  // draft takes Backspace even when empty, so it never leaves the message;
  // any other empty field leaves it to the caller as Back (#2166).
  // `tapped_shift`: a tapped Shift came with the key (sentenceCase()).
  bool typeKey(offband::gui::KeyKind k, char ch, bool tapped_shift = false);
  // A password, a channel's key or the Bluetooth PIN is being entered, so no tap or key
  // position may be logged (InputLog.h).
  bool typingSecret() const;
  // A held key's symbol (#1740): swaps it for the letter typeKey() put in
  // last, `was` as the keyboard sent it. Only when that letter is still the
  // field's last character and nothing was typed since; otherwise nothing
  // changes and it returns false.
  bool replaceTyped(char was, char now);
  // The keyboard reports its Shift (the T-Deck Pro): a letter typed at a
  // sentence start is a capital, in the fields the on-screen keyboard
  // capitalizes (#2167).
  void setKeyboardSentenceCaps(bool on) { _kb_sentence_caps = on; }
  // Sticky keys (Epic Q #1740, mockup 3): the modifiers waiting for the next
  // key, at the right of Compose's key hint (ShellModel::latchedMods bits).
  // Redraws only the marks, and only when they change.
  void setLatchedMods(uint8_t bits);
  // The keyboard changed mode (it fell back to key mode, say): redraws
  // Display › Keyboard if that page is open with no sheet over it.
  void keyboardModeChanged() {
    if (_tab == Tab::Setup && _set_page == SetPage::Display && _ss == SetSheet::None) rebuild();
    if (_composing) fillChips();   // the reply buttons gain or lose their numbers
  }
  // A physical keyboard is present (the T-Deck): text fields drop the
  // on-screen keys and take the room, and Compose shows a one-line key hint
  // instead (owner, 2026-10-21: mockup 2). Rebuilds an open text field.
  void setHardwareKeyboard(bool on);

  // Handles an action; false if the screen had no use for it.
  bool action(offband::gui::Action a);

  void updateHome(const HomeData& d);
  void updateLock(const LockData& d);
  // The one-time "Use <zone> time?" prompt (Epic L). False while Lock,
  // Compose, a login or another sheet is up: it waits for a free screen.
  bool offerZone(int zone);
  void setAdvertState(offband::gui::AdvertButton::State s);
  // Redraws Chats or the open conversation if the store changed.
  void updateChats();
  // The Chat and DMs tab badges, refreshed in place when the store changes.
  void updateTabBadges();
  // Nodes: row text refreshed in place; the list rebuilt when the order
  // changes, at most every few seconds.
  void updateNodes(uint32_t now_ms);

  StatusBar& status() { return _status; }

private:
  void rebuild();
#ifdef GUI_OPT_ONE_REBUILD
  // Every rebuild counts, so a caller can tell one already ran under it: a
  // new Look or rotation rebuilds through prefsChanged() (#2168 prototype).
  uint32_t _rebuilds = 0;
#endif
  void buildHome(lv_obj_t* content);
  void styleCard(lv_obj_t* card, offband::gui::TileCat cat);   // Epic Look: fill and edge
  static constexpr int16_t kCardGap = 6;                       // between Settings tiles
  static constexpr int16_t kHomeCardGap = 4;                   // between Home cards: tighter, so Send advert fits
  void buildChats(lv_obj_t* content);
  void buildConversation(lv_obj_t* content);
  // A conversation's message row, and what follows the list (the scroll, the
  // compose bar and Newest).
  lv_obj_t* messageRow(lv_obj_t* list, uint32_t seq, bool channel, const offband::gui::Thread* th, int zone,
                       int16_t max_w);
  void buildConversationTail(lv_obj_t* content, lv_obj_t* jump_to);
#ifdef GUI_OPT_INPLACE
  // #2168 prototype: the open conversation follows the store in place. Each
  // shown row's seq and what its look depends on; a change the rows can't
  // absorb (an evicted row in the middle, the route line, the thread's name)
  // rebuilds.
  static constexpr uint8_t kRowsMax = 40;
  uint32_t _row_seq[kRowsMax] = {};
  uint32_t _row_sig[kRowsMax] = {};
  uint8_t _rows = 0;
  char _route_shown[32] = {};
  char _name_shown[offband::gui::kThreadNameLen] = {};
  uint32_t rowSig(uint32_t seq);
  bool conversationInPlace();
#endif
#ifdef GUI_OPT_LAZY
  // #2168 prototype: a conversation builds its newest messages only, and the
  // older ones as the reader scrolls up to them (40 at most, as before).
  static constexpr uint8_t kLazyFirst = 12;   // built on opening
  static constexpr uint8_t kLazyChunk = 12;   // added at the top each time
  uint8_t _lazy_rows = 0;         // rows built; a redraw keeps at least this many
  uint32_t _lazy_first_seq = 0;   // the oldest row built
  // Set while the code itself scrolls or rearranges the list: LVGL sends
  // SCROLL_END for those too, and only a reader's scroll loads older rows.
  bool _lazy_quiet = false;
  void loadOlder();
#endif
  void buildPlaceholder(lv_obj_t* content);
  void buildNodes(lv_obj_t* content);
  lv_obj_t* nodeRow(lv_obj_t* list, const offband::gui::NodeRow& r);
  lv_obj_t* typeTile(lv_obj_t* parent, offband::gui::NodeKind kind);   // Epic Look: tokens + color icon
  // The 22x22 frame every list tile has, rounded by Look (#2871). `round`: the
  // circle a Chat tile gets under pill chips. The caller fills it.
  lv_obj_t* tileFrame(lv_obj_t* parent, bool round = false);
  // An outlined tile holding one text glyph in `color`: the request "?" and
  // the banner's channel "#" (#2871).
  lv_obj_t* glyphTile(lv_obj_t* parent, const char* glyph, uint32_t color);
  // An unread-count pill in `bg`, its number in `ink`, rounded by Look: the
  // chat row's, the node row's and the tab's (#2871). Returns the pill; its
  // label is child 0.
  lv_obj_t* countBadge(lv_obj_t* parent, uint32_t bg, uint32_t ink, const char* text);
  void buildKeyboard(lv_obj_t* scr);
  void buildKeyHint(lv_obj_t* scr);
  void openSearch(bool wheel);
  void closeSearch();
  void buildSearch(lv_obj_t* scr);
  void refreshSearch();
  void buildWheel(lv_obj_t* scr);
  void wheelPick();
  // Node detail (E4)
  void openDetail(const uint8_t* key);
  void closeDetail();
  void buildDetail(lv_obj_t* content);
  void buildLogin(lv_obj_t* scr);
  // The sheet a password is typed on, over a page the caller has drawn: `title`, the
  // field, a status line and the keyboard. A node's login and a Wi-Fi network's (#2117).
  lv_obj_t* passwordSheet(lv_obj_t* scr, const char* title, void (*close)(GuiShell*));
  void openLogin();
  void closeLogin();
  void actPressed(NodeAct a);
  void refreshLoginField();     // the masked password, one dot a character
  void refreshActs(uint32_t now_ms);   // the action buttons' text and look, from their state
  uint32_t detailSignature();   // what the detail shows; it redraws when this moves

  // Map (Epic F): the radar.
  void buildRadar(lv_obj_t* content);
  void radarStep(int dir);       // USR/AUX: the next or previous node, nearest first
  void radarOpen();              // the selected node's detail
  uint32_t radarSignature();     // what the radar shows; it redraws when this moves
  bool detailTab() const { return _tab == Tab::Nodes || _tab == Tab::Map; }

public:
  // Node detail: redraws as its actions progress; the login sheet closes
  // itself after a success.
  void updateDetail(uint32_t now_ms);
  // Map: redrawn when a position, the selection or the scale changes.
  void updateRadar(uint32_t now_ms);
  // Setup: timed notes ("Not saved") clear themselves.
  void updateSetup(uint32_t now_ms);
  bool setupSheetOpen() const { return _ss != SetSheet::None; }

private:
  // Setup (Epic G, SetupScreens.cpp): the list, the pages, and the edit
  // sheets of mockups 3-6.
  enum class SetSheet : uint8_t { None, Pick, Step, Pad, Confirm };
  void resetSetup();
  void buildSetup(lv_obj_t* content);
  void buildSetupList(lv_obj_t* content);
  void buildRadioPage(lv_obj_t* content);
  void buildMsgPage(lv_obj_t* content);
  void buildNodePage(lv_obj_t* content);
  void buildStatsPage(lv_obj_t* content);
  void buildSensorsPage(lv_obj_t* content);
  void buildSdPage(lv_obj_t* content);
  bool sdPageCurrent();
  bool connPageCurrent();
  void buildPrivacyPage(lv_obj_t* content);
  void buildContactsPage(lv_obj_t* content);
  // Node › Name: the keyboard under a one-line field (as Admin login).
  void openSetText();
  void buildSetText(lv_obj_t* scr);
  void refreshSetText();
  void closeSetText(bool keep);
  void buildDisplayPage(lv_obj_t* content);
  void buildThemePage(lv_obj_t* content);
  void buildSoundsPage(lv_obj_t* content);
  // A tune sheet (#2616): the Pick sheet over the radio's tunes, for an event on
  // Sounds or for a channel from its menu. The cursor auditions; a pick stores.
  enum class TuneFor : uint8_t { None, Event, Channel };
  void openTuneSheet(TuneFor what, uint8_t ev_row, int thread);
  void tunePreview();
  void buildConnPage(lv_obj_t* content);
  void buildPowerPage(lv_obj_t* content);
  void buildActionsPage(lv_obj_t* content);
  void buildDebugPage(lv_obj_t* content);
  void buildExperimentalPage(lv_obj_t* content);   // Epic Y (#2632)
  void buildAboutPage(lv_obj_t* content);
  void actionDone(uint8_t row, const char* note);   // an action's one-line result

  // Connectivity › Network (#2117, WifiScreens.cpp; epic-w-network-entry-mockups.html).
  // Row ids: 0 up are the nearby networks, in the list's order.
  static constexpr uint8_t kNetSaved = 0x20;
  static constexpr uint8_t kNetOther = 0x21;
  static constexpr uint8_t kNetAgain = 0x22;
  static constexpr uint8_t kNetForget = 0x23;   // not a row: the sheet that asks first
  static constexpr uint8_t kNetFirst = 0xFE;    // focus: whatever a fresh list leads with
  void buildNetPage(lv_obj_t* content);
  lv_obj_t* netRow(lv_obj_t* body, uint8_t id, const char* ssid, const offband::WifiNetwork* n, const char* hint,
                   const char* short_hint, uint32_t hint_ink);
  void netActionRows(lv_obj_t* body, bool again_first, bool again);
  void netRowPressed(uint8_t id);
  void netSheetText(bool forget, char* title, size_t tn, char* sub, size_t sn);
  void netSheetPress(int i);
  void netPick(const char* ssid, offband::WifiLock lock);   // a listed network
  void netTry(const char* password);                        // _net_ssid
  bool netConnected(char* ssid, size_t n);                  // on the saved network; `ssid` is its name or ""
  uint32_t netSignature();   // what the list shows; it redraws when this moves
  void updateNet(uint32_t now_ms);
  void openNetName(bool keep);
  void closeNetName(bool next);
  void openNetPassword(bool may_be_open);
  void closeNetPassword();
  void buildNetPassword(lv_obj_t* scr);
  void refreshNetStatus();
  void refreshSendKey();     // Join and Next are dim until what's typed can be used
  bool netReady() const;
  void netEdited();          // a key changed the password: the last try's result goes
  void netSaveAnyway();
  bool netItemOffered(int i) const;
  void netItemHot(int i);    // the button cursor on Show (0) or Save anyway (1); -1: on neither
  void netItemPress(int i);
  void netStep(int dir);     // over the keys, then Show, then Save anyway
  void closeNet();           // the list, and anything typed over it
  void backToConn();         // Connectivity, on its Network row
  void leaveNet();           // locking or another tab: closeNet(), and Connectivity is what shows next
  void leaveSetup();         // another tab opens: keep the changes, close the network list
  char _net_ssid[offband::kWifiSsidMax + 1] = {};   // the network being joined
  bool _net_typed = false;       // its name was typed, so Back returns to that
  bool _net_may_be_open = false;
  bool _net_name = false;        // _set_text is a network's name, not this node's
  bool _wifi_pw = false;         // _login is a network's password, not a node's
  bool _net_show = false;        // the password is shown as typed
  bool _net_tried = false;       // the model's pick is _net_ssid's
  bool _net_save_failed = false;
  int _net_item = -1;
  lv_obj_t* _net_item_obj[2] = {};
  uint32_t _net_edits = 0;       // _login_pw's edits, as of the last look
  uint8_t _net_landed = kNetFirst;   // the row the page put the focus on itself
  uint32_t _net_sig = 0;
  uint32_t _net_at = 0;          // next check of what the list shows
  // The open picker or stepper, for whichever page and row opened it.
  int pickCount();
  int pickCurrent();
  void pickText(int i, char* out, size_t n);
  void pickSide(int i, char* out, size_t n);   // right of the option; empty but for Time zone
  const char* pickTitle(const char** sub);
  void pickApply(int i);
  void stepApply(int v);
  void stepText(int v, char* out, size_t n);
  lv_obj_t* setHeader(lv_obj_t* content, const char* title);
  lv_obj_t* setSection(lv_obj_t* parent, const char* h);
  // kInfo reads as kRo but takes focus, so buttons can scroll a long page.
  enum RowKind : uint8_t { kVal, kSel, kNav, kTog, kRo, kInfo };
  lv_obj_t* setRow(lv_obj_t* parent, uint8_t id, const char* k, const char* hint, const char* v, uint8_t kind,
                   bool on, bool changed, bool off);
  void setOpen(SetPage p);
  void setBack();
  void setRowPressed(uint8_t id);
  bool setAction(offband::gui::Action a);
  bool fullScreenSetup() const { return _tab == Tab::Setup && _set_page == SetPage::Radio; }
  void setFlag(uint8_t& flag);   // a toggle row: flip, save, redraw
  void openSetSheet(SetSheet kind, uint8_t row);
  void closeSetSheet();
  void setSheetCursor(int i);
  void setSheetStep(int dir);
  void setSheetPress(int i);   // a row, a key, or a button
  void setSheetCommit();
  void setNote(const char* text);

  // Adding a channel (Epic R #1743, ChannelScreens.cpp). One step at a time,
  // under the Chat tab; the typing steps share the keyboard with Compose.
  enum class ChanStep : uint8_t {
    None,
    Kinds,      // the Offband client's four choices (#2222)
    Hashtag,    // mockup 4: the name, typed
    PrivName,   // mockup 5: a private channel's name, typed
    KeyEntry,   // mockup 6: the key, on the hex keypad (Join a Private Channel)
    ShowKey,    // mockup 7: a new key, to share (Create a Private Channel)
  };
  ChanStep _chan = ChanStep::None;
  bool _chan_create = false;                // PrivName: Create (a new key) rather than Join (type one)
  offband::gui::ComposeBuffer _chan_buf;    // the name or key being typed
  char _chan_name[offband::gui::kChannelNameMax + 1] = {};   // a private channel's name
  uint8_t _chan_key[offband::gui::kChannelKeyLen] = {};      // the key ShowKey shows
  int _chan_thread = -1;                    // the chat to open after ShowKey
  bool _chan_already = false;               // Hashtag: the name is a channel already held
  int _chan_pick = 0;                       // the row a tap picked, for the deferred handler
  bool chanAccepts(char ch) const;          // what the typing step will take
  bool plainField() const;                  // the open field gets no capitals of its own
  lv_obj_t* _chan_field = nullptr;
  lv_obj_t* _chan_note = nullptr;
  lv_obj_t* _chan_count = nullptr;
  bool chanTyping() const {
    return _chan == ChanStep::Hashtag || _chan == ChanStep::PrivName || _chan == ChanStep::KeyEntry;
  }
  void openAddChannel();
  void closeAddChannel();
  void chanGo(ChanStep step);
  void chanBack();
  void chanSubmit();
  void chanPick(int row);
  bool chanAction(offband::gui::Action a);
  void buildAddChannel(lv_obj_t* scr);
  void refreshChanField();
  int chanJoin(const char* name, const uint8_t key[offband::gui::kChannelKeyLen]);
  void chanOpenThread(int thread);

  bool _set_text = false;                   // Node › Name is being typed
  offband::gui::ComposeBuffer _set_buf;
  lv_obj_t* _set_text_label = nullptr;
  uint8_t _pad_stage = 0;                   // Position: 0 latitude, 1 longitude
  int32_t _pad_lat = 0;
  SdView _sd_shown{};                       // SD card: what the page was drawn from
  DeviceInfo _conn_shown{};                 // Connectivity: the same
  uint32_t _stats_at = 0;                   // Radio stats: next refresh
  lv_coord_t _stats_scroll = 0;             // Radio stats, Sensors: where the reader is, across refreshes
  lv_obj_t* _set_body = nullptr;            // the page's scrolling body (Radio stats)
  SetPage _set_page = SetPage::List;
  SetPage _set_focus = SetPage::Node;    // the list row to refocus
  uint8_t _set_focus_row = 0xFF;         // a page's row to refocus
  offband::gui::RadioValues _radio_was{};
  offband::gui::RadioValues _radio_now{};
  int _preset_hint = -1;                 // the preset last picked, among twins
  char _set_note[48] = {};               // shown on Save, or an action's row, for 2 s (Epic Y's notes reach 37)
  uint32_t _set_note_at = 0;
  uint8_t _note_row = 0xFF;              // Actions: the row the note is for
  bool _note_warn = false;               // Experimental: the note is a shortfall, drawn amber
  lv_obj_t* _set_save = nullptr;
  SetSheet _ss = SetSheet::None;
  uint8_t _ss_row = 0;                   // the row the sheet edits
  int _ss_cur = 0;                       // the cursor: an option, a key, a button
  int _ss_count = 0;
  int _ss_val = 0;                       // the stepper's value
  offband::gui::StepSpec _ss_spec{0, 0, 1};
  offband::gui::NumberEntry _ss_pad;
  lv_obj_t* _ss_obj = nullptr;           // on the top layer
  lv_obj_t* _ss_list = nullptr;          // the picker's scrolling list
  lv_obj_t* _ss_value = nullptr;         // the stepper's or pad's value
  lv_obj_t* _ss_limit = nullptr;         // the range line under it
  static constexpr size_t kSheetItems = 16;   // a picker builds only its window
  lv_obj_t* _ss_item[kSheetItems] = {};
  int _ss_top = 0;                       // the picker's first option on screen
  int _ss_gz = 0;                        // the GPS zone when the sheet opened (Time zone)
  int _ss_picked = -1;                   // the option the value has now
  TuneFor _ss_tune = TuneFor::None;      // a tune sheet, and for what (#2616)
  uint8_t _ss_tune_row = 0;              // Event: the Sounds row (kSoundEvents)
  int _ss_tune_thread = -1;              // Channel: its chat thread
  uint8_t _ss_tune_ids[offband::kPickerIdEnd] = {};   // what the sheet lists, in order
  int _ss_tune_n = 0;
  int _ss_tune_heard = -1;               // the option last auditioned
  bool _ss_tune_played = false;          // an audition sounded: closing stops it
  TuneFor _ss_tune_pending = TuneFor::None;   // handed from openTuneSheet() to openSetSheet()
  char _ss_tune_title[48] = {};          // Channel: "<name> · sound"
  int16_t _ss_drag = 0;                  // a drag's travel since the last row step
  bool _ss_dragged = false;
  void setPickTop(int top);

  void buildCompose(lv_obj_t* scr);
  void buildKeys();
  void refreshDraft();
  void setHotKey(int i, bool preview);
  void stepKey(int dir);   // the button cursor over the keys; nothing with no keys
  void pressKey(int i);
  void submitText();    // Send, or the field's Done / Log in
  void refreshText();   // whichever text field is open, after an edit
  void insertText(const char* text);
  const char* cannedFor(int i);   // reply i: Setup's text, or the default
  void leaveCompose();
  // Bottom sheets (D6): the channel notification sheet, and the menu USR
  // hold opens in a channel (owner pick a, 2026-10-16). Zone: the one-time
  // "Use <zone> time?" prompt (Epic L, owner pick 5a).
  // Request: a message request's Accept and Decline (Epic Z mockup 6).
  enum class Sheet : uint8_t { None, Notify, Menu, Zone, Leave, Request };
  void openLeaveSheet();   // a channel's Leave, confirmed (Epic R mockup 9)
  void showChannelKey();   // a private channel's key, to share (Epic R mockup 7)
  void openSheet(Sheet kind);
  void closeSheet();
  void sheetHot(int i);
  void sheetPick(int i);
  void buildTabs(lv_obj_t* parent);
  void buildLock(lv_obj_t* scr);
  void focusable(lv_obj_t* o);
  void openThread(int thread);   // -1: back to the list
  void resetNodes();             // Nodes opens on its list
  void resetMap();               // Map opens on the radar, nothing selected
  void later(void (*fn)(GuiShell*));

  offband::gui::ThemeTokens _t{};
  offband::gui::LookTokens _look{};
  offband::gui::Layout _lay = offband::gui::layoutFor(0);
  // Class B: the area right of the rail that the screens build in, full
  // height (the status strip is drawn over its top). Class A: the screen.
  lv_obj_t* host(lv_obj_t* scr);
  bool landscape() const { return _lay.cls == offband::gui::LayoutClass::B; }
  int16_t kbTop() const;
  bool keyHinted() const;   // a hardware keyboard's field that keeps the key hint
  bool _hw_kb = false;                        // see setHardwareKeyboard()
  bool _kb_sentence_caps = false;             // see setKeyboardSentenceCaps()
  // The field typeKey()'s last letter went into, and that field's edit count
  // just after, for replaceTyped(): any other change to it since, by any
  // path, rules the swap out.
  const void* _kb_typed_buf = nullptr;
  uint32_t _kb_typed_edits = 0;
  // The open field a hardware key types into, or null.
  offband::gui::ComposeBuffer* keyField();
  static constexpr int16_t kKeyHintH = 20;    // Compose's key hint, with a hardware keyboard
  static constexpr int16_t kWheelH = 70;   // the letter wheel's strip
  // A sheet's backdrop on the top layer (below the status strip), a tap on
  // which runs `close`; and the sheet itself, which starts right of the rail
  // in class B.
  lv_obj_t* sheetBackdrop(void (*close)(GuiShell*));
  lv_obj_t* sheetPanel(lv_obj_t* backdrop);
  // Every sheet's buttons (#2872). A filled button is filled in its edge color.
  struct SheetButton {
    const char* text;
    uint32_t ink;
    uint32_t edge;
    bool fill;
  };
  // What the buttons sit in: side by side, or stacked a full row each.
  lv_obj_t* sheetButtonRow(lv_obj_t* sheet, bool stacked = false);
  // One button, drawn; what a press does is the caller's.
  lv_obj_t* sheetButton(lv_obj_t* row, const SheetButton& b, lv_coord_t h);
  // `o` becomes item i of the open _sheet: a press on it runs sheetPick(i).
  void sheetItem(lv_obj_t* o, uint8_t i);
  // A confirm sheet's two buttons, wired, the cursor on the first.
  void sheetButtons(lv_obj_t* sheet, const SheetButton (&b)[2], lv_coord_t h, bool stacked = false);
  // The cursor on a sheet's item (#2891): an outline in `rgb`, `pad` from the
  // item's edge; on a button filled in the signal color, in its text's color.
  void sheetCursor(lv_obj_t* o, bool on, uint32_t rgb, lv_coord_t pad);
  // A list row's frame (#2872): full width, 8 px side margins, the hairline
  // under it, its children centered in a row `gap` apart. The text goes in
  // ShellWidgets.h's rowText() and rowLine().
  lv_obj_t* listRow(lv_obj_t* parent, lv_coord_t h, lv_coord_t gap = 6);
  ShellModel* _model = nullptr;
  StatusBar _status;
  lv_group_t* _group = nullptr;
  bool _locked = false;
  Tab _tab = Tab::Home;
  Tab _pending_tab = Tab::Home;   // a switch asked for from inside an event
  int _pending_thread = -1;
  void (*_pending_fn)(GuiShell*) = nullptr;

  // Chats and Conversation
  int _thread = -1;               // the open conversation; -1 = the list
  int _focus_thread = -1;         // the list row to refocus after a redraw
  uint32_t _shown_rev = 0xFFFFFFFF;
  lv_obj_t* _msg_list = nullptr;  // the conversation's scrolling column
  lv_obj_t* _jump_newest = nullptr;   // "Newest", while scrolled up into history
  void showJumpNewest();
  lv_obj_t* _focus_row = nullptr; // the list row for _focus_thread, if shown
  lv_coord_t _keep_scroll = -1;   // a conversation's scroll to restore on redraw; -1 = bottom
  size_t _jump_unread = 0;        // on opening: unread messages to start above (Jump to oldest unread)

  // Compose (D5)
  bool _composing = false;
  offband::gui::ComposeBuffer _draft;
  offband::gui::ShiftState _shift;
  offband::gui::PageState _page;
  offband::gui::KeyRect _keys[40];
  size_t _nkeys = 0;
  lv_obj_t* _key_obj[40] = {};
  int _hot = -1;                    // the highlighted key: pressed, or the button cursor
  lv_obj_t* _kb = nullptr;          // the keyboard area, which takes the touches
  lv_obj_t* _draft_box = nullptr;
  lv_obj_t* _draft_label = nullptr;
  lv_obj_t* _caret = nullptr;
  lv_obj_t* _counter = nullptr;
  lv_obj_t* _key_preview = nullptr; // on the top layer while a finger is down
  // Mentions (#2234): an open "@" in a channel's draft turns the chip row
  // into suggestions; a hardware keyboard's Enter takes the first.
  lv_obj_t* _chips = nullptr;       // the chip row: canned replies, or suggestions
  lv_obj_t* _hint_send = nullptr;   // the key hint's "send"; "mention" while suggestions show
  lv_obj_t* _hint_mods = nullptr;   // the key hint's latched-modifier marks (Epic Q #1740)
  uint8_t _latched = 0;             // what they show
  void drawLatchedMods();
  char _mention[offband::gui::kMentionShown][offband::gui::kMentionNameLen] = {};
  size_t _nmention = 0;             // suggestions shown; 0: the canned replies are
  size_t _mention_at = 0;           // the open "@"'s offset in the draft
  int _mention_take = -1;           // a tapped suggestion, taken after the tap's event
  const char* _chip_text = nullptr; // a tapped canned reply, likewise
  void fillChips();
  void refreshMentions();           // from refreshDraft: suggestions for the draft as it is
  void takeMention(int i);
  uint32_t _not_sent_at = 0;        // "Not sent" shows in the counter for 2 s

  // Bottom sheet
  Sheet _sheet = Sheet::None;
  lv_obj_t* _sheet_obj = nullptr;   // the backdrop on the top layer; the sheet is its child
  // The SD copy notice (Epic I, mockup 6), over everything while it runs.
  lv_obj_t* _banner = nullptr;      // on the top layer; null when none shows
  int _banner_thread = -1;          // the conversation it opens
  uint32_t _banner_until = 0;       // millis() it comes down at
  bool _banner_req = false;         // a request's banner: View goes to DMs' Requests
  char _banner_name[32] = "";       // its sender, to put that row in focus
  void hideBanner();
  void openBanner();
  void bannerBar(uint32_t edge);              // the bar both banners share
  // Something is being typed, or the lock is up: no banner shows or opens (#2871).
  bool bannerBlocked();
  lv_obj_t* requestTile(lv_obj_t* parent);    // a request's "?" tile
  // Message requests (Epic Z, Z4): the list as last read, its signature (a change redraws),
  // the request a sheet is open on, and the row View or a redraw should focus.
  static constexpr size_t kReqShown = 8;
  static constexpr uint32_t kReqPollMs = 1000;
  IntroReq _reqs[kReqShown] = {};
  size_t _nreq = 0;
  uint32_t _req_sig = 0;
  uint32_t _req_drawn = 0;          // _req_sig as the DMs list last drew it
  uint32_t _req_polled = 0;
  bool _req_dirty = true;           // read again now, not at the next poll
  IntroReq _req_open = {};          // the request pressed, then the one the sheet shows
  lv_obj_t* _req_note = nullptr;    // the sheet's "Contact list is full", hidden until it is
  uint8_t _req_focus_key[32] = {};  // the request row to put in focus, if _req_focus
  bool _req_focus = false;
  void readRequests();              // _reqs, _nreq and _req_sig from the model
  int requestIndex(const uint8_t* key) const;   // in _reqs, or -1
  void openRequestSheet(size_t i);
  void requestRow(lv_obj_t* list, size_t i);
  lv_obj_t* _sdn = nullptr;
  lv_obj_t* _sdn_bar = nullptr;
  lv_obj_t* _sdn_count = nullptr;
  lv_obj_t* _sheet_rows[5] = {};   // the channel menu's five, at most; a request's two
  // A channel's menu (Epic R mockup 8): which action each row is, since
  // Channel key appears only for a private channel.
  enum MenuRow : uint8_t { MenuWrite, MenuNotify, MenuSound, MenuKey, MenuLeave };
  uint8_t _menu_rows[5] = {};
  int _leave_thread = -1;   // the channel Leave's confirmation names
  uint8_t _sheet_count = 0;
  int _sheet_hot = 0;
  int _sheet_zone = 0;   // the zone the Zone prompt offers

  // Nodes (Epic E)
  static constexpr size_t kNodeRowsShown = 50;   // the newest; search reaches the rest
  // Built 12 at a time: 50 rows cost ~515 ms to build and ~380 ms to draw
  // (bench, #1534). More are added on scrolling near the end, or when USR
  // steps past the last row.
  static constexpr size_t kNodeBatch = 12;
  size_t _node_cap = kNodeBatch;
  lv_obj_t* _node_list = nullptr;
  lv_obj_t* _node_clear = nullptr;   // the unread view's footer, in the focus order
  lv_obj_t* _tab_obj[kTabCount] = {};
  // The tab bar (Epic Z): the strip that scrolls, its edge cues, where it was
  // left scrolled (kept across rebuilds), and the two badges.
  lv_obj_t* _tab_strip = nullptr;
  lv_obj_t* _tab_cue_before = nullptr;
  lv_obj_t* _tab_cue_after = nullptr;
  int16_t _tab_off = 0;
  lv_obj_t* _tab_badge[kTabCount] = {};
  uint32_t _badge_rev = 0;
  int16_t tabPx() const;      // one tab's length along the bar
  int16_t tabWindow() const;  // the bar's length on screen
  void tabCues();
  void tabBadge(Tab tab);
  void forgetTabs() {   // the screen is being rebuilt: none of these exist now
    for (auto& t : _tab_obj) t = nullptr;
    for (auto& b : _tab_badge) b = nullptr;
    _tab_strip = _tab_cue_before = _tab_cue_after = nullptr;
  }
  void appendNodeRows();
  offband::gui::TypeFilter _node_filter = offband::gui::TypeFilter::All;
  bool _node_unread = false;
  char _node_query[33] = {};
  uint16_t _node_order[kNodeRowsShown] = {};
  size_t _node_shown = 0;
  lv_obj_t* _node_row_obj[kNodeRowsShown] = {};
  lv_obj_t* _node_count = nullptr;
  uint32_t _node_refresh_at = 0;
  uint32_t _node_rebuild_at = 0;
  uint8_t _focus_key[6] = {};   // the focused row's node, kept across rebuilds
  bool _focus_key_set = false;

  // Nodes search (E3): the field takes the header; the keyboard (touch) or
  // the letter wheel (buttons) sits under the results, or neither once Done.
  bool _searching = false;
  bool _search_kb = false;
  bool _search_wheel = false;
  offband::gui::ComposeBuffer _query;
  offband::gui::LetterWheel _wheel;
  lv_obj_t* _query_label = nullptr;
  lv_obj_t* _match_label = nullptr;
  lv_obj_t* _search_list = nullptr;
  lv_obj_t* _wheel_strip = nullptr;
  // Performance (bench, #1534: 889 ms per keystroke with a full contact
  // list): the rows are read once per search, the results redraw 250 ms
  // after typing stops, and only what fits is built while typing.
  const offband::gui::NodeRow* _search_rows = nullptr;
  size_t _search_total = 0;
  uint32_t _search_due = 0;   // when the results next redraw; 0 = not owed
  void querySoon();           // the field now, the results shortly

  // Node detail (E4): which node, and the login sheet over it.
  bool _detail = false;
  uint8_t _detail_key[32] = {};
  bool _login = false;
  offband::gui::ComposeBuffer _login_pw;
  uint32_t _detail_sig = 0;
  uint32_t _detail_at = 0;     // next check of what the detail shows
  uint32_t _login_ok_at = 0;   // when a login succeeded: the sheet closes 1 s later
  bool _login_sent = false;    // a login is in flight from this sheet
  lv_obj_t* _login_field = nullptr;
  lv_obj_t* _login_status = nullptr;
  uint32_t _login_at = 0;      // lv tick when the login went
  uint32_t _detail_now = 0;    // the loop's clock, for the actions' timed text
  lv_obj_t* _act_btn[3] = {};  // the detail's action buttons, primary first
  NodeAct _act_kind[3] = {};   // NodeAct::Count: DM
  bool _act_off[3] = {};       // Trace with no route
  uint8_t _act_count = 0;
  uint8_t _act_focus = 0;      // the focused button, kept across redraws
  uint8_t _pending_act = 0;
  offband::gui::NodeKind _detail_kind = offband::gui::NodeKind::Other;
  uint8_t _row_keys[kNodeRowsShown][32] = {};   // each built row's node, for opening it
  void rowOpens(lv_obj_t* row, size_t i, const uint8_t* key);

  // Map (Epic F): the scale, the selection (by key, so it survives a
  // redraw), and the pins drawn.
  static constexpr size_t kRadarPins = 20;   // the nearest shown (owner default, 2026-10-17)
  size_t _radar_step = offband::gui::kRadarStartStep;
  uint8_t _radar_sel[32] = {};   // the whole key: two nodes can share a prefix
  bool _radar_sel_set = false;
  uint8_t _radar_keys[kRadarPins][32] = {};   // each drawn pin's node, for a tap
  uint32_t _radar_sig = 0;
  uint32_t _radar_at = 0;

  // Home
  lv_obj_t* _name = nullptr;
  lv_obj_t* _key = nullptr;
  lv_obj_t* _value[6] = {};
  lv_obj_t* _cell_name[6] = {};   // the cells' labels; the last turns to SENSORS (Epic M)
  bool _home_sensors = false;     // the last cell is the sensors' reading
  // Epic Look (#2623): the last cell's card and icon, which change with it
  // between AIRTIME and SENSORS (a filled card changes category too).
  lv_obj_t* _cell5_card = nullptr;
  lv_obj_t* _cell5_icon = nullptr;
  bool _cell5_sensors = false;    // what _cell5_card/_cell5_icon show now
  lv_obj_t* _sub[6] = {};
  lv_obj_t* _advert = nullptr;
  lv_obj_t* _advert_label = nullptr;
  offband::gui::AdvertButton::State _advert_shown = offband::gui::AdvertButton::State::Idle;

  // Lock
  lv_obj_t* _lock_clock = nullptr;
  lv_obj_t* _lock_ampm = nullptr;   // 12-hour: the clock font has digits and a colon only
  lv_obj_t* _lock_sub = nullptr;
  lv_obj_t* _lock_zone = nullptr;
};
