#ifdef GUI_PANEL_EINK

#include "EinkPanel.h"

#include <Arduino.h>
#include <MeshLog.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>

#include "../Uc8253.h"

#ifdef OFFBAND_BUS_BASELINE
  #include <helpers/diagnostics/BusBaseline.h>
#endif

using namespace offband::gui;

static_assert(GUI_PANEL_WIDTH == kUcWidth && GUI_PANEL_HEIGHT == kUcHeight,
              "the UC8253 driver is written for the 240x320 GDEQ031T10");

namespace {

// Front-light PWM. Nothing else on this board uses LEDC; channel 3 keeps
// clear of channel 0, Arduino's default, as GuiPanel's backlight does.
constexpr uint8_t kFrontlightChannel = 3;
constexpr uint32_t kFrontlightHz = 5000;
constexpr uint8_t kFrontlightBits = 8;

#if defined(PIN_DISPLAY_FRONTLIGHT) && PIN_DISPLAY_FRONTLIGHT >= 0
// #2285: Arduino 3 attaches LEDC by pin and writes by pin; ledcAttachChannel
// keeps channel 3.
void frontlightBegin() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttachChannel(PIN_DISPLAY_FRONTLIGHT, kFrontlightHz, kFrontlightBits, kFrontlightChannel);
#else
  ledcSetup(kFrontlightChannel, kFrontlightHz, kFrontlightBits);
  ledcAttachPin(PIN_DISPLAY_FRONTLIGHT, kFrontlightChannel);
#endif
}

void frontlightWrite(uint32_t duty) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(PIN_DISPLAY_FRONTLIGHT, duty);
#else
  ledcWrite(kFrontlightChannel, duty);
#endif
}
#endif

// A refresh is about a second; a panel that holds BUSY this long is stuck.
#ifndef EINK_BUSY_TIMEOUT_MS
  #define EINK_BUSY_TIMEOUT_MS 10000UL
#endif
// The panel's own clock limit is higher; this is the rate it has run at on
// this board's shared wiring since #2037.
constexpr int kPanelHz = 4000000;

// The panel as one device on SPI2 under ESP-IDF's bus lock, beside the radio
// (EspSharedSpiHal) and the micro-SD (SdCard.cpp), as on the color T-Deck
// (#2674, owner 2026-12-26). Arduino's SPIClass must never be begun on these
// pins: it writes the same registers outside that lock.
class PanelBus : public EinkBus {
public:
  // Null when everything is up; otherwise what failed, with *err.
  const char* begin(esp_err_t* err) {
    if (_dev) return nullptr;
    pinMode(PIN_DISPLAY_CS, OUTPUT);
    digitalWrite(PIN_DISPLAY_CS, HIGH);
    pinMode(PIN_DISPLAY_DC, OUTPUT);
    digitalWrite(PIN_DISPLAY_DC, HIGH);
    pinMode(PIN_DISPLAY_RST, OUTPUT);
    digitalWrite(PIN_DISPLAY_RST, HIGH);
    pinMode(PIN_DISPLAY_BUSY, INPUT);

    spi_bus_config_t bus = {};
    bus.sclk_io_num = PIN_DISPLAY_SCLK;
    bus.mosi_io_num = PIN_DISPLAY_MOSI;
    bus.miso_io_num = PIN_DISPLAY_MISO;   // the panel never answers; the radio and card do
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = kEinkBusMaxTransfer;
    // Already up (the radio got there first, with the same size): join it.
    *err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    if (*err != ESP_OK && *err != ESP_ERR_INVALID_STATE) return "bus";
    spi_device_interface_config_t dev = {};
    dev.clock_speed_hz = kPanelHz;
    dev.mode = 0;
    dev.spics_io_num = -1;   // by hand: one select over all of an image's data
    dev.queue_size = 1;
    *err = spi_bus_add_device(SPI2_HOST, &dev, &_dev);
    if (*err != ESP_OK) {
      _dev = nullptr;
      return "device";
    }
    return nullptr;
  }

  bool acquire() override { return _dev && spi_device_acquire_bus(_dev, portMAX_DELAY) == ESP_OK; }
  void release() override { spi_device_release_bus(_dev); }
  void select(bool data) override {
    digitalWrite(PIN_DISPLAY_DC, data ? HIGH : LOW);
    digitalWrite(PIN_DISPLAY_CS, LOW);
  }
  void deselect() override { digitalWrite(PIN_DISPLAY_CS, HIGH); }
  bool write(const uint8_t* bytes, size_t n) override {
    spi_transaction_t t = {};
    t.length = n * 8;
    t.tx_buffer = bytes;
    return spi_device_polling_transmit(_dev, &t) == ESP_OK;
  }
  bool busy() override { return digitalRead(PIN_DISPLAY_BUSY) == LOW; }
  void resetPulse() override {
    digitalWrite(PIN_DISPLAY_RST, HIGH);
    delay(10);
    digitalWrite(PIN_DISPLAY_RST, LOW);
    delay(2);
    digitalWrite(PIN_DISPLAY_RST, HIGH);
    delay(10);
  }
  uint32_t nowMs() override { return millis(); }
  void delayMs(uint32_t ms) override { delay(ms); }

private:
  spi_device_handle_t _dev = nullptr;
};

PanelBus s_bus;
Uc8253 s_uc(s_bus, EINK_BUSY_TIMEOUT_MS);
uint8_t* s_frame = nullptr;   // what LVGL draws into
uint16_t s_rotation = 0;

// The refresh running now, for its log lines. The rectangle is as asked; the
// driver widens x to the controller's 8-pixel steps.
const char* s_what = "";
uint32_t s_start_ms = 0;
int16_t s_x1 = 0, s_y1 = 0, s_x2 = 0, s_y2 = 0;

#ifdef OFFBAND_BUS_BASELINE
offband::busbase::RefreshMeter s_meter;
#endif

uint8_t* psramFirst(size_t n) {
  return static_cast<uint8_t*>(
      heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

void noteRefresh(const char* what, uint32_t ms) {
#ifdef OFFBAND_EINK_TIMING
  mesh_log_line(MLOG_BOOT, "[gui] eink: %s %lu ms\n", what, (unsigned long)ms);
#else
  (void)what;
  (void)ms;
#endif
}

bool startRefresh(const char* what, bool full, const UcWindow& w) {
  s_what = what;
  s_start_ms = millis();
#ifdef OFFBAND_BUS_BASELINE
  const uint32_t t0 = micros();
#endif
  if (!s_uc.start(s_frame, full, w)) return false;
#ifdef OFFBAND_BUS_BASELINE
  offband::busbase::g_refresh_seq = offband::busbase::g_refresh_seq + 1;
  offband::busbase::g_refreshing = true;
  s_meter.start(t0);
  s_meter.pass(t0, micros());
#endif
  return true;
}

// One step of the running refresh; logs how it ended.
Uc8253::Result stepRefresh() {
#ifdef OFFBAND_BUS_BASELINE
  const uint32_t t0 = micros();
#endif
  const Uc8253::Result r = s_uc.poll();
  if (r == Uc8253::Result::Idle) return r;
#ifdef OFFBAND_BUS_BASELINE
  const uint32_t end = micros();
  s_meter.pass(t0, end);
#endif
  if (r == Uc8253::Result::Running) return r;
#ifdef OFFBAND_BUS_BASELINE
  offband::busbase::g_refreshing = false;
  // The whole time is noteRefresh()'s line; this one splits it.
  mesh_log_line(MLOG_BOOT, "[bus] refresh %s busy %lu data %lu ms, %lu passes, longest gap %lu ms\n",
                s_uc.lastWasFull() ? "full" : "partial", (unsigned long)(s_meter.busyUs(end) / 1000),
                (unsigned long)(s_meter.dataUs() / 1000), (unsigned long)s_meter.passes(),
                (unsigned long)(s_meter.longestGapUs() / 1000));
#endif
  if (r == Uc8253::Result::Failed) {
    mesh_log_line(MLOG_BOOT, "[gui] eink: %s gave up after %lu ms: %s (BUSY limit %lu ms)\n", s_what,
                  (unsigned long)(millis() - s_start_ms), ucFaultName(s_uc.fault()),
                  (unsigned long)EINK_BUSY_TIMEOUT_MS);
  }
  return r;
}

// Runs the refresh to its end.
bool finishRefresh() {
  Uc8253::Result r;
  while ((r = stepRefresh()) == Uc8253::Result::Running) delay(1);
  return r == Uc8253::Result::Done;
}

}  // namespace

bool GuiPanel::begin() {
  if (_ready) return true;
  if (_peripher_power) _peripher_power->claim();

#if defined(PIN_DISPLAY_FRONTLIGHT) && PIN_DISPLAY_FRONTLIGHT >= 0
  frontlightBegin();
  frontlightWrite(0);
#endif

  const uint32_t t0 = millis();
  esp_err_t err = ESP_OK;
  if (const char* what = s_bus.begin(&err)) {
    mesh_log_line(MLOG_BOOT, "[gui] eink: not started, SPI %s: %s\n", what, esp_err_to_name(err));
    return false;
  }
  // The two frames are only copied by the CPU, so PSRAM serves them. The bus
  // sends from the bounce buffer, which its DMA has to be able to read.
  s_frame = psramFirst(kUcFrameBytes);
  uint8_t* sent = psramFirst(kUcFrameBytes);
  uint8_t* bounce =
      static_cast<uint8_t*>(heap_caps_malloc(kEinkBusMaxTransfer, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
  if (!s_frame || !sent || !bounce) {
    mesh_log_line(MLOG_BOOT, "[gui] eink: not started, no memory (frame %d sent %d bounce %d)\n", int(s_frame != nullptr),
                  int(sent != nullptr), int(bounce != nullptr));
    heap_caps_free(s_frame);
    heap_caps_free(sent);
    heap_caps_free(bounce);
    s_frame = nullptr;
    return false;
  }
  s_uc.attach(bounce, kEinkBusMaxTransfer, sent);
  memset(s_frame, 0xFF, kUcFrameBytes);

  // A full white refresh clears whatever was on the glass. If the panel
  // doesn't finish it, that is logged and the GUI still starts: the next
  // refresh resets the panel and tries again.
  const bool cleared = startRefresh("init + full refresh", true, kUcWhole) && finishRefresh();
  _init_fault = cleared ? nullptr : ucFaultName(s_uc.fault());
  _init_ms = millis() - t0;
  noteInit();

  _ready = true;
  _on = true;
  return true;
}

void GuiPanel::noteInit() {
  if (!_init_fault) {
    noteRefresh("init + full refresh", _init_ms);
  } else {
    // On every build, and repeated with the replay: the first line is written
    // before log capture is on.
    mesh_log_line(MLOG_BOOT, "[gui] eink: the panel didn't finish its first refresh (%s, %lu ms)\n",
                  _init_fault, (unsigned long)_init_ms);
  }
}

void GuiPanel::replayInitTiming() {
  if (_ready) noteInit();
}

void GuiPanel::setBrightness(uint8_t pct) {
#if defined(PIN_DISPLAY_FRONTLIGHT) && PIN_DISPLAY_FRONTLIGHT >= 0
  if (pct > 100) pct = 100;
  frontlightWrite(uint32_t(pct) * 255 / 100);
#else
  (void)pct;
#endif
}

void GuiPanel::turnOn() {
  if (!_ready || _on) return;
  _on = true;   // the next refresh wakes the controller, in full: mustBeFull()
}

bool GuiPanel::mustBeFull() const { return s_uc.mustBeFull(); }

void GuiPanel::turnOff() {
  if (!_ready || !_on) return;
  setBrightness(0);
  if (s_uc.running()) finishRefresh();   // nothing may be sent into a refresh; at worst the BUSY limit
  if (!s_uc.sleep()) mesh_log_line(MLOG_BOOT, "[gui] eink: the sleep command wasn't sent\n");
  _on = false;
}

void GuiPanel::setInk(int16_t x, int16_t y, bool ink) {
  if (s_frame) ucSetPixel(s_frame, s_rotation, x, y, ink);
}

bool GuiPanel::start(bool full, int16_t x1, int16_t y1, int16_t x2, int16_t y2) {
  if (!_ready || !_on) return false;
  UcWindow w = kUcWhole;
  if (!full && !ucWindowFor(s_rotation, x1, y1, x2, y2, &w)) return false;
  full = full || mustBeFull();
  s_x1 = x1;
  s_y1 = y1;
  s_x2 = x2;
  s_y2 = y2;
  return startRefresh(full ? "full refresh" : "partial refresh", full, w);
}

GuiPanel::Refresh GuiPanel::service() {
  switch (stepRefresh()) {
    case Uc8253::Result::Idle: return Refresh::Idle;
    case Uc8253::Result::Running: return Refresh::Running;
    case Uc8253::Result::Failed: return Refresh::Failed;   // logged there, and never timed
    default: break;
  }
  noteRefresh(s_what, millis() - s_start_ms);
#ifdef OFFBAND_EINK_TIMING
  // #2168: whether a smaller window refreshes faster on this panel.
  if (!s_uc.lastWasFull()) {
    mesh_log_line(MLOG_BOOT, "[gui] eink: partial window %dx%d at %d,%d\n", int(s_x2 - s_x1 + 1),
                  int(s_y2 - s_y1 + 1), int(s_x1), int(s_y1));
  }
#endif
  return Refresh::Done;
}

// 180 isn't offered (GuiLayout.h).
void GuiPanel::setRotation(uint16_t rotation) { s_rotation = rotation == 90 || rotation == 270 ? rotation : 0; }

#endif  // GUI_PANEL_EINK
