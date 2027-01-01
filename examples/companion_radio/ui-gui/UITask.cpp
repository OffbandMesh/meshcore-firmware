#include "UITask.h"

#include <Arduino.h>
#include <MeshLog.h>
#include <helpers/gui/ConferenceJoin.h>   // Epic Y (#2632)
// Epic Y: the badge's conference table, by path. Only the badge env puts
// variants/qcc_badge on the include path, and the GUI envs must not take the rest
// of that folder (its variant and target headers) with it.
#include "../../../variants/qcc_badge/QccChannels.h"
#include <esp_heap_caps.h>
#include <helpers/diagnostics/HeapStages.h>   // #2515
#include <helpers/diagnostics/ResetTrace.h>   // #2263
#ifdef OFFBAND_BENCH_SOAK
  #include <Preferences.h>
  #include <helpers/diagnostics/BenchSoak.h>   // #2674 E1: bench only, set by no build config
#endif
#include <helpers/ChannelKeys.h>
#include <lvgl.h>

#include <helpers/AdvertDataHelpers.h>
#include <helpers/ClockSanity.h>
#include <helpers/diagnostics/CrashLog.h>
#include <helpers/diagnostics/PanicRecord.h>
#include <helpers/TimeZones.h>
#include <helpers/gui/ClockPolicy.h>
#include <helpers/gui/EinkFrame.h>   // kEinkTheme
#include <helpers/gui/EinkInput.h>   // keyGoesFirst
#include <helpers/gui/GuiViews.h>
#include <helpers/gui/GuiSounds.h>   // #2614: the GUI's switches, before the tune engine
#ifdef PIN_BUZZER
  #include "../ToneEvents.h"   // #2614: toneEventFor
#endif
#include <helpers/gui/SignalLevel.h>
#include <helpers/gui/hw/Chsc6xTouch.h>
#include <helpers/gui/hw/Cst66xxTouch.h>
#include <helpers/gui/hw/Gt911Touch.h>
#include <helpers/gui/hw/GuiPanel.h>
#include <helpers/gui/hw/InputLog.h>
#include <helpers/gui/hw/LvglPort.h>
#include <helpers/gui/hw/TDeckInput.h>
#include <helpers/gui/hw/Tca8418Keyboard.h>
#include <helpers/power/BatteryCapacity.h>   // #2312
#include <helpers/ui/OffbandSplash.h>   // offbandShortVersion
#include <helpers/ui/ScreenOff.h>
#if defined(OFFBAND_CUTOFF_TO_SAFEBOOT)
  #include <SafeBoot.h>                      // #2648: the cutoff hands off to SafeBoot's sleep
  #include <helpers/SafeBootEinkScreen.h>   // and leaves SafeBoot's words on the glass
  #include <helpers/ui/VoltsText.h>
#endif

#include "../MyMesh.h"
#include "ShellWidgets.h"
#include "target.h"

extern MyMesh the_mesh;

#ifdef OFFBAND_BATT_PROBE
#include <Wire.h>
#include <helpers/power/Bq27220.h>
#include <helpers/power/PowerChipWire.h>

// The T-Deck Pro battery probe (#2144, A1 #2311): what the BQ27220 gauge and
// the BQ25896 charger hold, read at boot and every 60 s and logged, so the
// reader (A2) and the charger ruling (plan §9 choice 3) rest on the chips'
// real values. Diag envs only.
//
// Read-only: every read writes only a register pointer, and no setting on
// either chip is written. Beyond the pointers, the gauge gets one command, its
// documented DEVICE_NUMBER query to the Control register, at boot only; it
// changes no setting. Everything runs on the board Wire from the UI loop, the
// same task and bus as touch and the keyboard (plan row 3). Each sample logs
// how long its reads held the loop (us=).
namespace {
using namespace offband::power;

void logBatteryProbe(bool at_boot) {
  PowerChipWire gauge_bus(Wire, kGaugeAddr);
  PowerChipWire charger(Wire, kChargerAddr);
  Bq27220 gauge(gauge_bus);
  if (at_boot) {
    uint16_t dev = 0;
    const bool ok = gauge.identify(&dev);
    mesh_log_line(MLOG_BOOT, "[batt] gauge id %s dev=0x%04x (want 0x%04x)\n", ok ? "ok" : "NO ANSWER",
                  unsigned(dev), unsigned(kGaugeDeviceNumber));
  }

  const uint32_t t0 = micros();
  uint16_t op = 0, mv = 0, cur = 0, avg = 0, soc = 0, rem = 0, fcc = 0, des = 0, temp = 0, bst = 0;
  const bool g = gauge.word(kGaugeOperationStatus, &op) && gauge.word(kGaugeVoltage, &mv) &&
                 gauge.word(kGaugeCurrent, &cur) && gauge.word(kGaugeAverageCurrent, &avg) &&
                 gauge.word(kGaugeStateOfCharge, &soc) && gauge.word(kGaugeRemaining, &rem) &&
                 gauge.word(kGaugeFullCharge, &fcc) && gauge.word(kGaugeDesignCapacity, &des) &&
                 gauge.word(kGaugeTemperature, &temp) && gauge.word(kGaugeBatteryStatus, &bst);
  if (!g) {
    mesh_log_line(MLOG_BOOT, "[batt] gauge read FAILED at 0x%02x\n", unsigned(kGaugeAddr));
  } else {
    const GaugeOpStatus o = decodeGaugeOpStatus(op);
    const GaugeBattStatus b = decodeGaugeBattStatus(bst);
    const int16_t dc = gaugeDeciCelsius(temp);
    mesh_log_line(MLOG_BOOT,
                  "[batt] gauge mv=%u ma=%d avg_ma=%d soc=%u rem=%u fcc=%u design=%u temp=%s%d.%dC "
                  "op=0x%04x sec=%s initcomp=%d cfgupd=%d bs=0x%04x dsg=%d pres=%d fc=%d fd=%d\n",
                  unsigned(mv), int(int16_t(cur)), int(int16_t(avg)), unsigned(soc), unsigned(rem),
                  unsigned(fcc), unsigned(des), dc < 0 ? "-" : "", (dc < 0 ? -dc : dc) / 10,
                  (dc < 0 ? -dc : dc) % 10, unsigned(op),
                  gaugeSecName(o.sec), int(o.initcomp), int(o.cfgupdate), unsigned(bst), int(b.dsg),
                  int(b.battpres), int(b.fc), int(b.fd));
  }

  uint8_t r[kChargerRegCount] = {};
  const bool chg = charger.read(0x00, r, sizeof r);
  const uint32_t us = micros() - t0;   // all the reads, before any logging
  if (!chg) {
    mesh_log_line(MLOG_BOOT, "[batt] chg read FAILED at 0x%02x\n", unsigned(kChargerAddr));
    return;
  }
  const ChargerState c = decodeCharger(r, sizeof r);
  mesh_log_line(MLOG_BOOT,
                "[batt] chg pg=%d vbus=%u(%s) vbus_gd=%d chrg=%s ichgr=%u ilim=%u%s ichg=%u vreg=%u sysmin=%u "
                "pre=%u term=%u wd=%us adc=%s chg_en=%d hiz=%d otg=%d batfet_off=%d fault=0x%02x\n",
                int(c.power_good), unsigned(c.vbus_stat), chargerVbusName(c.vbus_stat), int(c.vbus_gd),
                chargerChrgName(c.chrg_stat), unsigned(c.ichgr_ma), unsigned(c.ilim_ma),
                c.ilim_pin ? "+pin" : "", unsigned(c.ichg_ma),
                unsigned(c.vreg_mv), unsigned(c.sysmin_mv), unsigned(c.iprechg_ma), unsigned(c.iterm_ma),
                unsigned(c.watchdog_s), c.adc_continuous ? "cont" : "oneshot", int(c.chg_enabled), int(c.hiz),
                int(c.otg), int(c.batfet_disabled), unsigned(c.faults));
  char hex[kChargerRegCount * 3 + 1];
  for (size_t i = 0; i < kChargerRegCount; i++) snprintf(hex + i * 3, 4, " %02x", r[i]);
  mesh_log_line(MLOG_BOOT, "[batt] chg adc batv=%u sysv=%u vbusv=%u us=%lu raw00-14:%s\n", unsigned(c.batv_mv),
                unsigned(c.sysv_mv), unsigned(c.vbusv_mv), (unsigned long)us, hex);
}
}  // namespace
#endif

#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  #include <helpers/config/WifiStore.h>
  #include <helpers/esp32/WifiLink.h>
extern offband::WifiLink wifi_link;   // main.cpp (#1942); switched from Connectivity (#2117)
#endif

// The battery scale's ends, as in ui-new: empty here, full from the learned or
// pinned prefs value (#1254) or this.
#ifndef BATT_MIN_MILLIVOLTS
  #define BATT_MIN_MILLIVOLTS 3000
#endif
#ifndef BATT_MAX_MILLIVOLTS
  #define BATT_MAX_MILLIVOLTS 4200
#endif

using namespace offband::gui;

// Touch axes relative to the panel's portrait orientation. Confirmed on the
// bench with the Epic A test screen's touch readout (A7).
#ifndef GUI_TOUCH_SWAP_XY
  #define GUI_TOUCH_SWAP_XY 0
#endif
#ifndef GUI_TOUCH_MIRROR_X
  #define GUI_TOUCH_MIRROR_X 0
#endif
#ifndef GUI_TOUCH_MIRROR_Y
  #define GUI_TOUCH_MIRROR_Y 0
#endif
#ifndef PIN_TOUCH_RST
  #define PIN_TOUCH_RST -1
#endif
// The touch chip's INT line, for a driver that reads on it (cst66xx); -1
// reads on every poll.
#ifndef PIN_TOUCH_INT
  #define PIN_TOUCH_INT -1
#endif

// Screen timing until Display settings land (B6, G3): dim after 30 s; off
// after the existing screen-off pref, whose 0 means this GUI default.
#ifndef GUI_DIM_AFTER_MS
  #define GUI_DIM_AFTER_MS 30000
#endif
#ifndef GUI_OFF_AFTER_MS
  #define GUI_OFF_AFTER_MS 120000
#endif
#ifndef GUI_DIM_PERCENT
  #define GUI_DIM_PERCENT 20
#endif

namespace {

// The Accent theme's signal color until Display settings let the user pick
// one (the prototype's default, ObScreen.dc.html:330).
constexpr uint32_t kDefaultAccent = 0xF2C14E;

// The theme on screen. A black-and-white e-paper panel always shows the
// high-contrast theme, and the stored theme is kept for a color panel.
ThemeId shownTheme(uint8_t stored) {
#ifdef GUI_PANEL_EINK
  (void)stored;
  return kEinkTheme;
#else
  return ThemeId(stored);
#endif
}

const char* screenName(ScreenState s) {
  switch (s) {
    case ScreenState::On: return "on";
    case ScreenState::Dim: return "dim";
    case ScreenState::Off: return "off";
  }
  return "?";
}

// On the R8's Expansion Board V2 the touch chip sits on the board's own I2C
// bus with the sensors (schematic V2.03, TP_SDA/TP_SCL = I2C_SDA/I2C_SCL), so
// it must share that controller: a second one driving the same pins breaks both.
// The T-Deck's GT911 (Epic J #1434) is on the board bus too, with the keyboard.
// The T-Deck Pro's cst66xx (#2110) shares the board bus with the keyboard,
// fuel gauge and charger.
#if defined(TOUCH_GT911)
Gt911Touch s_touch(Wire);
constexpr const char* kTouchChip = "gt911";
#elif defined(TOUCH_CST66XX)
Cst66xxTouch s_touch(Wire);
constexpr const char* kTouchChip = "cst66xx";
#elif defined(PIN_BOARD_SDA) && defined(PIN_TOUCH_SDA) && PIN_TOUCH_SDA == PIN_BOARD_SDA
Chsc6xTouch s_touch(Wire);
constexpr const char* kTouchChip = "chsc6x";
#else
Chsc6xTouch s_touch;
constexpr const char* kTouchChip = "chsc6x";
#endif

#if defined(PIN_TOUCH_SDA) && defined(PIN_TOUCH_SCL)
bool startTouch() {
  #if defined(TOUCH_CST66XX)
  // The board has started the bus already, and this driver never starts it.
  return s_touch.begin(PIN_TOUCH_RST, PIN_TOUCH_INT);
  #else
  return s_touch.begin(PIN_TOUCH_SDA, PIN_TOUCH_SCL, PIN_TOUCH_RST);
  #endif
}
#endif

// The T-Deck's keyboard is on the same board bus; its trackball is four
// direction lines, and its press is USR (GPIO0).
#ifdef TDECK_KEYBOARD
TDeckKeyboard s_keyboard(Wire);
#endif
// The T-Deck Pro's keyboard is a TCA8418 on the board bus (Epic C #2098). It
// takes the same path as the T-Deck's from here on.
#ifdef TDECK_PRO_KEYBOARD
  #ifndef PIN_KEYBOARD_INT
    #define PIN_KEYBOARD_INT -1
  #endif
  #ifndef PIN_KEYBOARD_LED
    #define PIN_KEYBOARD_LED -1
  #endif
Tca8418Keyboard s_keyboard(Wire, PIN_KEYBOARD_INT, PIN_KEYBOARD_LED);
#endif
#if defined(TDECK_KEYBOARD) && defined(TDECK_PRO_KEYBOARD)
  #error "TDECK_KEYBOARD and TDECK_PRO_KEYBOARD are two boards' keyboards; set one"
#endif
#if defined(TDECK_KEYBOARD) || defined(TDECK_PRO_KEYBOARD)
  #define GUI_HW_KEYBOARD 1
#endif
#ifdef PIN_TRACKBALL_UP
TDeckTrackball s_trackball;
  #ifndef TRACKBALL_PULSES_PER_STEP
    #define TRACKBALL_PULSES_PER_STEP 1
  #endif
#endif

// AUX pulls to ground on the V4 TFT. On the R8's Expansion Board V2 it closes
// to 3.3 V through 10K (schematic V2.03, "LED KEY"), so its env says HIGH.
#ifndef PIN_USER_BTN_2_ACTIVE
  #define PIN_USER_BTN_2_ACTIVE LOW
#endif

// With an AUX button USR clicks aren't grouped into double and triple:
// AUX does "previous", and AUX held 3 s the buzzer (#1534).
#ifdef PIN_USER_BTN_2
constexpr bool kUsrClicksAtOnce = true;
#else
constexpr bool kUsrClicksAtOnce = false;
#endif
#ifdef PIN_TRACKBALL_UP
constexpr bool kTrackballPress = true;
#else
constexpr bool kTrackballPress = false;
#endif

#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
// The same stored switch the `wifi.` settings commands use. A failure is logged: the radio
// does as asked now, and the next boot won't.
void storeWifiSwitch(bool on) {
  if (offband::WifiStore::putEnabled(on) != offband::WifiStoreResult::Ok) {
    mesh_log_line(MLOG_BOOT, "[gui] wifi switch not stored\n");
  }
}
#endif

}  // namespace

void UITask::begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs) {
  _display = display;
  _sensors = sensors;
  _prefs = node_prefs;
  // The [reset] and [panic] lines were printed by the shared boot path
  // (#2263/#2267), before MeshLog capture was on. Re-log them here so the
  // capture -- and the SD diag log that copies it (#1730) -- keeps them.
  if (offband::resetTraceBootLine()[0]) mesh_log_line(MLOG_BOOT, "%s\n", offband::resetTraceBootLine());
  if (offband::panicRecordLine()[0]) mesh_log_line(MLOG_BOOT, "%s\n", offband::panicRecordLine());
#ifdef PIN_SD_CS
  // A card has worked here before: an empty slot shows red from boot (owner
  // pick A, 2026-10-21). Before the mesh loop's first SD poll.
  the_mesh.guiSd().remember(_prefs && _prefs->gui.sd_used);
#endif
#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  // The stored switch (#2117), unless the last reset was unclean with it on:
  // then it comes back off and says so (owner, 2026-11-11).
  {
    const bool stored = offband::WifiStore::enabled(false);
    const WifiBoot wb = wifiAtBoot(stored, uncleanBoot(board.getResetReason(), board.safeBootAttempt()));
    _wifi_off_after_restart = wb.off_after_restart;
    if (wb.off_after_restart) storeWifiSwitch(false);
    wifi_link.setMode(wb.on ? offband::WifiMode::AlwaysOn : offband::WifiMode::Off);
    mesh_log_line(MLOG_BOOT, "[gui] wifi %s%s\n", wb.on ? "on" : "off",
                  wb.off_after_restart ? " (unclean reset with it on)" : "");
  }
#endif

  GuiPanel* panel = static_cast<GuiPanel*>(display);
  OFFBAND_HEAP_STAGE("gui:before lvglBegin");   // #2515
  _gui_ok = panel && lvglBegin(*panel);
  OFFBAND_HEAP_STAGE("gui:after lvglBegin");
  mesh_log_line(MLOG_BOOT, "[gui] lvgl %s %dx%d bufs=%uB int free=%u largest=%u\n",
                _gui_ok ? "up" : "FAILED", display ? display->width() : 0,
                display ? display->height() : 0, (unsigned)lvglDrawBufBytes(),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
#ifdef GUI_PANEL_EINK
  if (panel) panel->replayInitTiming();   // its first log line went to UART0 only
#endif
  if (!_gui_ok) return;

#if defined(PIN_TOUCH_SDA) && defined(PIN_TOUCH_SCL)
  _touch_ok = startTouch();
  if (_touch_ok) attachTouch();
  // No answer from the controller: the GUI runs on buttons only (PLAN.md §6).
  mesh_log_line(MLOG_BOOT, "[gui] touch %s%s\n", _touch_ok ? kTouchChip : "none (buttons only)",
                _touch_ok ? " ok" : "");
#ifdef TOUCH_GT911
  logTouchProbe();
#endif
#ifdef TOUCH_CST66XX
  if (_touch_ok) logTouchInfo();
#endif
#endif

#ifdef GUI_HW_KEYBOARD
  _kb_ok = s_keyboard.begin();
  mesh_log_line(MLOG_BOOT, "[gui] keyboard %s\n", _kb_ok ? "ok" : "none");
  #ifdef TDECK_PRO_KEYBOARD
  // Keys typed during an e-paper refresh are taken from the chip on every
  // pass, so its 10-event FIFO can't overflow (plan row 5). Harmless before
  // the chip answers: service() needs it.
  lvglSetBusyClient([]() { s_keyboard.service(); });
  lvglSetKeyWaiting([](uint32_t* at) { return s_keyboard.waiting(at); });
  // It reports its Shift, so a tapped Shift can undo a sentence-start
  // capital: it gets them (#2167). The T-Deck's keyboard can't, so doesn't.
  _shell.setKeyboardSentenceCaps(true);
  #endif
  _shell.setHardwareKeyboard(_kb_ok);   // only a flag before the shell is built
  if (_kb_ok) s_keyboard.setBacklight(keyboardBacklightFor(_screen == ScreenState::On));
  applyStickyKeys();   // before a key is read: raw mode, or key mode as before
#endif
#ifdef OFFBAND_BATT_PROBE
  logBatteryProbe(true);
#endif
#ifdef PIN_TRACKBALL_UP
  s_trackball.begin(PIN_TRACKBALL_UP, PIN_TRACKBALL_DOWN, PIN_TRACKBALL_LEFT, PIN_TRACKBALL_RIGHT);
#endif

  // USR pulls to ground when pressed; AUX does too, except where its env says
  // it's active-high.
  pinMode(PIN_USER_BTN, INPUT_PULLUP);
#ifdef PIN_USER_BTN_2
  pinMode(PIN_USER_BTN_2, PIN_USER_BTN_2_ACTIVE == HIGH ? INPUT_PULLDOWN : INPUT_PULLUP);
#endif

#ifdef PIN_BUZZER
  _buzzer.begin();
  _buzzer.quiet(_prefs ? _prefs->buzzer_quiet : false);
  _tones.begin(&_buzzer, the_mesh.dataStore(), _prefs);   // #2614
  _buzzer.startup();
#endif

  _started_at = millis();
  _last_input = _started_at;
  setCpuFrequencyMhz(cpuMhzFor(true));
  mesh_log_line(MLOG_BOOT, "[gui] screen on cpu=%u\n", (unsigned)getCpuFrequencyMhz());

  // Display › Theme and Look, as stored (Epic G, G3).
  if (_prefs) {
    _theme = shownTheme(_prefs->gui.theme);
    _look = Look(_prefs->gui.look);
    _accent_shown = _prefs->gui.accent;
  }
  // Display › Rotation (Epic H): the panel, touch and layout class, before
  // the first frame.
  _rotation = layoutFor(_prefs ? _prefs->gui.rotation : 0).rotation;
  if (_rotation != 0) lvglSetRotation(_rotation, GUI_PANEL_MADCTL);
  _shell.setLayout(layoutFor(_rotation));
  mesh_log_line(MLOG_BOOT, "[gui] rotation %u\n", (unsigned)_rotation);
  _shell.begin(themeTokens(_theme, _prefs ? _prefs->gui.accent : kDefaultAccent), _look, this);

  // The boot screen over it (G6): versions, setup's checks, and a line
  // only after an unclean reset.
  {
    char version[48], reset_line[48] = "";
    // #2383: the first argument is bootVersionLine's `meshcore` parameter, so
    // it takes MESHCORE_VERSION; the Offband half is the splash's own form.
    bootVersionLine(MESHCORE_VERSION, offband::offbandShortVersion(), version, sizeof version);
    const uint8_t attempt = board.safeBootAttempt();
    const uint32_t code = board.getResetReason();
    if (uncleanBoot(code, attempt)) bootLine(attempt, board.safeBootLimit(), code, reset_line, sizeof reset_line);
    _boot.show(themeTokens(_theme, _accent_shown), version, reset_line, millis(),
               layoutClassFor(_rotation) == LayoutClass::B);
    _boot.update(bootFacts(), millis());
    mesh_log_line(MLOG_BOOT, "[gui] boot screen: %s%s%s\n", version, reset_line[0] ? " / " : "", reset_line);
  }
  _next_status = _next_screen = 0;
  loop();   // fill the first frame before the backlight comes up
  lv_refr_now(nullptr);
  panel->setBrightness(litPercent());
}

// Display › Brightness while lit; GUI_DIM_PERCENT while dim.
uint8_t UITask::litPercent() const { return _prefs ? _prefs->gui.brightness : 100; }

// Display › Dim after; 0 never dims.
uint32_t UITask::dimMs() const { return _prefs ? uint32_t(_prefs->gui.dim_secs) * 1000 : GUI_DIM_AFTER_MS; }

// Idle time is the shorter of "since the last button" and LVGL's own "since
// the last touch", so either kind of input keeps the screen lit.
uint32_t UITask::idleMs(uint32_t now) const {
  uint32_t idle = now - _last_input;
  if (_touch_ok && _screen != ScreenState::Off) {
    uint32_t touch_idle = lv_disp_get_inactive_time(nullptr);
    if (touch_idle < idle) idle = touch_idle;
  }
  return idle;
}

static InputEvent clicksEvent(uint8_t n) {
  return n >= 3 ? InputEvent::UsrTripleClick : n == 2 ? InputEvent::UsrDoubleClick : InputEvent::UsrClick;
}

// A button acts at once, or, while the e-paper panel refreshes, once the glass
// shows the screen it was pressed against (#2674 D2).
void UITask::button(InputEvent ev, uint32_t now) {
  if (!lvglRefreshing()) {
    handle(ev, now);
  } else if (!_held_buttons.push({ev, now})) {
    mesh_log_line(MLOG_BOOT, "[gui] button lost: too many in one refresh\n");
  }
}

void UITask::pollButtons(uint32_t now) {
  if (!lvglRefreshing()) {
    ButtonPress b{};
    while (_held_buttons.pop(b)) handle(b.ev, b.at);
  }
  PressKind kind;
  if (_usr.update(digitalRead(PIN_USER_BTN) == LOW, now, &kind)) {
    if (kind != PressKind::Press) {
      // Clicks just before this hold go first, in the order they happened.
      if (uint8_t n = _usr_clicks.take()) button(clicksEvent(n), now);
      button(kind == PressKind::Hold ? InputEvent::UsrHold : InputEvent::UsrLongHold, now);
    } else if (kTrackballPress) {
      // The T-Deck: USR is the trackball's press. The ball steps, so a click
      // selects, at once, with no multi-click wait (tester bench, #1730).
      button(InputEvent::TrackPress, now);
    } else if (kUsrClicksAtOnce || _screen == ScreenState::Off || _shell.locked() || _shell.stepping()) {
      // A dark or locked screen acts on the click itself, without waiting
      // out the multi-click window. So does a screen where USR steps, and
      // every screen on a board with AUX (owner, 2026-10-17, #1534): fast
      // clicks are fast steps, never a double ("previous", AUX's job) or a
      // triple (the buzzer, AUX held 3 s there).
      button(InputEvent::UsrClick, now);
    } else {
      _usr_clicks.click(now);
    }
  }
  if (uint8_t n = _usr_clicks.poll(now, _usr.isDown())) button(clicksEvent(n), now);
#ifdef PIN_USER_BTN_2
  if (_aux.update(digitalRead(PIN_USER_BTN_2) == PIN_USER_BTN_2_ACTIVE, now, &kind)) {
    button(kind == PressKind::Press  ? InputEvent::AuxPress
           : kind == PressKind::Hold ? InputEvent::AuxHold
                                     : InputEvent::AuxLongHold,
           now);
  }
#endif
}

void UITask::attachTouch() {
#if defined(PIN_TOUCH_SDA) && defined(PIN_TOUCH_SCL)
  TouchMapping m = {GUI_TOUCH_SWAP_XY != 0, GUI_TOUCH_MIRROR_X != 0, GUI_TOUCH_MIRROR_Y != 0,
                    uint16_t(_display->width()), uint16_t(_display->height())};
  lvglAttachTouch(s_touch, m);
#endif
}

#ifdef TOUCH_GT911
// What each GT911 address answered at the last probe (#1730 bench): whether
// it acked, and the product id bytes ("911" is 39 31 31).
void UITask::logTouchProbe() {
  for (uint8_t i = 0; i < 2; i++) {
    const Gt911Touch::Probe& p = s_touch.probe(i);
    mesh_log_line(MLOG_BOOT, "[gui] gt911 0x%02X ack=%d id_read=%d id=%02x %02x %02x %02x\n", i ? 0x14 : 0x5D,
                  int(p.acked), int(p.id_read), p.id[0], p.id[1], p.id[2], p.id[3]);
  }
}
#endif

#ifdef TOUCH_CST66XX
// The chip's info block, as begin() read it (#2110): which firmware the
// panel runs and the resolution it reports in.
void UITask::logTouchInfo() {
  const offband::gui::HynInfo& i = s_touch.info();
  mesh_log_line(MLOG_BOOT, "[gui] cst66xx type=%08lx fw=%08lx proj=%08lx res=%ux%u int=%d rst=%d\n",
                (unsigned long)i.chip_type, (unsigned long)i.fw_ver, (unsigned long)i.project_id, unsigned(i.res_x),
                unsigned(i.res_y), int(PIN_TOUCH_INT), int(PIN_TOUCH_RST));
}
#endif

// A touch chip that didn't answer at boot may still be starting: look again
// every 2 s for the first minute, as for the keyboard.
void UITask::pollTouchLate(uint32_t now) {
#if defined(TOUCH_GT911) || defined(TOUCH_CST66XX)
  if (!_gui_ok || _touch_ok || now > 60000 || now - _touch_probed < 2000) return;
  _touch_probed = now;
  if (!startTouch()) return;
  _touch_ok = true;
  attachTouch();
  mesh_log_line(MLOG_BOOT, "[gui] touch %s ok (late)\n", kTouchChip);
  #ifdef TOUCH_GT911
  logTouchProbe();
  #else
  logTouchInfo();
  #endif
#else
  (void)now;
#endif
}

void UITask::pollKeys(uint32_t now) {
  (void)now;
#ifdef GUI_HW_KEYBOARD
  // The T-Deck keyboard holds one key until it's read, so a key typed before the
  // last one is read can be lost: poll every 10 ms (a one-byte read is about
  // 0.3 ms of the bus). A few per pass, so a stuck bus can't hold the loop.
  if (!_kb_ok) {
    // Its own chip may still be booting when the GUI starts, or it stopped
    // answering (#2861): the driver looks again every 2 s until it answers.
    if ((_kb_ok = s_keyboard.retry(now))) {   // re-asks for raw mode if Sticky keys is on
      mesh_console_line(MLOG_BOOT, "[gui] keyboard found\n");
      _shell.setHardwareKeyboard(true);
      s_keyboard.setBacklight(keyboardBacklightFor(_screen == ScreenState::On));
      applyStickyKeys();
      _shell.keyboardModeChanged();   // Display › Keyboard's rows, if they're open
    }
  } else if (now - _kb_polled >= 10 && !lvglRefreshing()) {
    // During an e-paper refresh the keys stay in the driver's queue, which the
    // port keeps filling: they act once the glass shows the screen they were
    // typed at (#2674 D2).
    _kb_polled = now;
    for (uint8_t i = 0; i < 4; i++) {
  #ifdef TDECK_PRO_KEYBOARD
      // A touch from the refresh made before this key goes first: the tap may
      // open the field it is typed in.
      uint32_t key_ms = 0, touch_ms = 0;
      if (lvglTouchWaiting(&touch_ms)) {
        s_keyboard.service();
        if (!keyGoesFirst(s_keyboard.waiting(&key_ms), key_ms, true, touch_ms)) break;
      }
  #endif
      bool repeat = false, tapped_shift = false;
      const uint8_t b = s_keyboard.read(&repeat, &tapped_shift);
      if (!b) break;
      // A held key's symbol (#1740) swaps the letter its press typed, and only
      // in the field that letter went into. Anywhere else it's nothing: the
      // letter already acted, and a second key would act twice.
      if (const uint8_t was = s_keyboard.replaces()) {
        if (_screen != ScreenState::Off && !_boot.open() && _shell.replaceTyped(char(was), char(b))) {
          lvglNoteKey();
          _last_input = now;
          _next_screen = 0;
        }
        continue;
      }
      const KeyKind k = classifyKey(b);
      if (k == KeyKind::None) continue;
      lvglNoteKey();   // the refresh that shows it waits the short gap (#2164)
      // An open text field takes the key; on a dark screen, Lock or the boot
      // screen it is ordinary input (it wakes, or Enter opens).
      if (_screen != ScreenState::Off && !_boot.open() && _shell.typeKey(k, char(b), tapped_shift)) {
        _last_input = now;
        _next_screen = 0;
        continue;
      }
      // A Backspace repeat is never Back, or holding it past an empty field's
      // start would walk out of the screen (#2150). An empty message draft
      // takes even a single press (#2166).
      if (repeat) continue;
      handle(k == KeyKind::Enter       ? InputEvent::KeyEnter
             : k == KeyKind::Backspace ? InputEvent::KeyBackspace
                                       : InputEvent::KeyOther,
             now);
    }
    if (!s_keyboard.present()) {   // a read above got no answer (#2861)
      _kb_ok = false;
      mesh_console_line(MLOG_BOOT, "[gui] keyboard lost: no answer, looking for it every 2 s\n");
      _shell.setHardwareKeyboard(false);   // the on-screen keys, until it's back
      _shell.keyboardModeChanged();
    }
  #ifdef TDECK_KEYBOARD
    // Epic Q (#1740): a fallback to key mode happens inside a read, so it's
    // noticed and logged here, once.
    // Logged again once at 15 s: the boot line is written before USB serial is
    // up, so a capture opened after boot never sees it. mesh_console_line, not
    // mesh_log_line: a radio with capture saved off must still show it.
    const uint8_t mode = uint8_t(s_keyboard.mode());
    const bool relog = !_kb_mode_relogged && now >= 15000;
    if (mode != _kb_mode_seen || relog) {
      if (relog) _kb_mode_relogged = true;
      static const char* const kModeName[] = {"key", "raw", "key (no raw mode in this keyboard)"};
      mesh_console_line(MLOG_BOOT, "[gui] keyboard mode %s, sticky keys %s, hold for symbols %s\n",
                        kModeName[mode < 3 ? mode : 0], _prefs && _prefs->gui.sticky_keys ? "on" : "off",
                        _prefs && _prefs->gui.hold_symbols ? "on" : "off");
      if (mode != _kb_mode_seen) {
        _kb_mode_seen = mode;
        // In raw mode the keyboard reports its Shift as the T-Deck Pro's does,
        // so it gets sentence-start capitals too (owner, 2026-12-27). Key mode
        // can't tell a tapped Shift from none, so a capital couldn't be undone.
        _shell.setKeyboardSentenceCaps(s_keyboard.mode() == TDeckKeyboard::Mode::Raw);
        _shell.keyboardModeChanged();   // Display › Keyboard's rows, if they're open
      }
    }
  #endif
    // The compose marks follow the latches. On e-paper a mark waits the short
    // key gap, as a letter does (#2164).
    const uint8_t latch = latchedMods();
    if (latch != _kb_latch_seen) {
      _kb_latch_seen = latch;
      _shell.setLatchedMods(latch);
      if (_shell.composing()) lvglNoteKey();   // elsewhere there is no mark to refresh for
    }
  }
#endif
#ifdef PIN_TRACKBALL_UP
  static const InputEvent kTrack[TDeckTrackball::kDirs] = {InputEvent::TrackUp, InputEvent::TrackDown,
                                                           InputEvent::TrackLeft, InputEvent::TrackRight};
  for (uint8_t d = 0; d < TDeckTrackball::kDirs; d++) {
    const uint32_t pulses = s_trackball.take(TDeckTrackball::Dir(d));
    // A ball rolled in a pocket must not light the screen: a dark screen
    // drops the pulses, and USR or a key wakes it.
    if (_screen == ScreenState::Off) {
      _track_carry[d] = 0;
  #ifdef OFFBAND_GUI_PERF
      (void)s_trackball.takeRises(TDeckTrackball::Dir(d));   // dropped with the pulses
  #endif
      continue;
    }
    const uint8_t steps = trackballSteps(pulses, TRACKBALL_PULSES_PER_STEP, &_track_carry[d]);
  #ifdef OFFBAND_GUI_PERF
    const uint32_t rises = s_trackball.takeRises(TDeckTrackball::Dir(d));
    if (pulses || rises) {
      if (!_tb_first) _tb_first = now;
      _tb_last = now;
      // Totals only: an edge between the two takes lands its pulse and its
      // rise in different polls, so falls are worked out once per roll.
      _tb_edges[d] += pulses;   // pulses counts every edge
      _tb_rises[d] += rises;
      _tb_steps[d] += steps;
    }
  #endif
    for (uint8_t n = steps; n; n--) {
      handle(kTrack[d], now);
    }
  }
  #ifdef OFFBAND_GUI_PERF
  // One line per roll, 300 ms after its last edge, on the console so a radio
  // with capture saved off still shows it: steps should equal falls plus
  // rises, one per notch (#1727).
  if (_tb_first && now - _tb_last >= 300) {
    static const char* const kName[4] = {"up", "down", "left", "right"};
    for (uint8_t d = 0; d < 4; d++) {
      if (!_tb_edges[d] && !_tb_rises[d]) continue;
      const uint32_t falls = _tb_edges[d] > _tb_rises[d] ? _tb_edges[d] - _tb_rises[d] : 0;
      mesh_console_line(MLOG_BOOT, "[gui] trackball %s falls=%lu rises=%lu steps=%lu ms=%lu\n", kName[d],
                        (unsigned long)falls, (unsigned long)_tb_rises[d], (unsigned long)_tb_steps[d],
                        (unsigned long)(_tb_last - _tb_first));
      _tb_edges[d] = _tb_rises[d] = _tb_steps[d] = 0;
    }
    _tb_first = 0;
  }
  #endif
#endif
}

void UITask::handle(InputEvent ev, uint32_t now) {
  const Action a = mapInput(ev, _screen != ScreenState::Off, _pocket_locked);
#ifdef OFFBAND_GUI_PERF
  // Diag builds: which inputs arrive and what they do, for a bench run where
  // nobody is watching the screen (#1730). The first 200 only.
  static uint8_t s_logged = 0;
  if (s_logged < 200) {
    s_logged++;
    mesh_log_line(MLOG_BOOT, "[gui] input ev=%d action=%d\n", int(ev), int(a));
  }
#endif
  if (a == Action::None) return;
  _last_input = now;
  // Any press ends the boot screen. CLI rescue, pocket lock and the buzzer
  // still act; a move or an open doesn't, on a screen not yet seen.
  const bool booting = _boot.open();
  if (booting) _boot.close();
  if (a == Action::PocketLock) {
    _pocket_locked = true;
    applyScreen(ScreenState::Off);
    return;
  }
  _pocket_locked = false;
  applyScreen(ScreenState::On);   // a wake from off shows Lock

  switch (a) {
    case Action::Wake:
      return;
    case Action::ToggleBuzzer:
      toggleBuzzer();
      return;
    case Action::Open:
      // As on stock MeshCore: a USR long press in the first 8 s after boot
      // enters CLI rescue.
      if (ev == InputEvent::UsrHold && now - _started_at < 8000) {
        the_mesh.enterCLIRescue();
        return;
      }
      break;
    default:
      break;
  }
  if (booting) return;
  _shell.action(a);
  _next_screen = 0;   // show the result now, not at the next 1 s refresh
}

bool UITask::buzzerQuiet() {
#ifdef PIN_BUZZER
  return _buzzer.isQuiet();
#else
  return true;
#endif
}

void UITask::toggleBuzzer() {
#ifdef PIN_BUZZER
  _buzzer.quiet(!_buzzer.isQuiet());
  if (!_buzzer.isQuiet()) notify(UIEventType::ack);
  if (_prefs) {
    _prefs->buzzer_quiet = _buzzer.isQuiet();
    _prefs_dirty = true;   // saved when idle, like every GUI pref (Epic D gate)
  }
#endif
}

void UITask::applyBuzzerMute(bool quiet) {
#ifdef PIN_BUZZER
  _buzzer.quiet(quiet);
#else
  (void)quiet;
#endif
}

void UITask::applyScreen(ScreenState s) {
  if (s == _screen) return;
  GuiPanel* panel = static_cast<GuiPanel*>(_display);
  if (s == ScreenState::Off) {
#ifdef GUI_PANEL_EINK
    // E-paper keeps its image with no power, so "off" would leave the last
    // screen readable: the lock screen goes on the glass first (#2218).
    if (_gui_ok) {
      const bool was_locked = _shell.locked();
      _shell.showLock();
      const uint32_t ms = lvglPaintBeforeSleep();
      mesh_log_line(MLOG_BOOT, "[gui] lock on the glass before sleep: %s, %lu ms\n",
                    was_locked ? "already locked" : "locked now", (unsigned long)ms);
    }
#endif
    panel->turnOff();
  } else {
    if (_screen == ScreenState::Off) {
      // A screen that went dark comes back locked (design: Lock).
      _shell.showLock();
      _next_screen = 0;
      panel->turnOn();
#ifndef GUI_PANEL_EINK
      lv_obj_invalidate(lv_scr_act());  // redraw what the sleeping panel lost
#endif
      // E-paper: the glass already shows Lock, painted before it slept. The
      // panel's next refresh is full anyway (it forgot its image asleep).
    }
    panel->setBrightness(s == ScreenState::Dim ? GUI_DIM_PERCENT : litPercent());
  }
  const bool lit = s != ScreenState::Off;
  if ((_screen == ScreenState::Off) != !lit) setCpuFrequencyMhz(cpuMhzFor(lit));
  _screen = s;
#ifdef GUI_HW_KEYBOARD
  // The keys light with the screen and go dark when it dims (tester bench, #1730).
  if (_kb_ok) s_keyboard.setBacklight(keyboardBacklightFor(s == ScreenState::On));
#endif
  mesh_log_line(MLOG_BOOT, "[gui] screen %s cpu=%u\n", screenName(s), (unsigned)getCpuFrequencyMhz());
}

bool UITask::gpsEnabled() const {
  if (!_sensors) return false;
  const int num = _sensors->getNumSettings();
  for (int i = 0; i < num; i++) {
    if (strcmp(_sensors->getSettingName(i), "gps") == 0) return strcmp(_sensors->getSettingValue(i), "1") == 0;
  }
  return false;   // no GPS setting: no module
}

uint8_t UITask::battPercent() const {
  const uint16_t full = (_prefs && _prefs->batt_full_mv) ? _prefs->batt_full_mv : uint16_t(BATT_MAX_MILLIVOLTS);
  const uint16_t mv = _batt.seeded() ? _batt.value() : getBattMilliVolts();
  // #2313: a board's gauge, which knows the cell's capacity, before the curve.
  return uint8_t(offband::displayBatteryPercent(board.getBattPercent(), mv, BATT_MIN_MILLIVOLTS, full));
}

// Epic L (#1610): the zone the GUI shows the time in, set here or from the
// one-time prompt, and saved with the other prefs when idle.
void UITask::setZone(int index) {
  if (!_prefs) return;
  _prefs->ui_tz = uint8_t(offband::tz::isSet(index) ? index : offband::tz::kNotSet);
  _prefs_dirty = true;
}

// The zone the radio's position suggests: the last fix's, which the sensors
// keep after the fix goes (or one set under Node › Position). A live fix
// alone came and went indoors while the screen was dark, and the prompt
// never showed (bench, 2026-10-18).
int UITask::gpsZone() {
  GeoPos p{};
  if (!ownPos(&p)) return offband::tz::kNotSet;
  return zoneForPosition(p.lat_e6, p.lon_e6);
}

// Epic M (#1661): the readings the phone's telemetry request gets, from the
// same querySensors() call, at most every 5 s (Home asks each second).
void UITask::refreshSensors() {
  const uint32_t now = millis();
  if (_sens_at != 0 && now - _sens_at < 5000) return;
  _sens_at = now ? now : 1;
  // A sensor writes up to about 21 bytes (BME680: five fields); 16 of them
  // fit. CayenneLPP refuses a field that doesn't fit rather than cutting it.
  static CayenneLPP lpp(400);
  lpp.reset();
  sensors.querySensors(TELEM_PERM_ENVIRONMENT, lpp);
  _sens_n = decodeLpp(lpp.getBuffer(), lpp.getSize(), _sens, kSensMax);
}

size_t UITask::sensorReadings(SensorReading* out, size_t max) {
  refreshSensors();
  const size_t n = _sens_n < max ? _sens_n : max;
  memcpy(out, _sens, n * sizeof *out);
  return n;
}

int UITask::sensorCount() { return sensors.activeSensorCount(); }

// The SHT's channel, preferred for temperature and humidity (owner's
// Field_Compass rule); 0 without one.
uint8_t UITask::climateChannel() {
  const char* names[16];
  const int n = sensors.activeSensorCount() < 16 ? sensors.activeSensorCount() : 16;
  for (int i = 0; i < n; i++) names[i] = sensors.activeSensorName(i);
  return preferredClimateChannel(names, size_t(n), uint8_t(TELEM_CHANNEL_SELF + 1));
}

const char* UITask::sensorName(uint8_t channel) {
  return sensors.activeSensorName(int(channel) - (TELEM_CHANNEL_SELF + 1));
}

// The GPS section: whether it has a fix and with how many satellites, and
// the fix's altitude. Never the position (Node › Position shows that). `next` is when
// Power save tries again, empty when nothing is waiting.
bool UITask::gpsLines(char* fix, size_t fn, char* alt, size_t an, char* next, size_t nn) {
  if (nn > 0) next[0] = '\0';
#if ENV_INCLUDE_GPS == 1
  if (!sensors.gpsDetected()) return false;
  snprintf(alt, an, "—");
  if (!gpsEnabled()) {
    // #2430: from the setting. "Off" is the setting being Off; a Power-save sleep says so.
    const offband::GpsMode mode = the_mesh.gpsMode();
    const char* v = gpsShownValue(mode, the_mesh.gpsActivity(), false, the_mesh.guiFixType());
    if (mode == offband::GpsMode::PowerSave) {
      snprintf(fix, fn, "Power save · %s", v);
      // When it tries next: here, not on the home tile (owner, 2026-12-03).
      gpsNextTry(the_mesh.gpsActivity(), the_mesh.gpsWaitRemainingS(), next, nn);
    } else {
      snprintf(fix, fn, "%s", v);
    }
    return true;
  }
  LocationProvider* loc = sensors.getLocationProvider();
  const unsigned sats = loc ? unsigned(loc->satellitesCount()) : 0;
  snprintf(fix, fn, "%s · %u sats", gpsValue(true, the_mesh.guiFixType()), sats);
  const long mm = (loc && loc->isValid()) ? loc->getAltitude() : 0;   // 0: none reported yet
  if (mm != 0) snprintf(alt, an, "%ld m", mm / 1000);
  return true;
#else
  (void)fix; (void)fn; (void)alt; (void)an; (void)next;
  return false;
#endif
}

// Which the copy names: GPS with a fix now, else the kept lat/lon.
bool UITask::gpsLiveFix() {
#if ENV_INCLUDE_GPS == 1
  LocationProvider* gps = sensors.getLocationProvider();
  return gps && gpsEnabled() && gps->isValid();
#else
  return false;
#endif
}

uint32_t UITask::utcNow() { return rtc_clock.getCurrentTime(); }

StatusReadings UITask::statusReadings(uint32_t now) {
  StatusReadings r{};
  formatClock(_prefs ? _prefs->ui_tz : 0, rtc_clock.getCurrentTime(), r.clock, sizeof r.clock, clock12h());
  r.utc = !offband::tz::isSet(_prefs ? _prefs->ui_tz : 0);

  MsgStore& store = the_mesh.guiStore();
  r.unread = store.ready() ? store.totalUnread() : uint32_t(_unread > 0 ? _unread : 0);

  const SnrMedian& snr = the_mesh.guiMetrics().snr;
  r.lora_heard = !snr.empty();
  r.bars = r.lora_heard ? signalBars(snr.median(), _prefs ? _prefs->sf : 12) : 0;

  r.ble = bleIcon(isBluetoothEnabled(), isBluetoothConnected());
#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  r.wifi = wifiIcon(wifi_link.wanted(), wifi_link.state());
#else
  r.wifi = WifiIcon::Hidden;
#endif

  // Time without a fix counts from when GPS was turned on, so enabling it
  // late doesn't start it red.
  const bool gps_on = gpsEnabled();
  if (gps_on && !_gps_was_on) _gps_on_at = now;
  _gps_was_on = gps_on;
  const FixTracker& fix = the_mesh.guiFix();
  const uint32_t since_on = (now - _gps_on_at) / 1000;
  uint32_t without = since_on;
  if (fix.everFixed() && fix.secsSinceLost(now) < since_on) without = fix.secsSinceLost(now);
  r.gps = gpsIcon(gps_on, the_mesh.guiFixType(), without);

  r.batt_pct = battPercent();
#ifdef PIN_SD_CS
  r.sd = the_mesh.guiSd().icon();   // Epic I: green, red, or none
#endif
  return r;
}

#ifdef PIN_SD_CS
// Settings -> SD card (Epic I #1705).
void UITask::sdView(SdView* out) {
  *out = SdView{};
  GuiSd& sd = the_mesh.guiSd();
  out->state = sd.state();
  out->waiting = sd.waiting(the_mesh.guiStore());
  if (out->state != SdState::Working) return;
  out->usage_ok = sd.usage(&out->total, &out->free_bytes);
  out->on_card = sd.messagesOnCard();
  uint64_t cap = 0;
  const char* fs = nullptr;
  if (sd.describe(&cap, &fs)) {
    char size[16];
    sdSizeText(cap, size, sizeof size);
    snprintf(out->card, sizeof out->card, "%s · %s", size, fs ? fs : "FAT");
  }
}

bool UITask::sdFormat() {
  return the_mesh.guiSd().format(millis(), the_mesh.guiStore());
}
#endif

void UITask::homeData(HomeData* d) {
  memset(d, 0, sizeof *d);
  const char* node = _prefs ? _prefs->node_name : "";
  displayText(node, strlen(node), d->name, sizeof d->name);
  keySummary(the_mesh.self_id.pub_key, d->key, sizeof d->key);

  HomeCell* cell = d->cells;
  formatFreq(_prefs ? _prefs->freq : 0, cell[0].value, sizeof cell[0].value);
  radioSub(_prefs ? _prefs->sf : 0, _prefs ? _prefs->bw : 0, _prefs ? _prefs->cr : 0, cell[0].sub,
           sizeof cell[0].sub);

  // Heard: contacts with a packet since boot, by type.
  MetricsHub& m = the_mesh.guiMetrics();
  uint16_t rpt = 0, room = 0, chat = 0;
  ContactInfo ci;
  // The iterator skips the anonymous-request slots at the front of the
  // table; getContactByIdx doesn't, so a 0..getNumContacts() walk read those
  // and missed the newest contacts (#1550).
  ContactsIterator it = the_mesh.startContactsIterator();
  while (it.hasNext(&the_mesh, ci)) {
    const ContactStat* st = m.contacts.find(ci.id.pub_key);
    if (!st || !st->heard) continue;
    if (ci.type == ADV_TYPE_REPEATER) rpt++;
    else if (ci.type == ADV_TYPE_ROOM) room++;
    else if (ci.type == ADV_TYPE_CHAT) chat++;
  }
  snprintf(cell[1].value, sizeof cell[1].value, "%u", unsigned(rpt + room + chat));
  heardSub(rpt, room, chat, cell[1].sub, sizeof cell[1].sub);

  MsgStore& store = the_mesh.guiStore();
  snprintf(cell[2].value, sizeof cell[2].value, "%lu", (unsigned long)(store.ready() ? store.totalUnread() : 0));
  unreadSub(store, cell[2].sub, sizeof cell[2].sub);

  const bool gps_on = gpsEnabled();
#if ENV_INCLUDE_GPS == 1
  // #2430: the setting first, so a Power-save sleep reads "Asleep", never "Off".
  snprintf(cell[3].value, sizeof cell[3].value, "%s",
           gpsShownValue(the_mesh.gpsMode(), the_mesh.gpsActivity(), gps_on, the_mesh.guiFixType()));
#else
  snprintf(cell[3].value, sizeof cell[3].value, "%s", gpsValue(gps_on, the_mesh.guiFixType()));
#endif
  uint8_t sats = 0;
  LocationProvider* loc = sensors.getLocationProvider();
  if (gps_on && loc) sats = uint8_t(loc->satellitesCount());
  gpsSub(sats, offband::tz::clockSet(rtc_clock.getCurrentTime()), cell[3].sub, sizeof cell[3].sub);
  if (!gps_on) cell[3].sub[0] = '\0';

  snprintf(cell[4].value, sizeof cell[4].value, "%u%%", unsigned(battPercent()));
  const uint16_t batt_mv = _batt.seeded() ? _batt.value() : getBattMilliVolts();
  // #2731: a charger with power that won't charge says so here, in place of the uptime.
  if (board.isChargeBlocked()) batteryBlockedSub(batt_mv, cell[4].sub, sizeof cell[4].sub);
  else batterySub(batt_mv, millis() / 1000, cell[4].sub, sizeof cell[4].sub);

  formatAirtime(m.airtime.dutyPermille(millis()), cell[5].value, sizeof cell[5].value);
  snprintf(cell[5].sub, sizeof cell[5].sub, "tx, last hour");
  // Epic M (owner pick 5a): with a sensor found, the last cell is their
  // consolidated reading instead.
  if (sensorCount() > 0) {
    static SensorReading r[kSensMax];
    const size_t n = sensorReadings(r, kSensMax);
    char v[sizeof cell[5].value], s[sizeof cell[5].sub];
    if (sensorSummary(r, n, _prefs && _prefs->gui.temp_f, v, sizeof v, s, sizeof s, climateChannel())) {
      memcpy(cell[5].value, v, sizeof v);
      memcpy(cell[5].sub, s, sizeof s);
      d->sensors = true;
    }
  }
}

void UITask::lockData(LockData* d) {
  memset(d, 0, sizeof *d);
  const int zone = _prefs ? _prefs->ui_tz : 0;
  const uint32_t now = rtc_clock.getCurrentTime();
  formatClock(zone, now, d->clock, sizeof d->clock, clock12h());
  char date[24];
  formatDate(zone, now, date, sizeof date);
  if (date[0]) {
    snprintf(d->sub, sizeof d->sub, "%s · %s · %u%%", date, _prefs ? _prefs->node_name : "", unsigned(battPercent()));
  } else {
    snprintf(d->sub, sizeof d->sub, "%s · %u%%", _prefs ? _prefs->node_name : "", unsigned(battPercent()));
  }
  zoneLockText(zone, d->zone, sizeof d->zone);
  d->zone_unset = !offband::tz::isSet(zone);
}

void UITask::openLoraPopover() {
  const SnrMedian& snr = the_mesh.guiMetrics().snr;
  LoraReadings r{};
  r.packets = snr.size();
  r.snr_db = snr.median();
  r.rssi = int16_t(radio_driver.getLastRSSI());
  r.noise = int16_t(radio_driver.getNoiseFloor());
  r.sf = _prefs ? _prefs->sf : 12;
  _shell.status().openPopover(r, millis());
  _last_input = millis();
}

// Home's Send advert: a flood advert, as the phone app's "Advert (flood)".
void UITask::sendAdvert() {
  const uint32_t now = millis();
  if (!_advert.press(now)) return;
  const bool ok = the_mesh.cmdSendAdvert(true) == CmdResult::Ok;
  _advert.result(ok, now);
  _shell.setAdvertState(_advert.state(now));
  mesh_log_line(MLOG_BOOT, "[gui] advert %s\n", ok ? "sent" : "not sent");
}

const MsgStore& UITask::store() { return the_mesh.guiStore(); }

int UITask::channelSlot(int thread) {
  const Thread* th = the_mesh.guiStore().threadAt(thread);
  if (!th || ThreadKind(th->kind) != ThreadKind::Channel) return -1;
  ChannelDetails ch;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    if (the_mesh.getChannel(i, ch) && memcmp(ch.channel.secret, th->key, sizeof ch.channel.secret) == 0) return i;
  }
  return -1;
}

// Channels have a per-channel mode (GuiPrefs, B6); DMs and rooms always alert.
NotifyMode UITask::threadMode(int thread) {
  const int slot = channelSlot(thread);
  return (slot >= 0 && _prefs) ? _prefs->gui.channelMode(uint8_t(slot)) : NotifyMode::All;
}

// The bell's sheet (D6): the channel's mode, kept in the GUI prefs (B6).
void UITask::setThreadMode(int thread, NotifyMode m) {
  const int slot = channelSlot(thread);
  if (slot < 0 || !_prefs || _prefs->gui.channelMode(uint8_t(slot)) == m) return;
  _prefs->gui.setChannelMode(uint8_t(slot), m);
  _prefs_dirty = true;   // saved when idle (#1472's rule for internal flash)
  mesh_log_line(MLOG_BOOT, "[gui] channel %d notify %u\n", slot, unsigned(m));
}

void UITask::threadOpened(int thread) {
  MsgStore& store = the_mesh.guiStore();
  const Thread* th = store.threadAt(thread);
  if (!th || th->unread == 0) return;
  if (ThreadKind(th->kind) != ThreadKind::Channel) the_mesh.guiMetrics().contacts.markRead(th->key);
  store.markRead(thread);
  the_mesh.guiStoreFlash().indexChanged(millis());   // written when idle (#1472)
}

// The conversation header's route line: a channel shows how many repeats of
// your last message were heard (plan §9 #13); a DM or room the contact's path.
void UITask::routeMeta(int thread, char* out, size_t n) {
  const MsgStore& store = the_mesh.guiStore();
  const Thread* th = store.threadAt(thread);
  if (!th || !n) {
    if (n) out[0] = '\0';
    return;
  }
  if (ThreadKind(th->kind) == ThreadKind::Channel) {
    uint32_t seqs[16];
    const size_t k = store.threadMessages(thread, seqs, 16);
    for (size_t i = k; i > 0; i--) {
      const MsgRecord* m = store.msg(seqs[i - 1]);
      if (m && m->own) {
        if (m->echoes) {
          snprintf(out, n, "flood · %u", unsigned(m->echoes));
          return;
        }
        break;
      }
    }
    snprintf(out, n, "flood");
    return;
  }
  const ContactInfo* ci = the_mesh.lookupContactByPubKey(th->key, PUB_KEY_SIZE);
  if (!ci || ci->out_path_len == OUT_PATH_UNKNOWN) {
    snprintf(out, n, "flood");
    return;
  }
  const unsigned hops = ci->out_path_len & 63;
  if (hops == 0) snprintf(out, n, "direct");
  else snprintf(out, n, "direct · %u hop%s", hops, hops == 1 ? "" : "s");
}

// ------------------------------------------------------------- Compose (D5)

// A channel message goes out as "<name>: <text>" inside the 160-byte text
// payload, so the name and ": " come off the top (as compose::budget).
size_t UITask::composeBudget(int thread) {
  const Thread* th = the_mesh.guiStore().threadAt(thread);
  if (!th || ThreadKind(th->kind) != ThreadKind::Channel) return kMsgTextMax;
  const size_t name = _prefs ? strlen(_prefs->node_name) : 0;
  return name + 2 < kMsgTextMax ? kMsgTextMax - name - 2 : 0;
}

const char* UITask::cannedText(int i) {
  return (_prefs && i >= 0 && i < int(kCannedCount)) ? _prefs->gui.canned[i] : "";
}

size_t UITask::recentSenders(int thread, const char** out, size_t max) {
  return the_mesh.guiSenders().list(thread, out, max);
}

bool UITask::sendDirect(int thread, const char* text, uint32_t timestamp, uint8_t attempt, uint32_t* timeout_ms) {
  const Thread* th = the_mesh.guiStore().threadAt(thread);
  if (!th) return false;
  ContactInfo* to = the_mesh.lookupContactByPubKey(th->key, PUB_KEY_SIZE);
  if (!to) return false;
  bool flood = false;
  uint32_t ack = 0, est = 0;
  const CmdResult r = the_mesh.cmdSendDirect(*to, timestamp, attempt, text, false, &flood, &ack, &est);
  *timeout_ms = est ? est : 10000;
  return r == CmdResult::Ok;
}

bool UITask::sendText(int thread, const char* text, size_t len) {
  MsgStore& store = the_mesh.guiStore();
  const Thread* th = store.threadAt(thread);
  if (!th || len == 0 || len > kMsgTextMax) return false;
  char buf[kMsgTextMax + 1];
  memcpy(buf, text, len);
  buf[len] = '\0';
  const uint32_t now = rtc_clock.getCurrentTime();

  if (ThreadKind(th->kind) == ThreadKind::Channel) {
    const int slot = channelSlot(thread);
    const bool ok = slot >= 0 && the_mesh.cmdSendChannel(uint8_t(slot), now, buf, len) == CmdResult::Ok;
    mesh_log_line(MLOG_BOOT, "[gui] channel send %s\n", ok ? "ok" : "failed");
    return ok;
  }
  // Every device DM is tracked to delivered or failed, so with no free slot
  // it isn't sent (Compose says "Not sent") rather than left "sending…".
  DmRetry* slot = nullptr;
  for (DmRetry& r : _dm) {
    if (!r.active()) {
      slot = &r;
      break;
    }
  }
  uint32_t timeout = 0;
  if (!slot || !sendDirect(thread, buf, now, 0, &timeout)) {
    mesh_log_line(MLOG_BOOT, "[gui] dm send failed%s\n", slot ? "" : " (8 awaiting ACK)");
    return false;
  }
  // The store kept it as Sending (#1464); watch for its ACK.
  const uint32_t seq = store.findOwn(thread, buf, len);
  if (seq) slot->start(seq, millis(), timeout);
  mesh_log_line(MLOG_BOOT, "[gui] dm send ok, ack timeout %lums\n", (unsigned long)timeout);
  return true;
}

uint8_t UITask::dmAttempt(uint32_t seq) {
  for (const DmRetry& r : _dm) {
    if (r.active() && r.seq() == seq) return r.attempt();
  }
  return 0;
}

// Held on a DM that wasn't delivered: a fresh round of tries, sent as a
// resend (same timestamp) so a recipient that did get it sees a repeat.
void UITask::resend(uint32_t seq) {
  MsgStore& store = the_mesh.guiStore();
  const MsgRecord* m = store.msg(seq);
  if (!m || !m->own || Delivery(m->delivery) != Delivery::Failed || dmAttempt(seq)) return;
  char buf[kMsgTextMax + 1];
  memcpy(buf, m->text, m->text_len);
  buf[m->text_len] = '\0';
  uint32_t timeout = 0;
  if (!sendDirect(m->thread, buf, m->time, 1, &timeout)) return;
  for (DmRetry& r : _dm) {
    if (!r.active()) {
      r.start(seq, millis(), timeout);
      break;
    }
  }
  mesh_log_line(MLOG_BOOT, "[gui] dm resend\n");
}

void UITask::pollDmRetries(uint32_t now) {
  MsgStore& store = the_mesh.guiStore();
  for (DmRetry& r : _dm) {
    if (!r.active()) continue;
    const uint32_t seq = r.seq();   // poll() clears it on Fail
    const MsgRecord* m = store.msg(seq);
    // Gone counts as done; so does a DM held as a request or refused (Epic Z, dmSettled).
    const bool delivered = !m || dmSettled(Delivery(m->delivery));
    switch (r.poll(now, delivered)) {
      case DmRetry::Step::Resend: {
        char buf[kMsgTextMax + 1];
        memcpy(buf, m->text, m->text_len);
        buf[m->text_len] = '\0';
        uint32_t timeout = 10000;
        sendDirect(m->thread, buf, m->time, r.attempt(), &timeout);
        r.resent(now, timeout);
        mesh_log_line(MLOG_BOOT, "[gui] dm retry %u/%u\n", unsigned(r.attempt()), unsigned(kDmAttempts));
        break;
      }
      case DmRetry::Step::Fail: {
        store.setDelivery(seq, Delivery::Failed);
        the_mesh.guiStoreFlash().ringChanged(millis());
        the_mesh.guiStoreChanged(seq);
        // Messages & alerts › Clear path on max retry: the next send floods
        // and finds a route again.
        const Thread* th = m ? store.threadAt(m->thread) : nullptr;
        ContactInfo* ci = th ? the_mesh.lookupContactByPubKey(th->key, PUB_KEY_SIZE) : nullptr;
        const bool clear = ci && _prefs && _prefs->gui.clear_path_on_fail;
        if (clear) the_mesh.cmdResetPath(*ci);
        mesh_log_line(MLOG_BOOT, "[gui] dm not delivered%s\n", clear ? "; path cleared" : "");
        break;
      }
      default:
        break;
    }
  }
}

// ------------------------------------------------------------- Nodes (E)

// Every contact as a list row. Last heard is the contact's advert time on
// our clock (ContactInfo::lastmod, kept across reboots); SNR and unread come
// from the GUI's per-contact stats, which start empty at boot.
const NodeRow* UITask::nodeRows(size_t* total) {
  *total = 0;
  if (!_node_rows || !_node_keys) {
    // Both or neither: a half-made pair is freed so the next call tries again.
    if (!_node_rows) _node_rows = static_cast<NodeRow*>(heap_caps_malloc(sizeof(NodeRow) * MAX_CONTACTS, MALLOC_CAP_SPIRAM));
    if (!_node_keys) _node_keys = static_cast<uint8_t(*)[32]>(heap_caps_malloc(32 * MAX_CONTACTS, MALLOC_CAP_SPIRAM));
    if (!_node_rows || !_node_keys) {
      heap_caps_free(_node_rows);
      heap_caps_free(_node_keys);
      _node_rows = nullptr;
      _node_keys = nullptr;
      return nullptr;
    }
  }
  const uint32_t now = rtc_clock.getCurrentTime();
  const bool clock_ok = offband::tz::clockSet(now);
  ContactInfo ci;
  size_t n = 0;
  // Every contact, as the phone's list walks them: past the anonymous-request
  // slots (see homeData, #1550).
  ContactsIterator it = the_mesh.startContactsIterator();
  while (n < MAX_CONTACTS && it.hasNext(&the_mesh, ci)) {
    if (ci.type == ADV_TYPE_NONE) continue;   // an empty slot
    fillNodeRow(ci, _node_rows[n], _node_keys[n], now, clock_ok);
    n++;
  }
  *total = n;
  return _node_rows;
}

void UITask::fillNodeRow(const ContactInfo& ci, NodeRow& r, uint8_t* key_copy, uint32_t now, bool clock_ok) {
  memcpy(key_copy, ci.id.pub_key, 32);
  snprintf(r.name, sizeof r.name, "%s", ci.name);
  r.key = key_copy;
  r.kind = nodeKind(ci.type);
  r.out_path_len = ci.out_path_len;
  // A clock stepped back (a GPS or phone sync) reads as "now", not "never".
  r.heard = clock_ok && ci.lastmod != 0;
  r.heard_age_s = (r.heard && now >= ci.lastmod) ? now - ci.lastmod : 0;
  const ContactStat* st = the_mesh.guiMetrics().contacts.find(ci.id.pub_key);
  r.snr_known = st && st->heard;
  r.snr_db = r.snr_known ? st->snr_db : 0;
  // Unread from the store, as Chats counts it (it survives a reboot).
  const MsgStore& store = the_mesh.guiStore();
  const int t = store.find(ci.type == ADV_TYPE_ROOM ? ThreadKind::Room : ThreadKind::Direct, ci.id.pub_key,
                           PUB_KEY_SIZE);
  const Thread* th = store.threadAt(t);
  r.unread = th ? th->unread : 0;
  r.lat_e6 = ci.gps_lat;
  r.lon_e6 = ci.gps_lon;
}

// ------------------------------------------------------------ Setup (G)

bool UITask::clock12h() const { return _prefs && _prefs->gui.clock_12h; }

// A contact added (an advert heard from a node not yet known): one chirp,
// once a second at most. The first count after boot only sets the baseline.
void UITask::pollNewNodes(uint32_t now) {
  static uint32_t s_next = 0;
  if (int32_t(now - s_next) < 0) return;
  s_next = now + 1000;
  const int n = the_mesh.getNumContacts();
  const bool more = _contacts_seen >= 0 && n > _contacts_seen;
  _contacts_seen = n;
  if (!more || !_prefs || !_prefs->gui.notify_on || !_prefs->gui.notify_new_node) return;
  mesh_log_line(MLOG_BOOT, "[gui] new node: %d contacts\n", n);
#ifdef PIN_BUZZER
  _buzzer.play("node:d=16,o=6,b=180:c,g");
#endif
}

GuiPrefs& UITask::guiPrefs() {
  static GuiPrefs s_none;   // before begin(): defaults, never saved
  return _prefs ? _prefs->gui : s_none;
}

// A GUI setting changed: saved when idle (#1472), and the Display ones now.
void UITask::prefsChanged() {
  if (!_prefs) return;
  _prefs->gui.sanitize();
  _prefs_dirty = true;
  // Display › Rotation (Epic H): the panel turns and every screen rebuilds in
  // the new layout class at once.
  const uint16_t rotation = layoutFor(_prefs->gui.rotation).rotation;
  if (rotation != _rotation) {
    _rotation = rotation;
    lvglSetRotation(_rotation, GUI_PANEL_MADCTL);
    _shell.setLayout(layoutFor(_rotation));
    mesh_log_line(MLOG_BOOT, "[gui] rotation %u\n", (unsigned)_rotation);
  }
  const ThemeId theme = shownTheme(_prefs->gui.theme);
  const Look look = Look(_prefs->gui.look);
  if (theme != _theme || look != _look || _prefs->gui.accent != _accent_shown) {
    _theme = theme;
    _look = look;
    _accent_shown = _prefs->gui.accent;
    _shell.setTheme(themeTokens(_theme, _accent_shown), _look);
  }
  if (_screen == ScreenState::On) static_cast<GuiPanel*>(_display)->setBrightness(litPercent());
  applyStickyKeys();   // Display › Keyboard takes effect at once
}

// Epic Q (#1740): the setting to the keyboard. Cheap to repeat: the driver
// does nothing when the mode already matches.
void UITask::applyStickyKeys() {
#ifdef GUI_HW_KEYBOARD
  if (_prefs) s_keyboard.configure(_prefs->gui.sticky_keys != 0, _prefs->gui.hold_symbols != 0);
#endif
}

// One Display › Keyboard setting's row state: the setting, unless the
// keyboard can't. The T-Deck's needs raw mode, which older keyboard firmware
// lacks; the T-Deck Pro's chip always reports its matrix (#2860).
ShellModel::StickyKeys UITask::rawKeyFeature(uint8_t setting) {
#ifdef GUI_HW_KEYBOARD
  if (!_kb_ok || !_prefs) return StickyKeys::Absent;
  if (!setting) return StickyKeys::Off;
  #ifdef TDECK_KEYBOARD
  if (s_keyboard.mode() == TDeckKeyboard::Mode::NoRaw) return StickyKeys::Refused;
  #endif
  return StickyKeys::On;
#else
  (void)setting;
  return StickyKeys::Absent;   // no keyboard on this board
#endif
}

ShellModel::StickyKeys UITask::stickyKeys() { return rawKeyFeature(_prefs ? _prefs->gui.sticky_keys : 0); }

ShellModel::StickyKeys UITask::holdSymbols() { return rawKeyFeature(_prefs ? _prefs->gui.hold_symbols : 0); }

// Only the T-Deck's raw mode reports Alt as Alt; the T-Deck Pro's types the
// key's symbol (#2866).
bool UITask::altPicksReply() {
#ifdef TDECK_KEYBOARD
  return _kb_ok && s_keyboard.mode() == TDeckKeyboard::Mode::Raw;
#else
  return false;
#endif
}

uint8_t UITask::latchedMods() {
#ifdef TDECK_KEYBOARD
  if (_kb_ok && s_keyboard.mode() == TDeckKeyboard::Mode::Raw) {
    return offband::gui::latchBits(s_keyboard.shift(), s_keyboard.sym(), s_keyboard.alt());
  }
#elif defined(TDECK_PRO_KEYBOARD)
  if (_kb_ok) return s_keyboard.latched();
#endif
  return 0;
}

bool UITask::pressCaughtInRefresh() { return lvglPressCaughtInRefresh(); }   // #2430

NodeSettings UITask::nodeSettings() {
  NodeSettings s{};
  if (!_prefs) return s;
  snprintf(s.name, sizeof s.name, "%s", _prefs->node_name);
#if ENV_INCLUDE_GPS == 1
  s.gps_mode = the_mesh.gpsMode();   // #2361: the stored mode, resolved as the badge reads it  // gps-writer: view model read
  s.gps_power_save = MyMesh::gpsPowerSaveAvailable();
#else
  s.gps_mode = _prefs->gps_enabled ? offband::GpsMode::On : offband::GpsMode::Off;   // gps-writer: view model read
#endif
  s.gps_on = s.gps_mode != offband::GpsMode::Off;
  s.gps_secs = _prefs->gps_interval;
  if (_sensors) {   // the fix while there is one, else the position set here
    s.lat_e6 = int32_t(lround(_sensors->node_lat * 1e6));
    s.lon_e6 = int32_t(lround(_sensors->node_lon * 1e6));
  }
  s.share_location = _prefs->advert_loc_policy != ADVERT_LOC_NONE;
  s.extra_acks = _prefs->multi_acks != 0;
  s.tel_base = _prefs->telemetry_mode_base;
  s.tel_loc = _prefs->telemetry_mode_loc;
  s.tel_env = _prefs->telemetry_mode_env;
  s.manual_add = (_prefs->manual_add_contacts & 1) != 0;
  s.auto_bits = _prefs->autoadd_config;
  s.auto_hops = _prefs->autoadd_max_hops;
  s.contacts = uint16_t(the_mesh.getNumContacts());
  s.contacts_max = MAX_CONTACTS;
  return s;
}

// Applied at once, as the phone's commands would set them; written when
// the page is left (owner pick a).
void UITask::setNodeSettings(const NodeSettings& s) {
  if (!_prefs) return;
  if (s.name[0]) snprintf(_prefs->node_name, sizeof _prefs->node_name, "%s", s.name);
#if ENV_INCLUDE_GPS == 1
  const offband::GpsPrefsWrite gps_write =
      offband::gpsPrefsWrite(the_mesh.gpsMode(), s.gps_mode, _prefs->gps_interval, s.gps_secs);
#else
  _prefs->gps_enabled = s.gps_on ? 1 : 0;   // gps-writer: a build with no GPS, so no guard
#endif
  _prefs->gps_interval = s.gps_secs;
  if (_sensors && !s.gps_on && latOk(s.lat_e6) && lonOk(s.lon_e6)) {   // with GPS on, the fix wins
    _sensors->node_lat = s.lat_e6 / 1e6;
    _sensors->node_lon = s.lon_e6 / 1e6;
  }
  _prefs->advert_loc_policy = s.share_location ? ADVERT_LOC_SHARE : ADVERT_LOC_NONE;
  _prefs->multi_acks = s.extra_acks ? 1 : 0;
  _prefs->telemetry_mode_base = s.tel_base & 0x03;
  _prefs->telemetry_mode_loc = s.tel_loc & 0x03;
  _prefs->telemetry_mode_env = s.tel_env & 0x03;
  _prefs->manual_add_contacts = uint8_t((_prefs->manual_add_contacts & ~1) | (s.manual_add ? 1 : 0));
  _prefs->autoadd_config = s.auto_bits;
  _prefs->autoadd_max_hops = s.auto_hops > 64 ? 64 : s.auto_hops;
#if ENV_INCLUDE_GPS == 1
  // #2361: a new mode through setGpsMode(), as the badge does: it writes gps_enabled and
  // the mode byte together (Off keeps the byte, so Off then On returns to Power save),
  // saves, and applies. A new interval alone just applies.
  if (gps_write == offband::GpsPrefsWrite::Mode) the_mesh.setGpsMode(s.gps_mode, "Settings > Node > GPS picker");
  else if (gps_write == offband::GpsPrefsWrite::Interval) the_mesh.applyGpsPrefs();
#endif
  _prefs_dirty = true;
}

void UITask::radioStats(RadioStats* out) {
  out->uptime_secs = millis() / 1000;
  out->tx_air_secs = the_mesh.getTotalAirTime() / 1000;
  out->noise_floor = int16_t(radio_driver.getNoiseFloor());
  out->snr_x4 = int(radio_driver.getLastSNR() * 4);
  out->rssi = int(radio_driver.getLastRSSI());
  out->recv = radio_driver.getPacketsRecv();
  out->sent_flood = the_mesh.getNumSentFlood();
  out->sent_direct = the_mesh.getNumSentDirect();
}

const uint8_t* UITask::selfKey() { return the_mesh.self_id.pub_key; }

void UITask::savePrefsNow() {
  if (!_prefs_dirty) return;
  _prefs_dirty = false;
  const uint32_t t0 = millis();
  the_mesh.savePrefs();
  mesh_log_line(MLOG_BOOT, "[gui] prefs saved on leaving Settings: %lums\n", (unsigned long)(millis() - t0));
}

uint16_t UITask::screenOffSecs() {
  return offband::screenOffSecsShown(_prefs ? _prefs->ui_screen_secs : 0, GUI_OFF_AFTER_MS);
}

void UITask::setScreenOffSecs(uint16_t secs) {
  if (!_prefs) return;
  _prefs->ui_screen_secs = secs;
  _prefs_dirty = true;
}

bool UITask::buzzerOn() { return !buzzerQuiet(); }

#ifdef PIN_BUZZER
// #2616: Settings › Sounds and a channel's Sound. Every rule lives in the engine and the
// slot store, so a pick here and a SET from the client store exactly the same bytes.
int UITask::listTunes(uint8_t* ids, int max) {
  return offband::gui::listTuneIds([this](uint8_t id) { return _tones.listed(id); }, ids, max);
}

void UITask::tuneLabel(uint8_t id, char* out, size_t n) {
  offband::tuneLabel(the_mesh.dataStore(), id, out, n);
}

uint8_t UITask::eventTune(offband::ToneEvent ev) {
  uint8_t stored = 0, effective = offband::kTuneSilent;
  _tones.eventTone(uint8_t(ev), stored, effective);
  return effective;
}

bool UITask::setEventTune(offband::ToneEvent ev, uint8_t id) {
  if (!_tones.setEventTone(uint8_t(ev), id)) return false;   // the client's own rule
  _prefs_dirty = true;   // saved when idle, and on leaving the page (savePrefsNow)
  return true;
}

// A preview plays even with notifications off: it is the person asking to hear it. The
// buzzer switch still silences it (the tune rows can't be opened while it is off).
void UITask::previewTune(uint8_t id) { _tones.preview(id); }

void UITask::stopTune() { _tones.stop(); }

bool UITask::channelTune(int thread, uint8_t* stored) {
  const int slot = channelSlot(thread);
  ChannelDetails ch;
  if (slot < 0 || !the_mesh.getChannel(uint8_t(slot), ch) || ch.name[0] == 0) return false;
  *stored = ch.tune;
  return true;
}

// The one writer of a channel's tune, as the client's CHTUNE SET (#1525): a no-op writes
// no flash.
bool UITask::setChannelTune(int thread, uint8_t stored) {
  const int slot = channelSlot(thread);
  return slot >= 0 && the_mesh.setChannelTune(uint8_t(slot), stored);
}
#endif

void UITask::setBuzzerOn(bool on) {
  if (buzzerOn() != on) toggleBuzzer();   // saves the pref, and chirps when it comes on
}

// ------------------------------------------------------- Boot screen (G6)

BootFacts UITask::bootFacts() {
  BootFacts f{};
  DataStore* ds = the_mesh.guiDataStore();
  const DataStore::PrefsLoad pl = ds ? ds->prefsLoad() : DataStore::PrefsDefaults;
  f.prefs = pl == DataStore::PrefsFromFile ? PrefsSource::File
          : pl == DataStore::PrefsMigrated ? PrefsSource::Migrated
                                           : PrefsSource::Defaults;
#if defined(USE_SX1262)
  f.radio = "SX1262";
#elif defined(USE_SX1268)
  f.radio = "SX1268";
#elif defined(USE_SX1276)
  f.radio = "SX1276";
#elif defined(USE_LR1110)
  f.radio = "LR1110";
#else
  f.radio = "LoRa";
#endif
#if ENV_INCLUDE_GPS == 1
  f.gps_built = true;
  f.gps_on = the_mesh.gpsMode() != offband::GpsMode::Off;   // #2430: the setting, not the receiver
  f.gps_seen = sensors.gpsDetected();
#endif
  f.contacts = uint16_t(the_mesh.getNumContacts());
  f.contacts_max = MAX_CONTACTS;
#ifdef BLE_PIN_CODE
  f.ble_built = true;
  f.ble_on = isBluetoothEnabled();
  f.phone = isBluetoothConnected();
#endif
  return f;
}

// ------------------------------- Connectivity, Power, Debug, About (G5)

#if defined(OFFBAND_CUTOFF_TO_SAFEBOOT)
// #2648: the board chooses when to stop, so it has time to say why. E-paper keeps the
// frame with no power, so this screen stays up while the board is dark: the battery is
// low, the reading, and that charging starts it again. The words and layout are
// SafeBoot's own (SafeBootEinkScreen.h), so both ways a low cell darkens the board read
// the same. Returns how long the glass took, 0 when nothing reached it.
uint32_t UITask::paintLowBatteryScreen(uint16_t mv) {
  if (!_gui_ok) return 0;
  applyScreen(ScreenState::On);
  lv_obj_t* m = lv_obj_create(lv_layer_top());
  if (!m) return 0;
  lv_obj_remove_style_all(m);
  lv_obj_set_size(m, LV_PCT(100), LV_PCT(100));
  lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(m, lv_color_white(), 0);
  char volts[offband::kVoltsTextLen];
  offband::formatVolts(mv, volts, sizeof volts);
  offband::SafeBootScreenLine lines[8];
  const size_t n = offband::safeBootScreenLines(volts, lines, sizeof lines / sizeof lines[0]);
  const lv_coord_t h = lv_disp_get_ver_res(nullptr);
  for (size_t i = 0; i < n; i++) {
    lv_obj_t* l = shell::label(m, lines[i].size >= 3 ? FontRole::Title : FontRole::Body, 0x000000, lines[i].text);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, lv_coord_t(lines[i].y * h / offband::kSafeBootScreenH));
  }
#ifdef GUI_PANEL_EINK
  return lvglPaintBeforeSleep();   // one full refresh, now, not when the pacer gets to it
#else
  lv_refr_now(nullptr);   // a TFT goes dark with the board: keep the words up a moment
  delay(3000);
  return 0;
#endif
}
#endif

// The older screens' words (ui-new), lit for 3 s, then the board powers off.
// #2648: with OFFBAND_CUTOFF_TO_SAFEBOOT, a screen that says how to recover, then
// SafeBoot's sleep, which starts the board again once the cell is charged.
void UITask::lowBatteryShutdown(uint16_t mv) {
  mesh_log_line(MLOG_BOOT, "[gui] low battery %u mV: shutting down\n", unsigned(mv));
  offband::crashLogShutdown("low-battery", mv);
  savePending();
  the_mesh.flushPending();   // contacts and messages, as a reboot does
#if defined(OFFBAND_CUTOFF_TO_SAFEBOOT)
  // The old path's 3 s message never reached the e-paper: lv_refr_now() fills the frame
  // buffer, and nothing pushed it to the glass before the power-off (D1, #2568).
  const uint32_t glass_ms = paintLowBatteryScreen(mv);
  mesh_log_line(MLOG_BOOT, "[gui] low-battery screen on the glass: %lu ms\n", (unsigned long)glass_ms);
#ifdef PIN_BUZZER
  _buzzer.shutdown();
  const uint32_t t_tune = millis();   // fail-safe: never held up by the tune
  while (_buzzer.isPlaying() && millis() - t_tune < 2500) _buzzer.loop();
#endif
  if (_display) static_cast<GuiPanel*>(_display)->turnOff();   // not applyScreen(): that paints the lock
  SafeBoot::restartIntoSleep();
#else
  if (_gui_ok) {   // the words are best effort; the power-off isn't
    applyScreen(ScreenState::On);
    lv_obj_t* m = lv_obj_create(lv_layer_top());
    if (m) {
      lv_obj_remove_style_all(m);
      lv_obj_set_size(m, LV_PCT(100), LV_PCT(100));
      lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(m, lv_color_black(), 0);
      lv_obj_t* l = shell::label(m, FontRole::Title, 0xFFFFFF, "Low Battery.\nShutting Down!");
      lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_center(l);
      lv_refr_now(nullptr);
      delay(3000);
    }
  }
#ifdef PIN_BUZZER
  _buzzer.shutdown();
  const uint32_t t0 = millis();   // fail-safe: never held up by the tune
  while (_buzzer.isPlaying() && millis() - t0 < 2500) _buzzer.loop();
#endif
  board.powerOff();
#endif  // OFFBAND_CUTOFF_TO_SAFEBOOT
}

void UITask::deviceInfo(DeviceInfo* d) {
  *d = DeviceInfo{};
  d->ble_on = isBluetoothEnabled();
  d->ble_reason = bleOffReason();
  d->phone = isBluetoothConnected();
#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  d->wifi_built = true;
  d->wifi_on = wifi_link.mode() != offband::WifiMode::Off;
  d->wifi_off_after_restart = _wifi_off_after_restart;
  d->wifi_job = !d->wifi_on && wifi_link.wanted();
  d->wifi_state = wifi_link.state();
  d->wifi_reason = wifi_link.offReason();
  snprintf(d->wifi_ssid, sizeof d->wifi_ssid, "%s", wifi_link.ssid());
  wifi_link.address(d->wifi_addr, sizeof d->wifi_addr);
#endif
  d->pin_stored = _prefs ? _prefs->ble_pin : 0;
  d->pin_active = the_mesh.getBLEPin();
  d->batt_mv = _batt.seeded() ? _batt.value() : getBattMilliVolts();
  d->batt_pct = battPercent();
  d->full_mv = (_prefs && _prefs->batt_full_mv) ? _prefs->batt_full_mv : uint16_t(BATT_MAX_MILLIVOLTS);
  d->full_pinned = _prefs && _prefs->batt_full_user;
  d->cap_stock = board.getStockBatteryCapacity();
  if (d->cap_stock) {
    const uint16_t pref = _prefs ? _prefs->batt_capacity_mah : 0;
    d->cap_mah = offband::power::batteryCapacityTarget(pref, d->cap_stock);
    d->cap_set = offband::power::batteryCapacityValid(pref);
  }
#ifdef AUTO_SHUTDOWN_MILLIVOLTS
  d->shutdown_mv = AUTO_SHUTDOWN_MILLIVOLTS;
#endif
  d->log_index = _prefs ? uint8_t(logIndex(_prefs->caplog_enabled, _prefs->caplog_level)) : 0;
  d->boot_attempt = board.safeBootAttempt();
  d->boot_limit = board.safeBootLimit();
  d->reset_code = board.getResetReason();
#ifdef OFFBAND_VERSION
  snprintf(d->offband, sizeof d->offband, "%s",
           strncmp(OFFBAND_VERSION, "offband-", 8) == 0 ? OFFBAND_VERSION + 8 : OFFBAND_VERSION);
#endif
  // #2383: the field is named `meshcore` and shown next to `offband` above, so
  // it is the base alone. It used to be FIRMWARE_VERSION, which was the base
  // plus a commit hash -- right by accident, and wrong the moment that macro
  // became the composed Offband-first string.
  snprintf(d->meshcore, sizeof d->meshcore, "%s", MESHCORE_VERSION);
#if defined(OFFBAND_GIT_SHA) && defined(OFFBAND_BUILD_DATE)
  buildText(OFFBAND_GIT_SHA, OFFBAND_BUILD_DATE, d->build, sizeof d->build);
#endif
  snprintf(d->model, sizeof d->model, "%s", board.getManufacturerName());
  d->msgs = store().count();
  d->msgs_cap = store().capacity();
  d->contacts = uint16_t(the_mesh.getNumContacts());
  d->contacts_max = MAX_CONTACTS;
}

// Live, and stored (#2117). Every start still goes through the memory rule in
// WifiLink; touching the switch clears "Off after a restart".
void UITask::setWifiOn(bool on) {
#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
  storeWifiSwitch(on);
  _wifi_off_after_restart = false;
  wifi_link.setMode(on ? offband::WifiMode::AlwaysOn : offband::WifiMode::Off);
  mesh_log_line(MLOG_BOOT, "[gui] wifi %s\n", on ? "on" : "off");
#else
  (void)on;
#endif
}

#if defined(OFFBAND_WIFI_LINK) && defined(ESP32)
// Settings › Connectivity › Network: WifiLink does the work, a pass of the loop at a time.
void UITask::wifiListOpen() { wifi_link.openList(); }
void UITask::wifiListClose() { wifi_link.closeList(); }
void UITask::wifiLookAgain() { wifi_link.lookAgain(); }
offband::WifiLook UITask::wifiLook() { return wifi_link.look(); }
const offband::WifiNetworkList* UITask::wifiNetworks() { return wifi_link.networks(); }
void UITask::wifiPick(const char* ssid, const char* password) { wifi_link.pick(ssid, password); }
void UITask::wifiPickCancel() { wifi_link.cancelPick(); }
offband::WifiPick UITask::wifiPicked() {
  const offband::WifiPick p = wifi_link.picked();
  if (p == offband::WifiPick::Joined) _wifi_off_after_restart = false;   // joining turned it on
  return p;
}
offband::WifiJoinFail UITask::wifiPickFail() { return wifi_link.pickFail(); }
bool UITask::wifiPickSaved() { return wifi_link.pickSaved(); }
bool UITask::wifiSave(const char* ssid, const char* password) { return wifi_link.save(ssid, password); }
bool UITask::wifiForget() {
  if (!wifi_link.forget()) return false;
  _wifi_off_after_restart = false;   // off because it was asked for
  return true;
}
#endif

// Until the next boot, as the phone's own toggle on ui-new. Turning it on can be refused
// for lack of memory (#2944), so the log says what happened, not only what was asked.
void UITask::setBleOn(bool on) {
  if (on) enableBluetooth();
  else disableBluetooth();
  mesh_log_line(MLOG_BOOT, "[gui] bluetooth %s, now %s reason=%s\n", on ? "on" : "off",
                isBluetoothEnabled() ? "on" : "off", offband::bleOffReasonName(bleOffReason()));
}

// As the phone's CMD_SET_DEVICE_PIN: 0, or six digits. The next pairing uses
// it, with no reboot, and it is saved now rather than when idle: a PIN that a
// restart a moment later took back is one a phone can't pair with (#2222).
bool UITask::setBlePin(uint32_t pin) {
  if (!_prefs || (pin != 0 && !pinOk(pin))) return false;
  if (!the_mesh.setBlePin(pin)) return false;
  _prefs_dirty = true;
  savePrefsNow();
  mesh_log_line(MLOG_BOOT, "[gui] ble pin set (%s), in use now\n", pin ? "fixed" : "new each boot");
  return true;
}

bool UITask::setFullMv(uint16_t mv) {
  if (!_prefs || !offband::FullPointLearner::plausibleFullMv(mv)) return false;
  _prefs->batt_full_mv = mv;
  _prefs->batt_full_user = 1;
  _full_learner.reset();   // a pending window would otherwise overwrite it
  _prefs_dirty = true;
  return true;
}

void UITask::learnFullAgain() {
  if (!_prefs) return;
  _prefs->batt_full_mv = 0;
  _prefs->batt_full_user = 0;
  _full_learner.reset();   // watch again from the next charge
  _prefs_dirty = true;
}

// #2312: saved now, then given to the gauge, which writes only on a change.
// Saved first so that the gauge and the setting never disagree after a
// restart: the next boot applies the saved value again.
bool UITask::setBatteryCapacity(uint16_t mah) {
  const uint16_t stock = board.getStockBatteryCapacity();
  if (!_prefs || !stock) return false;
  if (mah != 0 && !offband::power::batteryCapacityValid(mah)) return false;
  _prefs->batt_capacity_mah = mah;
  _prefs_dirty = true;
  savePrefsNow();
  return board.setBatteryCapacity(offband::power::batteryCapacityTarget(mah, stock));
}

// The caplog switch the app and the CLI use; it writes the prefs itself.
bool UITask::setLogLevel(int index) {
  if (index < 0 || size_t(index) >= kLogCount) return false;
  const bool ok = the_mesh.setCaplogCapture(index > 0, index > 0 ? uint8_t(index) : MLOG_DEBUG);
  mesh_log_line(MLOG_BOOT, "[gui] serial log: %s%s\n", logName(index), ok ? "" : " (not saved)");
  return ok;
}

bool UITask::advertNow() {
  const bool ok = the_mesh.cmdSendAdvert(false) == CmdResult::Ok;
  mesh_log_line(MLOG_BOOT, "[gui] zero-hop advert: %s\n", ok ? "sent" : "busy");
  return ok;
}

// What the sensors' own sync takes (#152, #607): a plausible epoch from a GPS
// that's on. Without one, the phone sets the clock when it connects.
bool UITask::syncTimeFromGps() {
#if ENV_INCLUDE_GPS == 1
  LocationProvider* gps = sensors.getLocationProvider();
  if (gps && gpsEnabled()) {
    const long t = gps->getTimestamp();
    if (t >= long(GPS_CLOCK_SANE_MIN) && offband::plausibleEpoch(uint32_t(t))) {
      mesh::RTCClock* clk = the_mesh.getRTCClock();
      const uint32_t old_t = clk->getCurrentTime();
      clk->setCurrentTime(uint32_t(t));
      offband::logClockSet("gui-gps", old_t, uint32_t(t));
      return true;
    }
  }
#endif
  mesh_log_line(MLOG_BOOT, "[gui] sync time: no GPS time\n");
  return false;
}

// Before a restart or power-off: what is otherwise saved when idle.
void UITask::savePending() {
  if (_prefs_dirty) {
    _prefs_dirty = false;
    the_mesh.savePrefs();
  }
  if (_passwords_dirty) {
    _passwords_dirty = false;
    savePasswords();
  }
}

void UITask::reboot() {
  savePending();
  mesh_log_line(MLOG_BOOT, "[gui] reboot from Settings\n");
  the_mesh.cmdReboot();   // writes pending contacts and messages, then restarts
}

// Every contact back to flood, as Reset path does for one; one contacts
// write follows (cmdResetPath arms the lazy save).
uint16_t UITask::deleteAllPaths() {
  uint16_t n = 0;
  ContactsIterator it = the_mesh.startContactsIterator();
  ContactInfo ci;
  while (it.hasNext(&the_mesh, ci)) {
    ContactInfo* live = the_mesh.lookupContactByPubKey(ci.id.pub_key, PUB_KEY_SIZE);
    if (live && the_mesh.cmdResetPath(*live) == CmdResult::Ok) n++;
  }
  mesh_log_line(MLOG_BOOT, "[gui] paths deleted: %u\n", unsigned(n));
  return n;
}

// ----------------------------------------------------- channels (Epic R #1743)

int UITask::channelSlots(ChannelSlot* out, int max) {
  const int n = MAX_GROUP_CHANNELS < max ? MAX_GROUP_CHANNELS : max;
  for (int i = 0; i < n; i++) {
    ChannelDetails ch;
    const bool got = the_mesh.getChannel(i, ch);
    out[i].used = got && ch.name[0] != 0;
    if (out[i].used) memcpy(out[i].key, ch.channel.secret, kChannelKeyLen);
    else memset(out[i].key, 0, kChannelKeyLen);
  }
  return n;
}

// Through cmdSetChannel, the app's own path: the new channel gets the default
// notification mode (#1457), a tune (#1523) and its Chats thread (#1741).
int UITask::addChannel(int slot, const char* name, const uint8_t key[kChannelKeyLen]) {
  if (slot < 0 || slot >= MAX_GROUP_CHANNELS || !name || !name[0]) return -1;
  ChannelDetails held;
  if (the_mesh.getChannel(slot, held) && held.name[0] != 0 &&
      memcmp(held.channel.secret, key, kChannelKeyLen) == 0) {
    return the_mesh.guiThreadForChannelSlot(uint8_t(slot));   // already here: open it, keep its name
  }
  if (the_mesh.cmdSetChannel(uint8_t(slot), name, key) != CmdResult::Ok) return -1;
  return the_mesh.guiThreadForChannelSlot(uint8_t(slot));
}

void UITask::newChannelKey(uint8_t out[kChannelKeyLen]) { the_mesh.getRNG()->random(out, kChannelKeyLen); }

// ----------------------------------------------- Settings › Experimental (Epic Y #2632)

bool UITask::conferenceSwitch() { return _prefs && _prefs->gui.qcc; }

// On joins the badge's conference channels that are missing, in the badge's order,
// each through addChannel() (the app's own path: notification default, Chats
// thread), then the badge's per-channel tune where it has one, so #test and #echo
// arrive silent. Keys come from the names; test_channel_key pins them to the
// table's stored keys. Off removes nothing (owner, 2026-12-25).
void UITask::setConferenceSwitch(bool on, ConferenceResult* out) {
  ConferenceResult r{};
  if (_prefs) {
    _prefs->gui.qcc = on ? 1 : 0;
    prefsChanged();
  }
  if (on && _prefs) {
    constexpr int kN = offband::kQccPreflashChannelCount;
    static_assert(kN <= kConferenceMax, "the conference table outgrew the planner");
    uint8_t keys[kN][kChannelKeyLen];
    for (int i = 0; i < kN; i++) offband::hashtagChannelKey(offband::kQccPreflashChannels[i].name, keys[i]);
    ChannelSlot slots[MAX_GROUP_CHANNELS];
    const int count = channelSlots(slots, MAX_GROUP_CHANNELS);
    const ConferencePlan plan = planConferenceJoin(slots, count, keys, kN);
    r.already = plan.already;
    r.skipped = plan.skipped;
    for (int i = 0; i < kN; i++) {
      if (plan.slot[i] < 0) continue;
      const auto& c = offband::kQccPreflashChannels[i];
      if (addChannel(plan.slot[i], c.name, keys[i]) < 0) {
        r.skipped++;   // the slot was refused: say so rather than count it joined
        continue;
      }
      if (c.tune != offband::kChannelTuneUnset) the_mesh.setChannelTune(uint8_t(plan.slot[i]), c.tune);
      r.joined++;
    }
  }
  mesh_log_line(MLOG_BOOT, "[gui] conference %s: joined %d, held %d, skipped %d\n", on ? "on" : "off", r.joined,
                r.already, r.skipped);
  if (out) *out = r;
}

// #2642: the client's switch is this one. The Experimental page reads the pref when it
// is next drawn, so a page open at the time shows the new state on its next rebuild.
bool UITask::setConferenceFromApp(bool on, uint8_t* joined, uint8_t* already, uint8_t* skipped) {
  ConferenceResult r{};
  setConferenceSwitch(on, &r);
  auto clamp = [](int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); };
  *joined = clamp(r.joined);
  *already = clamp(r.already);
  *skipped = clamp(r.skipped);
  return conferenceSwitch();
}

// R3 (#1750). Private means neither Public nor a hashtag: only then is the key
// a secret worth showing, and only then is it gone for good on Leave.
bool UITask::channelOf(int thread, uint8_t key[kChannelKeyLen], bool* is_private) {
  const int slot = channelSlot(thread);
  if (slot < 0) return false;
  ChannelDetails ch;
  if (!the_mesh.getChannel(slot, ch) || ch.name[0] == 0) return false;
  memcpy(key, ch.channel.secret, kChannelKeyLen);
  bool shared = memcmp(key, offband::kPublicChannelKey, kChannelKeyLen) == 0;
  if (!shared && ch.name[0] == '#') {
    uint8_t derived[kChannelKeyLen];
    offband::hashtagChannelKey(ch.name, derived);
    shared = memcmp(key, derived, kChannelKeyLen) == 0;
  }
  if (is_private) *is_private = !shared;
  return true;
}

// The slot is emptied through cmdSetChannel, the app's own path: an empty
// name and a zero key, as the app's delete does.
bool UITask::leaveChannel(int thread) {
  const int slot = channelSlot(thread);
  if (slot < 0) return false;
  const uint8_t zero[kChannelKeyLen] = {};
  if (the_mesh.cmdSetChannel(uint8_t(slot), "", zero) != CmdResult::Ok) return false;
  threadOpened(thread);   // its unread count goes with it
  mesh_log_line(MLOG_BOOT, "[gui] channel left: slot %d thread %d\n", slot, thread);
  return true;
}

bool UITask::channelHeld(const uint8_t key[kChannelKeyLen]) {
  ChannelDetails ch;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    if (the_mesh.getChannel(i, ch) && ch.name[0] != 0 && memcmp(ch.channel.secret, key, kChannelKeyLen) == 0) {
      return true;
    }
  }
  return false;
}

RadioValues UITask::radioValues() {
  RadioValues v{};
  if (!_prefs) return v;
  v.freq_khz = uint32_t(lround(_prefs->freq * 1000.0));
  v.bw_hz = uint32_t(lround(_prefs->bw * 1000.0));
  v.sf = _prefs->sf;
  v.cr = _prefs->cr;
  v.tx_dbm = _prefs->tx_power_dbm;
  v.path_hash_mode = _prefs->path_hash_mode;
  v.repeat = _prefs->isRepeatEn();
  return v;
}

int8_t UITask::txMax() { return MAX_LORA_TX_POWER; }

// Through the same commands the phone uses: the radio first (it checks the
// values, and off-grid repeat against its frequencies), then TX power and
// the path hash mode, each only if it changed.
bool UITask::saveRadio(const RadioValues& v) {
  const RadioValues was = radioValues();
  if (v.freq_khz != was.freq_khz || v.bw_hz != was.bw_hz || v.sf != was.sf || v.cr != was.cr ||
      v.repeat != was.repeat) {
    const CmdResult r = the_mesh.cmdSetRadio(v.freq_khz, v.bw_hz, v.sf, v.cr, v.repeat);
    if (r != CmdResult::Ok) {
      mesh_log_line(MLOG_BOOT, "[gui] radio not saved (%u)\n", unsigned(r));
      return false;
    }
  }
  if (v.tx_dbm != was.tx_dbm && the_mesh.cmdSetTxPower(v.tx_dbm) != CmdResult::Ok) return false;
  if (v.path_hash_mode != was.path_hash_mode && the_mesh.cmdSetPathHashMode(v.path_hash_mode) != CmdResult::Ok) {
    return false;
  }
  mesh_log_line(MLOG_BOOT, "[gui] radio saved: %lu kHz bw %lu sf%u cr%u %d dBm path %u repeat %u\n",
                (unsigned long)v.freq_khz, (unsigned long)v.bw_hz, unsigned(v.sf), unsigned(v.cr), int(v.tx_dbm),
                unsigned(v.path_hash_mode), unsigned(v.repeat));
  return true;
}

// The Settings list's value column; Actions has none.
void UITask::setupSummary(SetPage page, char* out, size_t n) {
  out[0] = '\0';
  if (!_prefs) return;
  switch (page) {
    case SetPage::Node:
      snprintf(out, n, "%s", _prefs->node_name);
      break;
    case SetPage::Radio: {
      const RadioValues v = radioValues();
      radioSummary(v.freq_khz, v.sf, out, n);
      break;
    }
    case SetPage::Power:
      batteryNowText(_batt.seeded() ? _batt.value() : getBattMilliVolts(), battPercent(), out, n);
      break;
    case SetPage::Conn:
      snprintf(out, n, "Bluetooth %s", isBluetoothEnabled() ? "on" : "off");
      break;
    case SetPage::Debug:
      snprintf(out, n, "Log: %s", logName(logIndex(_prefs->caplog_enabled, _prefs->caplog_level)));
      break;
    case SetPage::Msg:
      snprintf(out, n, "%s", _prefs->gui.notify_on ? "On" : "Off");
      break;
    case SetPage::Sensors: {   // Epic M: "2 found · 71.5 °F", "None found"
      static SensorReading r[kSensMax];
      const size_t k = sensorReadings(r, kSensMax);
      sensorsListValue(sensorCount(), r, k, _prefs->gui.temp_f != 0, out, n, climateChannel());
      break;
    }
    case SetPage::Stats: {
      RadioStats st{};
      radioStats(&st);
      char pct[12];
      airtimeText(st.tx_air_secs, st.uptime_secs, pct, sizeof pct);
      snprintf(out, n, "%s air", pct);
      break;
    }
    case SetPage::Privacy:
      snprintf(out, n, "Location %s", _prefs->advert_loc_policy == ADVERT_LOC_NONE ? "off" : "on");
      break;
    case SetPage::Contacts:
      autoAddText(_prefs->manual_add_contacts & 1, _prefs->autoadd_config, out, n);
      break;
    case SetPage::Display:
      // The theme on screen: on e-paper, not the stored one it ignores (#2258).
      snprintf(out, n, "%s", themeName(uint8_t(shownTheme(_prefs->gui.theme))));
      break;
    case SetPage::Experimental:   // Epic Y (#2632): "On" once anything on the page is on (mockup 1)
      snprintf(out, n, "%s", _prefs->gui.qcc ? "On" : "Off");
      break;
    case SetPage::About:
#ifdef OFFBAND_VERSION
      snprintf(out, n, "%s", strncmp(OFFBAND_VERSION, "offband-", 8) == 0 ? OFFBAND_VERSION + 8 : OFFBAND_VERSION);
#endif
      break;
    default:
      break;
  }
}

// The GPS fix while there is one, else the position set in Setup: the
// sensors keep both in node_lat/lon (MyMesh seeds them from the prefs).
bool UITask::ownPos(GeoPos* out) {
  if (!_sensors) return false;
  *out = GeoPos{int32_t(lround(_sensors->node_lat * 1e6)), int32_t(lround(_sensors->node_lon * 1e6))};
  return hasPos(*out);
}

// ------------------------------------------------------- Node detail (E4)

namespace {

// A hop's hash as the hash size gives it: a hop's bytes in out_path, which
// are the first bytes of that repeater's key. The trace flags carry the size
// as a power of two; a 3-byte hash can't be traced.
int traceSizeCode(uint8_t hash_size) {
  return hash_size == 1 ? 0 : hash_size == 2 ? 1 : hash_size == 4 ? 2 : -1;
}

// "Hilltop-2" for a hop whose hash matches a contact, else its hash in hex.
void hopName(const uint8_t* hash, uint8_t size, char* out, size_t n) {
  ContactInfo* c = the_mesh.lookupContactByPubKey(hash, size);
  if (c && c->name[0]) {
    snprintf(out, n, "%s", c->name);
    return;
  }
  size_t o = 0;
  for (uint8_t i = 0; i < size && o + 2 < n; i++) o += snprintf(out + o, n - o, "%02x", hash[i]);
}

}  // namespace

bool UITask::nodeDetail(const uint8_t* key, NodeDetail* out) {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(key, PUB_KEY_SIZE);
  if (!ci) return false;
  const uint32_t now = rtc_clock.getCurrentTime();
  fillNodeRow(*ci, out->row, out->key, now, offband::tz::clockSet(now));
  const ContactStat* st = the_mesh.guiMetrics().contacts.find(ci->id.pub_key);
  out->rssi = st && st->heard ? st->rssi : 0;
  out->path[0] = '\0';
  out->can_trace = false;
  if (ci->out_path_len == OUT_PATH_UNKNOWN) return true;   // flood: no route yet

  // "path: You › Hilltop-2 › Wren": each hop, then the node.
  const uint8_t hops = ci->out_path_len & 63, size = uint8_t((ci->out_path_len >> 6) + 1);
  textf(out->path, sizeof out->path, "path: You");
  char name[32];
  for (uint8_t h = 0; h < hops && size_t(h + 1) * size <= MAX_PATH_SIZE; h++) {
    hopName(&ci->out_path[h * size], size, name, sizeof name);
    const size_t o = strlen(out->path);
    textf(out->path + o, sizeof out->path - o, " › %s", name);   // cut whole characters at the end
  }
  const size_t o = strlen(out->path);
  textf(out->path + o, sizeof out->path - o, " › %s", ci->name);
  // Trace: out along the route and back. A repeater turns it around itself;
  // anything else, at the last repeater before it.
  const bool turns = ci->type == ADV_TYPE_REPEATER;
  const size_t legs = size_t(hops) * 2 + (turns ? 1 : 0) - (turns || hops == 0 ? 0 : 1);
  out->can_trace = traceSizeCode(size) >= 0 && (hops > 0 || turns) && legs * size <= MAX_PATH_SIZE;
  return true;
}

void UITask::detailOpened(const uint8_t* key) {
  memcpy(_act_key, key, PUB_KEY_SIZE);
  for (NodeActRun& a : _acts) a = NodeActRun{};
  // A reply meant for an earlier detail mustn't land on this one.
  Reply r;
  ReplyBox& box = the_mesh.guiReplies();
  box.take(ReplyKind::Login, &r);
  box.take(ReplyKind::Status, &r);
  box.take(ReplyKind::Trace, &r);
}

bool UITask::startNodeAct(const uint8_t* key, NodeAct a, const char* password) {
  if (a == NodeAct::Count) return false;
  if (memcmp(key, _act_key, PUB_KEY_SIZE) != 0) detailOpened(key);
  NodeActRun& run = _acts[size_t(a)];
  if (run.view.state == ActView::Busy) return false;
  // Ping and Login share the mesh's one request slot (#1454): one at a time.
  if ((a == NodeAct::Ping && _acts[size_t(NodeAct::Login)].view.state == ActView::Busy) ||
      (a == NodeAct::Login && _acts[size_t(NodeAct::Ping)].view.state == ActView::Busy)) {
    return false;
  }
  ContactInfo* ci = the_mesh.lookupContactByPubKey(key, PUB_KEY_SIZE);
  if (!ci) return false;
  const uint32_t now = millis();
  bool flood = false;
  uint32_t tag = 0, est = 0;
  CmdResult res = CmdResult::Failed;
  Reply stale;
  switch (a) {
    case NodeAct::Ping:
      the_mesh.guiReplies().take(ReplyKind::Status, &stale);
      res = the_mesh.cmdStatusReq(*ci, &flood, &tag, &est);
      break;
    case NodeAct::Login:
      the_mesh.guiReplies().take(ReplyKind::Login, &stale);
      // An empty field tries the guest password (mockup 5).
      snprintf(_login_pw, sizeof _login_pw, "%s", password ? password : "");
      res = the_mesh.cmdLogin(*ci, _login_pw, &flood, &tag, &est);
      break;
    case NodeAct::Trace: {
      NodeDetail d;
      if (!nodeDetail(key, &d) || !d.can_trace) return false;
      const uint8_t hops = ci->out_path_len & 63, size = uint8_t((ci->out_path_len >> 6) + 1);
      uint8_t path[MAX_PATH_SIZE];
      size_t len = 0;
      for (uint8_t h = 0; h < hops; h++, len += size) memcpy(&path[len], &ci->out_path[h * size], size);
      if (ci->type == ADV_TYPE_REPEATER) {
        memcpy(&path[len], ci->id.pub_key, size);
        len += size;
      }
      const int back_from = ci->type == ADV_TYPE_REPEATER ? int(hops) - 1 : int(hops) - 2;
      for (int h = back_from; h >= 0; h--, len += size) memcpy(&path[len], &ci->out_path[h * size], size);
      tag = esp_random();
      the_mesh.guiReplies().take(ReplyKind::Trace, &stale);
      res = the_mesh.cmdTrace(tag, 0, uint8_t(traceSizeCode(size)), path, uint8_t(len), &est);
      break;
    }
    case NodeAct::Share:
      res = the_mesh.cmdShareContact(*ci);
      run.view = ActView{};
      run.view.state = res == CmdResult::Ok ? ActView::Ok : ActView::Failed;
      run.view.done_ms = now;
      mesh_log_line(MLOG_BOOT, "[gui] node share: %s\n", res == CmdResult::Ok ? "sent" : "not sent");
      return res == CmdResult::Ok;
    default:
      return false;
  }
  if (res != CmdResult::Ok) {
    mesh_log_line(MLOG_BOOT, "[gui] node act %u not sent (%u)\n", unsigned(a), unsigned(res));
    return false;
  }
  run.view = ActView{};
  run.view.state = ActView::Busy;
  run.started = now;
  run.deadline = now + (est ? est : 10000) + 2000;   // the send's own estimate, and a margin
  run.tag = tag;
  mesh_log_line(MLOG_BOOT, "[gui] node act %u sent (%s, %lums)\n", unsigned(a), flood ? "flood" : "direct",
                (unsigned long)est);
  return true;
}

void UITask::nodeActState(NodeAct a, ActView* out) {
  *out = a < NodeAct::Count ? _acts[size_t(a)].view : ActView{};
}

const char* UITask::savedPassword(const uint8_t* key) {
  loadPasswords();
  return _passwords.get(key);
}

int UITask::openDm(const uint8_t* key) {
  ContactInfo* ci = the_mesh.lookupContactByPubKey(key, PUB_KEY_SIZE);
  return ci ? the_mesh.guiThreadForContact(*ci) : -1;
}

// Epic Z Z4 (#2633): the radio's own requests, accept and decline (MyMesh does the work,
// the same way the client's commands do).
size_t UITask::introRequests(IntroReq* out, size_t max) {
  offband::intro_dm::IntroRequest r[8];
  const size_t n = the_mesh.introRequestList(r, max < 8 ? max : 8);
  for (size_t i = 0; i < n; i++) {
    static_assert(sizeof out[i].key == PUB_KEY_SIZE, "a request's key is a public key");
    static_assert(sizeof out[i].name == sizeof r[i].name, "IntroReq carries the whole name");
    memcpy(out[i].key, r[i].pub_key, PUB_KEY_SIZE);
    memcpy(out[i].name, r[i].name, sizeof out[i].name);
    out[i].held = r[i].held;
  }
  return n;
}

bool UITask::acceptIntro(const uint8_t* key) {
  const bool ok = the_mesh.acceptIntro(key);
  mesh_log_line(MLOG_BOOT, "[gui] request %02X%02X accept: %s\n", key[0], key[1], ok ? "added" : "contact list full");
  return ok;
}

void UITask::declineIntro(const uint8_t* key) {
  const size_t n = the_mesh.declineIntro(key);
  mesh_log_line(MLOG_BOOT, "[gui] request %02X%02X declined, %u held dropped\n", key[0], key[1], unsigned(n));
}

// Replies for the open detail's actions, and their timeouts.
void UITask::pollNodeActs(uint32_t now) {
  ReplyBox& box = the_mesh.guiReplies();
  Reply r;
  auto finish = [&](NodeActRun& run, bool ok, const Reply* rep) {
    run.view.state = ok ? ActView::Ok : ActView::Failed;
    run.view.done_ms = now;
    if (rep) {
      run.view.rtt_ms = rep->at_ms - run.started;
      run.view.len = rep->len < sizeof run.view.body ? rep->len : uint8_t(sizeof run.view.body);
      memcpy(run.view.body, rep->data, run.view.len);
    }
  };

  NodeActRun& ping = _acts[size_t(NodeAct::Ping)];
  if (ping.view.state == ActView::Busy) {
    if (box.take(ReplyKind::Status, &r) && memcmp(r.peer, _act_key, 4) == 0) {
      finish(ping, true, &r);
      mesh_log_line(MLOG_BOOT, "[gui] ping reply %lums\n", (unsigned long)ping.view.rtt_ms);
    } else if (int32_t(now - ping.deadline) >= 0) {
      finish(ping, false, nullptr);
      mesh_log_line(MLOG_BOOT, "[gui] ping: no reply\n");
    }
  }

  NodeActRun& login = _acts[size_t(NodeAct::Login)];
  if (login.view.state == ActView::Busy) {
    if (box.take(ReplyKind::Login, &r) && memcmp(r.peer, _act_key, 4) == 0) {
      finish(login, r.ok, &r);
      login.view.login_refused = !r.ok;
      if (r.ok) {   // remembered for next time (owner pick a)
        loadPasswords();
        _passwords.set(_act_key, _login_pw);
        _passwords_dirty = true;
      }
      mesh_log_line(MLOG_BOOT, "[gui] login %s\n", r.ok ? "ok" : "refused");
    } else if (int32_t(now - login.deadline) >= 0) {
      finish(login, false, nullptr);
      mesh_log_line(MLOG_BOOT, "[gui] login: no reply\n");
    }
  }

  NodeActRun& trace = _acts[size_t(NodeAct::Trace)];
  if (trace.view.state == ActView::Busy) {
    if (box.take(ReplyKind::Trace, &r) && r.tag == trace.tag) {
      finish(trace, true, &r);
      mesh_log_line(MLOG_BOOT, "[gui] trace reply %lums\n", (unsigned long)trace.view.rtt_ms);
    } else if (int32_t(now - trace.deadline) >= 0) {
      finish(trace, false, nullptr);
      mesh_log_line(MLOG_BOOT, "[gui] trace: no reply\n");
    }
  }
}

namespace {
const char* const kPasswordPath = "/gui_pw";
const char* const kPasswordTmp = "/gui_pw.tmp";

FILESYSTEM* guiFs() {
  DataStore* ds = the_mesh.guiDataStore();
  if (!ds) return nullptr;
  return ds->getSecondaryFS() ? ds->getSecondaryFS() : ds->getPrimaryFS();
}

class PwFileSource : public ByteSource {
public:
  explicit PwFileSource(File& f) : _f(f) {}
  size_t read(void* data, size_t len) override { return _f.read(static_cast<uint8_t*>(data), len); }

private:
  File& _f;
};
class PwFileSink : public ByteSink {
public:
  explicit PwFileSink(File& f) : _f(f) {}
  bool write(const void* data, size_t len) override {
    return _f.write(static_cast<const uint8_t*>(data), len) == len;
  }

private:
  File& _f;
};
}  // namespace

// Read once, on first use: the book is small, and nothing else writes it.
void UITask::loadPasswords() {
  if (_passwords_loaded) return;
  _passwords_loaded = true;
  FILESYSTEM* fs = guiFs();
  if (!fs) return;
  // Cut off between the remove and the rename: the temp file is the book.
  if (!fs->exists(kPasswordPath) && fs->exists(kPasswordTmp)) fs->rename(kPasswordTmp, kPasswordPath);
  if (!fs->exists(kPasswordPath)) return;
  File f = the_mesh.guiDataStore()->openRead(fs, kPasswordPath);
  if (!f) return;
  PwFileSource in(f);
  const LoadResult res = _passwords.load(in);
  f.close();
  mesh_log_line(MLOG_BOOT, "[gui] passwords: %u (load %u)\n", unsigned(_passwords.size()), unsigned(res));
}

// Written whole to a temp file, then swapped in, so a power cut mid-write
// leaves the old book (or the new one), never a cut-short file.
void UITask::savePasswords() {
  FILESYSTEM* fs = guiFs();
  if (!fs) return;
  File f = the_mesh.guiDataStore()->openWriteFile(fs, kPasswordTmp);
  if (!f) return;
  PwFileSink out(f);
  const bool ok = _passwords.save(out);
  f.close();
  if (ok) {
    fs->remove(kPasswordPath);
    fs->rename(kPasswordTmp, kPasswordPath);
  } else {
    fs->remove(kPasswordTmp);
  }
  mesh_log_line(MLOG_BOOT, "[gui] passwords saved: %s\n", ok ? "ok" : "failed");
}

void UITask::msgRead(int msgcount) { _unread = msgcount; }

void UITask::newMsg(uint8_t path_len, const char* from_name, const char* text, int msgcount) {
  (void)path_len;
  (void)from_name;
  (void)text;
  _unread = msgcount;
}

// Epic Y (#2632): the GUI has the switch, so the behavior follows it, on every GUI board.
// Before begin() there are no prefs, and Off is the shipped state.
bool UITask::conferenceOn() const {
  return offband::gui::conferenceBehaviorOn(true, _prefs != nullptr && _prefs->gui.qcc != 0);
}

#ifdef PIN_BUZZER
// #2086: reports whether the buzzer took the request. The engine already honors quiet and
// refuses a request below whatever is playing, so nothing here repeats that.
bool UITask::playTriggerTune() {
  return _tones.playId(offband::kTuneTrigger, offband::TonePriority::Trigger) ==
         offband::TonePlay::Played;
}

// #2614: a channel's own tune, else the Channel event's tune (ToneEngine::playChannel).
void UITask::notifyChannel(uint8_t channel_idx) {
  ChannelDetails ch;
  _tones.playChannel(the_mesh.getChannel(channel_idx, ch) ? ch.tune
                                                          : offband::kChannelTuneUnset);
}
#endif

// #2614: every event plays through the shared tune engine, so the client's choices reach
// this board. The GUI's own switches are applied first (GuiSounds.h); the engine's defaults
// are the three melodies this UI hard-coded before (test_tunes pins that).
void UITask::notify(UIEventType t) {
#ifdef PIN_BUZZER
  offband::ToneEvent ev;
  if (!offband::toneEventFor(t, ev)) return;
  const bool on = _prefs ? _prefs->gui.notify_on : true;
  const bool dm = _prefs ? _prefs->gui.notify_dm : true;
  if (offband::gui::eventSounds(ev, on, dm)) _tones.playEvent(ev);
#else
  (void)t;
#endif
}

#ifdef OFFBAND_BENCH_SOAK
// #2674 E1: the unattended soak's clock and its screen. "Always on" keeps the screen
// lit without counting as somebody using it, so flash saves run as they do on a desk.
// A finished soak is remembered by build, so a restart doesn't run it again.
void UITask::pollSoak(uint32_t now) {
  using namespace offband::soak;
  static bool s_begun = false, s_ended = false;
  static Every s_redraw(kRedrawMs);
  if (s_ended) return;
  if (!s_begun) {
    s_begun = true;
    Preferences p;
    p.begin("bench-soak", true);
    s_ended = p.getString("done", "") == OFFBAND_VERSION;
    p.end();
    mesh_log_line(MLOG_BOOT, "[soak] %s\n", s_ended ? "already run on this build" : "starts by itself");
    if (s_ended) return;
    _always_on = true;
  }
  const Phase ph = phaseAt(now);
  if (ph != g_phase) {
    mesh_log_line(MLOG_BOOT, "[soak] phase: %s\n", phaseName(ph));
    g_phase = ph;
  }
  if (ph == Phase::Done) {
    s_ended = true;
    _always_on = false;
    Preferences p;
    p.begin("bench-soak", false);
    p.putString("done", OFFBAND_VERSION);
    p.end();
    return;
  }
  if (ph != Phase::Settle && s_redraw.due(now)) lv_obj_invalidate(lv_scr_act());
}
#endif

void UITask::loop() {
  if (!_gui_ok) return;
  const uint32_t now = millis();

#ifdef OFFBAND_BENCH_SOAK
  pollSoak(now);
#endif

#ifdef OFFBAND_BATT_PROBE
  static uint32_t s_next_batt = 60000;
  if (int32_t(now - s_next_batt) >= 0) {
    s_next_batt = now + 60000;
    logBatteryProbe(false);
  }
#endif

#ifdef OFFBAND_GUI_PERF
  // #1472: the longest gap between two loop passes. Frame time can't see a
  // stall elsewhere in the loop (a flash write), but this does: the screen
  // can't redraw or take input while the loop is held.
  static uint32_t s_last_loop = 0, s_gap_max = 0;
  if (s_last_loop && now - s_last_loop > s_gap_max) s_gap_max = now - s_last_loop;
  s_last_loop = now;
#endif

#ifdef PIN_BUZZER
  if (_buzzer.isPlaying()) _buzzer.loop();
#endif

#ifdef OFFBAND_GUI_PERF
  static uint32_t s_t_input = 0;   // input handling, which includes screen rebuilds
  const uint32_t t_in = millis();
#endif
  pollButtons(now);
  inputLogQuiet() = _shell.typingSecret();   // no password in a diag build's log (#2937)
  pollKeys(now);
  pollTouchLate(now);
#ifdef OFFBAND_GUI_PERF
  if (millis() - t_in > s_t_input) s_t_input = millis() - t_in;
#endif

  // With the panel off LVGL isn't running, so a touch is read here to wake it
  // (ignored while pocket-locked); Power › Wake on touch off leaves it to USR.
  if (_screen == ScreenState::Off && _touch_ok && (!_prefs || _prefs->gui.wake_touch)) {
    TouchPoint p{};
    if (s_touch.read(&p) && p.pressed) handle(InputEvent::TouchTap, now);
  }

  // Not during an e-paper refresh: a key or button pressed in it hasn't been
  // taken yet, and must keep the screen on.
  if (!_pocket_locked && !lvglRefreshing()) {
    const uint32_t off_ms = offband::screenOffMillis(_prefs ? _prefs->ui_screen_secs : 0, GUI_OFF_AFTER_MS);
    applyScreen(screenStateFor(idleMs(now), dimMs(), off_ms, _always_on));
  }

  // #1472: internal-flash writes stall both cores, so they wait until nobody
  // is using the device: the screen dim or off, or no input for the dim time
  // (which covers "always on", where the screen never dims).
  // The dim time is Display › Dim after; with Never, the compiled 30 s, so a
  // save can't be held off for as long as the screen stays lit.
  const uint32_t quiet_ms = dimMs() ? dimMs() : GUI_DIM_AFTER_MS;
  const bool idle = _screen != ScreenState::On || idleMs(now) >= quiet_ms;
  the_mesh.setGuiScreenIdle(idle);
  if (idle && _prefs_dirty) {   // a channel's notify mode (D6)
    _prefs_dirty = false;
    the_mesh.savePrefs();
  }
  if (idle && _passwords_dirty) {   // a login that worked (E4)
    _passwords_dirty = false;
    savePasswords();
  }

  // DMs sent from here retry and fail on their own, screen lit or not; so
  // do a node detail's Ping, Trace and login.
  pollDmRetries(now);
  pollNodeActs(now);
  pollNewNodes(now);

#ifdef AUTO_SHUTDOWN_MILLIVOLTS
  // Low-voltage protection, as the older screens run it (ui-new): every 8 s, on battery
  // only -- but #1667 changed what "as ui-new runs it" means, and this comment used to
  // say "on the raw reading", which was the defect rather than the design.
  //
  // One raw sample is not enough evidence to power a board off. On the QCC badge, raw
  // reads scatter +/-600 mV on a cell moving ~1.1 mV/min (#1672), so 1036 of 5421 samples
  // fell below a 3400 mV threshold while the board ran 12.4 hours continuously without a
  // brownout. The old form would have shut it down on the first of those.
  //
  // This family already keeps the average every display path reads, so the cutoff gets it
  // too: both the raw and the smoothed value must be under the line, and must stay there
  // for OFFBAND_LOW_BATT_SUSTAIN_MS. See helpers/ui/LowBattCutoff.h.
  if ((int32_t)(now - _next_batt_check) >= 0) {
    _next_batt_check = now + 8000;
    const uint16_t mv = getBattMilliVolts();
    const uint16_t smoothed = _batt.seeded() ? _batt.value() : mv;
    if (offband::lowBattShouldShutdown(_low_batt, now, mv, smoothed,
                                       (uint16_t)AUTO_SHUTDOWN_MILLIVOLTS,
                                       OFFBAND_LOW_BATT_SUSTAIN_MS,
                                       board.isExternalPowered())) {
      lowBatteryShutdown(mv);
    }
  }
#endif

  // One battery reading a second into the average (#1246), lit or not.
  if ((int32_t)(now - _next_batt_read) >= 0) {
    const uint16_t raw_mv = getBattMilliVolts();
    _batt.feed(raw_mv);
    offband::resetTraceSetBattery(raw_mv);   // #2263: the raw reading, for a brown-out's record
    _next_batt_read = now + 1000;
    // #1254: the same reading teaches where this cell's 100% is (Power ›
    // Full charge at). A value set in Settings stands until Learn again.
    if (_prefs) {
      const uint16_t learned = _full_learner.feed(now, _batt.value(), board.isExternalPowered());
      if (!_prefs->batt_full_user && learned != 0 && learned != _prefs->batt_full_mv) {
        _prefs->batt_full_mv = learned;
        _prefs_dirty = true;   // saved when idle
        mesh_log_line(MLOG_BOOT, "[gui] battery full point learned: %u mV\n", unsigned(learned));
      }
    }
  }

  // The boot screen: its rows four times a second, the Morse bar every pass,
  // then gone; gone
  // too if the screen went dark first, so a wake never finds it.
  if (_boot.open()) {
    if (_boot.expired(now) || _screen == ScreenState::Off) {
      _boot.close();
    } else if ((int32_t)(now - _next_boot_rows) >= 0) {
      _next_boot_rows = now + 250;
      _boot.update(bootFacts(), now);
    } else {
      _boot.tick(now);
    }
  }

  if (_screen == ScreenState::Off) return;

#ifdef OFFBAND_GUI_PERF
  // #1501: where a long loop gap comes from, piece by piece.
  static uint32_t s_t_status = 0, s_t_data = 0, s_t_update = 0, s_t_lvgl = 0;
  uint32_t t0 = millis();
  #define GUI_SPAN(acc) do { const uint32_t t1 = millis(); if (t1 - t0 > acc) acc = t1 - t0; t0 = t1; } while (0)
#else
  #define GUI_SPAN(acc) do {} while (0)
#endif

  // Four passes a second for the status bar; once a second for the screen.
  if ((int32_t)(now - _next_status) >= 0) {
    _next_status = now + 250;
    if (!_shell.locked()) {
      _shell.status().update(statusReadings(now), now);
      _shell.status().tick(now);
    }
    _shell.setAdvertState(_advert.state(now));
#ifdef PIN_SD_CS
    // The SD copy notice (Epic I mockup 6): only for a copy still running
    // after kSdNoticeMs, so a quick one never flashes a sheet.
    {
      const GuiSd& sd = the_mesh.guiSd();
      const bool show = sd.copying() && now - sd.copyStartedMs() >= kSdNoticeMs && !_shell.locked();
      _shell.sdNotice(show, sd.copyDone(), sd.copyTotal());
      // The first card that works here is remembered, saved when the screen
      // is next idle like any other pref: an internal-flash write stalls both
      // cores (#1472), and nobody should see it happen.
      if (_prefs && !_prefs->gui.sd_used && sd.state() == SdState::Working) {
        _prefs->gui.sd_used = 1;
        prefsChanged();
      }
    }
#endif
    GUI_SPAN(s_t_status);
  }
  if ((int32_t)(now - _next_screen) >= 0) {
    _next_screen = now + 1000;
    if (_shell.locked()) {
      static LockData d;   // off the stack; the GUI is single-threaded
      lockData(&d);
      GUI_SPAN(s_t_data);
      _shell.updateLock(d);
      GUI_SPAN(s_t_update);
    } else if (_shell.tab() == Tab::Home) {
      static HomeData d;
      homeData(&d);
      GUI_SPAN(s_t_data);
      _shell.updateHome(d);
      GUI_SPAN(s_t_update);
    }
    // Epic L (owner pick 5a): the first fix with no zone set offers the
    // zone once, on a lit, unlocked screen; offerZone waits out a busy one.
    if (_prefs && !_prefs->gui.zone_asked && _screen == ScreenState::On && !_shell.locked()) {
      const int gz = gpsZone();
      if (zonePromptDue(_prefs->ui_tz, gz, _prefs->gui.zone_asked)) _shell.offerZone(gz);
    }
  }
  // Chats redraw only when the store's revision moved, which is a compare on
  // every other pass.
  _shell.updateChats();
  _shell.updateTabBadges();  // Chat and DMs numbers, on the same revision compare
  if (_banner_seq) {         // Epic Z: the newest message's banner, if it raises one
    _shell.offerBanner(_banner_seq, _banner_mention, now);
    _banner_seq = 0;
  }
  if (_banner_intro[0]) {    // Epic Z Z4: a request's banner, once per sender (notifyIntro)
    _shell.offerRequestBanner(_banner_intro, now);
    _banner_intro[0] = '\0';
  }
  _shell.requestsTick(now);  // DMs' badge and Requests, when the list moved
  _shell.bannerTick(now);
  _shell.updateNodes(now);   // once a second while the Nodes tab is up
  _shell.updateDetail(now);  // a node detail's actions as they progress
  _shell.updateRadar(now);   // the Map, when a position moves
  _shell.updateSetup(now);   // Setup's timed notes
  GUI_SPAN(s_t_update);
  inputLogQuiet() = _shell.typingSecret();   // again: a key may have opened a password field
  lvglLoop();
  GUI_SPAN(s_t_lvgl);
#undef GUI_SPAN

#ifdef OFFBAND_GUI_PERF
  // Diag builds: refresh timing for the frame-rate check (#1441).
  static uint32_t s_next_perf = 0;
  if (now >= s_next_perf) {
    s_next_perf = now + 30000;
    uint32_t frames, avg_ms, max_ms;
    lvglTakeFrameStats(&frames, &avg_ms, &max_ms);
    mesh_log_line(MLOG_BOOT, "[gui] frames=%lu avg=%lums max=%lums loop_gap_max=%lums cpu=%u\n",
                  (unsigned long)frames, (unsigned long)avg_ms, (unsigned long)max_ms,
                  (unsigned long)s_gap_max, (unsigned)getCpuFrequencyMhz());
    mesh_log_line(MLOG_BOOT, "[gui] spans max: input=%lums status=%lums data=%lums update=%lums lvgl=%lums\n",
                  (unsigned long)s_t_input, (unsigned long)s_t_status, (unsigned long)s_t_data,
                  (unsigned long)s_t_update, (unsigned long)s_t_lvgl);
    s_gap_max = s_t_input = s_t_status = s_t_data = s_t_update = s_t_lvgl = 0;
  #ifdef TOUCH_GT911
    // The T-Deck bench (#1730): is the chip read, does it report, and where.
    const Gt911Touch::Stats ts = s_touch.takeStats();
    mesh_log_line(MLOG_BOOT, "[gui] gt911 present=%d reads=%lu bus_err=%lu reports=%lu presses=%lu invalid=%lu last=%u,%u\n",
                  int(s_touch.present()), (unsigned long)ts.reads, (unsigned long)ts.bus_errors,
                  (unsigned long)ts.reports, (unsigned long)ts.presses, (unsigned long)ts.invalid,
                  inputLogQuiet() ? 0u : unsigned(ts.last_x), inputLogQuiet() ? 0u : unsigned(ts.last_y));
  #elif defined(TOUCH_CST66XX)
    // The T-Deck Pro bench (#2110). max_held_gap and stale say whether the
    // chip keeps reporting while a finger rests (Cst66xxTouch::Stats).
    const Cst66xxTouch::Stats ts = s_touch.takeStats();
    mesh_log_line(MLOG_BOOT,
                  "[gui] cst66xx present=%d reads=%lu bus_err=%lu reports=%lu presses=%lu stale=%lu max_held_gap=%lums\n",
                  int(s_touch.present()), (unsigned long)ts.reads, (unsigned long)ts.bus_errors,
                  (unsigned long)ts.reports, (unsigned long)ts.presses, (unsigned long)ts.stale_releases,
                  (unsigned long)ts.max_held_gap_ms);
  #endif
  #ifdef TDECK_PRO_KEYBOARD
    // The keyboard (#2149): int_missed counts events the 100 ms safety poll
    // found with the interrupt line idle, so a nonzero value says INT isn't
    // reaching us; overflow and dropped say keys were lost.
    const Tca8418Keyboard::Stats ks = s_keyboard.takeStats();
    mesh_log_line(MLOG_BOOT, "[gui] keyboard present=%d events=%lu overflow=%lu dropped=%lu bus_err=%lu int_missed=%lu\n",
                  int(s_keyboard.present()), (unsigned long)ks.events, (unsigned long)ks.overflows,
                  (unsigned long)ks.dropped, (unsigned long)ks.bus_errors, (unsigned long)ks.int_missed);
  #endif
  }
#endif
}
