// #2222: two bench findings on the T-Deck Pro GUI, run against the real
// GuiShell (Screens.cpp and friends), LVGL 8.3.11 and the device's lv_conf.h,
// on a 240x320 portrait display.
//
// 1. A Bluetooth PIN set in Settings › Connectivity is handed on at once, and
//    the PIN row shows it. (That it then reaches the Bluetooth stack is
//    test_multiserial and test_ble_pin; that a phone pairs with it is the
//    bench check on tdeck-pro-1.)
// 2. "+" in Chats opens Add Channel, with the Offband client's four choices in
//    its words and order, each leading to its step.
// 3. An open conversation follows new messages while it's at the newest, and
//    holds its place while the reader is scrolled up (bench, 2026-11-22).
//
// env:native_gui_shell builds it as the T-Deck Pro's e-paper GUI, with its
// fonts; env:native_gui_shell_lit as a lit panel's (Heltec V4 TFT, R8).

#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include <lvgl.h>

#define private public
#define protected public
#include "Screens.h"
#undef private
#undef protected

#include <helpers/ChannelKeys.h>
#include <helpers/gui/EinkFrame.h>
#include <helpers/gui/GuiLayout.h>
#include <helpers/gui/hw/GuiFonts.h>
#include <helpers/gui/GuiTheme.h>
#include <helpers/gui/MsgStore.h>

using namespace offband::gui;

namespace {

const char* const kChoices[4] = {"Create a Private Channel", "Join a Private Channel", "Join the Public Channel",
                                 "Join a Hashtag Channel"};

// --------------------------------------------------------------- the panel

void flushCb(lv_disp_drv_t* drv, const lv_area_t*, lv_color_t*) { lv_disp_flush_ready(drv); }

void readCb(lv_indev_drv_t*, lv_indev_data_t* data) {
  data->point.x = 0;
  data->point.y = 0;
  data->state = LV_INDEV_STATE_RELEASED;
}

// --------------------------------------------------------------- the model

class FakeModel : public ShellModel {
public:
  MsgStore msgs;
  GuiPrefs prefs;
  // Bluetooth: the PIN set, and the one in use (as MyMesh::setBlePin).
  uint32_t pin_stored = 0, pin_active = 731554;
  std::vector<uint32_t> pins_set;
  // Channels: eight slots, Public in slot 0 unless a test clears it.
  ChannelSlot slots[8] = {};
  struct Added {
    int slot;
    std::string name;
    uint8_t key[kChannelKeyLen];
  };
  std::vector<Added> added;
  int new_keys = 0;

  FakeModel() {
    msgs.begin(200, 16);
    slots[0].used = true;
    memcpy(slots[0].key, offband::kPublicChannelKey, kChannelKeyLen);
  }

  const MsgStore& store() override { return msgs; }
  NotifyMode threadMode(int) override { return NotifyMode::All; }
  void threadOpened(int) override {}
  void routeMeta(int, char* out, size_t n) override { snprintf(out, n, "1 hop"); }
  int zone() override { return 0; }
  void setZone(int) override {}
  int gpsZone() override { return 0; }
  bool gpsLiveFix() override { return false; }
  uint32_t utcNow() override { return 1763400000; }
  void sendAdvert() override {}
  void loraPopover() override {}
  size_t composeBudget(int) override { return 140; }
  const char* cannedText(int) override { return ""; }
  bool sendText(int, const char*, size_t) override {
    sends++;
    return true;
  }
  uint8_t dmAttempt(uint32_t) override { return 0; }
  void resend(uint32_t) override {}
  void setThreadMode(int, NotifyMode) override {}
  const char* nodeName() override { return "Bench-7"; }
  // Contacts, and the channel senders heard since boot (#2234).
  std::vector<NodeRow> rows;
  std::vector<std::string> senders;   // newest first, every channel
  int sends = 0;
  const NodeRow* nodeRows(size_t* total) override {
    *total = rows.size();
    return rows.empty() ? nullptr : rows.data();
  }
  size_t recentSenders(int, const char** out, size_t max) override {
    size_t n = 0;
    for (const std::string& s : senders)
      if (n < max) out[n++] = s.c_str();
    return n;
  }
  uint8_t radioSf() override { return 10; }
  bool nodeDetail(const uint8_t*, NodeDetail*) override { return false; }
  void detailOpened(const uint8_t*) override {}
  bool startNodeAct(const uint8_t*, NodeAct, const char*) override { return false; }
  void nodeActState(NodeAct, ActView* out) override { *out = ActView{}; }
  const char* savedPassword(const uint8_t*) override { return nullptr; }
  int openDm(const uint8_t*) override { return -1; }
  bool ownPos(GeoPos*) override { return false; }
  RadioValues radioValues() override { return RadioValues{}; }
  int8_t txMax() override { return 22; }
  bool saveRadio(const RadioValues&) override { return true; }
  void setupSummary(SetPage, char* out, size_t n) override { snprintf(out, n, "On"); }
  GuiPrefs& guiPrefs() override { return prefs; }
  void prefsChanged() override {}
  void savePrefsNow() override {}
  uint16_t screenOffSecs() override { return 60; }
  void setScreenOffSecs(uint16_t) override {}
  bool buzzerOn() override { return false; }
  void setBuzzerOn(bool) override {}
  // Node: what the page reads, and every write it makes (as UITask applies them).
  NodeSettings node{};
  std::vector<NodeSettings> node_set;
  bool caught = false;   // #2430: the press now acting was replayed after a refresh
  bool pressCaughtInRefresh() override { return caught; }
  NodeSettings nodeSettings() override { return node; }
  void setNodeSettings(const NodeSettings& s) override {
    node_set.push_back(s);
    node = s;
  }
  void radioStats(RadioStats* out) override { *out = RadioStats{}; }
  size_t sensorReadings(SensorReading*, size_t) override { return 0; }
  int sensorCount() override { return 0; }
  const char* sensorName(uint8_t) override { return ""; }
  bool gpsLines(char*, size_t, char*, size_t, char*, size_t) override { return false; }
  const uint8_t* selfKey() override {
    static uint8_t k[32] = {1, 2, 3};
    return k;
  }
  void deviceInfo(DeviceInfo* out) override {
    *out = DeviceInfo{};
    out->ble_on = true;
    out->pin_stored = pin_stored;
    out->pin_active = pin_active;
  }
  void setBleOn(bool) override {}
  bool setBlePin(uint32_t pin) override {
    pins_set.push_back(pin);
    pin_stored = pin;
    if (pin) pin_active = pin;   // in use at once (#2222)
    return true;
  }
  bool setFullMv(uint16_t) override { return true; }
  void learnFullAgain() override {}
  bool setLogLevel(int) override { return true; }
  bool advertNow() override { return true; }
  bool syncTimeFromGps() override { return false; }
  void reboot() override {}
  uint16_t deleteAllPaths() override { return 0; }
  int channelSlots(ChannelSlot* out, int max) override {
    const int n = max < 8 ? max : 8;
    for (int i = 0; i < n; i++) out[i] = slots[i];
    return n;
  }
  int addChannel(int slot, const char* name, const uint8_t* key) override {
    Added a{slot, name, {}};
    memcpy(a.key, key, kChannelKeyLen);
    added.push_back(a);
    slots[slot].used = true;
    memcpy(slots[slot].key, key, kChannelKeyLen);
    return msgs.thread(ThreadKind::Channel, key, kChannelKeyLen, name);
  }
  void newChannelKey(uint8_t* out) override {
    new_keys++;
    memset(out, 0xAB, kChannelKeyLen);
  }
  bool channelOf(int, uint8_t* key, bool* p) override {
    memset(key, 0, kChannelKeyLen);
    *p = false;
    return true;
  }
  int leaves = 0;
  bool leaveChannel(int) override {
    leaves++;
    return false;
  }
  bool channelHeld(const uint8_t*) override { return true; }
  // Settings › Experimental (Epic Y #2632): the switch, each call to it, and what
  // switching on reports.
  bool conf_on = false;
  std::vector<bool> conf_calls;
  ConferenceResult conf_result{4, 3, 0};
  bool conferenceSwitch() override { return conf_on; }
  void setConferenceSwitch(bool on, ConferenceResult* out) override {
    conf_on = on;
    conf_calls.push_back(on);
    if (out) *out = on ? conf_result : ConferenceResult{};
  }
};

// --------------------------------------------------------------- the rig

void pump(int passes = 4) {
  for (int i = 0; i < passes; i++) {
    lv_tick_inc(5);
    lv_timer_handler();
  }
}

void setupRig() {
  static bool done = false;
  if (done) return;
  done = true;
  lv_init();
  static lv_disp_draw_buf_t buf;
  static lv_color_t b1[240 * 32], b2[240 * 32];
  lv_disp_draw_buf_init(&buf, b1, b2, 240 * 32);
  static lv_disp_drv_t disp;
  lv_disp_drv_init(&disp);
  disp.hor_res = 240;
  disp.ver_res = 320;
  disp.flush_cb = flushCb;
  disp.draw_buf = &buf;
  lv_disp_drv_register(&disp);
  static lv_indev_drv_t indev;
  lv_indev_drv_init(&indev);
  indev.type = LV_INDEV_TYPE_POINTER;
  indev.read_cb = readCb;
  lv_indev_drv_register(&indev);
}

void collectLabels(lv_obj_t* o, std::vector<lv_obj_t*>* out) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  if (lv_obj_check_type(o, &lv_label_class)) out->push_back(o);
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) collectLabels(lv_obj_get_child(o, int32_t(i)), out);
}

std::vector<lv_obj_t*> labels() {
  std::vector<lv_obj_t*> out;
  collectLabels(lv_scr_act(), &out);
  collectLabels(lv_layer_top(), &out);
  return out;
}

// The shown label whose text is exactly `text`, or null.
lv_obj_t* labelOf(const char* text) {
  for (lv_obj_t* l : labels())
    if (strcmp(lv_label_get_text(l), text) == 0) return l;
  return nullptr;
}

bool shows(const char* what) {
  for (lv_obj_t* l : labels())
    if (strstr(lv_label_get_text(l), what)) return true;
  return false;
}

// Whether a one-line label's text fits its width, so it isn't cut to "...".
bool fits(lv_obj_t* l) {
  lv_obj_update_layout(lv_scr_act());
  lv_point_t size;
  lv_txt_get_size(&size, lv_label_get_text(l), lv_obj_get_style_text_font(l, 0),
                  lv_obj_get_style_text_letter_space(l, 0), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  return size.x <= lv_obj_get_content_width(l);
}

// A tap on what holds `text`: the nearest clickable object above its label.
bool tap(const char* text) {
  lv_obj_t* o = labelOf(text);
  while (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) o = lv_obj_get_parent(o);
  if (!o) return false;
  lv_event_send(o, LV_EVENT_CLICKED, nullptr);
  pump();
  return true;
}

}  // namespace

class Gui : public ::testing::Test {
protected:
  FakeModel* model = nullptr;
  GuiShell* shell = nullptr;

  void SetUp() override {
    setupRig();
    lv_obj_clean(lv_scr_act());
    lv_obj_clean(lv_layer_top());
    model = new FakeModel();
    shell = new GuiShell();
    shell->setLayout(layoutFor(0));
    shell->begin(themeTokens(kEinkTheme, kDefaultAccentRgb), Look(model->prefs.look), model);
    pump();
  }
  void TearDown() override {
    lv_obj_clean(lv_scr_act());
    lv_obj_clean(lv_layer_top());
    delete shell;
    delete model;
  }

  // Settings › Connectivity › PIN, its pad open.
  void openPinPad() {
    shell->showTab(Tab::Setup);
    shell->setOpen(SetPage::Conn);
    pump();
    ASSERT_TRUE(tap("PIN"));
    ASSERT_EQ(shell->_ss, GuiShell::SetSheet::Pad);
  }
  // The pad's digits, then Set: key i is kPadKeys[i] ("1".."9", ".", "0").
  void typePin(const char* digits) {
    for (const char* d = digits; *d; d++) shell->setSheetPress(*d == '0' ? 10 : *d - '1');
    shell->setSheetPress(14);   // Set
    pump();
  }

  void openAddChannel() {
    shell->showTab(Tab::Chat);
    pump();
    ASSERT_TRUE(tap("+")) << "Chats has no \"+\"";
  }
  void typeName(const char* name) {
    for (const char* p = name; *p; p++) shell->_chan_buf.insert(p, 1);   // one character a call
    shell->chanSubmit();
    pump();
  }

  // A channel with enough history to scroll, open in Chats. Every third
  // message is long enough to wrap to several lines.
  int openBusyChannel(int n = 14) {
    const uint8_t key[16] = {9, 9, 9};
    const int t = model->msgs.thread(ThreadKind::Channel, key, sizeof key, "#busy");
    for (int i = 0; i < n; i++) arrive(t, i);
    shell->showTab(Tab::Chat);
    shell->openThread(t);
    pump();
    return t;
  }
  void arrive(int t, int i) {
    char text[160];
    if (i % 3 == 2)
      snprintf(text, sizeof text, "msg %d: a longer one that wraps across several lines of the bubble, as a real "
               "channel's chatter does", i);
    else
      snprintf(text, sizeof text, "msg %d", i);
    model->msgs.addIncoming(t, 1763400000u + uint32_t(i), "Wren", text, strlen(text), 1, 20);
  }
  // As UITask does each pass: the shell sees the store changed.
  void newMessage(int t, int i) {
    arrive(t, i);
    shell->updateChats();
    pump();
  }
  lv_coord_t belowView() {
    lv_obj_update_layout(lv_scr_act());
    return lv_obj_get_scroll_bottom(shell->_msg_list);
  }
};

// ------------------------------------------------------------ GPS mode (#2361)

// Settings > Node, with GPS in `mode` and Power save built in or not.
class GpsRow : public Gui {
protected:
  void openNode(offband::GpsMode mode, bool power_save) {
    model->node.gps_mode = mode;
    model->node.gps_on = mode != offband::GpsMode::Off;
    model->node.gps_power_save = power_save;
    model->node.gps_secs = 60;
    shell->showTab(Tab::Setup);
    shell->setOpen(SetPage::Node);
    pump();
  }
  // #2430: a tap on the GPS row opens the picker and writes nothing.
  void openPicker() {
    const size_t before = model->node_set.size();
    ASSERT_TRUE(tap("GPS")) << "Node has no GPS row";
    ASSERT_EQ(shell->_ss, GuiShell::SetSheet::Pick) << "the GPS row didn't open a picker";
    EXPECT_EQ(model->node_set.size(), before) << "a tap on the row changed the setting";
  }
  // A touch on the picker's option `i`.
  void pick(int i) {
    lv_obj_t* o = shell->_ss_item[i - shell->_ss_top];
    ASSERT_NE(o, nullptr) << "no option " << i;
    lv_event_send(o, LV_EVENT_CLICKED, nullptr);
    pump();
  }
};

// #2430 positive: the T-Deck Pro's row names the mode and opens a picker of all three;
// a pick of a different one writes it.
TEST_F(GpsRow, WithPowerSaveTheRowOpensAPickerOfTheThreeModes) {
  openNode(offband::GpsMode::On, true);
  EXPECT_TRUE(labelOf("On")) << "the row doesn't name the mode";
  openPicker();
  EXPECT_EQ(shell->_ss_count, 3);
  EXPECT_EQ(shell->_ss_cur, 1) << "the picker doesn't open on the current mode";
  EXPECT_TRUE(shows("Power save"));
  pick(2);
  ASSERT_EQ(model->node_set.size(), 1u);
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::PowerSave);
  openPicker();
  pick(0);
  ASSERT_EQ(model->node_set.size(), 2u);
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::Off);
  EXPECT_FALSE(model->node.gps_on) << "Off left gps_on set";
}

// #2430 negative: the incident. Power save, and presses on the row alone -- however many --
// never reach Off. Only a pick of a different mode writes.
TEST_F(GpsRow, PressesOnTheRowNeverChangeTheSetting) {
  openNode(offband::GpsMode::PowerSave, true);
  for (int i = 0; i < 3; i++) {
    shell->closeSetSheet();
    openPicker();
  }
  EXPECT_TRUE(model->node_set.empty());
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::PowerSave);
}

// #2430 negative: re-picking the mode in effect writes nothing, and neither does Enter or
// USR straight after the picker opens, since its cursor sits on the current mode.
TEST_F(GpsRow, RePickingTheCurrentModeOrOpenAtOnceWritesNothing) {
  openNode(offband::GpsMode::PowerSave, true);
  openPicker();
  pick(2);
  EXPECT_TRUE(model->node_set.empty()) << "re-picking Power save wrote";
  openPicker();
  shell->action(offband::gui::Action::Open);
  pump();
  EXPECT_TRUE(model->node_set.empty()) << "Open on a fresh picker wrote";
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::PowerSave);
}

// #2430 negative: a touch made while the refresh drew the picker, and replayed after it,
// was aimed at the page underneath. It doesn't pick.
TEST_F(GpsRow, ATouchCaughtInTheRefreshDoesNotPick) {
  openNode(offband::GpsMode::PowerSave, true);
  openPicker();
  model->caught = true;
  pick(0);
  EXPECT_TRUE(model->node_set.empty()) << "a replayed touch turned GPS off";
  EXPECT_EQ(shell->_ss, GuiShell::SetSheet::Pick) << "the picker closed on a replayed touch";
  model->caught = false;
  pick(0);
  ASSERT_EQ(model->node_set.size(), 1u) << "a deliberate touch after it didn't pick";
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::Off);
}

// #2430: keys still work, deliberately -- move the cursor, then Open.
TEST_F(GpsRow, KeysPickByMovingThenOpening) {
  openNode(offband::GpsMode::On, true);
  openPicker();
  shell->action(offband::gui::Action::Next);
  shell->action(offband::gui::Action::Open);
  pump();
  ASSERT_EQ(model->node_set.size(), 1u);
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::PowerSave);
}

// Power save drives the rows that only ask on or off as On: the position comes from GPS.
TEST_F(GpsRow, PowerSaveCountsAsOnForThePositionRow) {
  openNode(offband::GpsMode::PowerSave, true);
  EXPECT_TRUE(labelOf("Power save"));
  EXPECT_TRUE(labelOf("From GPS")) << "Power save showed the position as set here";
}

// The HV4 TFT, R8 and T-Deck GUI builds: no Power save. #2430 made their toggle a picker
// of Off and On, so a stray press there can't change the setting either.
TEST_F(GpsRow, WithoutPowerSaveItIsAnOffOnPicker) {
  openNode(offband::GpsMode::On, false);
  EXPECT_TRUE(labelOf("On")) << "the row doesn't name the setting";
  openPicker();
  EXPECT_EQ(shell->_ss_count, 2);
  EXPECT_FALSE(shows("Power save")) << "Power save offered where nothing runs it";
  pick(0);
  ASSERT_EQ(model->node_set.size(), 1u);
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::Off);
  openPicker();
  pick(1);
  ASSERT_EQ(model->node_set.size(), 2u);
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::On);
}

// A stored Power save on a build without it (a downgrade): the picker can still leave it,
// and opening the picker alone does not.
TEST_F(GpsRow, WithoutPowerSaveAStoredPowerSaveChangesOnlyOnAPick) {
  openNode(offband::GpsMode::PowerSave, false);
  openPicker();
  EXPECT_TRUE(model->node_set.empty());
  pick(0);
  ASSERT_EQ(model->node_set.size(), 1u);
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::Off);
}

// Other Node rows don't touch the mode.
TEST_F(GpsRow, OtherRowsLeaveTheModeAlone) {
  openNode(offband::GpsMode::PowerSave, true);
  NodeSettings s = model->nodeSettings();
  s.gps_secs = 300;
  model->setNodeSettings(s);
  shell->rebuild();
  pump();
  EXPECT_EQ(model->node.gps_mode, offband::GpsMode::PowerSave);
  EXPECT_TRUE(labelOf("Power save"));
}

// ------------------------------------------------------------ Bluetooth PIN

TEST_F(Gui, ASetPinIsHandedOnAndShownAtOnce) {
  openPinPad();
  typePin("482913");
  ASSERT_EQ(model->pins_set.size(), 1u);
  EXPECT_EQ(model->pins_set[0], 482913u);
  EXPECT_EQ(shell->_ss, GuiShell::SetSheet::None) << "the pad stayed open after Set";
  EXPECT_TRUE(shows("482913")) << "the PIN row still shows the PIN from boot";
  EXPECT_FALSE(shows("731554"));
}

// The PIN is drawn once, in the clock's 46 px digits, and fits the screen.
// At 12 px the owner couldn't read it on the T-Deck Pro without magnifying it.
TEST_F(Gui, ThePinIsDrawnLargeOnce) {
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Conn);
  pump();
  int found = 0;
  lv_obj_t* big = nullptr;
  for (lv_obj_t* l : labels()) {
    if (strcmp(lv_label_get_text(l), "731554") == 0) {
      found++;
      big = l;
    }
  }
  ASSERT_EQ(found, 1) << "the PIN is drawn small as well as large, or not at all";
  EXPECT_EQ(lv_obj_get_style_text_font(big, 0), font(FontRole::Clock));
  // How tall a digit is drawn, against the 12 px row value it replaces.
  lv_font_glyph_dsc_t g, small;
  ASSERT_TRUE(lv_font_get_glyph_dsc(lv_obj_get_style_text_font(big, 0), &g, '8', 0));
  ASSERT_TRUE(lv_font_get_glyph_dsc(font(FontRole::BodySmall), &small, '8', 0));
  RecordProperty("digit_px", g.box_h);
  RecordProperty("old_digit_px", small.box_h);
  EXPECT_GE(g.box_h, 3 * small.box_h) << "digits " << g.box_h << " px, against " << small.box_h << " px before";
  EXPECT_TRUE(fits(big)) << "six large digits don't fit a 240 px screen";
}

// Landscape (Heltec V4 TFT, R8, T-Deck): the large PIN still leaves the
// Phone row on screen without scrolling.
TEST_F(Gui, ThePhoneRowStaysOnScreenInLandscape) {
  for (uint16_t rot : {uint16_t(90), uint16_t(270)}) {
    shell->setLayout(layoutFor(rot));
    lv_disp_set_rotation(nullptr, rot == 90 ? LV_DISP_ROT_90 : LV_DISP_ROT_270);
    shell->showTab(Tab::Setup);
    shell->setOpen(SetPage::Conn);
    pump();
    lv_obj_update_layout(lv_scr_act());
    ASSERT_EQ(lv_disp_get_ver_res(nullptr), 240) << "not landscape: the check below would pass trivially";
    lv_obj_t* phone = labelOf("Phone");
    ASSERT_NE(phone, nullptr);
    lv_area_t a;
    lv_obj_get_coords(phone, &a);
    EXPECT_LE(a.y2, lv_disp_get_ver_res(nullptr)) << "rotation " << rot << ": the Phone row is pushed off screen";
    EXPECT_NE(labelOf("731554"), nullptr);
  }
  lv_disp_set_rotation(nullptr, LV_DISP_ROT_NONE);
}

// Negative: with no PIN in use, nothing is drawn large; the row says None.
TEST_F(Gui, NoPinIsNotDrawnLarge) {
  model->pin_stored = model->pin_active = 0;
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Conn);
  pump();
  for (lv_obj_t* l : labels()) EXPECT_NE(lv_obj_get_style_text_font(l, 0), font(FontRole::Clock));
  EXPECT_TRUE(shows("None"));
}

// The pad said "Used from the next boot". With the PIN in use at once, it
// says nothing of a reboot.
TEST_F(Gui, ThePinPadDoesNotTalkOfAReboot) {
  openPinPad();
  EXPECT_FALSE(shows("next boot"));
  EXPECT_FALSE(shows("reboot"));
}

// Negative: five digits are refused; nothing is handed on and the pad stays.
TEST_F(Gui, AShortPinIsRefused) {
  openPinPad();
  typePin("48291");
  EXPECT_TRUE(model->pins_set.empty());
  EXPECT_EQ(shell->_ss, GuiShell::SetSheet::Pad) << "a refused PIN closed the pad as if set";
  EXPECT_EQ(model->pin_active, 731554u);
}

// An empty pad is "new each boot": 0, handed on.
TEST_F(Gui, AnEmptyPinIsNewEachBoot) {
  model->pin_stored = model->pin_active = 482913;
  openPinPad();
  typePin("");
  ASSERT_EQ(model->pins_set.size(), 1u);
  EXPECT_EQ(model->pins_set[0], 0u);
  EXPECT_TRUE(shows("New each boot"));
}

// ------------------------------------------------------------ Add Channel

TEST_F(Gui, PlusOpensAddChannelWithTheClientsChoicesInOrder) {
  model->slots[0].used = false;   // Public not held: all four are listed
  openAddChannel();
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::Kinds);
  EXPECT_TRUE(shows("Add Channel"));
  lv_coord_t last_y = -1;
  for (const char* c : kChoices) {
    lv_obj_t* l = labelOf(c);
    ASSERT_NE(l, nullptr) << "missing: " << c;
    lv_obj_update_layout(lv_scr_act());
    lv_area_t a;
    lv_obj_get_coords(l, &a);
    EXPECT_GT(a.y1, last_y) << c << " is out of the client's order";
    last_y = a.y1;
    EXPECT_TRUE(fits(l)) << c << " is cut short on a 240 px screen";
  }
}

// Negative: the old in-between sheet is gone.
TEST_F(Gui, PlusNoLongerAsksWhatToStart) {
  openAddChannel();
  EXPECT_EQ(shell->_sheet, GuiShell::Sheet::None);
  EXPECT_FALSE(shows("Start a chat"));
  EXPECT_FALSE(shows("Message a node"));
}

// With no chats, the empty Chats button opens it too.
TEST_F(Gui, TheEmptyChatsButtonOpensAddChannel) {
  shell->showTab(Tab::Chat);
  pump();
  ASSERT_TRUE(tap("+ Add Channel"));
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::Kinds);
}

TEST_F(Gui, CreateAPrivateChannelMakesAKeyAndShowsIt) {
  openAddChannel();
  ASSERT_TRUE(tap("Create a Private Channel"));
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::PrivName);
  EXPECT_TRUE(shows("Create a Private Channel"));
  typeName("Ops");
  EXPECT_EQ(model->new_keys, 1);
  ASSERT_EQ(model->added.size(), 1u);
  EXPECT_EQ(model->added[0].name, "Ops");
  EXPECT_EQ(model->added[0].key[0], 0xAB);
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::ShowKey);
}

// Negative: the last slot goes while the name is typed (a phone added a
// channel). No key is shown for a channel that wasn't saved; the choices say
// the slots are full.
TEST_F(Gui, CreateWithNoSlotLeftShowsNoKey) {
  openAddChannel();
  ASSERT_TRUE(tap("Create a Private Channel"));
  for (auto& s : model->slots) s.used = true;
  typeName("Ops");
  EXPECT_TRUE(model->added.empty());
  EXPECT_NE(shell->_chan, GuiShell::ChanStep::ShowKey);
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::Kinds);
  EXPECT_TRUE(shows("slots are in use"));
}

TEST_F(Gui, JoinAPrivateChannelAsksForItsKey) {
  openAddChannel();
  ASSERT_TRUE(tap("Join a Private Channel"));
  EXPECT_TRUE(shows("Join a Private Channel"));
  typeName("Ops");
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::KeyEntry);
  EXPECT_EQ(model->new_keys, 0) << "Join made a key instead of asking for one";
  EXPECT_TRUE(model->added.empty());
  for (const char* p = "00112233445566778899aabbccddeeff"; *p; p++) shell->_chan_buf.insert(p, 1);
  shell->chanSubmit();
  pump();
  ASSERT_EQ(model->added.size(), 1u);
  EXPECT_EQ(model->added[0].name, "Ops");
  EXPECT_EQ(model->added[0].key[15], 0xFF);
}

// Back from the key returns to the name, as typed.
TEST_F(Gui, BackFromTheKeyKeepsTheName) {
  openAddChannel();
  ASSERT_TRUE(tap("Join a Private Channel"));
  typeName("Ops");
  shell->chanBack();
  pump();
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::PrivName);
  EXPECT_STREQ(shell->_chan_buf.text(), "Ops");
}

// The same with a name that isn't all ASCII.
TEST_F(Gui, BackFromTheKeyKeepsANameWithAccents) {
  openAddChannel();
  ASSERT_TRUE(tap("Join a Private Channel"));
  const char* name = "Caf\xC3\xA9 \xE2\x9C\xA8";   // "Café ✨"
  for (const char* p = name; *p;) {
    const uint8_t b = uint8_t(*p);
    const size_t k = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : 2;
    ASSERT_TRUE(shell->_chan_buf.insert(p, k));
    p += k;
  }
  shell->chanSubmit();
  pump();
  shell->chanBack();
  pump();
  EXPECT_STREQ(shell->_chan_buf.text(), name);
}

TEST_F(Gui, JoinThePublicChannelJoinsIt) {
  model->slots[0].used = false;
  openAddChannel();
  ASSERT_TRUE(tap("Join the Public Channel"));
  ASSERT_EQ(model->added.size(), 1u);
  EXPECT_EQ(memcmp(model->added[0].key, offband::kPublicChannelKey, kChannelKeyLen), 0);
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::None);
}

// Public already held: not offered again (mockup 3), the other three are.
TEST_F(Gui, PublicHeldIsNotOfferedAgain) {
  openAddChannel();
  EXPECT_EQ(labelOf("Join the Public Channel"), nullptr);
  EXPECT_NE(labelOf("Join a Hashtag Channel"), nullptr);
}

TEST_F(Gui, JoinAHashtagChannelAsksForTheName) {
  openAddChannel();
  ASSERT_TRUE(tap("Join a Hashtag Channel"));
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::Hashtag);
}

// Negative: with every slot used, the three that take a slot do nothing.
TEST_F(Gui, AFullTableRefusesTheChoicesThatNeedASlot) {
  for (auto& s : model->slots) s.used = true;
  openAddChannel();
  for (int i = 0; i < 4; i++) {
    if (i == 2) continue;   // Public: held here, so not listed
    shell->_chan = GuiShell::ChanStep::Kinds;
    shell->rebuild();
    pump();
    tap(kChoices[i]);
    EXPECT_EQ(shell->_chan, GuiShell::ChanStep::Kinds) << kChoices[i] << " opened with no free slot";
  }
  EXPECT_TRUE(model->added.empty());
}

// ------------------------------------------------------------ a conversation

// At the newest, each new message is shown as it arrives, short or long,
// message after message (owner, bench: "if I'm at newest, it should advance").
TEST_F(Gui, AtTheNewestEachNewMessageIsShown) {
  const int t = openBusyChannel();
  ASSERT_GT(lv_obj_get_scroll_top(shell->_msg_list), 0) << "the history doesn't scroll: the test proves nothing";
  ASSERT_LE(belowView(), 0) << "opening didn't start at the newest";
  for (int i = 14; i < 22; i++) {
    newMessage(t, i);
    EXPECT_LE(belowView(), 0) << "message " << i << " arrived below the view";
    char want[16];
    snprintf(want, sizeof want, "msg %d", i);
    EXPECT_TRUE(shows(want));
  }
}

// Scrolled up, the reader keeps their place as messages come in, and Newest
// offers the way back (owner: "it should stay where I've scrolled to").
TEST_F(Gui, ScrolledUpTheViewHoldsItsPlace) {
  const int t = openBusyChannel();
  lv_obj_scroll_to_y(shell->_msg_list, 0, LV_ANIM_OFF);
  pump();
  const lv_coord_t at = lv_obj_get_scroll_y(shell->_msg_list);
  for (int i = 14; i < 18; i++) {
    newMessage(t, i);
    EXPECT_EQ(lv_obj_get_scroll_y(shell->_msg_list), at) << "message " << i << " moved the reader";
  }
  EXPECT_GT(belowView(), 0);
  ASSERT_NE(shell->_jump_newest, nullptr);
  EXPECT_FALSE(lv_obj_has_flag(shell->_jump_newest, LV_OBJ_FLAG_HIDDEN)) << "no way back to the newest";
}

// Back at the newest (the Newest button), it follows again.
TEST_F(Gui, BackAtTheNewestItFollowsAgain) {
  const int t = openBusyChannel();
  lv_obj_scroll_to_y(shell->_msg_list, 0, LV_ANIM_OFF);
  pump();
  newMessage(t, 14);
  ASSERT_GT(belowView(), 0);
  lv_event_send(shell->_jump_newest, LV_EVENT_CLICKED, nullptr);
  pump();
  ASSERT_LE(belowView(), 0) << "Newest didn't reach the newest";
  for (int i = 15; i < 19; i++) {
    newMessage(t, i);
    EXPECT_LE(belowView(), 0) << "message " << i << " arrived below the view after Newest";
  }
}

// ------------------------------------------------------------------ mentions
//
// #2234 (bench, 2026-11-22): the T-Deck Pro keyboard has no "[" or "]", so a
// mention, "@[Name]", could not be typed. "@" in a channel's draft now offers
// names, as the Offband client does.

class Mention : public Gui {
protected:
  int openCompose(ThreadKind kind = ThreadKind::Channel) {
    const uint8_t key[32] = {4, 4, 4};
    const int t = model->msgs.thread(kind, key, kind == ThreadKind::Channel ? 16 : 32,
                                     kind == ThreadKind::Channel ? "#hikers" : "Wren");
    shell->showTab(Tab::Chat);
    shell->openThread(t);
    pump();
    shell->openCompose(t);
    pump();
    return t;
  }
  void type(const char* s) {
    for (const char* p = s; *p; p++) shell->typeKey(KeyKind::Char, *p);
    pump();
  }
  // The suggestion chips on screen, as their labels read.
  std::vector<std::string> chips() {
    std::vector<std::string> out;
    if (!shell->_chips) return out;
    std::vector<lv_obj_t*> ls;
    collectLabels(shell->_chips, &ls);
    for (lv_obj_t* l : ls) out.push_back(lv_label_get_text(l));
    return out;
  }
  void SetUp() override {
    Gui::SetUp();
    model->senders = {"Wren", "River"};
    NodeRow ash{};
    snprintf(ash.name, sizeof ash.name, "Ash");
    ash.kind = NodeKind::Chat;
    ash.heard = true;
    ash.heard_age_s = 60;
    model->rows.push_back(ash);
  }
};

TEST_F(Mention, AnAtOffersRecentSendersThenContacts) {
  openCompose();
  type("hi @");
  EXPECT_EQ(chips(), (std::vector<std::string>{"@Wren", "@River", "@Ash"}));
}

TEST_F(Mention, EachLetterNarrowsThem) {
  openCompose();
  type("@r");
  EXPECT_EQ(chips(), (std::vector<std::string>{"@River"}));
}

TEST_F(Mention, TappingOneInsertsTheMentionAsTheReceiverMatchesIt) {
  openCompose();
  type("hi @wr");
  ASSERT_TRUE(tap("@Wren"));
  pump();
  EXPECT_STREQ(shell->_draft.text(), "hi @[Wren] ");
  EXPECT_EQ(shell->_nmention, 0u) << "the suggestions stayed after one was taken";
  EXPECT_EQ(model->sends, 0);
}

TEST_F(Mention, WithAKeyboardEnterTakesTheFirstThenSends) {
  shell->setHardwareKeyboard(true);
  openCompose();
  type("@");
  ASSERT_NE(shell->_hint_send, nullptr);
  EXPECT_STREQ(lv_label_get_text(shell->_hint_send), "mention");
  EXPECT_TRUE(shell->typeKey(KeyKind::Enter, 0));
  pump();
  EXPECT_STREQ(shell->_draft.text(), "@[Wren] ");
  EXPECT_EQ(model->sends, 0) << "Enter sent instead of taking the mention";
  EXPECT_STREQ(lv_label_get_text(shell->_hint_send), "send");
  type("hello");
  EXPECT_TRUE(shell->typeKey(KeyKind::Enter, 0));
  pump();
  EXPECT_EQ(model->sends, 1);
}

// Negative: no open "@", no suggestions, and Enter sends as it always has.
TEST_F(Mention, AnAtInsideAWordOrAfterASpaceOffersNothing) {
  shell->setHardwareKeyboard(true);
  openCompose();
  type("me@home");
  EXPECT_EQ(shell->_nmention, 0u);
  type(" @Wren ");
  EXPECT_EQ(shell->_nmention, 0u);
  EXPECT_TRUE(shell->typeKey(KeyKind::Enter, 0));
  pump();
  EXPECT_EQ(model->sends, 1);
}

TEST_F(Mention, NoMatchOffersNothing) {
  openCompose();
  type("@zz");
  EXPECT_EQ(shell->_nmention, 0u);
}

// Negative: a DM has no mentions; the chip row keeps the canned replies.
TEST_F(Mention, ADirectMessageOffersNone) {
  openCompose(ThreadKind::Direct);
  type("@");
  EXPECT_EQ(shell->_nmention, 0u);
  for (const std::string& c : chips()) EXPECT_NE(c, "@Wren");
}

// A long name is cut, so a second suggestion still fits the row.
TEST_F(Mention, ALongNameLeavesRoomForTheNext) {
  model->senders = {"Offband-TDeck-Ink-Long-Name", "Wren"};
  openCompose();
  type("@");
  ASSERT_GE(lv_obj_get_child_cnt(shell->_chips), 2u);
  lv_obj_update_layout(lv_scr_act());
  lv_obj_t* second = lv_obj_get_child(shell->_chips, 1);
  EXPECT_LE(lv_obj_get_x(second) + lv_obj_get_width(second), lv_obj_get_content_width(shell->_chips))
      << "the second suggestion is pushed off the row";
}

// Negative: a mention that doesn't fit the budget leaves the draft alone.
TEST_F(Mention, ATokenPastTheBudgetChangesNothing) {
  openCompose();
  shell->_draft.start(8);
  type("1234 @W");   // "@[Wren]" would end at byte 12
  ASSERT_GT(shell->_nmention, 0u) << "draft \"" << shell->_draft.text() << "\"";
  ASSERT_TRUE(tap("@Wren"));
  pump();
  EXPECT_STREQ(shell->_draft.text(), "1234 @W");
}

// ------------------------------------- e-paper cues (#2258, #2259, Epic #2605)
//
// On e-paper (env:native_gui_shell) each pixel prints black or white and the
// theme is always high contrast, so a theme pick and partial opacity both
// show nothing there. Each state that leaned on them must read some other
// way. On a lit panel (env:native_gui_shell_lit) nothing changes.

#ifdef GUI_PANEL_EINK
constexpr bool kEink = true;
#else
constexpr bool kEink = false;
#endif

namespace {

// Shown objects under `o` drawn at part opacity: whole-object, or a part fill.
void collectFaded(lv_obj_t* o, std::vector<lv_obj_t*>* out) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
  const lv_opa_t a = lv_obj_get_style_opa(o, LV_PART_MAIN);
  const lv_opa_t b = lv_obj_get_style_bg_opa(o, LV_PART_MAIN);
  if ((a > LV_OPA_TRANSP && a < LV_OPA_COVER) || (b > LV_OPA_TRANSP && b < LV_OPA_COVER)) out->push_back(o);
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) collectFaded(lv_obj_get_child(o, int32_t(i)), out);
}

size_t faded() {
  std::vector<lv_obj_t*> out;
  collectFaded(lv_scr_act(), &out);
  collectFaded(lv_layer_top(), &out);
  return out.size();
}

size_t countShown(const char* text) {
  size_t n = 0;
  for (lv_obj_t* l : labels()) n += strcmp(lv_label_get_text(l), text) == 0;
  return n;
}

// The text of the first label under `o`, or "".
const char* firstLabel(lv_obj_t* o) {
  std::vector<lv_obj_t*> ls;
  if (o) collectLabels(o, &ls);
  return ls.empty() ? "" : lv_label_get_text(ls[0]);
}

}  // namespace

// #2258: no Theme row on e-paper, and Display opens with Look focused.
TEST_F(Gui, DisplayShowsAThemeRowOnlyWhereAThemeShows) {
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Display);
  pump();
  EXPECT_EQ(labelOf("Theme") != nullptr, !kEink) << "the Theme row is " << (kEink ? "drawn on e-paper" : "missing");
  ASSERT_TRUE(labelOf("Look"));
  lv_obj_t* f = lv_group_get_focused(shell->_group);
  ASSERT_NE(f, nullptr) << "Display opened with nothing focused";
  EXPECT_STREQ(firstLabel(f), kEink ? "Look" : "Theme");
}

// #2258: Enter on the row Display opens on acts on that row.
TEST_F(Gui, EnterOnDisplaysFirstRowActsOnIt) {
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Display);
  pump();
  lv_obj_t* f = lv_group_get_focused(shell->_group);
  ASSERT_NE(f, nullptr);
  lv_event_send(f, LV_EVENT_CLICKED, nullptr);
  pump();
  if (kEink) {
    EXPECT_EQ(shell->_ss, GuiShell::SetSheet::Pick) << "Enter on Look didn't open its picker";
    EXPECT_EQ(shell->_set_page, SetPage::Display);
  } else {
    EXPECT_EQ(shell->_set_page, SetPage::Theme) << "Enter on Theme didn't open Theme";
  }
}

// #2259: a row that's off. Messages & alerts with notifications off greys
// three rows on a lit panel; on e-paper they say "Disabled" instead.
TEST_F(Gui, ARowThatIsOffReadsAsOffOnEveryPanel) {
  model->prefs.notify_on = 0;
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Msg);
  pump();
  EXPECT_EQ(countShown("Disabled"), kEink ? 3u : 0u);
  if (kEink) EXPECT_EQ(faded(), 0u) << "e-paper still fades a row it prints as full ink";
  else EXPECT_GE(faded(), 3u) << "the lit panel stopped greying rows that are off";
}

// Negative: with notifications on, no row says "Disabled" on either panel.
TEST_F(Gui, ARowThatIsOnNeverSaysDisabled) {
  model->prefs.notify_on = 1;
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Msg);
  pump();
  EXPECT_EQ(countShown("Disabled"), 0u);
}

// #2259: the scrims. Part black prints as nothing on e-paper, so there each
// one covers; on a lit panel each still dims.
TEST_F(Gui, ScrimsCoverOnEpaperAndDimWhenLit) {
  const lv_opa_t want_sheet = kEink ? LV_OPA_COVER : LV_OPA_50;
  // A setting's picker (sheetBackdrop).
  model->prefs.notify_on = 1;
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Msg);
  pump();
  ASSERT_TRUE(tap("New channels default"));
  ASSERT_NE(shell->_ss_obj, nullptr);
  EXPECT_EQ(lv_obj_get_style_bg_opa(shell->_ss_obj, LV_PART_MAIN), want_sheet);
  // The SD card notice.
  shell->sdNotice(true, 1, 10);
  ASSERT_NE(shell->_sdn, nullptr);
  EXPECT_EQ(lv_obj_get_style_bg_opa(shell->_sdn, LV_PART_MAIN), kEink ? LV_OPA_COVER : LV_OPA_70);
  shell->sdNotice(false, 0, 0);
  // The LoRa popover.
  shell->status().openPopover(LoraReadings{}, 0);
  ASSERT_NE(shell->status()._pop, nullptr);
  EXPECT_EQ(lv_obj_get_style_bg_opa(shell->status()._pop, LV_PART_MAIN), want_sheet);
  // A covering scrim starts below the strip, which stays readable; a dimming one may cover it.
  lv_obj_update_layout(lv_layer_top());
  EXPECT_EQ(lv_obj_get_y(shell->status()._pop), kEink ? 20 : 0);   // the 20 px strip
  shell->status().closePopover();
  pump();   // its delete is async: let it run before TearDown cleans the top layer
}

// #2259: a DM's own messages. Lit: sending fades. E-paper (Modern): filled
// went out, a thin outline is sending, a heavy outline wasn't delivered.
TEST_F(Gui, ADirectMessagesDeliveryReadsOnEveryPanel) {
  const uint8_t key[32] = {7, 7, 7};
  const int t = model->msgs.thread(ThreadKind::Direct, key, sizeof key, "Ash");
  model->msgs.addOwn(t, 1763400000u, "gone out", 8, Delivery::Delivered);
  model->msgs.addOwn(t, 1763400001u, "on its way", 10, Delivery::Sending);
  model->msgs.addOwn(t, 1763400002u, "never got", 9, Delivery::Failed);
  shell->showTab(Tab::Chat);
  shell->openThread(t);
  pump();
  auto bubbleOf = [](const char* text) {
    lv_obj_t* l = labelOf(text);
    return l ? lv_obj_get_parent(l) : nullptr;
  };
  lv_obj_t* sent = bubbleOf("gone out");
  lv_obj_t* sending = bubbleOf("on its way");
  lv_obj_t* failed = bubbleOf("never got");
  ASSERT_TRUE(sent && sending && failed);
  EXPECT_TRUE(shows("sending…")) << "the meta line no longer names the state";
  const lv_part_t m = LV_PART_MAIN;
  EXPECT_EQ(lv_obj_get_style_bg_opa(sent, m), LV_OPA_COVER);
  if (kEink) {
    EXPECT_EQ(faded(), 0u);
    EXPECT_EQ(lv_obj_get_style_opa(sending, m), LV_OPA_COVER);
    EXPECT_EQ(lv_obj_get_style_bg_opa(sending, m), LV_OPA_TRANSP) << "sending is filled like a sent one";
    EXPECT_EQ(lv_obj_get_style_border_width(sending, m), 1);
    EXPECT_EQ(lv_obj_get_style_border_width(failed, m), 2) << "failed reads like sending";
  } else {
    EXPECT_EQ(lv_obj_get_style_opa(sending, m), LV_OPA_60);
    EXPECT_EQ(lv_obj_get_style_bg_opa(sending, m), LV_OPA_COVER);
    EXPECT_EQ(lv_obj_get_style_border_width(failed, m), 1);
  }
}

// #2259, Classic look: every own bubble is an outline, so on e-paper sending
// reads from the meta line, and a failed one still has the heavy outline.
TEST_F(Gui, AClassicDirectMessagesDeliveryReadsOnEveryPanel) {
  shell->_look = lookTokens(Look::Classic);
  const uint8_t key[32] = {8, 8, 8};
  const int t = model->msgs.thread(ThreadKind::Direct, key, sizeof key, "Ash");
  model->msgs.addOwn(t, 1763400000u, "gone out", 8, Delivery::Delivered);
  model->msgs.addOwn(t, 1763400001u, "on its way", 10, Delivery::Sending);
  model->msgs.addOwn(t, 1763400002u, "never got", 9, Delivery::Failed);
  shell->showTab(Tab::Chat);
  shell->openThread(t);
  pump();
  lv_obj_t* l_sending = labelOf("on its way");
  lv_obj_t* l_failed = labelOf("never got");
  ASSERT_TRUE(l_sending && l_failed);
  lv_obj_t* sending = lv_obj_get_parent(l_sending);
  lv_obj_t* failed = lv_obj_get_parent(l_failed);
  EXPECT_TRUE(shows("sending…"));
  EXPECT_TRUE(shows("✓ delivered"));
  EXPECT_EQ(lv_obj_get_style_border_width(failed, LV_PART_MAIN), kEink ? 2 : 1);
  EXPECT_EQ(lv_obj_get_style_opa(sending, LV_PART_MAIN), kEink ? LV_OPA_COVER : LV_OPA_60);
  if (kEink) EXPECT_EQ(faded(), 0u);
}

// #2259: GPS seeking. Lit: the icon pulses. E-paper: no pulse (it can't show,
// and each step would redraw), and seeking drops the four ticks instead.
TEST_F(Gui, GpsSeekingReadsOnEveryPanel) {
  StatusBar& sb = shell->status();
  StatusReadings r{};
  snprintf(r.clock, sizeof r.clock, "12:00");
  r.gps = GpsIcon::Fix2D;
  sb.update(r, 0);
  auto ticksShown = [&] {
    int n = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(sb._gps); i++) {
      lv_obj_t* ch = lv_obj_get_child(sb._gps, int32_t(i));
      n += lv_obj_check_type(ch, &lv_line_class) && !lv_obj_has_flag(ch, LV_OBJ_FLAG_HIDDEN);
    }
    return n;
  };
  EXPECT_EQ(ticksShown(), 4);
  r.gps = GpsIcon::Seeking;
  sb.update(r, 0);
  EXPECT_EQ(lv_anim_get(sb._gps, nullptr) != nullptr, !kEink);
  EXPECT_EQ(ticksShown(), kEink ? 0 : 4);
  r.gps = GpsIcon::Fix3D;   // a fix brings the ticks back and stops any pulse
  sb.update(r, 0);
  EXPECT_EQ(ticksShown(), 4);
  EXPECT_EQ(lv_anim_get(sb._gps, nullptr), nullptr);
  EXPECT_EQ(lv_obj_get_style_opa(sb._gps, LV_PART_MAIN), LV_OPA_COVER);
}

// ------------------------------------------------ Settings › Experimental (Epic Y #2632)

// Mockups 1 and 2: listed in Setup, and the switch ships Off. Opening the page
// changes nothing.
TEST_F(Gui, ExperimentalIsListedAndOpeningItChangesNothing) {
  shell->showTab(Tab::Setup);
  pump();
  EXPECT_EQ(countShown("Experimental"), 1u);
  shell->setOpen(SetPage::Experimental);
  pump();
  EXPECT_EQ(countShown("Queen City Con"), 1u);
  EXPECT_TRUE(model->conf_calls.empty()) << "opening the page switched it";
}

// Mockup 4: on joins, and the row says what happened.
TEST_F(Gui, SwitchingTheConferenceOnJoinsAndSaysWhatHappened) {
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Experimental);
  pump();
  ASSERT_TRUE(tap("Queen City Con"));
  pump();
  ASSERT_EQ(model->conf_calls.size(), 1u);
  EXPECT_TRUE(model->conf_calls[0]);
  EXPECT_EQ(countShown("Joined 4 \xC2\xB7 3 already here"), 1u);
}

// Mockup 6 (negative): off removes nothing and says so (owner, 2026-12-25).
TEST_F(Gui, SwitchingTheConferenceOffRemovesNothing) {
  model->conf_on = true;
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Experimental);
  pump();
  ASSERT_TRUE(tap("Queen City Con"));
  pump();
  ASSERT_EQ(model->conf_calls.size(), 1u);
  EXPECT_FALSE(model->conf_calls[0]);
  EXPECT_EQ(model->leaves, 0) << "switching off left a channel";
  EXPECT_TRUE(model->added.empty());
  EXPECT_EQ(countShown("Channels kept \xC2\xB7 leave them from Chat"), 1u);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
