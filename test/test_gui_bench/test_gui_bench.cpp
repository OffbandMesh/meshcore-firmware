// #2168: the T-Deck Pro GUI on the host. The real GuiShell (Screens.cpp and
// friends) runs against LVGL 8.3.11 with the device's lv_conf.h, a 240x320
// display whose flush copies the e-paper port's (LvglPort.cpp: brightness to
// ink, one call per pixel into a 1-bit frame buffer), and the real EinkPacer.
//
// What it measures is what the GUI does, which is the same on any CPU: how
// many objects a screen builds, how many times an event rebuilds the screen,
// how much of the screen each change dirties. It also times each step on the
// host; the device's own spans (#2168 capture) calibrate those times.

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <lvgl.h>

#define private public
#define protected public
#include "Screens.h"
#undef private
#undef protected

#include <helpers/gui/EinkFrame.h>
#include <helpers/gui/GuiLayout.h>
#include <helpers/gui/GuiTheme.h>
#include <helpers/gui/MsgStore.h>

using namespace offband::gui;

namespace {

// --------------------------------------------------------------- the clock

uint64_t nowUs() {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      std::chrono::steady_clock::now().time_since_epoch())
                      .count());
}

// ------------------------------------------------------------ reporting
// Results go to $BENCH_OUT, one line each, fields split by '|'.

FILE* out() {
  static FILE* f = nullptr;
  if (!f) {
    const char* p = getenv("BENCH_OUT");
    f = p ? fopen(p, "w") : stdout;
    if (!f) f = stdout;
  }
  return f;
}
#define REPORT(...)              \
  do {                           \
    fprintf(out(), __VA_ARGS__); \
    fflush(out());               \
  } while (0)

// ------------------------------------------------------------ the counters
// LVGL functions wrapped at link time (platformio.ini, -Wl,--wrap): each
// call from another file is counted, and the outermost call timed.

struct Counter {
  const char* name;
  uint64_t calls = 0;
  uint64_t us = 0;
  int depth = 0;
};

enum CounterId {
  C_TXT_SIZE, C_GLYPH_DSC, C_GLYPH_W, C_UPDATE_LAYOUT, C_STYLE_GET, C_REFR_SIZE, C_INV_AREA, C_CREATE,
  C_SET_LOCAL, C_REFRESH_STYLE, C_LAYOUT_DIRTY, C_DEL, C_COUNT
};
Counter g_ctr[C_COUNT] = {{"lv_txt_get_size"},      {"lv_font_get_glyph_dsc"}, {"lv_font_get_glyph_width"},
                          {"lv_obj_update_layout"}, {"lv_obj_get_style_prop"}, {"lv_obj_refr_size"},
                          {"_lv_inv_area"},         {"lv_obj_class_create_obj"}, {"lv_obj_set_local_style_prop"},
                          {"lv_obj_refresh_style"}, {"lv_obj_mark_layout_as_dirty"}, {"lv_obj_del"}};
bool g_time_counters = true;
// Each top-level lv_obj_update_layout while tracing: its time and the text
// measures inside it.
std::vector<std::pair<uint64_t, uint64_t>> g_trace_layout_log;

struct Scope {
  Counter& c;
  uint64_t t0 = 0;
  explicit Scope(CounterId id) : c(g_ctr[id]) {
    c.calls++;
    if (c.depth++ == 0 && g_time_counters) t0 = nowUsRaw();
  }
  ~Scope() {
    if (--c.depth == 0 && g_time_counters) c.us += nowUsRaw() - t0;
  }
  static uint64_t nowUsRaw() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count()) / 1000;
  }
};

void resetCounters() {
  for (auto& c : g_ctr) {
    c.calls = 0;
    c.us = 0;
  }
}

extern "C" {
void __real_lv_txt_get_size(lv_point_t*, const char*, const lv_font_t*, lv_coord_t, lv_coord_t, lv_coord_t,
                            lv_text_flag_t);
void __wrap_lv_txt_get_size(lv_point_t* r, const char* t, const lv_font_t* f, lv_coord_t ls, lv_coord_t lns,
                            lv_coord_t mw, lv_text_flag_t fl) {
  Scope s(C_TXT_SIZE);
  __real_lv_txt_get_size(r, t, f, ls, lns, mw, fl);
}
bool __real_lv_font_get_glyph_dsc(const lv_font_t*, lv_font_glyph_dsc_t*, uint32_t, uint32_t);
bool __wrap_lv_font_get_glyph_dsc(const lv_font_t* f, lv_font_glyph_dsc_t* d, uint32_t a, uint32_t b) {
  Scope s(C_GLYPH_DSC);
  return __real_lv_font_get_glyph_dsc(f, d, a, b);
}
uint16_t __real_lv_font_get_glyph_width(const lv_font_t*, uint32_t, uint32_t);
uint16_t __wrap_lv_font_get_glyph_width(const lv_font_t* f, uint32_t a, uint32_t b) {
  Scope s(C_GLYPH_W);
  return __real_lv_font_get_glyph_width(f, a, b);
}
bool g_trace_layout = false;
void __real_lv_obj_update_layout(const lv_obj_t*);
void __wrap_lv_obj_update_layout(const lv_obj_t* o) {
  const uint64_t txt0 = g_ctr[C_TXT_SIZE].calls;
  const uint64_t t0 = Scope::nowUsRaw();
  {
    Scope s(C_UPDATE_LAYOUT);
    __real_lv_obj_update_layout(o);
  }
  if (g_trace_layout && g_ctr[C_UPDATE_LAYOUT].depth == 0) {
    g_trace_layout_log.push_back({Scope::nowUsRaw() - t0, g_ctr[C_TXT_SIZE].calls - txt0});
  }
}
lv_style_value_t __real_lv_obj_get_style_prop(const lv_obj_t*, lv_part_t, lv_style_prop_t);
lv_style_value_t __wrap_lv_obj_get_style_prop(const lv_obj_t* o, lv_part_t p, lv_style_prop_t pr) {
  g_ctr[C_STYLE_GET].calls++;   // too hot to time without distorting it
  return __real_lv_obj_get_style_prop(o, p, pr);
}
bool __real_lv_obj_refr_size(lv_obj_t*);
bool __wrap_lv_obj_refr_size(lv_obj_t* o) {
  Scope s(C_REFR_SIZE);
  return __real_lv_obj_refr_size(o);
}
void __real__lv_inv_area(lv_disp_t*, const lv_area_t*);
void __wrap__lv_inv_area(lv_disp_t* d, const lv_area_t* a) {
  g_ctr[C_INV_AREA].calls++;
  __real__lv_inv_area(d, a);
}
lv_obj_t* __real_lv_obj_class_create_obj(const lv_obj_class_t*, lv_obj_t*);
lv_obj_t* __wrap_lv_obj_class_create_obj(const lv_obj_class_t* c, lv_obj_t* p) {
  Scope s(C_CREATE);
  return __real_lv_obj_class_create_obj(c, p);
}
void __real_lv_obj_set_local_style_prop(lv_obj_t*, lv_style_prop_t, lv_style_value_t, lv_style_selector_t);
void __wrap_lv_obj_set_local_style_prop(lv_obj_t* o, lv_style_prop_t p, lv_style_value_t v, lv_style_selector_t s) {
  Scope sc(C_SET_LOCAL);
  __real_lv_obj_set_local_style_prop(o, p, v, s);
}
void __real_lv_obj_refresh_style(lv_obj_t*, lv_part_t, lv_style_prop_t);
void __wrap_lv_obj_refresh_style(lv_obj_t* o, lv_part_t p, lv_style_prop_t pr) {
  Scope s(C_REFRESH_STYLE);
  __real_lv_obj_refresh_style(o, p, pr);
}
void __real_lv_obj_mark_layout_as_dirty(lv_obj_t*);
void __wrap_lv_obj_mark_layout_as_dirty(lv_obj_t* o) {
  g_ctr[C_LAYOUT_DIRTY].calls++;
  __real_lv_obj_mark_layout_as_dirty(o);
}
void __real_lv_obj_del(lv_obj_t*);
void __wrap_lv_obj_del(lv_obj_t* o) {
  Scope s(C_DEL);
  __real_lv_obj_del(o);
}
// Every rebuild starts by cleaning the screen, so this counts rebuilds, two
// in one callback included (the marks screenRebuilt() reads can't).
int g_screen_cleans = 0;
void __real_lv_obj_clean(lv_obj_t*);
void __wrap_lv_obj_clean(lv_obj_t* o) {
  if (o == lv_scr_act()) g_screen_cleans++;
  __real_lv_obj_clean(o);
}
}

void reportCounters(const char* what, uint64_t total_us) {
  REPORT("counters|%s|total_us=%llu", what, (unsigned long long)total_us);
  for (const auto& c : g_ctr) {
    REPORT("|%s=%llu", c.name, (unsigned long long)c.calls);
    if (c.us) REPORT(" (%llu us)", (unsigned long long)c.us);
  }
  REPORT("\n");
}

// --------------------------------------------------------------- the panel

// GxEPD2_BW<GDEQ031T10>'s frame buffer: 240x320, 1 bit a pixel. drawPixel
// stands in for Adafruit_GFX's: a virtual call, the rotation switch and the
// bounds check, then the bit (GxEPD2_BW.h drawPixel).
struct FakeEpd {
  uint8_t buf[240 * 320 / 8];
  int rotation = 0;
  virtual ~FakeEpd() {}
  virtual void drawPixel(int16_t x, int16_t y, uint16_t color) {
    if (x < 0 || x >= 240 || y < 0 || y >= 320) return;
    switch (rotation) {
      case 1: { int16_t t = x; x = 240 - y - 1; y = t; } break;
      case 2: x = 240 - x - 1; y = 320 - y - 1; break;
      case 3: { int16_t t = x; x = y; y = 320 - t - 1; } break;
    }
    const uint32_t i = uint32_t(x) / 8 + uint32_t(y) * (240 / 8);
    if (color) buf[i] |= uint8_t(1 << (7 - x % 8));
    else buf[i] &= uint8_t(~(1 << (7 - x % 8)));
  }
};

FakeEpd* g_epd = new FakeEpd();
EinkPacer g_pacer;
uint64_t g_flush_us = 0;      // time in the flush (the per-pixel copy)
uint32_t g_flush_px = 0;
uint32_t g_flushes = 0;

void flushCb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* px) {
  const uint64_t t0 = nowUs();
#ifdef GUI_OPT_PACKED_FLUSH
  // #2168 prototype: straight into the 1-bit buffer, a byte at a time where
  // the row allows, no call per pixel (rotation 0, the portrait layout).
  for (lv_coord_t y = area->y1; y <= area->y2; y++) {
    uint8_t* row = g_epd->buf + uint32_t(y) * (240 / 8);
    lv_coord_t x = area->x1;
    while (x <= area->x2) {
      if ((x & 7) == 0 && x + 7 <= area->x2) {
        uint8_t b = 0;
        for (int k = 0; k < 8; k++) b = uint8_t((b << 1) | (einkInk(lv_color_brightness(px[k])) ? 0 : 1));
        row[x >> 3] = b;
        px += 8;
        x += 8;
      } else {
        const uint8_t bit = uint8_t(1 << (7 - (x & 7)));
        if (einkInk(lv_color_brightness(*px++))) row[x >> 3] &= uint8_t(~bit);
        else row[x >> 3] |= bit;
        x++;
      }
    }
  }
#else
  for (lv_coord_t y = area->y1; y <= area->y2; y++) {
    for (lv_coord_t x = area->x1; x <= area->x2; x++) {
      g_epd->drawPixel(x, y, einkInk(lv_color_brightness(*px++)) ? 0 : 1);
    }
  }
#endif
  g_flush_px += uint32_t(area->x2 - area->x1 + 1) * uint32_t(area->y2 - area->y1 + 1);
  g_flushes++;
  g_pacer.mark(area->x1, area->y1, area->x2, area->y2);
  g_flush_us += nowUs() - t0;
  lv_disp_flush_ready(drv);
}

uint32_t g_render_ms_lvgl = 0;
void monitorCb(lv_disp_drv_t*, uint32_t ms, uint32_t) { g_render_ms_lvgl += ms; }

// --------------------------------------------------------------- the touch

lv_coord_t g_tx = 0, g_ty = 0;
bool g_pressed = false;
void readCb(lv_indev_drv_t*, lv_indev_data_t* data) {
  data->point.x = g_tx;
  data->point.y = g_ty;
  data->state = g_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

// --------------------------------------------------------------- the model

const char* kWords[] = {"the", "repeater", "on", "hill", "is", "back", "up", "and", "I", "can",
                        "hear", "you", "now", "signal", "looks", "good", "from", "here", "thanks",
                        "for", "checking", "path", "via", "two", "hops", "ok", "see", "you", "at", "noon"};

std::string sentence(uint32_t seed, size_t len) {
  std::string s;
  uint32_t r = seed * 2654435761u + 1;
  while (s.size() < len) {
    r = r * 1103515245u + 12345u;
    if (!s.empty()) s += ' ';
    s += kWords[(r >> 16) % (sizeof kWords / sizeof kWords[0])];
  }
  s.resize(len);
  return s;
}

class FakeModel : public ShellModel {
public:
  MsgStore msgs;
  GuiPrefs prefs;
  std::vector<NodeRow> rows;
  std::vector<std::array<uint8_t, 32>> keys;
  uint32_t clock = 1763400000;   // 2025-11-17
  int opened = 0;

  void fill(int threads, int msgs_per_thread, size_t text_len, int nodes) {
    msgs.begin(1000, 64);
    for (int t = 0; t < threads; t++) {
      uint8_t key[16] = {uint8_t(t + 1)};
      char name[24];
      snprintf(name, sizeof name, t == 0 ? "#queencitycon" : "Contact %d", t);
      const int ti = msgs.thread(t == 0 ? ThreadKind::Channel : ThreadKind::Direct, key, sizeof key, name);
      for (int i = 0; i < msgs_per_thread; i++) {
        const std::string s = sentence(uint32_t(t * 1000 + i), text_len);
        if (i % 3 == 2) msgs.addOwn(ti, clock - 3600 + i * 60, s.c_str(), s.size(), Delivery::Delivered);
        else msgs.addIncoming(ti, clock - 3600 + i * 60, "Wren", s.c_str(), s.size(), 2, 20);
      }
      msgs.markRead(ti);
    }
    keys.resize(size_t(nodes));
    rows.resize(size_t(nodes));
    for (int i = 0; i < nodes; i++) {
      keys[size_t(i)].fill(uint8_t(i + 7));
      NodeRow& r = rows[size_t(i)];
      memset(&r, 0, sizeof r);
      snprintf(r.name, sizeof r.name, "Node-%02d %s", i, i % 4 == 0 ? "Hilltop" : "Wren");
      r.key = keys[size_t(i)].data();
      r.kind = NodeKind(i % 3);
      r.out_path_len = uint8_t(i % 4);
      r.heard = true;
      r.heard_age_s = uint32_t(60 * i);
      r.snr_db = 5.5f;
      r.snr_known = i % 2;
    }
  }

  const MsgStore& store() override { return msgs; }
  NotifyMode threadMode(int) override { return NotifyMode::All; }
  void threadOpened(int t) override { opened++; msgs.markRead(t); }
  void routeMeta(int, char* out, size_t n) override { snprintf(out, n, "2 hops"); }
  int zone() override { return 0; }
  void setZone(int) override {}
  int gpsZone() override { return 0; }
  bool gpsLiveFix() override { return false; }
  uint32_t utcNow() override { return clock; }
  void sendAdvert() override {}
  void loraPopover() override {}
  size_t composeBudget(int) override { return 140; }
  const char* cannedText(int) override { return ""; }
  bool sendText(int, const char*, size_t) override { return true; }
  uint8_t dmAttempt(uint32_t) override { return 0; }
  void resend(uint32_t) override {}
  void setThreadMode(int, NotifyMode) override {}
  const char* nodeName() override { return "Bench"; }
  const NodeRow* nodeRows(size_t* total) override {
    *total = rows.size();
    return rows.data();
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
  // With a shell set, as UITask::prefsChanged(): a new Look redraws the
  // shell at once, through setTheme().
  GuiShell* shell = nullptr;
  uint8_t look_shown = 0;
  void prefsChanged() override {
    if (!shell || prefs.look == look_shown) return;
    look_shown = prefs.look;
    shell->setTheme(themeTokens(kEinkTheme, kDefaultAccentRgb), Look(prefs.look));
  }
  void savePrefsNow() override {}
  uint16_t screenOffSecs() override { return 60; }
  void setScreenOffSecs(uint16_t) override {}
  bool buzzerOn() override { return false; }
  void setBuzzerOn(bool) override {}
  NodeSettings nodeSettings() override { return NodeSettings{}; }
  void setNodeSettings(const NodeSettings&) override {}
  void radioStats(RadioStats* out) override { *out = RadioStats{}; }
  size_t sensorReadings(SensorReading*, size_t) override { return 0; }
  int sensorCount() override { return 0; }
  const char* sensorName(uint8_t) override { return ""; }
  bool gpsLines(char*, size_t, char*, size_t, char*, size_t) override { return false; }
  const uint8_t* selfKey() override {
    static uint8_t k[32] = {1, 2, 3};
    return k;
  }
  void deviceInfo(DeviceInfo* out) override { *out = DeviceInfo{}; }
  void setBleOn(bool) override {}
  bool setBlePin(uint32_t) override { return true; }
  bool setFullMv(uint16_t) override { return true; }
  void learnFullAgain() override {}
  bool setLogLevel(int) override { return true; }
  bool advertNow() override { return true; }
  bool syncTimeFromGps() override { return false; }
  void reboot() override {}
  uint16_t deleteAllPaths() override { return 0; }
  int channelSlots(ChannelSlot*, int) override { return 0; }
  int addChannel(int, const char*, const uint8_t*) override { return -1; }
  void newChannelKey(uint8_t* out) override { memset(out, 0, kChannelKeyLen); }
  bool channelOf(int, uint8_t* key, bool* p) override {
    memset(key, 0, kChannelKeyLen);
    *p = false;
    return true;
  }
  bool leaveChannel(int) override { return false; }
  bool channelHeld(const uint8_t*) override { return true; }
};

// --------------------------------------------------------------- the rig

FakeModel* g_model = nullptr;
GuiShell* g_shell = nullptr;

void pump(int passes = 1, uint32_t step_ms = 5) {
  for (int i = 0; i < passes; i++) {
    lv_tick_inc(step_ms);
    lv_timer_handler();
  }
}

int countObjs(lv_obj_t* o) {
  int n = 1;
  const uint32_t c = lv_obj_get_child_cnt(o);
  for (uint32_t i = 0; i < c; i++) n += countObjs(lv_obj_get_child(o, int32_t(i)));
  return n;
}

struct Frame {
  uint64_t render_us;   // lv_refr_now: draw + flush
  uint64_t flush_us;    // of which the per-pixel copy
  uint32_t px;
  EinkArea dirty;
};

// Draws what's invalid now and reports what the pacer would push.
Frame drawNow() {
  g_flush_us = 0;
  g_flush_px = 0;
  g_flushes = 0;
  const uint64_t t0 = nowUs();
  lv_refr_now(nullptr);
  Frame f{nowUs() - t0, g_flush_us, g_flush_px, g_pacer.dirty()};
  g_pacer.pushed(EinkPush::Partial, 0);   // clears the dirty area
  return f;
}

void setupRig() {
  static bool done = false;
  if (done) return;
  done = true;
  lv_init();
  static lv_disp_draw_buf_t buf;
  static lv_color_t b1[240 * 32], b2[240 * 32];   // kDrawBufLines = 32, two buffers
  lv_disp_draw_buf_init(&buf, b1, b2, 240 * 32);
  static lv_disp_drv_t disp;
  lv_disp_drv_init(&disp);
  disp.hor_res = 240;
  disp.ver_res = 320;
  disp.flush_cb = flushCb;
  disp.monitor_cb = monitorCb;
  disp.draw_buf = &buf;
  lv_disp_drv_register(&disp);
  static lv_indev_drv_t indev;
  lv_indev_drv_init(&indev);
  indev.type = LV_INDEV_TYPE_POINTER;
  indev.read_cb = readCb;
  lv_indev_drv_register(&indev);
}

}  // namespace

// The bench fixture: a fresh shell over a fresh store, as UITask sets it up
// on the T-Deck Pro (portrait, the e-paper theme, a hardware keyboard).
class Bench : public ::testing::Test {
protected:
  void SetUp() override {
    setupRig();
    lv_obj_clean(lv_scr_act());
    lv_obj_clean(lv_layer_top());
    delete g_shell;
    delete g_model;
    g_model = new FakeModel();
    g_shell = new GuiShell();
  }
  void start(int threads, int per_thread, size_t text_len, int nodes) {
    g_model->fill(threads, per_thread, text_len, nodes);
    g_shell->setHardwareKeyboard(true);
    g_shell->setLayout(layoutFor(0));
    g_shell->begin(themeTokens(kEinkTheme, kDefaultAccentRgb), Look(g_model->prefs.look), g_model);
    pump(3);
    drawNow();
  }
};

// The screen's direct children carry a mark; a rebuild replaces them all.
void markScreen() {
  lv_obj_t* scr = lv_scr_act();
  for (uint32_t i = 0; i < lv_obj_get_child_cnt(scr); i++)
    lv_obj_add_flag(lv_obj_get_child(scr, int32_t(i)), LV_OBJ_FLAG_USER_4);
}
bool screenRebuilt() {
  lv_obj_t* scr = lv_scr_act();
  if (lv_obj_get_child_cnt(scr) == 0) return true;
  return !lv_obj_has_flag(lv_obj_get_child(scr, 0), LV_OBJ_FLAG_USER_4);
}

// Host time of one rebuild of whatever is open, best of `n`.
uint64_t timeRebuild(int n = 15) {
  struct Untimed {
    Untimed() { g_time_counters = false; }
    ~Untimed() { g_time_counters = true; }
  } untimed;
  uint64_t best = ~0ull;
  for (int i = 0; i < n; i++) {
    const uint64_t t0 = nowUs();
    g_shell->rebuild();
    const uint64_t dt = nowUs() - t0;
    if (dt < best) best = dt;
    drawNow();
  }
  return best;
}

struct ScreenCost {
  uint64_t rebuild_us;
  int objs;
  Frame frame;
};

ScreenCost measureOpen() {
  ScreenCost c{};
  c.rebuild_us = timeRebuild();
  g_shell->rebuild();
  c.objs = countObjs(lv_scr_act());
  lv_obj_invalidate(lv_scr_act());
  c.frame = drawNow();
  return c;
}

void reportScreen(const char* name, const ScreenCost& c) {
  REPORT("screen|%s|rebuild_us=%llu|objs=%d|render_us=%llu|flush_us=%llu|px=%u\n", name,
         (unsigned long long)c.rebuild_us, c.objs, (unsigned long long)c.frame.render_us,
         (unsigned long long)c.frame.flush_us, c.frame.px);
}

TEST_F(Bench, BuildsAShell) {
  start(2, 40, 60, 41);
  EXPECT_GT(countObjs(lv_scr_act()), 10);
}

// The device's spans (#2168 capture) against the host's, screen by screen:
// Home 39-44 ms, Chats 41, a 40-message conversation 556-559, Nodes 144,
// Map 36, Setup 154, the message screen 48.
TEST_F(Bench, ScreensAsTheDeviceSawThem) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Home);
  reportScreen("home", measureOpen());
  g_shell->showTab(Tab::Chat);
  reportScreen("chats", measureOpen());
  g_shell->openThread(0);
  reportScreen("conversation40", measureOpen());
  g_shell->openCompose(0);
  reportScreen("compose", measureOpen());
  g_shell->_composing = false;
  g_shell->_thread = -1;
  g_shell->showTab(Tab::Nodes);
  reportScreen("nodes", measureOpen());
  g_shell->showTab(Tab::Map);
  reportScreen("map", measureOpen());
  g_shell->showTab(Tab::Setup);
  reportScreen("setup", measureOpen());
}

// D: what each store event does to the screen that's open. Each row: did the
// screen rebuild, the host time of the event's handling (updateChats), and
// the area the next refresh would push.
struct EventResult {
  bool rebuilt;
  uint64_t handle_us;
  uint64_t created = 0, measures = 0, layouts = 0;
  Frame frame;
  uint32_t rev_before, rev_after;
};

EventResult runEvent(void (*ev)(FakeModel&)) {
  drawNow();
  markScreen();
  EventResult r{};
  r.rev_before = g_model->msgs.revision();
  ev(*g_model);
  r.rev_after = g_model->msgs.revision();
  resetCounters();
  const uint64_t t0 = nowUs();
  g_shell->updateChats();
  g_shell->updateTabBadges();   // as UITask's loop does, right after updateChats (Epic Z)
  r.handle_us = nowUs() - t0;
  r.created = g_ctr[C_CREATE].calls;
  r.measures = g_ctr[C_TXT_SIZE].calls;
  r.layouts = g_ctr[C_UPDATE_LAYOUT].calls;
  r.rebuilt = screenRebuilt();
  pump(2);
  r.frame = drawNow();
  return r;
}

void reportEvent(const char* where, const char* what, const EventResult& r) {
  const EinkArea& a = r.frame.dirty;
  REPORT("event|%s|%s|rev %u->%u|rebuilt=%d|handle_us=%llu|window=%dx%d at %d,%d|render_us=%llu\n", where, what,
         r.rev_before, r.rev_after, int(r.rebuilt), (unsigned long long)r.handle_us,
         a.empty() ? 0 : a.x2 - a.x1 + 1, a.empty() ? 0 : a.y2 - a.y1 + 1, a.x1, a.y1,
         (unsigned long long)r.frame.render_us);
}

uint32_t g_own_seq = 0;

void evIncomingHere(FakeModel& m) { m.msgs.addIncoming(0, m.clock, "Wren", "a new one", 9, 2, 20); }
void evIncomingOther(FakeModel& m) { m.msgs.addIncoming(1, m.clock, "", "elsewhere", 9, 2, 20); }
void evOwnSend(FakeModel& m) { g_own_seq = m.msgs.addOwn(0, m.clock, "sent from here", 14, Delivery::Sending); }
void evDelivered(FakeModel& m) { m.msgs.setDelivery(g_own_seq, Delivery::Delivered); }
void evEcho(FakeModel& m) { m.msgs.addEcho(g_own_seq); }
void evNothing(FakeModel&) {}

TEST_F(Bench, StoreEventsInAnOpenConversation) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Chat);
  g_shell->openThread(0);
  drawNow();
  reportEvent("conversation", "nothing", runEvent(evNothing));
  const EventResult here = runEvent(evIncomingHere);
  reportEvent("conversation", "incoming, this thread", here);
  reportEvent("conversation", "incoming, another thread", runEvent(evIncomingOther));
  reportEvent("conversation", "own send (Sending)", runEvent(evOwnSend));
  reportEvent("conversation", "delivered", runEvent(evDelivered));
  reportEvent("conversation", "echo heard 1", runEvent(evEcho));
  reportEvent("conversation", "echo heard 2", runEvent(evEcho));
#ifdef GUI_OPT_INPLACE
  EXPECT_FALSE(here.rebuilt);
#else
  EXPECT_TRUE(here.rebuilt);
#endif
}

// Whatever path updateChats() takes, the screen it leaves must be the screen
// a rebuild of the same store draws: same frame, pixel for pixel.
void evIncomingLong(FakeModel& m) {
  const std::string t = sentence(77, 130);
  m.msgs.addIncoming(0, m.clock + 5, "Hilltop", t.c_str(), t.size(), 3, 8);
}
void evFailed(FakeModel& m) { m.msgs.setDelivery(g_own_seq, Delivery::Failed); }
// The open thread renamed (a contact renamed on the phone): the header shows
// the name, so an update that keeps the rows must not keep the old one.
void evRenamed(FakeModel& m) {
  const uint8_t key[16] = {1};
  m.msgs.thread(ThreadKind::Channel, key, sizeof key, "#renamed");
}

// Home: where each cell sits, so a refresh window in a device capture can be
// matched to the cell that changed.
TEST_F(Bench, HomeCellPositions) {
  start(2, 5, 40, 41);
  g_shell->showTab(Tab::Home);
  HomeData d{};
  snprintf(d.name, sizeof d.name, "Strycher-TDP");
  snprintf(d.key, sizeof d.key, "A1B2 C3D4");
  const char* names[6] = {"radio", "heard", "unread", "gps", "battery", "airtime"};
  snprintf(d.cells[0].value, 16, "910.525");
  snprintf(d.cells[0].sub, 48, "SF7 BW62.5 CR5");
  snprintf(d.cells[1].value, 16, "12");
  snprintf(d.cells[1].sub, 48, "8 rpt 1 room 3 chat");
  snprintf(d.cells[2].value, 16, "0");
  snprintf(d.cells[2].sub, 48, "all read");
  snprintf(d.cells[3].value, 16, "3D");
  snprintf(d.cells[3].sub, 48, "9 sats");
  snprintf(d.cells[4].value, 16, "87%%");
  snprintf(d.cells[4].sub, 48, "4.05 V");
  snprintf(d.cells[5].value, 16, "0.4%%");
  snprintf(d.cells[5].sub, 48, "tx, last hour");
  g_shell->updateHome(d);
  pump(3);
  drawNow();
  for (int i = 0; i < 6; i++) {
    lv_area_t v, s;
    lv_obj_get_coords(g_shell->_value[i], &v);
    lv_obj_get_coords(g_shell->_sub[i], &s);
    REPORT("homecell|%s|value %d,%d-%d,%d|sub %d,%d-%d,%d\n", names[i], v.x1, v.y1, v.x2, v.y2, s.x1, s.y1, s.x2, s.y2);
  }
  // One cell's text changes, as each second's updateHome may: the window.
  for (int i = 0; i < 6; i++) {
    HomeData e = d;
    snprintf(e.cells[i].sub, 48, "%s changed", names[i]);
    g_shell->updateHome(e);
    pump(3);
    const Frame f = drawNow();
    REPORT("homecell|%s sub changes|window=%dx%d at %d,%d\n", names[i], f.dirty.x2 - f.dirty.x1 + 1,
           f.dirty.y2 - f.dirty.y1 + 1, f.dirty.x1, f.dirty.y1);
    g_shell->updateHome(d);
    pump(3);
    drawNow();
  }
}

#ifdef GUI_OPT_LAZY
// C: the newest messages on opening, the older ones as the reader reaches the
// top, without the view jumping, until all 40 are there.
TEST_F(Bench, LazyLoadsOlderInPlace) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Chat);
  g_shell->openThread(0);
  pump(3);
  drawNow();
  lv_obj_t* list = g_shell->_msg_list;
  ASSERT_NE(list, nullptr);
  REPORT("lazy|open|rows=%u\n", unsigned(lv_obj_get_child_cnt(list)));
  EXPECT_EQ(lv_obj_get_child_cnt(list), 12u);
  for (int step = 0; step < 4; step++) {
    // The reader reaches the top: the oldest built row sits at the list's
    // top edge. Loading the older ones above must leave it right there.
    lv_obj_t* top = lv_obj_get_child(list, 0);
    const uint32_t before = lv_obj_get_child_cnt(list);
    const lv_coord_t edge = list->coords.y1 + lv_obj_get_style_pad_top(list, LV_PART_MAIN);
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);   // sends SCROLL_END, as a drag's end does
    lv_obj_update_layout(list);
    lv_area_t a1;
    lv_obj_get_coords(top, &a1);
    REPORT("lazy|scroll to top %d|rows %u -> %u|the old top row is %d px from where the reader left it\n", step,
           unsigned(before), unsigned(lv_obj_get_child_cnt(list)), int(a1.y1 - edge));
    EXPECT_EQ(a1.y1, edge);
  }
  EXPECT_EQ(lv_obj_get_child_cnt(list), 40u);
}
#endif

// The lock screen's message list, and its once-a-second redraw, are gone
// (#2218); test_gui_lock covers the lock screen that replaced it.
void golden(const char* name);

uint64_t frameHash();

TEST_F(Bench, UpdateMatchesRebuild) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Chat);
  g_shell->openThread(0);
  drawNow();
  struct Step {
    const char* what;
    void (*ev)(FakeModel&);
  } steps[] = {{"incoming, this thread", evIncomingHere}, {"incoming, another thread", evIncomingOther},
               {"own send (Sending)", evOwnSend},         {"delivered", evDelivered},
               {"echo heard", evEcho},                   {"incoming, long", evIncomingLong},
               {"own send 2", evOwnSend},                {"failed", evFailed},
               {"thread renamed", evRenamed}};
  for (const Step& st : steps) {
    const EventResult r = runEvent(st.ev);
    pump(2);
    lv_obj_invalidate(lv_scr_act());
    drawNow();
    const uint64_t updated = frameHash();
    g_shell->rebuild();
    pump(2);
    lv_obj_invalidate(lv_scr_act());
    drawNow();
    const uint64_t rebuilt = frameHash();
    const EinkArea& a = r.frame.dirty;
    REPORT("update|%s|rebuilt=%d|handle_us=%llu|created=%llu measures=%llu layouts=%llu|window=%dx%d at %d,%d|"
           "same_as_rebuild=%d\n",
           st.what, int(r.rebuilt), (unsigned long long)r.handle_us, (unsigned long long)r.created,
           (unsigned long long)r.measures, (unsigned long long)r.layouts, a.empty() ? 0 : a.x2 - a.x1 + 1,
           a.empty() ? 0 : a.y2 - a.y1 + 1, a.x1, a.y1, int(updated == rebuilt));
    // A thread lays out once, compose bar included, before it scrolls
    // (#2231), so an update and a rebuild land on the same frame.
    EXPECT_EQ(updated, rebuilt) << st.what;
  }
}

TEST_F(Bench, StoreEventsOnOtherScreens) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Chat);
  drawNow();
  reportEvent("chats", "incoming", runEvent(evIncomingOther));
  g_shell->openCompose(0);
  drawNow();
  reportEvent("compose", "incoming, this thread", runEvent(evIncomingHere));
  g_shell->_composing = false;
  g_shell->showTab(Tab::Home);
  drawNow();
  reportEvent("home", "incoming", runEvent(evIncomingOther));
}

// A and E: a tap, driven through LVGL's own pointer input in 5 ms loop
// passes (the device's loop runs about that often when idle; LVGL reads the
// pointer every LV_INDEV_DEF_READ_PERIOD = 30 ms). Reports what the press
// alone dirtied (what a refresh taken with the finger down would push), and
// when the screen rebuilt, measured from the press and from the release.
struct TapResult {
  EinkArea press_dirty;
  int rebuilt_after_press_ms;     // -1: not while the finger was down
  int rebuilt_after_release_ms;   // -1: not within 500 ms
  int rebuilds = 0;               // every rebuild, down and up (the device saw 4 in one hold)
};

TapResult tap(lv_coord_t x, lv_coord_t y, int hold_ms) {
  drawNow();
  pump(10, 5);   // settle a read period
  drawNow();
  markScreen();
  TapResult r{{}, -1, -1};
  g_tx = x;
  g_ty = y;
  g_pressed = true;
  for (int t = 0; t < hold_ms; t += 5) {
    pump(1, 5);
    if (screenRebuilt()) {
      if (r.rebuilt_after_press_ms < 0) r.rebuilt_after_press_ms = t + 5;
      r.rebuilds++;
      markScreen();
    }
  }
  {
    // What a refresh taken now, finger down, would push.
    g_flush_px = 0;
    lv_refr_now(nullptr);
    r.press_dirty = g_pacer.dirty();
    g_pacer.pushed(EinkPush::Partial, 0);
  }
  g_pressed = false;
  for (int t = 0; t < 500; t += 5) {
    pump(1, 5);
    if (screenRebuilt()) {
      if (r.rebuilt_after_release_ms < 0) r.rebuilt_after_release_ms = t + 5;
      r.rebuilds++;
      markScreen();
    }
  }
  pump(10, 5);
  drawNow();
  return r;
}

void reportTap(const char* what, int hold, const TapResult& r) {
  const EinkArea& a = r.press_dirty;
  REPORT("tap|%s|hold=%d|press window=%dx%d at %d,%d|rebuild after press=%d ms|after release=%d ms|rebuilds=%d\n",
         what, hold, a.empty() ? 0 : a.x2 - a.x1 + 1, a.empty() ? 0 : a.y2 - a.y1 + 1, a.x1, a.y1,
         r.rebuilt_after_press_ms, r.rebuilt_after_release_ms, r.rebuilds);
}

// A tab held as long as the bench's taps (210-650 ms): one rebuild, however
// long the finger stays; the tab already shown: none (GUI_OPT_TAB_ON_PRESS).
TEST_F(Bench, TabHeldRebuildsOnce) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Chat);
  for (int hold : {300, 650}) {
    g_shell->showTab(Tab::Chat);
    const TapResult r = tap(120, 300, hold);   // Nodes
    reportTap("hold on Nodes from Chat", hold, r);
    EXPECT_EQ(r.rebuilds, 1) << hold;
  }
  const TapResult same = tap(120, 300, 200);   // Nodes again, already shown
  reportTap("Nodes while on Nodes", 200, same);
#ifdef GUI_OPT_TAB_ON_PRESS
  EXPECT_EQ(same.rebuilds, 0);
#endif
}

// A pick from Display's sheet, committed: how many times Setup rebuilds, and
// whether the frame it leaves is a plain rebuild's.
struct PickResult {
  int rebuilds;
  uint64_t frame, rebuilt_frame;
};
uint64_t frameHash();
PickResult pickOnDisplay(uint8_t row, const char* title, int choice) {
  g_shell->showTab(Tab::Setup);
  g_shell->setOpen(SetPage::Display);
  g_shell->openSetSheet(GuiShell::SetSheet::Pick, row);
  const char* sub = nullptr;
  EXPECT_STREQ(g_shell->pickTitle(&sub), title);   // the row is SetupScreens.cpp's
  g_shell->_ss_cur = choice;
  g_screen_cleans = 0;
  g_shell->setSheetCommit();
  PickResult r{g_screen_cleans, 0, 0};
  EXPECT_EQ(g_shell->_ss, GuiShell::SetSheet::None);
  pump(3);
  lv_obj_invalidate(lv_scr_act());
  drawNow();
  r.frame = frameHash();
  g_shell->rebuild();
  pump(3);
  lv_obj_invalidate(lv_scr_act());
  drawNow();
  r.rebuilt_frame = frameHash();
  return r;
}

// Round 2 on the device (#2168): picking a Look rebuilt Setup twice, back to
// back, 106 ms each. UITask::prefsChanged() redraws a new Look through
// setTheme(), and the sheet's commit rebuilt again after it.
TEST_F(Bench, DisplayPickRebuildsOnce) {
  start(2, 40, 60, 41);
  g_model->shell = g_shell;
  g_model->look_shown = g_model->prefs.look;
  const int other = (g_model->prefs.look & 1) ? 0 : 1;
  const PickResult look = pickOnDisplay(1, "Look", other);   // dLook: redraws through setTheme()
  REPORT("pick|Look|rebuilds=%d\n", look.rebuilds);
  EXPECT_EQ(g_model->prefs.look & 1, other);
#ifdef GUI_OPT_ONE_REBUILD
  EXPECT_EQ(look.rebuilds, 1);
#else
  EXPECT_EQ(look.rebuilds, 2);   // the defect as the device showed it
#endif
  EXPECT_EQ(look.frame, look.rebuilt_frame);
  // A pick that changes no Look still rebuilds once, from the commit itself.
  const PickResult clock = pickOnDisplay(2, "Clock", g_model->prefs.clock_12h ? 0 : 1);   // dClock
  REPORT("pick|Clock|rebuilds=%d\n", clock.rebuilds);
  EXPECT_EQ(clock.rebuilds, 1);
  EXPECT_EQ(clock.frame, clock.rebuilt_frame);
}

TEST_F(Bench, TapsThroughLvglInput) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Chat);
  for (int hold : {60, 120, 200}) {
    g_shell->showTab(Tab::Chat);
    reportTap("chat tab -> nodes tab (120,300)", hold, tap(120, 300, hold));
  }
  g_shell->showTab(Tab::Chat);
  reportTap("chats row (118,81)", 120, tap(118, 81, 120));
  g_shell->_thread = -1;
  g_shell->showTab(Tab::Setup);
  reportTap("setup row (223,107)", 120, tap(223, 107, 120));
  g_shell->showTab(Tab::Home);
  reportTap("home tab bar, chat (76,312)", 120, tap(76, 312, 120));
}

// Where a rebuild goes, by LVGL call: one rebuild of each screen, then one
// full-screen draw of it.
void countOne(const char* name) {
  drawNow();
  resetCounters();
  uint64_t t0 = nowUs();
  g_shell->rebuild();
  const uint64_t rb = nowUs() - t0;
  char what[64];
  snprintf(what, sizeof what, "%s rebuild", name);
  reportCounters(what, rb);
  resetCounters();
  lv_obj_invalidate(lv_scr_act());
  t0 = nowUs();
  lv_refr_now(nullptr);
  const uint64_t dr = nowUs() - t0;
  snprintf(what, sizeof what, "%s draw", name);
  reportCounters(what, dr);
  g_pacer.pushed(EinkPush::Partial, 0);
}

TEST_F(Bench, WhereARebuildGoes) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Home);
  countOne("home");
  g_shell->showTab(Tab::Chat);
  countOne("chats");
  g_shell->openThread(0);
  countOne("conversation40");
  g_shell->_thread = -1;
  g_shell->showTab(Tab::Nodes);
  countOne("nodes");
  g_shell->showTab(Tab::Setup);
  countOne("setup");
}

// The 1-bit frame each screen leaves in the panel buffer, hashed. An
// optimization that changes no pixel leaves every hash as it was; the
// baseline is kept beside the results.
uint64_t frameHash() {
  uint64_t h = 1469598103934665603ull;   // FNV-1a
  for (uint8_t b : g_epd->buf) h = (h ^ b) * 1099511628211ull;
  return h;
}

// With $BENCH_DUMP set, each golden frame is also written there as a PBM.
void dumpFrame(const char* name) {
  const char* dir = getenv("BENCH_DUMP");
  if (!dir) return;
  std::string path = std::string(dir) + "/";
  for (const char* p = name; *p; p++) path += (isalnum(uint8_t(*p)) ? *p : '_');
  path += ".pbm";
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) return;
  fprintf(f, "P4\n240 320\n");
  // PBM: 1 is black. The buffer: 1 is white (GxEPD_WHITE), so invert.
  for (uint8_t b : g_epd->buf) fputc(uint8_t(~b), f);
  fclose(f);
}

void golden(const char* name) {
  pump(3);
  lv_obj_invalidate(lv_scr_act());
  drawNow();
  REPORT("golden|%s|%016llx|objs=%d\n", name, (unsigned long long)frameHash(), countObjs(lv_scr_act()));
  dumpFrame(name);
}

TEST_F(Bench, GoldenFrames) {
  start(3, 40, 60, 41);
  g_shell->showTab(Tab::Home);
  golden("home");
  g_shell->showTab(Tab::Chat);
  golden("chats");
  g_shell->openThread(0);
  golden("conversation channel 40x60");
  g_shell->openThread(1);
  golden("conversation dm 40x60");
  g_shell->openCompose(1);
  golden("compose");
  g_shell->_composing = false;
  g_shell->_thread = -1;
  g_shell->showTab(Tab::Nodes);
  golden("nodes");
  g_shell->showTab(Tab::Map);
  golden("map");
  g_shell->showTab(Tab::Setup);
  golden("setup list");
  for (SetPage p : {SetPage::Node, SetPage::Radio, SetPage::Msg, SetPage::Display, SetPage::Power, SetPage::About}) {
    g_shell->setOpen(p);
    char name[32];
    snprintf(name, sizeof name, "setup page %d", int(p));
    golden(name);
    g_shell->setBack();
  }
  SetUp();
  start(2, 40, 140, 41);
  g_shell->showTab(Tab::Chat);
  g_shell->openThread(0);
  golden("conversation channel 40x140");
  g_model->msgs.setDelivery(g_model->msgs.addOwn(0, g_model->clock, "this one failed", 15, Delivery::Sending),
                            Delivery::Failed);
  g_shell->updateChats();
  g_shell->updateTabBadges();
  golden("conversation with a failed DM");
  SetUp();
  start(2, 3, 20, 41);
  g_shell->showTab(Tab::Chat);
  g_shell->openThread(0);
  golden("conversation short 3x20");
}

// The conversation rebuild's layout passes one by one, and how many text
// measures happen outside any layout pass (while the widgets are built).
TEST_F(Bench, ConversationLayoutPasses) {
  start(2, 40, 60, 41);
  g_shell->showTab(Tab::Chat);
  g_shell->openThread(0);
  drawNow();
  resetCounters();
  g_trace_layout_log.clear();
  g_trace_layout = true;
  g_shell->rebuild();
  g_trace_layout = false;
  uint64_t in_layout = 0;
  for (size_t i = 0; i < g_trace_layout_log.size(); i++) {
    REPORT("layoutpass|%zu|us=%llu|text_measures=%llu\n", i, (unsigned long long)g_trace_layout_log[i].first,
           (unsigned long long)g_trace_layout_log[i].second);
    in_layout += g_trace_layout_log[i].second;
  }
  REPORT("layoutpass|outside layout|text_measures=%llu|labels=80\n",
         (unsigned long long)(g_ctr[C_TXT_SIZE].calls - in_layout));
}

TEST_F(Bench, ConversationPerMessage) {
  for (int n : {1, 2, 10, 40}) {
    SetUp();
    start(2, n, 60, 41);
    g_shell->showTab(Tab::Chat);
    g_shell->openThread(0);
    char name[32];
    snprintf(name, sizeof name, "conv_n%d", n);
    countOne(name);
  }
}

// How a conversation's cost grows: messages shown and their length.
TEST_F(Bench, ConversationScaling) {
  for (size_t len : {20u, 60u, 140u}) {
    for (int n : {1, 5, 10, 20, 40}) {
      SetUp();
      start(2, n, len, 41);
      g_shell->showTab(Tab::Chat);
      g_shell->openThread(0);
      const ScreenCost c = measureOpen();
      char name[48];
      snprintf(name, sizeof name, "conv_n%d_len%u", n, unsigned(len));
      reportScreen(name, c);
    }
  }
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
