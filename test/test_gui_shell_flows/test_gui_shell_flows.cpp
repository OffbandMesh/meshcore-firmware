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

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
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
#include <helpers/gui/LookMap.h>
#include "ShellWidgets.h"   // lvIcon, kEinkPanel (Epic Look)
#include <helpers/gui/MsgStore.h>

using namespace offband::gui;

namespace {

const char* const kChoices[4] = {"Create a Private Channel", "Join a Private Channel", "Join the Public Channel",
                                 "Join a Hashtag Channel"};

// --------------------------------------------------------------- the panel

// What the panel would show, kept so Screenshots (below) can write it out.
constexpr int kFbSide = 320;
lv_color_t g_fb[kFbSide * kFbSide];

void flushCb(lv_disp_drv_t* drv, const lv_area_t* a, lv_color_t* px) {
  const int w = lv_area_get_width(a);
  for (int y = a->y1; y <= a->y2; y++)
    for (int x = a->x1; x <= a->x2; x++)
      if (x >= 0 && y >= 0 && x < kFbSide && y < kFbSide) g_fb[y * kFbSide + x] = px[(y - a->y1) * w + (x - a->x1)];
  lv_disp_flush_ready(drv);
}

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
  bool phone = false;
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
  NotifyMode mode = NotifyMode::All;   // every thread's notification mode
  NotifyMode threadMode(int) override { return mode; }
  void threadOpened(int) override {}
  void routeMeta(int, char* out, size_t n) override { snprintf(out, n, "1 hop"); }
  int zone() override { return 0; }
  int zone_set = -1;   // the last zone picked
  void setZone(int z) override { zone_set = z; }
  int gpsZone() override { return 0; }
  bool gpsLiveFix() override { return false; }
  uint32_t utcNow() override { return 1763400000; }
  void sendAdvert() override {}
  void loraPopover() override {}
  size_t composeBudget(int) override { return 140; }
  std::string canned0;   // reply 1 as Setup saved it, or empty for the default
  const char* cannedText(int i) override { return i == 0 ? canned0.c_str() : ""; }
  bool alt_picks = false;   // a keyboard whose Alt+1-4 picks a canned reply
  bool altPicksReply() override { return alt_picks; }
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
  int dm_thread = -1;   // what a node's DM opens
  int openDm(const uint8_t*) override { return dm_thread; }
  // Message requests (Epic Z Z4): the list, and what Accept and Decline were told.
  std::vector<IntroReq> reqs;
  bool accept_ok = true;   // false: the contact list is full
  std::vector<std::vector<uint8_t>> accepted, declined;
  size_t introRequests(IntroReq* out, size_t max) override {
    size_t n = 0;
    for (const IntroReq& r : reqs)
      if (n < max) out[n++] = r;
    return n;
  }
  void dropReq(const uint8_t* key) {
    for (size_t i = 0; i < reqs.size(); i++)
      if (memcmp(reqs[i].key, key, 32) == 0) reqs.erase(reqs.begin() + long(i));
  }
  bool acceptIntro(const uint8_t* key) override {
    accepted.emplace_back(key, key + 32);
    if (accept_ok) dropReq(key);
    return accept_ok;
  }
  void declineIntro(const uint8_t* key) override {
    declined.emplace_back(key, key + 32);
    dropReq(key);
  }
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
    out->phone = phone;
    out->pin_stored = pin_stored;
    out->pin_active = pin_active;
    out->wifi_built = wifi_built;
    out->wifi_on = wifi_on;
    out->wifi_job = wifi_job;
    out->wifi_state = wifi_up || wifi_job ? offband::WifiState::Up : offband::WifiState::Off;
    snprintf(out->wifi_ssid, sizeof out->wifi_ssid, "%s", wifi_ssid.c_str());
    if (wifi_up) snprintf(out->wifi_addr, sizeof out->wifi_addr, "10.0.0.42:5000");
  }
  // Wi-Fi (#2117): what's stored and up, what the list holds, and each call to it. As
  // WifiLink does, a pick stays Joining until joined() or failed().
  bool wifi_built = false, wifi_on = false, wifi_up = false;
  bool wifi_job = false;   // a job has Wi-Fi up with the switch off
  std::string wifi_ssid;
  offband::WifiLook look = offband::WifiLook::Closed;
  offband::WifiNetworkList nets{};
  offband::WifiPick picked = offband::WifiPick::None;
  offband::WifiJoinFail pick_fail = offband::WifiJoinFail::None;
  bool pick_saved = false, save_ok = true, forget_ok = true;
  int opens = 0, closes = 0, looks = 0, cancels = 0, forgets = 0;
  std::vector<std::pair<std::string, std::string>> picks, saves;
  void wifiListOpen() override {
    opens++;
    look = offband::WifiLook::Looking;
  }
  void wifiListClose() override {
    closes++;
    look = offband::WifiLook::Closed;
    picked = offband::WifiPick::None;
  }
  void wifiLookAgain() override {
    looks++;
    look = offband::WifiLook::Looking;
  }
  offband::WifiLook wifiLook() override { return look; }
  const offband::WifiNetworkList* wifiNetworks() override {
    return look == offband::WifiLook::Closed || look == offband::WifiLook::NoMemory ? nullptr : &nets;
  }
  void wifiPick(const char* ssid, const char* password) override {
    picks.emplace_back(ssid, password);
    picked = offband::WifiPick::Joining;
    pick_fail = offband::WifiJoinFail::None;
    pick_saved = false;
  }
  void wifiPickCancel() override {
    cancels++;
    if (picked == offband::WifiPick::Joining) picked = offband::WifiPick::None;
  }
  offband::WifiPick wifiPicked() override { return picked; }
  offband::WifiJoinFail wifiPickFail() override { return pick_fail; }
  bool wifiPickSaved() override { return pick_saved; }
  bool wifiSave(const char* ssid, const char* password) override {
    if (!save_ok) return false;
    saves.emplace_back(ssid, password);
    wifi_ssid = ssid;
    return true;
  }
  bool wifiForget() override {
    forgets++;
    if (!forget_ok) return false;
    wifi_ssid.clear();
    wifi_on = wifi_up = false;
    return true;
  }
  void joined(bool saved) {
    picked = offband::WifiPick::Joined;
    pick_saved = saved;
    wifi_on = wifi_up = true;
    wifi_ssid = picks.back().first;
  }
  void failed(offband::WifiJoinFail f) {
    picked = offband::WifiPick::Failed;
    pick_fail = f;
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
  SdView sd{};
  void sdView(SdView* out) override { *out = sd; }
  int reboots = 0;
  void reboot() override { reboots++; }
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

// The whole screen as drawn now, written to `dir`/`name`.ppm.
bool writeShot(const char* dir, const std::string& name) {
  lv_obj_invalidate(lv_scr_act());
  lv_refr_now(nullptr);
  const std::string path = std::string(dir) + "/" + name + ".ppm";
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) return false;
  const int w = lv_disp_get_hor_res(nullptr), h = lv_disp_get_ver_res(nullptr);
  fprintf(f, "P6\n%d %d\n255\n", w, h);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      const uint32_t p = lv_color_to32(g_fb[y * kFbSide + x]);
      const unsigned char rgb[3] = {uint8_t(p >> 16), uint8_t(p >> 8), uint8_t(p)};
      fwrite(rgb, 1, 3, f);
    }
  return fclose(f) == 0;
}

// The nearest clickable object above the label showing `text`, or null.
lv_obj_t* pressable(const char* text) {
  lv_obj_t* o = labelOf(text);
  while (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) o = lv_obj_get_parent(o);
  return o;
}

// A tap on what holds `text`.
bool tap(const char* text) {
  lv_obj_t* o = pressable(text);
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
  EXPECT_FALSE(shell->typingSecret());
  typeName("Ops");
  EXPECT_EQ(shell->_chan, GuiShell::ChanStep::KeyEntry);
  EXPECT_TRUE(shell->typingSecret());   // a diag build logs no taps on it (#2937)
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

// ------------------------------------------- Epic Look (#2623), Look-2 #2655

namespace {

bool sameColor(lv_color_t got, uint32_t rgb) { return got.full == lv_color_hex(rgb & 0xFFFFFF).full; }

// A Home cell's card: the cell holding its name label. On Modern the name
// sits in a row with its icon, one level further down.
lv_obj_t* homeCard(const char* name, bool cards) {
  lv_obj_t* l = labelOf(name);
  if (!l) return nullptr;
  return cards ? lv_obj_get_parent(lv_obj_get_parent(l)) : lv_obj_get_parent(l);
}

const char* const kHomeNames[6] = {"RADIO", "HEARD", "UNREAD", "GPS", "BATTERY", "AIRTIME"};

}  // namespace

// Owner 2026-12-25: "Yes, move home to 6 cells as separate cards." Modern:
// six cards with the 10 px corner and a gap, two across in portrait and
// three across in landscape, each cell's content as before.
TEST_F(Gui, ModernHomeIsSixSeparateRoundedCards) {
  for (uint16_t rot : {uint16_t(0), uint16_t(90)}) {
    shell->setLayout(layoutFor(rot));
    lv_disp_set_rotation(nullptr, rot ? LV_DISP_ROT_90 : LV_DISP_ROT_NONE);
    shell->setTheme(themeTokens(ThemeId::Offband, kDefaultAccentRgb), Look::Modern);
    shell->showTab(Tab::Home);
    pump();
    lv_obj_update_layout(lv_scr_act());
    lv_obj_t* card[6];
    for (int i = 0; i < 6; i++) {
      card[i] = homeCard(kHomeNames[i], true);
      ASSERT_NE(card[i], nullptr) << kHomeNames[i];
      EXPECT_EQ(lv_obj_get_style_radius(card[i], 0), 10) << kHomeNames[i];
      EXPECT_NE(shell->_value[i], nullptr);   // the reading is still there
      EXPECT_NE(shell->_sub[i], nullptr);
      for (int j = 0; j < i; j++) EXPECT_NE(card[i], card[j]) << "two cells share a card";
    }
    lv_obj_t* grid = lv_obj_get_parent(card[0]);
    EXPECT_EQ(lv_obj_get_style_pad_column(grid, 0), GuiShell::kHomeCardGap);
    EXPECT_EQ(lv_obj_get_style_border_width(grid, 0), 0) << "the hairline grid is Classic's";
    const int across = rot ? 3 : 2;
    for (int i = 1; i < 6; i++) {
      const bool same_row = i % across != 0;
      if (same_row) EXPECT_EQ(lv_obj_get_y(card[i]), lv_obj_get_y(card[i - 1])) << "rotation " << rot << " cell " << i;
      else EXPECT_GT(lv_obj_get_y(card[i]), lv_obj_get_y(card[i - 1])) << "rotation " << rot << " cell " << i;
    }
  }
  lv_disp_set_rotation(nullptr, LV_DISP_ROT_NONE);
}

// Classic keeps the hairline grid, and (owner 2026-12-26) the color icons:
// Classic changes shapes, not icons. Its cells are never filled, so even in
// Tinted the icons are the plain set.
// Owner 2026-12-26: "Shrink the cards so Send advert fits." With the cards'
// gaps, Send advert sat half below the tab bar in portrait and Home had to
// scroll to reach it. In every look and orientation it shows in full, with
// Home unscrolled.
TEST_F(Gui, SendAdvertFitsWithoutScrollingHome) {
  for (Look look : {Look::Modern, Look::Classic}) {
    for (uint16_t rot : {uint16_t(0), uint16_t(90)}) {
      shell->setLayout(layoutFor(rot));
      lv_disp_set_rotation(nullptr, rot ? LV_DISP_ROT_90 : LV_DISP_ROT_NONE);
      shell->setTheme(themeTokens(ThemeId::Offband, kDefaultAccentRgb), look);
      shell->showTab(Tab::Home);
      pump();
      HomeData d = {};
      d.sensors = false;
      for (int i = 0; i < 6; i++) {   // every line filled, so no cell is shorter than real
        snprintf(d.cells[i].value, sizeof d.cells[i].value, "910.525");
        snprintf(d.cells[i].sub, sizeof d.cells[i].sub, "SF7 · 62.5 kHz");
      }
      shell->updateHome(d);
      pump();
      lv_obj_update_layout(lv_scr_act());
      ASSERT_NE(shell->_advert, nullptr);
      lv_obj_t* content = lv_obj_get_parent(shell->_advert);
      lv_area_t btn, box;
      lv_obj_get_coords(shell->_advert, &btn);
      lv_obj_get_coords(content, &box);
      const int bottom = box.y2 - lv_obj_get_style_pad_bottom(content, 0);
      EXPECT_LE(btn.y2, bottom) << (look == Look::Modern ? "Modern" : "Classic") << " rotation " << rot << ": Send advert is "
                                << (btn.y2 - bottom) << " px below the fold. content " << box.y1 << ".." << box.y2
                                << ", grid h " << lv_obj_get_height(lv_obj_get_parent(homeCard("RADIO", true)))
                                << ", cell h " << lv_obj_get_height(homeCard("RADIO", true)) << ", name row h "
                                << lv_obj_get_height(lv_obj_get_parent(labelOf("RADIO"))) << ", name label h "
                                << lv_obj_get_height(labelOf("RADIO")) << ", screen h " << lv_disp_get_ver_res(nullptr)
                                << ", content_w " << shell->_lay.content_w << ", grid w "
                                << lv_obj_get_width(lv_obj_get_parent(homeCard("RADIO", true))) << " inner "
                                << lv_obj_get_content_width(lv_obj_get_parent(homeCard("RADIO", true))) << ", cell w "
                                << lv_obj_get_width(homeCard("RADIO", true));
    }
  }
  lv_disp_set_rotation(nullptr, LV_DISP_ROT_NONE);
}

TEST_F(Gui, ClassicHomeKeepsTheHairlineGridWithIcons) {
  for (ThemeId id : {ThemeId::Offband, ThemeId::Tinted}) {
    shell->setTheme(themeTokens(id, kDefaultAccentRgb), Look::Classic);
    shell->showTab(Tab::Home);
    pump();
    for (int i = 0; i < 6; i++) {
      lv_obj_t* cell = homeCard(kHomeNames[i], true);
      ASSERT_NE(cell, nullptr) << kHomeNames[i];
      EXPECT_EQ(lv_obj_get_style_radius(cell, 0), 0) << kHomeNames[i];
      EXPECT_EQ(lv_obj_get_style_border_width(cell, 0), 1) << kHomeNames[i];
      lv_obj_t* icon = lv_obj_get_child(lv_obj_get_parent(labelOf(kHomeNames[i])), 0);
      if (shell::kEinkPanel) {
        EXPECT_STREQ(lv_label_get_text(icon), iconGlyph(kHomeCellIcon[i])) << kHomeNames[i];
      } else {
        ASSERT_TRUE(lv_obj_check_type(icon, &lv_img_class)) << kHomeNames[i];
        EXPECT_EQ(lv_img_get_src(icon), shell::lvIcon(kHomeCellIcon[i], IconSmall, IconPlain)) << kHomeNames[i];
      }
    }
    EXPECT_EQ(lv_obj_get_style_border_width(lv_obj_get_parent(homeCard("RADIO", true)), 0), 1);
  }
}

// Tinted: each card is its category's fill with white text, and carries the
// color icon (the one-color glyph on e-paper, which never shows Tinted in
// use but must not draw an image if it did).
TEST_F(Gui, TintedHomeCardsFillByCategoryWithTheirIcon) {
  const ThemeTokens t = themeTokens(ThemeId::Tinted, kDefaultAccentRgb);
  shell->setTheme(t, Look::Modern);
  shell->showTab(Tab::Home);
  pump();
  for (int i = 0; i < 6; i++) {
    lv_obj_t* card = homeCard(kHomeNames[i], true);
    ASSERT_NE(card, nullptr);
    EXPECT_TRUE(sameColor(lv_obj_get_style_bg_color(card, 0), t.tile[kHomeCellCat[i]])) << kHomeNames[i];
    EXPECT_EQ(lv_obj_get_style_bg_opa(card, 0), LV_OPA_COVER);
    EXPECT_TRUE(sameColor(lv_obj_get_style_text_color(labelOf(kHomeNames[i]), 0), t.tileInk)) << kHomeNames[i];
    lv_obj_t* icon = lv_obj_get_child(lv_obj_get_parent(labelOf(kHomeNames[i])), 0);
    if (shell::kEinkPanel) {
      ASSERT_TRUE(lv_obj_check_type(icon, &lv_label_class)) << kHomeNames[i];
      EXPECT_STREQ(lv_label_get_text(icon), iconGlyph(kHomeCellIcon[i]));
    } else {
      ASSERT_TRUE(lv_obj_check_type(icon, &lv_img_class)) << kHomeNames[i];
      // On a filled card, the white-outlined set (option C).
      EXPECT_EQ(lv_img_get_src(icon), shell::lvIcon(kHomeCellIcon[i], IconSmall, IconOnFill)) << kHomeNames[i];
    }
  }
}

// The outline is only for filled tiles: Offband's cards are bg2, so its
// icons are the plain set.
TEST_F(Gui, UnfilledCardsDrawThePlainIcons) {
  if (shell::kEinkPanel) GTEST_SKIP() << "e-paper draws glyphs";
  shell->setTheme(themeTokens(ThemeId::Offband, kDefaultAccentRgb), Look::Modern);
  shell->showTab(Tab::Home);
  pump();
  lv_obj_t* icon = lv_obj_get_child(lv_obj_get_parent(labelOf("RADIO")), 0);
  ASSERT_TRUE(lv_obj_check_type(icon, &lv_img_class));
  EXPECT_EQ(lv_img_get_src(icon), shell::lvIcon(IconAntenna, IconSmall, IconPlain));
}

// Owner 2026-12-26: Mono HC keeps the one-color icons.
TEST_F(Gui, MonoHcHomeDrawsTheOneColorGlyphs) {
  shell->setTheme(themeTokens(ThemeId::MonoHC, kDefaultAccentRgb), Look::Modern);
  shell->showTab(Tab::Home);
  pump();
  lv_obj_t* icon = lv_obj_get_child(lv_obj_get_parent(labelOf("RADIO")), 0);
  ASSERT_TRUE(lv_obj_check_type(icon, &lv_label_class));
  EXPECT_STREQ(lv_label_get_text(icon), "📡");
}

// Epic M's last cell turns to SENSORS; its icon and filled card follow, and
// turn back.
TEST_F(Gui, TheSensorsCellTakesItsOwnIconAndCategory) {
  const ThemeTokens t = themeTokens(ThemeId::Tinted, kDefaultAccentRgb);
  shell->setTheme(t, Look::Modern);
  shell->showTab(Tab::Home);
  pump();
  HomeData d = {};
  for (bool sensors : {true, false}) {
    d.sensors = sensors;
    shell->updateHome(d);
    pump();
    lv_obj_t* card = homeCard(sensors ? "SENSORS" : "AIRTIME", true);
    ASSERT_NE(card, nullptr);
    EXPECT_TRUE(sameColor(lv_obj_get_style_bg_color(card, 0), t.tile[sensors ? kHomeSensorsCat : kHomeCellCat[5]]));
    const IconId want = sensors ? kHomeSensorsIcon : kHomeCellIcon[5];
    lv_obj_t* icon = lv_obj_get_child(lv_obj_get_parent(shell->_cell_name[5]), 0);
    if (shell::kEinkPanel) EXPECT_STREQ(lv_label_get_text(icon), iconGlyph(want));
    else EXPECT_EQ(lv_img_get_src(icon), shell::lvIcon(want, IconSmall, IconOnFill));
  }
}

// Choice 1: Settings as a two-across tile grid on Modern. A tile opens its
// page as the row did.
TEST_F(Gui, ModernSettingsIsATwoAcrossGridOfTiles) {
  shell->setTheme(themeTokens(ThemeId::Offband, kDefaultAccentRgb), Look::Modern);
  shell->showTab(Tab::Setup);
  pump();
  lv_obj_update_layout(lv_scr_act());
  lv_obj_t* node = lv_obj_get_parent(labelOf("Node"));
  lv_obj_t* radio = lv_obj_get_parent(labelOf("Radio"));
  ASSERT_TRUE(node && radio);
  EXPECT_EQ(lv_obj_get_width(radio), (shell->_lay.content_w - 16 - GuiShell::kCardGap) / 2);
  EXPECT_EQ(lv_obj_get_style_radius(radio, 0), 10);
  EXPECT_EQ(lv_obj_get_y(node), lv_obj_get_y(radio)) << "Node and Radio share the first row";
  EXPECT_GT(lv_obj_get_x(radio), lv_obj_get_x(node));
  // Everything a tile holds is inside its content box: the summary ends
  // above the bottom padding and the edge, at the edge's widest (an SD alarm
  // draws 2 px). A fixed 62 px put the summary on the tile's edge.
  lv_obj_set_style_border_width(radio, 2, 0);
  lv_obj_update_layout(lv_scr_act());
  lv_obj_t* last = lv_obj_get_child(radio, lv_obj_get_child_cnt(radio) - 1);
  lv_area_t tile, text;
  lv_obj_get_coords(radio, &tile);
  lv_obj_get_coords(last, &text);
  EXPECT_LE(text.y2, tile.y2 - lv_obj_get_style_pad_bottom(radio, 0) - 2) << "the summary runs past the tile's padding";
  ASSERT_TRUE(tap("Radio"));
  EXPECT_EQ(shell->_set_page, SetPage::Radio);
}

TEST_F(Gui, ClassicSettingsKeepsTheList) {
  shell->setTheme(themeTokens(ThemeId::Offband, kDefaultAccentRgb), Look::Classic);
  shell->showTab(Tab::Setup);
  pump();
  lv_obj_update_layout(lv_scr_act());
  lv_obj_t* radio = lv_obj_get_parent(labelOf("Radio"));
  ASSERT_NE(radio, nullptr);
  EXPECT_EQ(lv_obj_get_height(radio), shell->_lay.cat_row_h);
  EXPECT_EQ(lv_obj_get_style_radius(radio, 0), 0);
  ASSERT_TRUE(tap("Radio"));
  EXPECT_EQ(shell->_set_page, SetPage::Radio);
}

// Tinted is the fifth tile under Theme, and picking it stores id 4. (E-paper
// has no Theme row to reach this page; that's #2258's test.)
TEST_F(Gui, TintedIsOfferedUnderThemeAndStoresItsId) {
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Theme);
  pump();
  for (const char* name : {"Offband", "Steel", "Mono HC", "Accent", "Tinted"}) EXPECT_NE(labelOf(name), nullptr) << name;
  ASSERT_TRUE(tap("Tinted"));
  EXPECT_EQ(model->prefs.theme, uint8_t(ThemeId::Tinted));
}

// Type tiles read the theme's tile tokens: today's 14% bright tint in the
// older themes, the category fill at 45% in Tinted (choice 4), with the color
// icon where the theme draws them.
TEST_F(Gui, TypeTilesReadTheThemesTileTokens) {
  for (ThemeId id : {ThemeId::Offband, ThemeId::Tinted}) {
    const ThemeTokens t = themeTokens(id, kDefaultAccentRgb);
    shell->setTheme(t, Look::Modern);
    pump();
    lv_obj_t* tile = shell->typeTile(lv_scr_act(), NodeKind::Room);
    EXPECT_TRUE(sameColor(lv_obj_get_style_bg_color(tile, 0), t.typeTile[NodeRoom])) << int(id);
    EXPECT_EQ(lv_obj_get_style_bg_opa(tile, 0), t.typeTileOpa) << int(id);
    lv_obj_t* icon = lv_obj_get_child(tile, 0);
    if (shell::kEinkPanel) EXPECT_STREQ(lv_label_get_text(icon), "👥");
    else
      EXPECT_EQ(lv_img_get_src(icon),
                shell::lvIcon(IconPeople, IconSmall, id == ThemeId::Tinted ? IconOnFill : IconPlain))
          << int(id);
  }
  EXPECT_EQ(themeTokens(ThemeId::Offband, 0).typeTileOpa, 36);
  EXPECT_EQ(themeTokens(ThemeId::Tinted, 0).typeTileOpa, 115);
}

// Not a check: with OFFBAND_GUI_SHOTS naming a folder, writes each screen as
// LVGL draws it (portrait 240x320, PPM) for a person to look at before a
// flash (Epic Look). Colors are read back through LVGL's own lv_color_to32,
// so an icon packed in the wrong byte order shows wrong here. Skipped
// without the variable, so CI never writes files.
TEST_F(Gui, Screenshots) {
  const char* dir = getenv("OFFBAND_GUI_SHOTS");
  if (!dir || !*dir) GTEST_SKIP() << "set OFFBAND_GUI_SHOTS to a folder to write screenshots";
  HomeData d = {};
  snprintf(d.name, sizeof d.name, "Trail-Node");
  snprintf(d.key, sizeof d.key, "a3f9 1c07");
  const char* const vals[6][2] = {{"910.525", "SF7 · 62.5 kHz"}, {"14", "3 new today"}, {"2", "from 2 chats"},
                                  {"3D", "8 sats"},              {"87%", "4.07 V"},      {"1.8%", "last hour"}};
  for (int i = 0; i < 6; i++) {
    snprintf(d.cells[i].value, sizeof d.cells[i].value, "%s", vals[i][0]);
    snprintf(d.cells[i].sub, sizeof d.cells[i].sub, "%s", vals[i][1]);
  }
  struct Shot {
    const char* name;
    ThemeId theme;
    Look look;
    Tab tab;
  };
  const Shot shots[] = {
      {"home-offband-modern", ThemeId::Offband, Look::Modern, Tab::Home},
      {"home-tinted-modern", ThemeId::Tinted, Look::Modern, Tab::Home},
      {"home-offband-classic", ThemeId::Offband, Look::Classic, Tab::Home},
      {"home-tinted-classic", ThemeId::Tinted, Look::Classic, Tab::Home},
      {"home-monohc-modern", ThemeId::MonoHC, Look::Modern, Tab::Home},
      {"settings-offband-modern", ThemeId::Offband, Look::Modern, Tab::Setup},
      {"settings-tinted-modern", ThemeId::Tinted, Look::Modern, Tab::Setup},
      {"settings-offband-classic", ThemeId::Offband, Look::Classic, Tab::Setup},
  };
  for (const Shot& s : shots) {
    shell->setTheme(themeTokens(s.theme, kDefaultAccentRgb), s.look);
    shell->showTab(s.tab);
    pump();
    if (s.tab == Tab::Home) shell->updateHome(d);
    pump();
    ASSERT_TRUE(writeShot(dir, s.name));
  }
}

// ------------------------------------------------------------ hold for symbol
//
// #1740 (owner, 2026-12-27): a T-Deck key held swaps the letter its press
// typed for the symbol on its cap. The swap must touch only that letter: a
// wrong one deletes text the user meant to keep.

class KeyHold : public Mention {};

TEST_F(KeyHold, TheSymbolReplacesTheLetterThePressTyped) {
  openCompose();
  type("hi q");
  EXPECT_TRUE(shell->replaceTyped('q', '#'));
  pump();
  EXPECT_STREQ(shell->_draft.text(), "hi #");
}

TEST_F(KeyHold, NegativeAKeyTypedSinceCancelsTheSwap) {
  openCompose();
  type("qw");
  EXPECT_FALSE(shell->replaceTyped('q', '#'));
  EXPECT_STREQ(shell->_draft.text(), "qw");
}

TEST_F(KeyHold, NegativeOneSwapPerLetter) {
  openCompose();
  type("q");
  EXPECT_TRUE(shell->replaceTyped('q', '#'));
  EXPECT_FALSE(shell->replaceTyped('#', '#'));
  EXPECT_FALSE(shell->replaceTyped('q', '#'));
  EXPECT_STREQ(shell->_draft.text(), "#");
}

// Same length, same last letter, but changed by another path (a canned
// reply, a mention, the on-screen keys): not the letter the press typed.
TEST_F(KeyHold, NegativeTheFieldChangedByAnotherPathCancelsTheSwap) {
  openCompose();
  type("q");
  shell->_draft.backspace();
  shell->_draft.insert("q", 1);
  EXPECT_FALSE(shell->replaceTyped('q', '#'));
  EXPECT_STREQ(shell->_draft.text(), "q");
}

TEST_F(KeyHold, NegativeADifferentLetterIsNotReplaced) {
  openCompose();
  type("q");
  EXPECT_FALSE(shell->replaceTyped('e', '2'));
  EXPECT_STREQ(shell->_draft.text(), "q");
}

TEST_F(KeyHold, ASentenceStartCapitalIsStillTheLetterToSwap) {
  shell->setKeyboardSentenceCaps(true);
  openCompose();
  type("a");
  ASSERT_STREQ(shell->_draft.text(), "A") << "sentence caps didn't capitalize the draft's start";
  EXPECT_TRUE(shell->replaceTyped('a', '*'));
  EXPECT_STREQ(shell->_draft.text(), "*");
}

TEST_F(KeyHold, NegativeWithNoFieldOpenNothingChanges) {
  shell->showTab(Tab::Chat);
  pump();
  EXPECT_FALSE(shell->replaceTyped('q', '#'));
}

// Typing in an open conversation before tapping the message field (owner,
// 2026-12-27): the first key opens the reply and goes into it.
class TypeToReply : public Mention {
protected:
  int openThreadOnly(ThreadKind kind = ThreadKind::Channel) {
    const uint8_t key[32] = {4, 4, 4};
    const int t = model->msgs.thread(kind, key, kind == ThreadKind::Channel ? 16 : 32,
                                     kind == ThreadKind::Channel ? "#hikers" : "Wren");
    shell->showTab(Tab::Chat);
    shell->openThread(t);
    pump();
    return t;
  }
};

TEST_F(TypeToReply, ALetterInAChannelOpensTheReplyWithIt) {
  openThreadOnly();
  ASSERT_FALSE(shell->composing());
  type("hi");
  EXPECT_TRUE(shell->composing());
  EXPECT_STREQ(shell->_draft.text(), "hi");
}

TEST_F(TypeToReply, ALetterInADirectMessageOpensTheReplyWithIt) {
  openThreadOnly(ThreadKind::Direct);
  type("ok");
  EXPECT_TRUE(shell->composing());
  EXPECT_STREQ(shell->_draft.text(), "ok");
}

TEST_F(TypeToReply, TheOpeningLetterGetsASentenceStartCapital) {
  shell->setKeyboardSentenceCaps(true);
  openThreadOnly();
  type("hi. there");
  EXPECT_STREQ(shell->_draft.text(), "Hi. There");
}

TEST_F(TypeToReply, NegativeEnterAndBackspaceDoNotOpenTheReply) {
  openThreadOnly();
  EXPECT_FALSE(shell->typeKey(KeyKind::Backspace, 0));
  EXPECT_FALSE(shell->typeKey(KeyKind::Enter, 0));
  EXPECT_FALSE(shell->composing());
}

// #2866 (owner, 2026-12-30): a digit types itself, and Alt+1-4 is the canned
// reply. The digit used to be taken for one, so "2 miles out" lost its "2".
TEST_F(TypeToReply, ADigitOpensTheReplyWithTheDigit) {
  for (const char* text : {"1", "2 miles out", "3", "4", "5"}) {
    openThreadOnly();
    ASSERT_FALSE(shell->composing());
    type(text);
    EXPECT_TRUE(shell->composing());
    EXPECT_STREQ(shell->_draft.text(), text);
    shell->leaveCompose();
    pump();
  }
}

TEST_F(TypeToReply, ACannedKeyOpensTheReplyWithItsTextAndSendsNothing) {
  const char* const want[kCannedReplies] = {"On my way", "Copy that", "Check-in OK", "Need help"};
  for (int i = 0; i < kCannedReplies; i++) {
    openThreadOnly();
    EXPECT_TRUE(shell->typeKey(KeyKind::Canned, char(cannedKeyFor(char('1' + i)))));
    pump();
    EXPECT_TRUE(shell->composing()) << "it waits in the draft: Enter sends it";
    EXPECT_STREQ(shell->_draft.text(), want[i]);
    shell->leaveCompose();
    pump();
  }
}

TEST_F(TypeToReply, ACannedKeyInADraftGoesInAfterWhatIsTypedAsItsButtonDoes) {
  openThreadOnly();
  type("ok");
  EXPECT_TRUE(shell->typeKey(KeyKind::Canned, char(cannedKeyFor('1'))));
  EXPECT_STREQ(shell->_draft.text(), "ok On my way");
}

TEST_F(TypeToReply, TouchingACannedReplyPutsItInTheDraft) {
  openCompose();
  ASSERT_TRUE(tap("Copy that"));
  pump();
  EXPECT_STREQ(shell->_draft.text(), "Copy that");
}

// tap() sends its event to the button whether or not it can be seen, so it
// passed while every canned reply was drawn 0 px tall (owner bench,
// 2026-12-31). These look at the screen as a finger does.
TEST_F(TypeToReply, CanShowsEveryCannedReplyWhereAFingerCanReachIt) {
  for (uint16_t rot : {uint16_t(0), uint16_t(90)}) {
    for (bool hw_kb : {false, true}) {
      SCOPED_TRACE(testing::Message() << "rotation " << rot << ", keyboard " << hw_kb);
      shell->setLayout(layoutFor(rot));
      lv_disp_set_rotation(nullptr, rot ? LV_DISP_ROT_90 : LV_DISP_ROT_NONE);
      shell->setHardwareKeyboard(hw_kb);
      openThreadOnly();
      ASSERT_TRUE(tap("Can"));
      ASSERT_TRUE(shell->composing());
      for (const char* text : {"On my way", "Copy that", "Check-in OK", "Need help"}) {
        lv_obj_update_layout(lv_scr_act());
        lv_obj_t* l = labelOf(text);
        ASSERT_NE(l, nullptr) << text;
        lv_obj_t* chip = lv_obj_get_parent(l);
        EXPECT_GE(lv_obj_get_height(chip), lv_obj_get_height(l)) << text << " is cut off";
        // Landscape, the T-Deck: all four fit. Upright, the row slides.
        if (rot) EXPECT_LE(chip->coords.x2, shell->_chips->coords.x2) << text << " runs off the row";
        lv_obj_scroll_to_view(chip, LV_ANIM_OFF);
        EXPECT_LE(chip->coords.x2, shell->_chips->coords.x2) << text << " can't be brought into view";
        lv_point_t p = {lv_coord_t((l->coords.x1 + l->coords.x2) / 2), lv_coord_t((l->coords.y1 + l->coords.y2) / 2)};
        EXPECT_EQ(lv_indev_search_obj(lv_scr_act(), &p), chip) << "a touch on \"" << text << "\" misses it";
      }
      EXPECT_FALSE(lv_obj_has_flag(shell->_chips, LV_OBJ_FLAG_GESTURE_BUBBLE)) << "sliding the row would go back";
      shell->leaveCompose();
      pump();
    }
  }
  lv_disp_set_rotation(nullptr, LV_DISP_ROT_NONE);
}

// Where Alt+1-4 picks a reply, its button carries the number (owner,
// 2026-12-31). The T-Deck is landscape: all four must still fit there.
TEST_F(TypeToReply, WhereAltPicksAReplyItsButtonCarriesTheNumber) {
  model->alt_picks = true;
  shell->setLayout(layoutFor(90));
  lv_disp_set_rotation(nullptr, LV_DISP_ROT_90);
  shell->setHardwareKeyboard(true);
  openThreadOnly();
  ASSERT_TRUE(tap("Can"));
  lv_obj_update_layout(lv_scr_act());
  for (const char* text : {"1 On my way", "2 Copy that", "3 Check-in OK", "4 Need help"}) {
    lv_obj_t* l = labelOf(text);
    ASSERT_NE(l, nullptr) << text;
    EXPECT_LE(lv_obj_get_parent(l)->coords.x2, shell->_chips->coords.x2) << text << " runs off the row";
  }
  ASSERT_TRUE(tap("2 Copy that"));
  pump();
  EXPECT_STREQ(shell->_draft.text(), "Copy that") << "the number is not part of the reply";
  lv_disp_set_rotation(nullptr, LV_DISP_ROT_NONE);
}

TEST_F(TypeToReply, ALongSavedReplyKeepsAllItsTextBesideTheNumber) {
  model->alt_picks = true;
  model->canned0 = std::string(kCannedLen - 1, 'm');
  openCompose();
  EXPECT_NE(labelOf(("1 " + model->canned0).c_str()), nullptr);
}

// The keyboard can enter or leave the mode that reports Alt while a message is
// open: the numbers follow, and the draft stays.
TEST_F(TypeToReply, TheNumbersFollowTheKeyboardMode) {
  openCompose();
  type("ok");
  EXPECT_NE(labelOf("Copy that"), nullptr);
  EXPECT_EQ(labelOf("2 Copy that"), nullptr) << "a number with no key behind it";
  model->alt_picks = true;
  shell->keyboardModeChanged();
  EXPECT_NE(labelOf("2 Copy that"), nullptr);
  model->alt_picks = false;
  shell->keyboardModeChanged();
  EXPECT_EQ(labelOf("2 Copy that"), nullptr);
  EXPECT_STREQ(shell->_draft.text(), "ok");
}

// Backspace on an empty draft stays put (#2166), so nothing may say it goes back.
TEST_F(TypeToReply, NegativeTheHintDoesNotSayBackspaceGoesBack) {
  shell->setHardwareKeyboard(true);
  openCompose();
  EXPECT_NE(labelOf("send"), nullptr);
  EXPECT_EQ(labelOf("on empty: back"), nullptr);
  shell->typeKey(KeyKind::Backspace, 0);
  pump();
  EXPECT_TRUE(shell->composing());
}

// The same row carries the mention suggestions, which are drawn before the
// screen is laid out when a draft with an open "@" is rebuilt.
TEST_F(TypeToReply, SuggestionsKeepTheirHeightWhenTheScreenIsRebuilt) {
  openCompose();
  type("@");
  ASSERT_GT(shell->_nmention, 0u);
  shell->rebuild();
  pump();
  lv_obj_update_layout(lv_scr_act());
  ASSERT_GT(lv_obj_get_child_cnt(shell->_chips), 0u);
  lv_obj_t* chip = lv_obj_get_child(shell->_chips, 0);
  EXPECT_EQ(lv_obj_get_height(chip), lv_obj_get_height(shell->_chips));
  EXPECT_GT(lv_obj_get_width(chip), 20);
}

// The trackball rolled left while writing, or while reading a conversation,
// stays where it is (owner bench, 2026-12-31). Backspace is still Back.
TEST_F(TypeToReply, NegativeTheBallRolledLeftNeverLeavesTheDraftOrTheConversation) {
  shell->setHardwareKeyboard(true);
  const int t = openThreadOnly();
  shell->action(mapInput(InputEvent::TrackLeft, true, false));
  pump();
  EXPECT_EQ(shell->_thread, t) << "it left the conversation";
  type("half a message");
  shell->action(mapInput(InputEvent::TrackLeft, true, false));
  pump();
  EXPECT_TRUE(shell->composing()) << "it left the draft";
  EXPECT_STREQ(shell->_draft.text(), "half a message");
}

TEST_F(TypeToReply, NegativeOnTheChatListACannedKeyOpensNothing) {
  shell->showTab(Tab::Chat);
  pump();
  EXPECT_FALSE(shell->typeKey(KeyKind::Canned, char(cannedKeyFor('1'))));
  EXPECT_FALSE(shell->composing());
}

TEST_F(TypeToReply, NegativeOnTheChatListALetterOpensNothing) {
  shell->showTab(Tab::Chat);
  pump();
  EXPECT_FALSE(shell->typeKey(KeyKind::Char, 'h'));
  EXPECT_FALSE(shell->composing());
}

// ------------------------------------------- Epic Z (#2633) Z3: DMs, the banner

class DmsTab : public Gui {
protected:
  int hikers = -1, wren = -1, ridge = -1;
  void SetUp() override {
    Gui::SetUp();
    const uint8_t ck[16] = {7, 1}, wk[32] = {7, 2}, rk[32] = {7, 3};
    hikers = model->msgs.thread(ThreadKind::Channel, ck, sizeof ck, "#hikers");
    wren = model->msgs.thread(ThreadKind::Direct, wk, sizeof wk, "Wren");
    ridge = model->msgs.thread(ThreadKind::Room, rk, sizeof rk, "Ridge Room");
  }
  uint32_t says(int t, const char* text, const char* sender = "") {
    return model->msgs.addIncoming(t, 1763400000u, sender, text, strlen(text), 1, 20);
  }
  void everyThreadSays() {
    says(hikers, "trail's dry", "Moss");
    says(wren, "On my way");
    says(ridge, "water's out", "Moss");
  }
};

TEST_F(DmsTab, DmsListsPeopleAndRoomsAndNoChannel) {
  everyThreadSays();
  shell->showTab(Tab::Dms);
  pump();
  EXPECT_TRUE(labelOf("DMs"));
  EXPECT_TRUE(labelOf("Wren"));
  EXPECT_TRUE(labelOf("Ridge Room"));
  EXPECT_FALSE(labelOf("#hikers"));
  EXPECT_FALSE(labelOf("+")) << "DMs has no \"+\": a message starts from Nodes";
}

TEST_F(DmsTab, ChatListsChannelsAndNoPersonOrRoom) {
  everyThreadSays();
  shell->showTab(Tab::Chat);
  pump();
  EXPECT_TRUE(labelOf("#hikers"));
  EXPECT_FALSE(labelOf("Wren"));
  EXPECT_FALSE(labelOf("Ridge Room"));
  EXPECT_TRUE(labelOf("+"));
}

// The empty states need a store with no thread at all: the plain fixture.
TEST_F(Gui, AnEmptyDmsSaysWhereOneStarts) {
  shell->showTab(Tab::Dms);
  pump();
  EXPECT_TRUE(labelOf("No direct messages yet"));
  EXPECT_TRUE(labelOf("Open a node in Nodes to send one."));
}

TEST_F(Gui, AnEmptyChatTalksOfChannelsOnly) {
  shell->showTab(Tab::Chat);
  pump();
  EXPECT_TRUE(labelOf("No channels yet"));
  EXPECT_FALSE(shows("people who message you"));
}

TEST_F(DmsTab, ADmRowOpensItsConversationUnderDms) {
  everyThreadSays();
  shell->showTab(Tab::Dms);
  pump();
  ASSERT_TRUE(tap("Wren"));
  EXPECT_EQ(shell->tab(), Tab::Dms);
  EXPECT_EQ(shell->_thread, wren);
}

TEST_F(DmsTab, ANodesDmOpensUnderDms) {
  model->dm_thread = wren;
  shell->showTab(Tab::Nodes);
  shell->_detail = true;
  shell->actPressed(NodeAct::Count);
  EXPECT_EQ(shell->tab(), Tab::Dms);
  EXPECT_EQ(shell->_thread, wren);
  EXPECT_TRUE(shell->composing());
}

TEST_F(DmsTab, ADmRaisesTheBannerWithItsFirstLine) {
  shell->showTab(Tab::Nodes);
  pump();
  shell->offerBanner(says(wren, "On my way\nsecond line"), false, 1000);
  pump();
  ASSERT_TRUE(shell->bannerShown());
  EXPECT_TRUE(labelOf("Wren"));
  EXPECT_TRUE(labelOf("On my way"));
  EXPECT_FALSE(shows("second line"));
}

TEST_F(DmsTab, ARoomsBannerSaysWhoWrote) {
  shell->offerBanner(says(ridge, "water's out", "Moss"), false, 1000);
  pump();
  ASSERT_TRUE(shell->bannerShown());
  EXPECT_TRUE(labelOf("Moss: water's out"));
}

TEST_F(DmsTab, TappingTheBannerOpensTheConversationUnderItsTab) {
  shell->showTab(Tab::Map);
  pump();
  shell->offerBanner(says(wren, "hi"), false, 1000);
  pump();
  ASSERT_TRUE(tap("Open \xE2\x80\xBA"));
  EXPECT_FALSE(shell->bannerShown());
  EXPECT_EQ(shell->tab(), Tab::Dms);
  EXPECT_EQ(shell->_thread, wren);
}

TEST_F(DmsTab, OpenOnButtonsOpensItAndAChannelsGoesUnderChat) {
  shell->showTab(Tab::Home);
  pump();
  shell->offerBanner(says(hikers, "hi", "Moss"), false, 1000);
  pump();
  ASSERT_TRUE(shell->bannerShown());
  EXPECT_TRUE(shell->action(Action::Open));
  pump();
  EXPECT_EQ(shell->tab(), Tab::Chat);
  EXPECT_EQ(shell->_thread, hikers);
}

TEST_F(DmsTab, NegativeOtherPressesGoToTheScreenBehindIt) {
  shell->showTab(Tab::Home);
  pump();
  shell->offerBanner(says(wren, "hi"), false, 1000);
  shell->action(Action::Next);
  pump();
  EXPECT_TRUE(shell->bannerShown());
  EXPECT_EQ(shell->_thread, -1);
}

TEST_F(DmsTab, ItComesDownAfterFourSeconds) {
  shell->offerBanner(says(wren, "hi"), false, 1000);
  shell->bannerTick(4999);
  EXPECT_TRUE(shell->bannerShown());
  shell->bannerTick(5000);
  EXPECT_FALSE(shell->bannerShown());
}

TEST_F(DmsTab, AChannelRaisesItByItsMode) {
  model->mode = NotifyMode::Mentions;
  shell->offerBanner(says(hikers, "hi", "Moss"), false, 1000);
  EXPECT_FALSE(shell->bannerShown()) << "Mentions, and no mention";
  shell->offerBanner(says(hikers, "@[Bench-7] hi", "Moss"), true, 1000);
  EXPECT_TRUE(shell->bannerShown());
}

TEST_F(DmsTab, NegativeAMutedChannelRaisesNothingEvenMentioned) {
  model->mode = NotifyMode::Off;
  shell->offerBanner(says(hikers, "@[Bench-7] hi", "Moss"), true, 1000);
  EXPECT_FALSE(shell->bannerShown());
}

TEST_F(DmsTab, NegativeNeverOnTheLockScreen) {
  shell->showLock();
  shell->offerBanner(says(wren, "hi"), false, 1000);
  pump();
  EXPECT_FALSE(shell->bannerShown());
  EXPECT_FALSE(shows("hi"));
}

TEST_F(DmsTab, NegativeLockingTakesAShowingBannerDown) {
  shell->offerBanner(says(wren, "secret plans"), false, 1000);
  ASSERT_TRUE(shell->bannerShown());
  shell->showLock();
  pump();
  EXPECT_FALSE(shell->bannerShown());
  EXPECT_FALSE(shows("secret plans"));
}

TEST_F(DmsTab, NegativeNotOverCompose) {
  shell->showTab(Tab::Dms);
  shell->openThread(ridge);
  shell->openCompose(ridge);
  ASSERT_TRUE(shell->composing());
  shell->offerBanner(says(wren, "hi"), false, 1000);
  EXPECT_FALSE(shell->bannerShown());
}

TEST_F(DmsTab, NegativeNotForTheConversationAlreadyOpen) {
  shell->showTab(Tab::Dms);
  shell->openThread(wren);
  pump();
  shell->offerBanner(says(wren, "hi"), false, 1000);
  EXPECT_FALSE(shell->bannerShown());
}

TEST_F(DmsTab, NegativeOwnMessagesRaiseNothing) {
  const uint32_t seq = model->msgs.addOwn(wren, 1763400000u, "mine", 4, Delivery::Sending);
  shell->offerBanner(seq, false, 1000);
  EXPECT_FALSE(shell->bannerShown());
  shell->offerBanner(0, false, 1000);   // not stored
  EXPECT_FALSE(shell->bannerShown());
}

// ------------------------------------------- Epic Z (#2633) Z4: message requests

class Requests : public DmsTab {
protected:
  const uint8_t kKey[32] = {0x3F, 0xA9, 0x1C, 0x07, 0xBE, 0x42, 0x11};
  void wrenAsks(uint8_t held = 2) {
    IntroReq r{};
    memcpy(r.key, kKey, 32);
    snprintf(r.name, sizeof r.name, "Wren");
    r.held = held;
    model->reqs.push_back(r);
  }
  const char* dmsBadge() {
    lv_obj_t* b = shell->_tab_badge[uint8_t(Tab::Dms)];
    if (!b || lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN)) return "";
    return lv_label_get_text(lv_obj_get_child(b, 0));
  }
  void openWrensSheet() {
    wrenAsks();
    shell->showTab(Tab::Dms);
    pump();
    ASSERT_TRUE(tap("Wren wants to message you"));
    ASSERT_EQ(shell->_sheet, GuiShell::Sheet::Request);
  }
};

TEST_F(Requests, ARequestSitsAtTheTopOfDmsInTheClientsWords) {
  says(ridge, "water's out", "Moss");
  wrenAsks();
  shell->showTab(Tab::Dms);
  pump();
  EXPECT_TRUE(labelOf("REQUESTS"));
  EXPECT_TRUE(labelOf("Wren wants to message you"));
  lv_obj_t* sub = labelOf("Key 3fa91c07be42 \xC2\xB7 2 messages waiting");
  ASSERT_TRUE(sub);
  EXPECT_TRUE(fits(sub)) << "the key and count fit a 240 px row, not cut to \"...\"";
  EXPECT_TRUE(labelOf("MESSAGES"));
  EXPECT_TRUE(labelOf("Ridge Room"));
}

TEST_F(Requests, OneMessageWaitingIsSingular) {
  wrenAsks(1);
  shell->showTab(Tab::Dms);
  pump();
  EXPECT_TRUE(labelOf("Key 3fa91c07be42 \xC2\xB7 1 message waiting"));
}

TEST_F(Requests, NegativeChatShowsNoRequest) {
  says(hikers, "hi", "Moss");
  wrenAsks();
  shell->showTab(Tab::Chat);
  pump();
  EXPECT_FALSE(shows("wants to message you"));
}

TEST_F(Requests, NegativeNoHeadingsWithoutARequest) {
  everyThreadSays();
  shell->showTab(Tab::Dms);
  pump();
  EXPECT_FALSE(labelOf("REQUESTS"));
  EXPECT_FALSE(labelOf("MESSAGES"));
}

TEST_F(Gui, ARequestAloneIsNotAnEmptyDms) {
  IntroReq r{};
  r.key[0] = 9;
  snprintf(r.name, sizeof r.name, "intro-090000");
  r.held = 1;
  model->reqs.push_back(r);
  shell->showTab(Tab::Dms);
  pump();
  EXPECT_FALSE(labelOf("No direct messages yet"));
  EXPECT_FALSE(labelOf("No channels yet"));
  EXPECT_TRUE(labelOf("intro-090000 wants to message you"));
  EXPECT_FALSE(labelOf("MESSAGES")) << "no Messages heading over nothing";
}

TEST_F(Requests, ItsSheetShowsTheRequestWithAcceptInFocus) {
  openWrensSheet();
  EXPECT_TRUE(labelOf("Key 3fa91c07be42"));
  EXPECT_TRUE(labelOf("2 messages waiting"));
  EXPECT_TRUE(labelOf("Accept"));
  EXPECT_TRUE(labelOf("Decline"));
  EXPECT_EQ(shell->_sheet_hot, 0) << "focus starts on Accept";
  EXPECT_FALSE(shows("Contact list is full"));
}

TEST_F(Requests, AcceptAddsThemAndOpensTheirConversation) {
  openWrensSheet();
  model->dm_thread = wren;
  EXPECT_TRUE(shell->action(Action::Open));
  pump();
  ASSERT_EQ(model->accepted.size(), 1u);
  EXPECT_EQ(memcmp(model->accepted[0].data(), kKey, 32), 0);
  EXPECT_TRUE(model->declined.empty());
  EXPECT_EQ(shell->_sheet, GuiShell::Sheet::None);
  EXPECT_EQ(shell->tab(), Tab::Dms);
  EXPECT_EQ(shell->_thread, wren);
}

TEST_F(Requests, NegativeAFullContactListKeepsTheRequestAndSaysSo) {
  openWrensSheet();
  model->accept_ok = false;
  EXPECT_TRUE(shell->action(Action::Open));
  pump();
  EXPECT_EQ(model->accepted.size(), 1u);
  EXPECT_EQ(shell->_sheet, GuiShell::Sheet::Request) << "the sheet stays";
  EXPECT_TRUE(shows("Contact list is full"));
  EXPECT_EQ(model->reqs.size(), 1u);
  EXPECT_EQ(shell->_thread, -1);
}

TEST_F(Requests, DeclineTellsTheRadioAndTheRequestGoes) {
  openWrensSheet();
  shell->action(Action::Next);
  EXPECT_EQ(shell->_sheet_hot, 1);
  EXPECT_TRUE(shell->action(Action::Open));
  pump();
  ASSERT_EQ(model->declined.size(), 1u);
  EXPECT_EQ(memcmp(model->declined[0].data(), kKey, 32), 0);
  EXPECT_TRUE(model->accepted.empty());
  EXPECT_EQ(shell->_sheet, GuiShell::Sheet::None);
  EXPECT_FALSE(shows("wants to message you"));
}

TEST_F(Requests, NegativeBackClosesTheSheetAndChangesNothing) {
  openWrensSheet();
  EXPECT_TRUE(shell->action(Action::Back));
  pump();
  EXPECT_EQ(shell->_sheet, GuiShell::Sheet::None);
  EXPECT_TRUE(model->accepted.empty());
  EXPECT_TRUE(model->declined.empty());
  EXPECT_TRUE(labelOf("Wren wants to message you"));
}

TEST_F(Requests, TheDmsBadgeAddsRequestsToUnreadDms) {
  says(wren, "hi");
  says(hikers, "hi", "Moss");
  wrenAsks();
  shell->showTab(Tab::Home);
  shell->requestsTick(1000);
  pump();
  EXPECT_STREQ(dmsBadge(), "2") << "Wren's unread DM, and one request";
}

TEST_F(Requests, ANewRequestRedrawsTheBadgeAndTheList) {
  shell->showTab(Tab::Dms);
  shell->requestsTick(1000);
  pump();
  EXPECT_STREQ(dmsBadge(), "");
  wrenAsks();
  shell->requestsTick(1500);   // inside the poll: not read yet
  EXPECT_STREQ(dmsBadge(), "");
  shell->requestsTick(2000);
  pump();
  EXPECT_STREQ(dmsBadge(), "1");
  EXPECT_TRUE(labelOf("Wren wants to message you"));
}

// WR8 panicked at the Z5 bench (2026-12-29): the lock screen's rebuild kept the
// badges pointing into the deleted tab bar, and a message arriving while locked
// wrote through them. The lock screen holds no badge; unlocking draws them again.
TEST_F(Requests, NegativeTheLockScreenKeepsNoBadgeToWriteThrough) {
  shell->showTab(Tab::Home);
  pump();
  ASSERT_NE(shell->_tab_badge[uint8_t(Tab::Dms)], nullptr);
  shell->showLock();
  pump();
  EXPECT_EQ(shell->_tab_badge[uint8_t(Tab::Dms)], nullptr);
  EXPECT_EQ(shell->_tab_badge[uint8_t(Tab::Chat)], nullptr);
  EXPECT_EQ(shell->_tab_strip, nullptr);
  says(wren, "while locked");   // the store moves, as a message arriving does
  wrenAsks();
  shell->updateTabBadges();
  shell->requestsTick(5000);
  pump();
  EXPECT_TRUE(shell->locked());
  EXPECT_FALSE(shows("while locked"));
}

TEST_F(Requests, AfterTheLockScreenTheBadgeCountsWhatArrived) {
  shell->showTab(Tab::Home);
  pump();
  shell->showLock();
  pump();
  says(wren, "while locked");
  wrenAsks();
  shell->updateTabBadges();
  shell->requestsTick(5000);
  shell->showTab(Tab::Home);
  shell->requestsTick(6000);
  pump();
  EXPECT_STREQ(dmsBadge(), "2") << "Wren's DM and Wren's request";
}

// Two wait and Wren's sheet is open when the client answers Moss. Wren's sheet stays, so
// the list behind it isn't redrawn then; it must be once the sheet closes, or Moss's row
// is still there and opens Wren's request (the Epic's review, #2728).
TEST_F(Requests, NegativeARequestAnsweredBehindAnOpenSheetLeavesTheList) {
  IntroReq moss_asks{};
  moss_asks.key[0] = 0x55;
  snprintf(moss_asks.name, sizeof moss_asks.name, "Moss");
  moss_asks.held = 1;
  model->reqs.push_back(moss_asks);   // Moss's row is the first
  openWrensSheet();
  model->reqs.erase(model->reqs.begin());
  shell->requestsTick(5000);
  pump();
  ASSERT_EQ(shell->_sheet, GuiShell::Sheet::Request) << "Wren still waits: the sheet stays";
  EXPECT_TRUE(shell->action(Action::Back));
  pump();
  shell->requestsTick(6000);
  pump();
  EXPECT_FALSE(shows("Moss wants to message you"));
  EXPECT_TRUE(labelOf("Wren wants to message you"));
  ASSERT_TRUE(tap("Wren wants to message you"));
  ASSERT_EQ(shell->_sheet, GuiShell::Sheet::Request);
  EXPECT_EQ(memcmp(shell->_req_open.key, kKey, 32), 0);
}

// A press opens the request that was pressed, not whichever took its place in the list
// before the press was handled.
TEST_F(Requests, NegativeAPressNeverOpensAnotherSendersRequest) {
  IntroReq moss_asks{};
  moss_asks.key[0] = 0x55;
  snprintf(moss_asks.name, sizeof moss_asks.name, "Moss");
  moss_asks.held = 1;
  model->reqs.push_back(moss_asks);
  wrenAsks();
  shell->showTab(Tab::Dms);
  pump();
  lv_obj_t* row = pressable("Moss wants to message you");
  ASSERT_NE(row, nullptr);
  lv_event_send(row, LV_EVENT_CLICKED, nullptr);   // handled on the next pass
  model->reqs.erase(model->reqs.begin());
  shell->requestsTick(5000);
  pump();
  EXPECT_EQ(shell->_sheet, GuiShell::Sheet::None) << "Moss is gone; Wren wasn't pressed";
}

TEST_F(Requests, ARequestAnsweredOnTheClientClosesItsSheet) {
  openWrensSheet();
  model->reqs.clear();
  shell->requestsTick(5000);
  pump();
  EXPECT_EQ(shell->_sheet, GuiShell::Sheet::None);
  EXPECT_FALSE(shows("wants to message you"));
}

TEST_F(Requests, ItsBannerSaysWhoAndViewGoesToTheirRow) {
  IntroReq other{};
  other.key[0] = 0x55;
  snprintf(other.name, sizeof other.name, "Moss");
  other.held = 1;
  model->reqs.push_back(other);   // Wren's row is the second
  wrenAsks();
  shell->showTab(Tab::Map);
  pump();
  shell->offerRequestBanner("Wren", 1000);
  pump();
  ASSERT_TRUE(shell->bannerShown());
  EXPECT_TRUE(labelOf("wants to message you"));
  ASSERT_TRUE(tap("View \xE2\x80\xBA"));
  EXPECT_FALSE(shell->bannerShown());
  EXPECT_EQ(shell->tab(), Tab::Dms);
  EXPECT_EQ(shell->_thread, -1);
  lv_obj_t* f = lv_group_get_focused(shell->_group);
  ASSERT_NE(f, nullptr);
  bool wrens = false;
  std::vector<lv_obj_t*> ls;
  collectLabels(f, &ls);
  for (lv_obj_t* l : ls) wrens = wrens || strcmp(lv_label_get_text(l), "Wren wants to message you") == 0;
  EXPECT_TRUE(wrens) << "View puts that sender's request in focus";
}

TEST_F(Requests, NegativeItsBannerNeverShowsOnTheLockScreenOrOverCompose) {
  wrenAsks();
  shell->showLock();
  shell->offerRequestBanner("Wren", 1000);
  pump();
  EXPECT_FALSE(shell->bannerShown());
  EXPECT_FALSE(shows("wants to message you"));
  shell->showTab(Tab::Dms);
  shell->openThread(ridge);
  shell->openCompose(ridge);
  ASSERT_TRUE(shell->composing());
  shell->offerRequestBanner("Wren", 2000);
  EXPECT_FALSE(shell->bannerShown());
}

// ------------------------------------------- #2871 (Z5b): one helper each

// The banner's line is lockText's: a DM shows the text alone even when its
// record carries the sender, because the name above already says who.
TEST_F(DmsTab, ADmsBannerLineIsTheLockScreensLine) {
  shell->showTab(Tab::Nodes);
  pump();
  const uint32_t seq = says(wren, "On my way\nsecond line", "Wren");
  shell->offerBanner(seq, false, 1000);
  pump();
  ASSERT_TRUE(shell->bannerShown());
  char want[kMsgTextMax + kMsgSenderLen + 3];
  lockText(*model->msgs.msg(seq), ThreadKind::Direct, want, sizeof want);
  EXPECT_STREQ(want, "On my way");
  EXPECT_TRUE(labelOf(want));
  EXPECT_FALSE(shows("Wren: On my way")) << "a DM's banner line never names its sender";
}

// Every count badge follows Look: round under pill chips, square without. The
// tab's was a fixed 6 and stayed round under Classic.
TEST_F(DmsTab, TheTabBadgeFollowsLook) {
  everyThreadSays();
  for (Look look : {Look::Modern, Look::Classic}) {
    shell->setTheme(themeTokens(ThemeId::Offband, kDefaultAccentRgb), look);
    shell->showTab(Tab::Home);
    pump();
    lv_obj_t* b = shell->_tab_badge[uint8_t(Tab::Dms)];
    ASSERT_NE(b, nullptr);
    ASSERT_FALSE(lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN));
    const lv_coord_t r = lv_obj_get_style_radius(b, LV_PART_MAIN);
    if (lookTokens(look).pill_chips) EXPECT_GT(r, 0) << "Modern: a round pill";
    else EXPECT_EQ(r, 0) << "Classic: square, as the chat and node rows' badges are";
  }
}

// The request "?" tile is the same frame as a node's type tile, so both
// square off together under Classic.
TEST_F(Requests, TheRequestTileFollowsLookAsTypeTilesDo) {
  for (Look look : {Look::Modern, Look::Classic}) {
    shell->setTheme(themeTokens(ThemeId::Offband, kDefaultAccentRgb), look);
    lv_obj_t* req = shell->requestTile(lv_scr_act());
    lv_obj_t* node = shell->typeTile(lv_scr_act(), NodeKind::Repeater);
    EXPECT_EQ(lv_obj_get_style_width(req, LV_PART_MAIN), lv_obj_get_style_width(node, LV_PART_MAIN));
    EXPECT_EQ(lv_obj_get_style_radius(req, LV_PART_MAIN), lv_obj_get_style_radius(node, LV_PART_MAIN))
        << (look == Look::Modern ? "Modern" : "Classic");
    lv_obj_del(req);
    lv_obj_del(node);
  }
}

// ------------------------------------------- #2872 (Z5c): sheets and list rows

// Every sheet and every list, whichever file builds it.
class Widgets : public Requests {
protected:
  using Sheet = GuiShell::Sheet;
  using SetSheet = GuiShell::SetSheet;
  // Rows of SetupScreens.cpp's pages, by their place in its enums.
  static constexpr uint8_t kReboot = 2, kPaths = 3;            // ActRow
  static constexpr uint8_t kFreq = 1, kBw = 2, kTx = 5;        // RadioRow
  static constexpr uint8_t kPinRow = 1;                        // ConnRow
  static constexpr uint8_t kPosRow = 3;                        // NodeRowId
  static constexpr int kZone = 3;

  void TearDown() override {
    lv_disp_set_rotation(nullptr, LV_DISP_ROT_NONE);
    Requests::TearDown();
  }

  void home() {
    shell->closeSheet();
    shell->closeSetSheet();
    if (shell->_chan != GuiShell::ChanStep::None) shell->closeAddChannel();
    shell->_thread = -1;
    shell->showTab(Tab::Home);
    pump();
  }
  void openChannel() {
    shell->showTab(Tab::Chat);
    shell->openThread(hikers);
    pump();
  }
  // A conversation-side sheet, open.
  void openIt(Sheet kind) {
    home();
    switch (kind) {
      case Sheet::Notify:
      case Sheet::Menu:
        openChannel();
        shell->openSheet(kind);
        break;
      case Sheet::Leave:
        openChannel();
        shell->openLeaveSheet();
        break;
      case Sheet::Zone:
        ASSERT_TRUE(shell->offerZone(kZone));
        break;
      default:
        shell->showTab(Tab::Dms);
        shell->openRequestSheet(0);
        break;
    }
    pump();
    ASSERT_EQ(shell->_sheet, kind);
  }
  // A Settings sheet, open.
  void openSet(SetPage page, SetSheet kind, uint8_t row) {
    home();
    shell->showTab(Tab::Setup);
    shell->setOpen(page);
    if (page == SetPage::Radio && kind == SetSheet::Confirm) shell->_radio_now.freq_khz += 125;
    shell->openSetSheet(kind, row);
    pump();
    ASSERT_EQ(shell->_ss, kind);
  }
  void nodes() {
    static const uint8_t keys[4][32] = {{1}, {2}, {3}, {4}};
    const NodeKind kinds[4] = {NodeKind::Chat, NodeKind::Repeater, NodeKind::Room, NodeKind::Sensor};
    const char* const names[4] = {"Wren", "Summit Repeater with a long name", "Ridge Room", "Creek Gauge"};
    for (int i = 0; i < 4; i++) {
      NodeRow r{};
      snprintf(r.name, sizeof r.name, "%s", names[i]);
      r.key = keys[i];
      r.kind = kinds[i];
      r.out_path_len = uint8_t(i);
      r.heard = true;
      r.heard_age_s = 60u * uint32_t(i + 1);
      r.snr_known = i != 3;
      r.snr_db = 6.5f - 5 * i;
      r.unread = i == 0 ? 3 : 0;
      model->rows.push_back(r);
    }
  }
  static lv_coord_t outline(lv_obj_t* o) { return lv_obj_get_style_outline_width(o, LV_PART_MAIN); }
  void everyScreen(const std::function<void(const std::string&)>& visit);
};

TEST_F(Widgets, ATapOnTheBackdropClosesEverySheetAndPicksNothing) {
  wrenAsks();
  for (Sheet kind : {Sheet::Notify, Sheet::Menu, Sheet::Leave, Sheet::Zone, Sheet::Request}) {
    ASSERT_NO_FATAL_FAILURE(openIt(kind));
    lv_event_send(shell->_sheet_obj, LV_EVENT_CLICKED, nullptr);
    pump();
    EXPECT_EQ(shell->_sheet, Sheet::None) << int(kind);
    EXPECT_EQ(shell->_sheet_obj, nullptr) << int(kind);
  }
  const struct {
    SetPage page;
    SetSheet kind;
    uint8_t row;
  } set[] = {{SetPage::Radio, SetSheet::Pick, kBw},
             {SetPage::Radio, SetSheet::Step, kTx},
             {SetPage::Radio, SetSheet::Pad, kFreq},
             {SetPage::Radio, SetSheet::Confirm, 0},
             {SetPage::Actions, SetSheet::Confirm, kReboot}};
  for (const auto& s : set) {
    ASSERT_NO_FATAL_FAILURE(openSet(s.page, s.kind, s.row));
    lv_event_send(shell->_ss_obj, LV_EVENT_CLICKED, nullptr);
    pump();
    EXPECT_EQ(shell->_ss, SetSheet::None) << int(s.kind);
    EXPECT_EQ(shell->_ss_obj, nullptr) << int(s.kind);
  }
  EXPECT_EQ(model->leaves, 0);
  EXPECT_EQ(model->zone_set, -1);
  EXPECT_EQ(model->reboots, 0);
  EXPECT_TRUE(model->accepted.empty());
  EXPECT_TRUE(model->declined.empty());
}

TEST_F(Widgets, NegativeATapOnTheSheetItselfDoesNotCloseIt) {
  wrenAsks();
  for (Sheet kind : {Sheet::Notify, Sheet::Menu, Sheet::Leave, Sheet::Zone, Sheet::Request}) {
    ASSERT_NO_FATAL_FAILURE(openIt(kind));
    lv_obj_t* panel = lv_obj_get_child(shell->_sheet_obj, 0);
    // What a finger on the sheet's top edge hits: the sheet, not the backdrop.
    lv_point_t p = {lv_coord_t((panel->coords.x1 + panel->coords.x2) / 2), lv_coord_t(panel->coords.y1 + 2)};
    EXPECT_EQ(lv_indev_search_obj(lv_layer_top(), &p), panel) << int(kind);
    // And a tap the backdrop hears of from the sheet isn't its own.
    lv_obj_add_flag(panel, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_event_send(panel, LV_EVENT_CLICKED, nullptr);
    pump();
    EXPECT_EQ(shell->_sheet, kind) << int(kind);
  }
}

TEST_F(Widgets, EachSheetButtonDoesItsOwnJob) {
  wrenAsks();
  ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Leave));
  ASSERT_TRUE(tap("Cancel"));
  EXPECT_EQ(model->leaves, 0);
  EXPECT_EQ(shell->_sheet, Sheet::None);
  ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Leave));
  ASSERT_TRUE(tap("Leave"));
  EXPECT_EQ(model->leaves, 1);

  ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Zone));
  ASSERT_TRUE(tap("Not now"));
  EXPECT_EQ(model->zone_set, -1);
  ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Zone));
  shell->action(Action::Next);
  shell->action(Action::Open);
  pump();
  EXPECT_EQ(model->zone_set, kZone);

  ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Request));
  ASSERT_TRUE(tap("Decline"));
  EXPECT_EQ(model->declined.size(), 1u);
  EXPECT_TRUE(model->accepted.empty());

  ASSERT_NO_FATAL_FAILURE(openSet(SetPage::Actions, SetSheet::Confirm, kReboot));
  ASSERT_TRUE(tap("Cancel"));
  EXPECT_EQ(shell->_ss, SetSheet::None);
  EXPECT_EQ(model->reboots, 0);

  ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Menu));
  ASSERT_TRUE(tap("Leave channel"));
  EXPECT_EQ(shell->_sheet, Sheet::Leave) << "the menu's last row opens Leave's confirmation";
}

// A held button never leaves, reboots or erases by accident.
TEST_F(Widgets, TheCursorStartsOnTheSafeButtonAndMovesToTheOther) {
  wrenAsks();
  for (Sheet kind : {Sheet::Leave, Sheet::Zone, Sheet::Request}) {
    ASSERT_NO_FATAL_FAILURE(openIt(kind));
    ASSERT_EQ(shell->_sheet_count, 2) << int(kind);
    EXPECT_GT(outline(shell->_sheet_rows[0]), 0) << int(kind);
    EXPECT_EQ(outline(shell->_sheet_rows[1]), 0) << int(kind);
    shell->action(Action::Next);
    EXPECT_EQ(outline(shell->_sheet_rows[0]), 0) << int(kind);
    EXPECT_GT(outline(shell->_sheet_rows[1]), 0) << int(kind);
  }
  ASSERT_NO_FATAL_FAILURE(openSet(SetPage::Actions, SetSheet::Confirm, kPaths));
  EXPECT_EQ(shell->_ss_cur, 0);
}

// One frame under every list: the same side margins and the same hairline.
TEST_F(Widgets, EveryListRowHasTheSameFrame) {
  wrenAsks();
  everyThreadSays();
  nodes();
  shell->setTheme(themeTokens(ThemeId::Offband, kDefaultAccentRgb), Look::Classic);   // Settings as a list
  auto framed = [this](const char* text) {
    lv_obj_t* row = pressable(text);
    ASSERT_NE(row, nullptr) << text;
    EXPECT_EQ(lv_obj_get_style_pad_left(row, LV_PART_MAIN), 8) << text;
    EXPECT_EQ(lv_obj_get_style_pad_right(row, LV_PART_MAIN), 8) << text;
    EXPECT_EQ(lv_obj_get_style_border_side(row, LV_PART_MAIN), LV_BORDER_SIDE_BOTTOM) << text;
    EXPECT_EQ(lv_obj_get_style_border_width(row, LV_PART_MAIN), 1) << text;
    EXPECT_EQ(lv_obj_get_style_border_color(row, LV_PART_MAIN).full, shell::c(shell->_t.line2).full) << text;
  };
  shell->showTab(Tab::Chat);
  pump();
  framed("#hikers");
  shell->showTab(Tab::Dms);
  pump();
  framed("Ridge Room");
  framed("Wren wants to message you");
  shell->showTab(Tab::Nodes);
  pump();
  framed("Creek Gauge");
  shell->showTab(Tab::Setup);
  pump();
  framed("Radio");
  shell->setOpen(SetPage::Radio);
  pump();
  framed("TX power");
  home();
  openAddChannel();
  framed("Create a Private Channel");
}

// The fonts have no en dash, and a row's hint drew an empty box for it. A row
// line's text takes the same stand-ins the mesh's does.
TEST_F(Widgets, ARowsHintDrawsNoEmptyBoxForADash) {
  shell->showTab(Tab::Setup);
  shell->setOpen(SetPage::Radio);
  pump();
  EXPECT_TRUE(labelOf("150.0-2500.0 MHz"));
  EXPECT_FALSE(shows("150.0\xE2\x80\x93"));
}

// Three keys across and a fourth row under them, in both orientations: a pad a
// pixel too narrow for its row wraps the last key.
TEST_F(Widgets, TheNumberPadsKeepTheirKeysAcross) {
  const struct {
    SetPage page;
    uint8_t row;
    int across;
  } pads[] = {{SetPage::Radio, kFreq, 3}, {SetPage::Conn, kPinRow, 3}, {SetPage::Node, kPosRow, 4}};
  for (uint16_t rot : {uint16_t(0), uint16_t(90)}) {
    shell->setLayout(layoutFor(rot));
    lv_disp_set_rotation(nullptr, rot ? LV_DISP_ROT_90 : LV_DISP_ROT_NONE);
    for (const auto& p : pads) {
      SCOPED_TRACE(std::string("page ") + std::to_string(int(p.page)) + " at " + std::to_string(rot));
      ASSERT_NO_FATAL_FAILURE(openSet(p.page, SetSheet::Pad, p.row));
      lv_obj_update_layout(lv_layer_top());
      for (int i = 0; i < 12; i++) {
        lv_obj_t* first = shell->_ss_item[i - i % p.across];
        lv_obj_t* k = shell->_ss_item[i];
        if (!first || !k) continue;   // the PIN pad's empty slot
        EXPECT_EQ(k->coords.y1, first->coords.y1) << "key " << i << " left its row";
        EXPECT_LE(k->coords.x2, lv_obj_get_parent(k)->coords.x2) << "key " << i << " runs past the pad";
      }
      EXPECT_GT(shell->_ss_item[p.across]->coords.y1, shell->_ss_item[0]->coords.y1);
      if (lv_obj_t* wide = shell->_ss_item[12]) {   // the Position pad's ±, a row of its own
        lv_area_t in;
        lv_obj_get_content_coords(lv_obj_get_parent(wide), &in);
        EXPECT_LE(wide->coords.x2, in.x2) << "the wide key runs past the pad";
      }
    }
  }
}

// On a button filled in the signal color, a cursor in that color, or in Mono
// HC's white, can't be seen.
TEST_F(Widgets, TheCursorShowsOnAFilledButtonInEveryTheme) {
  wrenAsks();
  auto seen = [](lv_obj_t* o, const char* what) {
    ASSERT_NE(o, nullptr) << what;
    ASSERT_GT(outline(o), 0) << what << ": the cursor isn't on it";
    ASSERT_EQ(lv_obj_get_style_bg_opa(o, LV_PART_MAIN), LV_OPA_COVER) << what << " isn't filled";
    const uint32_t edge = lv_obj_get_style_outline_color(o, LV_PART_MAIN).full;
    EXPECT_NE(edge, lv_obj_get_style_bg_color(o, LV_PART_MAIN).full) << what;
    EXPECT_EQ(edge, lv_obj_get_style_text_color(lv_obj_get_child(o, 0), LV_PART_MAIN).full)
        << what << ": its text's color is the one known to show on the fill";
  };
  for (uint8_t t = 0; t < kThemeCount; t++) {
    SCOPED_TRACE(std::string("theme ") + std::to_string(t));
    shell->setTheme(themeTokens(ThemeId(t), kDefaultAccentRgb), Look::Modern);
    ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Request));
    seen(shell->_sheet_rows[0], "Accept");
    ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Zone));
    shell->action(Action::Next);
    seen(shell->_sheet_rows[1], "Use <zone>");
    ASSERT_NO_FATAL_FAILURE(openSet(SetPage::Radio, SetSheet::Pad, kFreq));
    seen(shell->_ss_item[shell->_ss_cur], "Set");
  }
}

// LVGL draws an empty box for a character the font lacks (#1761, #2891).
TEST_F(Widgets, NoSheetOrListShowsACharacterItsFontLacks) {
  size_t read = 0;
  everyScreen([&](const std::string& name) {
    for (lv_obj_t* l : labels()) {
      const char* text = lv_label_get_text(l);
      const lv_font_t* f = lv_obj_get_style_text_font(l, LV_PART_MAIN);
      for (uint32_t i = 0; text[i];) {
        const uint32_t cp = _lv_txt_encoded_next(text, &i);
        lv_font_glyph_dsc_t g;
        if (cp >= 0x20 && (!lv_font_get_glyph_dsc(f, &g, cp, 0) || g.is_placeholder)) {
          ADD_FAILURE() << name << ": U+" << std::hex << cp << " in \"" << text << "\"";
        }
        read++;
      }
    }
  });
  EXPECT_GT(read, 10000u) << "the walk read almost nothing";
}

// Not a check: with OFFBAND_GUI_SHOTS naming a folder, writes every sheet and
// list as an image. Two folders written before and after a change to the
// shared widgets should hold the same bytes.
TEST_F(Widgets, Screenshots) {
  const char* dir = getenv("OFFBAND_GUI_SHOTS");
  if (!dir || !*dir) GTEST_SKIP() << "set OFFBAND_GUI_SHOTS to a folder to write screenshots";
  everyScreen([&](const std::string& name) { EXPECT_TRUE(writeShot(dir, name)) << name; });
}

// Every sheet and list, in both orientations and five theme and Look pairs.
void Widgets::everyScreen(const std::function<void(const std::string&)>& visit) {
  wrenAsks();
  everyThreadSays();
  nodes();
  const struct {
    const char* name;
    ThemeId theme;
    Look look;
  } looks[] = {{"offband-modern", ThemeId::Offband, Look::Modern},
               {"offband-classic", ThemeId::Offband, Look::Classic},
               {"tinted-modern", ThemeId::Tinted, Look::Modern},
               {"monohc-modern", ThemeId::MonoHC, Look::Modern},
               {"monohc-classic", ThemeId::MonoHC, Look::Classic}};
  for (uint16_t rot : {uint16_t(0), uint16_t(90)}) {
    shell->setLayout(layoutFor(rot));
    lv_disp_set_rotation(nullptr, rot ? LV_DISP_ROT_90 : LV_DISP_ROT_NONE);
    for (const auto& l : looks) {
      shell->setTheme(themeTokens(l.theme, kDefaultAccentRgb), l.look);
      const std::string tail = std::string("-") + l.name + (rot ? "-land" : "-port");
      auto shot = [&](const char* what) {
        pump();
        visit(std::string(what) + tail);
      };
      home();
      shell->showTab(Tab::Chat);
      shot("list-chat");
      model->mode = NotifyMode::Off;
      shell->showTab(Tab::Chat);
      shot("list-chat-muted");
      model->mode = NotifyMode::All;
      shell->showTab(Tab::Dms);
      shot("list-dms");
      shell->showTab(Tab::Nodes);
      shot("list-nodes");
      shell->showTab(Tab::Setup);
      shot("list-settings");
      for (SetPage p : {SetPage::Radio, SetPage::Node, SetPage::Conn, SetPage::Display, SetPage::Actions}) {
        home();
        shell->showTab(Tab::Setup);
        shell->setOpen(p);
        shot((std::string("page-") + std::to_string(int(p))).c_str());
      }
      home();
      openAddChannel();
      shot("list-addchannel");
      for (int i = 1; i < 8; i++) model->slots[i].used = true;
      shell->chanGo(GuiShell::ChanStep::Kinds);
      shot("list-addchannel-full");
      for (int i = 1; i < 8; i++) model->slots[i].used = false;

      const struct {
        const char* name;
        Sheet kind;
      } sheets[] = {{"sheet-notify", Sheet::Notify}, {"sheet-menu", Sheet::Menu}, {"sheet-leave", Sheet::Leave},
                    {"sheet-zone", Sheet::Zone},     {"sheet-request", Sheet::Request}};
      for (const auto& s : sheets) {
        ASSERT_NO_FATAL_FAILURE(openIt(s.kind));
        shot(s.name);
        shell->action(Action::Next);
        shot((std::string(s.name) + "-next").c_str());
      }
      model->accept_ok = false;
      ASSERT_NO_FATAL_FAILURE(openIt(Sheet::Request));
      shell->action(Action::Open);
      shot("sheet-request-full");
      model->accept_ok = true;

      const struct {
        const char* name;
        SetPage page;
        SetSheet kind;
        uint8_t row;
      } sets[] = {{"set-pick", SetPage::Radio, SetSheet::Pick, kBw},
                  {"set-step", SetPage::Radio, SetSheet::Step, kTx},
                  {"set-pad", SetPage::Radio, SetSheet::Pad, kFreq},
                  {"set-pin", SetPage::Conn, SetSheet::Pad, kPinRow},
                  {"set-position", SetPage::Node, SetSheet::Pad, kPosRow},
                  {"set-discard", SetPage::Radio, SetSheet::Confirm, 0},
                  {"set-format", SetPage::Sd, SetSheet::Confirm, 0},
                  {"set-reboot", SetPage::Actions, SetSheet::Confirm, kReboot},
                  {"set-paths", SetPage::Actions, SetSheet::Confirm, kPaths}};
      for (const auto& s : sets) {
        ASSERT_NO_FATAL_FAILURE(openSet(s.page, s.kind, s.row));
        shot(s.name);
      }
    }
  }
}

// ------------------------------------------- Epic W (#2117): choosing a Wi-Fi network
//
// Design of record: epic-w-network-entry-mockups.html, owner-approved 2026-12-31. The
// numbers below are its cards.

class Network : public Widgets {
protected:
  using Lock = offband::WifiLock;
  using Look = offband::WifiLook;
  using Fail = offband::WifiJoinFail;
  static constexpr const char* kGood = "maple-river-42";

  void SetUp() override {
    Widgets::SetUp();
    model->wifi_built = true;
  }
  void found() {
    model->nets.clear();
    model->nets.add("HomeNet", -48, Lock::Password);
    model->nets.add("Workshop", -63, Lock::Password);
    model->nets.add("Library Guest", -71, Lock::Open);
    model->nets.add("CampusSecure", -80, Lock::Username);
    model->look = Look::Done;
  }
  void savedAs(const char* ssid, bool up) {
    model->wifi_ssid = ssid;
    model->wifi_on = model->wifi_up = up;
  }
  // A loop pass, far enough on for the page to look at the model again.
  void later() {
    lv_tick_inc(600);
    shell->updateSetup(lv_tick_get());
    pump();
  }
  void openConn() {
    shell->showTab(Tab::Setup);
    shell->setOpen(SetPage::Conn);
    pump();
  }
  // The list, its search finished.
  void openList() {
    openConn();
    ASSERT_TRUE(tap("Network")) << "Connectivity's Network row takes no tap";
    ASSERT_EQ(shell->_set_page, SetPage::Network);
    found();
    later();
  }
  void type(const char* s) {
    for (const char* p = s; *p; p++) shell->typeKey(KeyKind::Char, *p);
    pump();
  }
  void enter() {
    shell->typeKey(KeyKind::Enter, 0);
    pump();
  }
  void openPassword(const char* ssid) {
    ASSERT_NO_FATAL_FAILURE(openList());
    ASSERT_TRUE(tap(ssid));
    ASSERT_TRUE(shell->_wifi_pw) << ssid << " opened no password sheet";
  }
  std::string focused() {
    lv_obj_t* f = lv_group_get_focused(shell->_group);
    if (!f) return "";
    std::vector<lv_obj_t*> in;
    collectLabels(f, &in);
    return in.empty() ? "" : lv_label_get_text(in[0]);
  }
  lv_obj_t* key(const char* label) {
    for (size_t i = 0; i < shell->_nkeys; i++)
      if (strcmp(shell->_keys[i].label, label) == 0) return shell->_key_obj[i];
    return nullptr;
  }
};

TEST_F(Network, TheConnectivityRowOpensTheListWithWifiOff) {   // 1
  openConn();
  EXPECT_TRUE(shows("None set"));
  ASSERT_TRUE(tap("Network"));
  EXPECT_EQ(shell->_set_page, SetPage::Network);
  EXPECT_EQ(model->opens, 1);
  EXPECT_TRUE(shows("Looking for networks"));
  EXPECT_FALSE(labelOf("Look again")) << "it's still looking";
  EXPECT_FALSE(shows("No networks found"));
}

TEST_F(Network, AJobWithTheSwitchOffIsShownWithNoAddress) {   // #2955
  savedAs("HomeNet", false);
  model->wifi_job = true;
  openConn();
  EXPECT_TRUE(shows("On for a download"));
  EXPECT_EQ(labelOf("Address"), nullptr) << "apps can't connect while only a job has Wi-Fi";
  model->wifi_job = false;
  openConn();
  EXPECT_FALSE(shows("On for a download"));
}

TEST_F(Network, NegativeWithoutWifiInTheBuildThereIsNoRow) {
  model->wifi_built = false;
  openConn();
  EXPECT_EQ(labelOf("Network"), nullptr);
}

TEST_F(Network, TheListIsStrongestFirstAndStartsOnTheFirst) {   // 2
  ASSERT_NO_FATAL_FAILURE(openList());
  lv_obj_update_layout(lv_scr_act());
  const char* const order[] = {"HomeNet", "Workshop", "Library Guest", "CampusSecure", "Look again"};
  lv_coord_t last = -1000;
  for (const char* n : order) {
    lv_obj_t* l = labelOf(n);
    ASSERT_NE(l, nullptr) << n;
    EXPECT_GT(l->coords.y1, last) << n;
    last = l->coords.y1;
  }
  EXPECT_TRUE(shows("Other network"));
  EXPECT_TRUE(shows("NEARBY"));   // section headings are capitals
  EXPECT_FALSE(labelOf("SAVED"));
  EXPECT_EQ(focused(), "HomeNet");
}

TEST_F(Network, NegativeAUsernameNetworkCannotBePicked) {
  ASSERT_NO_FATAL_FAILURE(openList());
  EXPECT_TRUE(shows("Needs a username, not supported"));
  tap("CampusSecure");
  shell->netRowPressed(3);
  pump();
  EXPECT_FALSE(shell->_login);
  EXPECT_TRUE(model->picks.empty());
}

TEST_F(Network, AnOpenNetworkJoinsAtOnce) {
  ASSERT_NO_FATAL_FAILURE(openList());
  ASSERT_TRUE(tap("Library Guest"));
  EXPECT_FALSE(shell->_login);
  ASSERT_EQ(model->picks.size(), 1u);
  EXPECT_EQ(model->picks[0].first, "Library Guest");
  EXPECT_EQ(model->picks[0].second, "");
  EXPECT_TRUE(shows("Joining"));
  model->failed(Fail::NotFound);
  later();
  EXPECT_TRUE(shows("Network not found"));
}

// #2430: a touch replayed after an e-paper refresh was aimed at another screen.
TEST_F(Network, NegativeATouchCaughtInARefreshJoinsNothing) {
  ASSERT_NO_FATAL_FAILURE(openList());
  model->caught = true;
  tap("Library Guest");
  EXPECT_TRUE(model->picks.empty());
  tap("HomeNet");
  EXPECT_FALSE(shell->_login);
}

TEST_F(Network, JoinWaitsForEightCharacters) {   // 3
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  EXPECT_TRUE(labelOf("Join HomeNet"));
  EXPECT_TRUE(labelOf("At least 8 characters"));
  lv_obj_t* join = key("Send");
  ASSERT_NE(join, nullptr);
  EXPECT_STREQ(lv_label_get_text(lv_obj_get_child(join, 0)), "Join");
  const auto dim = lv_obj_get_style_bg_color(join, LV_PART_MAIN).full;
  type("1234567");
  enter();
  EXPECT_TRUE(model->picks.empty()) << "seven characters were tried";
  EXPECT_EQ(lv_obj_get_style_bg_color(key("Send"), LV_PART_MAIN).full, dim);
  type("8");
  EXPECT_FALSE(labelOf("At least 8 characters"));
  EXPECT_EQ(lv_obj_get_style_bg_color(key("Send"), LV_PART_MAIN).full, shell::c(shell->_t.sig).full);
  enter();
  ASSERT_EQ(model->picks.size(), 1u);
  EXPECT_EQ(model->picks[0].second, "12345678");
  EXPECT_TRUE(shows("Joining"));
  enter();
  EXPECT_EQ(model->picks.size(), 1u) << "a second Join while joining started another";
}

TEST_F(Network, ThePasswordIsDotsUntilShow) {
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  type(kGood);
  EXPECT_FALSE(shows(kGood));
  ASSERT_TRUE(tap("Show"));
  EXPECT_TRUE(shows(kGood));
  ASSERT_TRUE(tap("Hide"));
  EXPECT_FALSE(shows(kGood));
}

// A diag build logs taps and keys, but none while this is true (InputLog.h).
TEST_F(Network, ThePasswordSheetIsASecretAndTheListIsNot) {
  ASSERT_NO_FATAL_FAILURE(openList());
  EXPECT_FALSE(shell->typingSecret());
  ASSERT_TRUE(tap("HomeNet"));
  EXPECT_TRUE(shell->typingSecret());
  shell->closeNetPassword();
  pump();
  EXPECT_FALSE(shell->typingSecret());
}

TEST_F(Network, TheBluetoothPinIsASecretAndOtherSheetsAreNot) {
  openConn();
  EXPECT_FALSE(shell->typingSecret());
  ASSERT_TRUE(tap("PIN"));
  ASSERT_EQ(shell->_ss, GuiShell::SetSheet::Pad);
  EXPECT_TRUE(shell->typingSecret());
  shell->closeSetSheet();
  pump();
  EXPECT_FALSE(shell->typingSecret());
}

TEST_F(Network, NegativeAReopenedSheetHoldsNoPassword) {
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  type(kGood);
  tap("Show");
  shell->action(Action::Back);
  pump();
  ASSERT_FALSE(shell->_login);
  EXPECT_EQ(shell->_set_page, SetPage::Network);
  ASSERT_TRUE(tap("HomeNet"));
  EXPECT_EQ(shell->_login_pw.length(), 0u);
  EXPECT_TRUE(labelOf("Show")) << "it opened with the text showing";
}

TEST_F(Network, AFailureKeepsWhatWasTypedAndSaysWhy) {   // 4
  const struct {
    Fail why;
    const char* says;
  } fails[] = {{Fail::Password, "Couldn't join. Check the password."},
               {Fail::NotFound, "Network not found"},
               {Fail::NoMemory, "Not enough memory"},
               {Fail::StartFailed, "Couldn't start Wi-Fi"},
               {Fail::Other, "Couldn't join"}};
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  type(kGood);
  for (const auto& f : fails) {
    enter();
    model->failed(f.why);
    later();
    lv_obj_t* l = labelOf(f.says);
    ASSERT_NE(l, nullptr) << f.says;
    EXPECT_EQ(lv_obj_get_style_text_color(l, LV_PART_MAIN).full, shell::c(shell->_t.bad).full);
    EXPECT_STREQ(shell->_login_pw.text(), kGood);
    EXPECT_TRUE(shell->_wifi_pw);
  }
  type("x");
  EXPECT_FALSE(labelOf("Couldn't join")) << "the last try's result stayed after an edit";
}

TEST_F(Network, JoinedGoesBackToConnectivityOnItsRow) {   // 5
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  type(kGood);
  enter();
  model->joined(true);
  later();
  EXPECT_FALSE(shell->_login);
  EXPECT_EQ(shell->_login_pw.length(), 0u);
  EXPECT_EQ(shell->_set_page, SetPage::Conn);
  EXPECT_TRUE(labelOf("HomeNet"));
  EXPECT_EQ(focused(), "Network");
  EXPECT_GE(model->closes, 1);
}

TEST_F(Network, NegativeJoinedButNotStoredSaysSo) {
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  type(kGood);
  enter();
  model->joined(false);
  later();
  EXPECT_TRUE(shell->_wifi_pw) << "it closed as if the network had been kept";
  EXPECT_TRUE(labelOf("Connected, not saved"));
}

TEST_F(Network, TheSavedNetworkLeadsAndIsListedOnce) {   // 6
  savedAs("Workshop", true);
  ASSERT_NO_FATAL_FAILURE(openList());
  EXPECT_TRUE(labelOf("SAVED"));
  EXPECT_TRUE(labelOf("Connected"));
  int times = 0;
  for (lv_obj_t* l : labels()) times += strcmp(lv_label_get_text(l), "Workshop") == 0;
  EXPECT_EQ(times, 1);
  EXPECT_EQ(focused(), "Workshop");
  ASSERT_TRUE(tap("Workshop"));
  ASSERT_EQ(shell->_ss, SetSheet::Confirm);
  EXPECT_EQ(shell->_ss_cur, 0);
  ASSERT_TRUE(tap("Change password"));
  EXPECT_TRUE(labelOf("Join Workshop"));
  EXPECT_EQ(shell->_login_pw.length(), 0u);
}

TEST_F(Network, ASavedNetworkOutOfRangeSaysSo) {
  savedAs("Cabin", false);
  ASSERT_NO_FATAL_FAILURE(openList());
  EXPECT_TRUE(labelOf("Not in range"));
}

TEST_F(Network, ForgetAsksFirstWithCancelTheDefault) {   // 7
  savedAs("HomeNet", true);
  ASSERT_NO_FATAL_FAILURE(openList());
  ASSERT_TRUE(tap("HomeNet"));
  ASSERT_TRUE(tap("Forget"));
  EXPECT_EQ(model->forgets, 0) << "it forgot without asking";
  EXPECT_TRUE(labelOf("Forget HomeNet?"));
  EXPECT_TRUE(shows("turns Wi-Fi off"));
  EXPECT_EQ(shell->_ss_cur, 0);
  shell->action(Action::Open);   // the default
  pump();
  EXPECT_EQ(model->forgets, 0);
  EXPECT_EQ(shell->_ss, SetSheet::None);

  ASSERT_TRUE(tap("HomeNet"));
  ASSERT_TRUE(tap("Forget"));
  ASSERT_TRUE(tap("Forget"));
  EXPECT_EQ(model->forgets, 1);
  EXPECT_EQ(shell->_ss, SetSheet::None);
  EXPECT_FALSE(labelOf("SAVED"));
}

TEST_F(Network, NegativeAFailedForgetKeepsTheSheetAndSaysSo) {
  savedAs("HomeNet", true);
  model->forget_ok = false;
  ASSERT_NO_FATAL_FAILURE(openList());
  tap("HomeNet");
  tap("Forget");
  tap("Forget");
  EXPECT_EQ(model->forgets, 1);
  EXPECT_EQ(shell->_ss, SetSheet::Confirm);
  EXPECT_TRUE(shows("Couldn't erase it"));
}

TEST_F(Network, ATypedNameCanBeSavedWhenItIsNotHere) {   // 8
  ASSERT_NO_FATAL_FAILURE(openList());
  shell->netRowPressed(GuiShell::kNetOther);
  pump();
  EXPECT_TRUE(labelOf("Network name"));
  EXPECT_TRUE(labelOf("Capitals matter"));
  EXPECT_STREQ(lv_label_get_text(lv_obj_get_child(key("Send"), 0)), "Next");
  enter();
  pump();
  EXPECT_TRUE(shell->_set_text) << "an empty name was taken";
  type("Cabin");
  enter();
  pump();
  ASSERT_TRUE(shell->_wifi_pw);
  EXPECT_TRUE(labelOf("Join Cabin"));
  EXPECT_TRUE(labelOf("Leave empty if it has no password"));
  EXPECT_FALSE(labelOf("Save anyway"));
  type(kGood);
  enter();
  model->failed(Fail::NotFound);
  later();
  EXPECT_TRUE(labelOf("Network not found"));
  ASSERT_TRUE(tap("Save anyway"));
  ASSERT_EQ(model->saves.size(), 1u);
  EXPECT_EQ(model->saves[0].first, "Cabin");
  EXPECT_EQ(model->saves[0].second, kGood);
  EXPECT_EQ(shell->_set_page, SetPage::Conn);
  EXPECT_TRUE(model->node_set.empty()) << "the network's name was given to this node";
}

TEST_F(Network, NegativeSaveAnywayIsNotOfferedForAWrongPassword) {
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  type(kGood);
  enter();
  model->failed(Fail::Password);
  later();
  EXPECT_FALSE(labelOf("Save anyway"));
  shell->netSaveAnyway();
  EXPECT_TRUE(model->saves.empty());
}

TEST_F(Network, NegativeAFailedSaveStaysAndSaysSo) {
  ASSERT_NO_FATAL_FAILURE(openList());
  shell->netRowPressed(GuiShell::kNetOther);
  type("Cabin");
  enter();
  pump();
  enter();   // empty: a network without a password
  ASSERT_EQ(model->picks.size(), 1u);
  model->failed(Fail::NotFound);
  later();
  model->save_ok = false;
  ASSERT_TRUE(tap("Save anyway"));
  EXPECT_TRUE(shell->_wifi_pw);
  EXPECT_TRUE(labelOf("Couldn't save it"));
}

TEST_F(Network, BackFromATypedNamesPasswordReturnsToTheName) {
  ASSERT_NO_FATAL_FAILURE(openList());
  shell->netRowPressed(GuiShell::kNetOther);
  type("Cabni");
  enter();
  pump();
  ASSERT_TRUE(shell->_wifi_pw);
  shell->action(Action::Back);
  pump();
  EXPECT_TRUE(shell->_net_name);
  EXPECT_STREQ(shell->_set_buf.text(), "Cabni");
  shell->action(Action::Back);
  pump();
  EXPECT_FALSE(shell->_set_text);
  EXPECT_EQ(shell->_set_page, SetPage::Network);
}

TEST_F(Network, NothingFoundLeadsWithLookAgain) {   // 9
  ASSERT_NO_FATAL_FAILURE(openConn());
  tap("Network");
  model->nets.clear();
  model->look = Look::Done;
  later();
  EXPECT_TRUE(labelOf("No networks found"));
  EXPECT_TRUE(labelOf("This radio sees 2.4 GHz networks only."));
  EXPECT_EQ(focused(), "Look again");
  shell->action(Action::Open);
  pump();
  EXPECT_EQ(model->looks, 1);
  EXPECT_TRUE(shows("Looking for networks"));
}

TEST_F(Network, ASearchThatDidNotWorkIsNotNothingFound) {
  const struct {
    Look look;
    const char* says;
  } looks[] = {{Look::NoMemory, "Not enough memory to look"},
               {Look::StartFailed, "Couldn't start Wi-Fi"},
               {Look::Failed, "Couldn't look for networks"}};
  openConn();
  tap("Network");
  model->nets.clear();
  for (const auto& l : looks) {
    model->look = l.look;
    later();
    EXPECT_TRUE(labelOf(l.says)) << l.says;
    EXPECT_FALSE(labelOf("No networks found"));
    EXPECT_TRUE(labelOf("Look again"));
  }
}

// Every way off the page puts the radio back as it was and drops what was typed.
TEST_F(Network, LeavingClosesTheListAndDropsThePassword) {
  for (int way = 0; way < 3; way++) {
    SCOPED_TRACE(way);
    ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
    type(kGood);
    const int before = model->closes;
    if (way == 0) shell->showTab(Tab::Chat);
    if (way == 1) shell->showLock();
    if (way == 2) {
      shell->action(Action::Back);
      pump();
      shell->action(Action::Back);
    }
    pump();
    EXPECT_EQ(model->closes, before + 1);
    EXPECT_EQ(model->look, Look::Closed);
    EXPECT_FALSE(shell->_login);
    EXPECT_EQ(shell->_login_pw.length(), 0u);
    shell->showTab(Tab::Home);
    pump();
  }
}

// With buttons only, Show is the next stop after Join, then the keys again.
TEST_F(Network, ButtonsReachShowAfterJoin) {
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  type(kGood);
  for (size_t i = 0; i < shell->_nkeys; i++) shell->action(Action::Next);
  EXPECT_EQ(shell->_hot, int(shell->_nkeys) - 1);
  shell->action(Action::Next);
  EXPECT_EQ(shell->_net_item, 0);
  EXPECT_EQ(shell->_hot, -1);
  shell->action(Action::Open);
  pump();
  EXPECT_TRUE(shows(kGood));
  shell->action(Action::Next);
  EXPECT_EQ(shell->_net_item, -1);
  EXPECT_EQ(shell->_hot, 0);
}

// 11: the T-Deck's keys type; its trackball reaches Show, and Save anyway when offered.
TEST_F(Network, WithRealKeysThereAreNoneOnScreen) {
  shell->setHardwareKeyboard(true);
  ASSERT_NO_FATAL_FAILURE(openPassword("HomeNet"));
  EXPECT_EQ(shell->_nkeys, 0u);
  EXPECT_TRUE(labelOf("Enter"));
  EXPECT_TRUE(labelOf("join"));
  type(kGood);
  shell->action(Action::Open);
  pump();
  EXPECT_TRUE(shows(kGood)) << "a trackball press didn't show it";
  shell->action(Action::Next);   // Show is the only stop: no divide by zero (#1730)
  EXPECT_EQ(shell->_net_item, 0);
  enter();
  EXPECT_EQ(model->picks.size(), 1u);
}

// The name page keeps Node › Name's look there: no key hint, and Enter still goes on.
TEST_F(Network, NegativeWithRealKeysTheNamePageHasNoHint) {
  shell->setHardwareKeyboard(true);
  ASSERT_NO_FATAL_FAILURE(openList());
  shell->netRowPressed(GuiShell::kNetOther);
  pump();
  EXPECT_FALSE(labelOf("Enter"));
  type("Cabin");
  enter();
  pump();
  EXPECT_TRUE(labelOf("Join Cabin"));
}

// E-paper redraws whatever a pass touches, so a pass with nothing new touches nothing.
TEST_F(Network, NegativeAQuietPassRedrawsNothing) {
  ASSERT_NO_FATAL_FAILURE(openList());
  lv_obj_t* row = pressable("HomeNet");
  later();
  later();
  EXPECT_EQ(pressable("HomeNet"), row) << "the list was rebuilt with nothing changed";
  ASSERT_TRUE(tap("HomeNet"));
  type(kGood);
  enter();
  lv_refr_now(nullptr);
  const uint16_t dirty = lv_disp_get_default()->inv_p;
  shell->updateNet(lv_tick_get());
  shell->updateNet(lv_tick_get());
  if (shell::kEinkPanel) EXPECT_EQ(lv_disp_get_default()->inv_p, dirty) << "Joining redraws on every pass";
}

// A 32-character name and a 64-character key: nothing past its box, in either shape.
TEST_F(Network, TheLongestNameAndKeyStayInside) {
  const std::string name(32, 'W'), hex(64, 'a');
  for (uint16_t rot : {uint16_t(0), uint16_t(90)}) {
    SCOPED_TRACE(rot);
    shell->setLayout(layoutFor(rot));
    lv_disp_set_rotation(nullptr, rot ? LV_DISP_ROT_90 : LV_DISP_ROT_NONE);
    openConn();
    tap("Network");
    model->nets.clear();
    model->nets.add(name.c_str(), -40, Lock::Password);
    model->look = Look::Done;
    later();
    shell->netRowPressed(0);
    pump();
    ASSERT_TRUE(shell->_wifi_pw);
    type(hex.c_str());
    EXPECT_EQ(shell->_login_pw.length(), 64u);
    type("a");
    EXPECT_EQ(shell->_login_pw.length(), 64u);
    for (int shown = 0; shown < 2; shown++) {
      lv_obj_update_layout(lv_scr_act());
      lv_area_t in;
      lv_obj_get_content_coords(shell->_login_field, &in);
      lv_obj_t* caret = lv_obj_get_child(shell->_login_field, -1);
      EXPECT_LE(caret->coords.x2, in.x2) << (shown ? "shown" : "dots") << ": the caret ran under Show";
      EXPECT_GE(caret->coords.x1, in.x1);
      shell->netItemPress(0);
    }
    shell->showTab(Tab::Home);
    pump();
  }
}

// Not a check, like Widgets.Screenshots: every card, in both shapes and three themes. The
// glyphs are checked on the way.
TEST_F(Network, EveryCardHasItsGlyphs) {
  const char* dir = getenv("OFFBAND_GUI_SHOTS");
  const struct {
    const char* name;
    ThemeId theme;
  } themes[] = {{"offband", ThemeId::Offband}, {"tinted", ThemeId::Tinted}, {"monohc", ThemeId::MonoHC}};
  for (bool keys : {false, true}) {
    shell->setHardwareKeyboard(keys);
    for (uint16_t rot : {uint16_t(0), uint16_t(90)}) {
      shell->setLayout(layoutFor(rot));
      lv_disp_set_rotation(nullptr, rot ? LV_DISP_ROT_90 : LV_DISP_ROT_NONE);
      for (const auto& t : themes) {
        shell->setTheme(themeTokens(t.theme, kDefaultAccentRgb), offband::gui::Look::Modern);
        const std::string tail = std::string("-") + t.name + (rot ? "-land" : "-port") + (keys ? "-keys" : "");
        auto shot = [&](const char* what) {
          pump();
          for (lv_obj_t* l : labels()) {
            const char* text = lv_label_get_text(l);
            const lv_font_t* f = lv_obj_get_style_text_font(l, LV_PART_MAIN);
            for (uint32_t i = 0; text[i];) {
              const uint32_t cp = _lv_txt_encoded_next(text, &i);
              lv_font_glyph_dsc_t g;
              if (cp >= 0x20 && (!lv_font_get_glyph_dsc(f, &g, cp, 0) || g.is_placeholder)) {
                ADD_FAILURE() << what << tail << ": U+" << std::hex << cp << " in \"" << text << "\"";
              }
            }
          }
          if (dir && *dir) EXPECT_TRUE(writeShot(dir, std::string("net-") + what + tail));
        };
        savedAs("", false);
        openConn();
        shot("01-conn");
        tap("Network");
        shot("02-looking");
        found();
        later();
        shot("02-list");
        tap("HomeNet");
        shot("03-password");
        type(kGood);
        shot("03-typed");
        enter();
        shot("04-joining");
        model->failed(Fail::Password);
        shell->netItemPress(0);
        later();
        shot("04-failed");
        enter();
        model->joined(true);
        later();
        shot("05-joined");
        tap("Network");
        found();
        later();
        shot("06-saved");
        tap("HomeNet");
        shot("06-sheet");
        shell->setSheetPress(1);
        shot("07-forget");
        shell->setSheetPress(0);
        shell->netRowPressed(GuiShell::kNetOther);
        type("Cabin");
        shot("08-name");
        enter();
        shot("08-password");
        type(kGood);
        enter();
        model->failed(Fail::NotFound);
        later();
        shot("08-save");
        shell->action(Action::Back);
        shell->action(Action::Back);
        savedAs("", false);
        model->nets.clear();
        model->look = Look::Done;
        later();
        shot("09-nothing");
        shell->showTab(Tab::Home);
        pump();
      }
    }
  }
}

TEST_F(Requests, YourHeldDmSaysItIsWaiting) {
  model->msgs.addOwn(wren, 1763400000u - 60, "trailhead?", 10, Delivery::Waiting);
  shell->showTab(Tab::Dms);
  shell->openThread(wren);
  pump();
  EXPECT_TRUE(shows("Waiting for them to accept your message request."));
  EXPECT_FALSE(shows("sending"));
}

TEST_F(Requests, YourRefusedDmSaysWhyAndNotFailed) {
  const uint32_t seq = model->msgs.addOwn(wren, 1763400000u - 60, "trailhead?", 10, Delivery::Sending);
  ASSERT_TRUE(model->msgs.setNotAccepted(seq, 3));
  shell->showTab(Tab::Dms);
  shell->openThread(wren);
  pump();
  EXPECT_TRUE(shows("They declined your message request."));
  EXPECT_FALSE(shows("not delivered"));
}

TEST_F(Requests, NegativeAnOrdinaryDmHasNoRequestLine) {
  model->msgs.addOwn(wren, 1763400000u - 60, "trailhead?", 10, Delivery::Delivered);
  shell->showTab(Tab::Dms);
  shell->openThread(wren);
  pump();
  EXPECT_FALSE(shows("message request"));
  EXPECT_FALSE(shows("Not accepted"));
}

// ------------------------------------------------- pages that look every 2 s

// A Settings page that looks at what it shows every 2 s, and is redrawn only when
// something on it has changed: on e-paper a redraw is a flicker the reader sees.
class LivePage : public Gui {
protected:
  bool redrawn = false;
  uint32_t now = 100000;

  // Two seconds pass. True if the page was built again.
  bool tick() {
    redrawn = false;
    lv_obj_add_event_cb(shell->_set_body, [](lv_event_t* e) { *static_cast<bool*>(lv_event_get_user_data(e)) = true; },
                        LV_EVENT_DELETE, &redrawn);
    now += 2000;
    shell->updateSetup(now);
    const bool was = redrawn;
    if (!was) lv_obj_remove_event_cb_with_user_data(shell->_set_body, nullptr, &redrawn);
    pump();
    return was;
  }
};

// Settings > SD card with a working card (#2929).
class SdPage : public LivePage {
protected:
  void SetUp() override {
    LivePage::SetUp();
    model->sd.state = SdState::Working;
    model->sd.usage_ok = true;
    model->sd.total = 31900000000ULL;
    model->sd.free_bytes = 31800000000ULL;
    model->sd.on_card = 100;
    snprintf(model->sd.card, sizeof model->sd.card, "31.9 GB FAT32");
    shell->showTab(Tab::Setup);
    shell->setOpen(SetPage::Sd);
    pump();
    ASSERT_TRUE(shows("Messages on card"));
  }
};

TEST_F(SdPage, NegativeNothingChangedIsNoRedraw) {
  for (int i = 0; i < 5; i++) EXPECT_FALSE(tick()) << "redraw " << i;
}

TEST_F(SdPage, NegativeAChangeTooSmallToShowIsNoRedraw) {
  model->sd.free_bytes -= 200000;   // the card log's writes: 31.8 GB and 0.1 GB either way
  EXPECT_FALSE(tick());
}

TEST_F(SdPage, ANewMessageOnTheCardIsRedrawnOnce) {
  model->sd.on_card = 101;
  EXPECT_TRUE(tick());
  EXPECT_TRUE(labelOf("101"));
  EXPECT_FALSE(tick()) << "redrawn again with nothing new";
}

TEST_F(SdPage, SpaceTakenIsRedrawn) {
  model->sd.free_bytes = 28900000000ULL;
  EXPECT_TRUE(tick());
  EXPECT_TRUE(labelOf("28.9 GB"));
  EXPECT_TRUE(labelOf("3.0 GB"));
}

TEST_F(SdPage, APulledCardAndWhatWaitsForItAreRedrawn) {
  model->sd = SdView{};
  model->sd.state = SdState::Removed;
  EXPECT_TRUE(tick());
  EXPECT_TRUE(shows("Not detected"));
  model->sd.waiting = 3;
  EXPECT_TRUE(tick());
  EXPECT_TRUE(shows("3 messages"));
  EXPECT_FALSE(tick());
}

TEST_F(SdPage, AnotherCardIsRedrawn) {
  snprintf(model->sd.card, sizeof model->sd.card, "31.9 GB exFAT");
  EXPECT_TRUE(tick());
  EXPECT_TRUE(shows("exFAT"));
}

// Settings > Connectivity on a build with Wi-Fi (#1891).
class ConnPage : public LivePage {
protected:
  void SetUp() override {
    LivePage::SetUp();
    model->wifi_built = true;
    model->wifi_ssid = "HomeNet";
    shell->showTab(Tab::Setup);
    shell->setOpen(SetPage::Conn);
    pump();
    ASSERT_TRUE(shows("HomeNet"));
  }
};

TEST_F(ConnPage, NegativeNothingChangedIsNoRedraw) {
  for (int i = 0; i < 5; i++) EXPECT_FALSE(tick()) << "redraw " << i;
  model->wifi_on = model->wifi_up = true;
  EXPECT_TRUE(tick());
  for (int i = 0; i < 5; i++) EXPECT_FALSE(tick()) << "redraw " << i << " with Wi-Fi up";
}

TEST_F(ConnPage, WifiComingUpAndGoingAwayAreRedrawn) {
  model->wifi_on = model->wifi_up = true;
  EXPECT_TRUE(tick());
  EXPECT_TRUE(shows("10.0.0.42:5000"));
  model->wifi_on = model->wifi_up = false;
  EXPECT_TRUE(tick());
  EXPECT_FALSE(shows("10.0.0.42:5000"));
}

TEST_F(ConnPage, AJobTakingWifiIsRedrawn) {
  model->wifi_job = true;
  EXPECT_TRUE(tick());
  EXPECT_FALSE(tick());
  model->wifi_job = false;
  EXPECT_TRUE(tick());
}

TEST_F(ConnPage, AnotherNetworkIsRedrawn) {
  model->wifi_ssid = "Workshop";
  EXPECT_TRUE(tick());
  EXPECT_TRUE(shows("Workshop"));
}

TEST_F(ConnPage, ThePhoneComingAndGoingIsRedrawn) {
  model->phone = true;
  EXPECT_TRUE(tick());
  EXPECT_FALSE(tick());
  model->phone = false;
  EXPECT_TRUE(tick());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
