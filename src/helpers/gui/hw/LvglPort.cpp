#include "LvglPort.h"

#include <Arduino.h>
#include <MeshLog.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>   // esp_ptr_external_ram()
#include <lvgl.h>
#include <stdio.h>

#include "../GuiLayout.h"
#ifdef GUI_PANEL_EINK
  #include "../EinkFrame.h"
  #include "../EinkInput.h"
  #include "../EinkScroll.h"
#endif
#include "Chsc6xTouch.h"
#include "GuiPanel.h"

namespace offband {
namespace gui {

static lv_disp_draw_buf_t s_draw_buf;
static uint16_t s_rotation = 0;   // Epic H: 0, 90 or 270
static lv_disp_drv_t s_disp_drv;
static GuiPanel* s_panel = nullptr;
static size_t s_buf_bytes = 0;

static bool s_flush_inflight = false;
static lv_indev_t* s_indev = nullptr;   // the touch input, once attached
static void (*s_busy_client)() = nullptr;   // lvglSetBusyClient()
static bool s_press_caught = false;   // #2430: see lvglPressCaughtInRefresh(); never set on a TFT

#ifdef GUI_PANEL_EINK
// E-paper (#2009): LVGL draws into the panel's frame buffer, which takes no
// time, and the pacer decides when the glass refreshes, which takes most of
// a second. The main loop runs through a refresh (#2674 D1): each lvglLoop()
// moves it on a step.
static EinkPacer s_pacer;
static EinkPush s_running = EinkPush::None;   // the refresh on its way to the glass

static void ackFlush(lv_disp_drv_t* drv) { (void)drv; }

// Touch made during a refresh (#2110, #2674 D2). LVGL's own touch reads are
// paused until the glass shows the screen; readDuringRefresh() keeps what the
// chip says, and touchReadCb hands it over after. While anything waits in the
// queue every read of the chip goes behind it, so the order holds. All of it
// is in the UI loop's task, like every other read of the board bus, so touch
// never contends with the keyboard or fuel gauge.
static TouchQueue s_queue;
static TouchReplay s_replay(s_queue, LV_INDEV_DEF_LONG_PRESS_TIME);
static GlassHold s_glass_hold;
static bool (*s_key_waiting)(uint32_t* at) = nullptr;   // lvglSetKeyWaiting()
static bool touchPressed();
#ifdef OFFBAND_GUI_PERF
// Diag builds: when the last press was taken, so each refresh after it can
// say how long the press waited for the glass.
static uint32_t s_press_ms = 0;
// The oldest key not yet on the glass, when the GUI took it (#2164). A key
// pressed during a refresh is taken after it, so for that key this counts
// short by up to one refresh.
static uint32_t s_key_ms = 0;
static uint32_t s_busy_reads = 0;
// Where the finger was at the first and last pressed read of a refresh, raw:
// a drag that moved but didn't scroll is settled by comparing the two
// (#2113 B6 bench, swipes that moved a few pixels).
static TouchPoint s_busy_first{}, s_busy_last{};
#endif

static void flushCb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* px) {
  for (lv_coord_t y = area->y1; y <= area->y2; y++) {
    for (lv_coord_t x = area->x1; x <= area->x2; x++) {
      s_panel->setInk(x, y, einkInk(lv_color_brightness(*px++)));
    }
  }
  s_pacer.mark(area->x1, area->y1, area->x2, area->y2);
  lv_disp_flush_ready(drv);
}

// LVGL's touch reads, off for the length of a refresh.
static void pauseTouch(bool pause) {
  if (!s_indev) return;
  if (pause) {
    lv_timer_pause(s_indev->driver->read_timer);
  } else {
    lv_timer_resume(s_indev->driver->read_timer);
  }
}

// Sends the frame buffer. The first step is taken at once: the panel is
// normally ready for the image.
static bool startRefresh(EinkPush kind) {
  const EinkArea a = s_pacer.dirty();
  if (!s_panel->start(kind == EinkPush::Full, a.x1, a.y1, a.x2, a.y2)) {
    s_pacer.pushed(kind, millis());   // nothing of it is on the panel
    return false;
  }
  s_pacer.started(kind);
  s_running = kind;
  // With reads still waiting from the last refresh the queue simply goes on.
  if (s_queue.empty()) s_queue.start(touchPressed(), s_indev ? s_indev->proc.pr_timestamp : 0);
  pauseTouch(true);
  return true;
}

// The refresh has ended, on the glass or not.
static void endRefresh(GuiPanel::Refresh r) {
  const uint32_t done = millis();
  const EinkPush kind = s_running;
  s_running = EinkPush::None;
  if (r == GuiPanel::Refresh::Failed) {
    s_pacer.failed(done, s_disp_drv.hor_res, s_disp_drv.ver_res);
  } else {
    s_pacer.finished(done);
  }
  s_glass_hold.refreshEnded();
  pauseTouch(false);   // its period has long passed, so LVGL reads on the next pass
#ifdef OFFBAND_GUI_PERF
  // The bench measure (B3): what the refresh caught, and how long after the
  // last press the glass was done. A press's own screen is the first
  // refresh that follows it, or the second when the press drew first.
  static uint32_t s_dropped_seen = 0;
  const uint32_t dropped = s_queue.dropped() - s_dropped_seen;
  s_dropped_seen = s_queue.dropped();
  if (!s_queue.empty() || dropped) {
    mesh_log_line(MLOG_BOOT, "[gui] touch in refresh: reads=%lu queued=%u dropped=%lu down %u,%u -> %u,%u\n",
                  (unsigned long)s_busy_reads, unsigned(s_queue.size()), (unsigned long)dropped,
                  unsigned(s_busy_first.x), unsigned(s_busy_first.y), unsigned(s_busy_last.x),
                  unsigned(s_busy_last.y));
  }
  s_busy_reads = 0;
  s_busy_first = s_busy_last = TouchPoint{};
  if (r == GuiPanel::Refresh::Failed) return;   // nothing reached the glass to time
  if (s_press_ms && done - s_press_ms < 5000) {
    mesh_log_line(MLOG_BOOT, "[gui] eink: %s refresh done %lu ms after the press\n",
                  kind == EinkPush::Full ? "full" : "partial", (unsigned long)(done - s_press_ms));
  }
  if (s_key_ms) {
    if (done - s_key_ms < 5000) {
      mesh_log_line(MLOG_BOOT, "[gui] eink: key on the glass %lu ms after the GUI took it (%s)\n",
                    (unsigned long)(done - s_key_ms), kind == EinkPush::Full ? "full" : "partial");
    }
    s_key_ms = 0;
  }
#else
  (void)kind;
#endif
}

// Sends what LVGL has drawn when the pacer says it's time. Nothing goes out
// while the panel sleeps; it's kept for the wake.
static void refreshIfDue() {
  if (!s_panel->isOn()) {
#ifdef OFFBAND_GUI_PERF
    s_key_ms = 0;   // a key the screen went dark on never reaches the glass
#endif
    return;
  }
  if (s_panel->takeNeedFull()) s_pacer.requestFull();
  const uint32_t now = millis();
  // A finger down on something LVGL is scrolling: draw where the swipe ends.
  s_pacer.dragging(touchPressed() && s_indev && lv_indev_get_scroll_obj(s_indev), now);
  const EinkPush kind = s_pacer.due(now);
  if (kind == EinkPush::None || !startRefresh(kind)) return;
  const GuiPanel::Refresh r = s_panel->service();
  if (r != GuiPanel::Refresh::Running) endRefresh(r);
}
#else
// A flush is finished when the SPI driver says the pixel write is done. It's
// asked from task context (LVGL's wait callback and the UI loop), never from
// the SPI interrupt: LVGL lives in flash, and the interrupt can fire while a
// SPIFFS write has the flash cache disabled.
static void ackFlush(lv_disp_drv_t* drv) {
  if (s_flush_inflight && s_panel->panel().pollDone()) {
    s_flush_inflight = false;
    lv_disp_flush_ready(drv);
  }
}

static void flushCb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* px) {
  const size_t len = size_t(area->x2 - area->x1 + 1) * size_t(area->y2 - area->y1 + 1) *
                     sizeof(lv_color_t);
  St7789Dma& panel = s_panel->panel();
  panel.setWindow(area->x1, area->y1, area->x2, area->y2);
  if (panel.writePixelsAsync(reinterpret_cast<const uint8_t*>(px), len)) {
    s_flush_inflight = true;
  } else {
    lv_disp_flush_ready(drv);  // nothing went out; don't stall LVGL on it
  }
}
#endif  // GUI_PANEL_EINK

#ifdef OFFBAND_GUI_PERF
// Diag builds: a pixel write that never finishes hangs the refresh until the
// task watchdog fires. Say so once, so the log names the cause (#1445).
static uint32_t s_wait_since = 0;
static bool s_stall_reported = false;

static void noteWait(bool still_waiting) {
  if (!still_waiting) {
    s_wait_since = 0;
    return;
  }
  if (!s_wait_since) s_wait_since = millis();
  if (!s_stall_reported && millis() - s_wait_since > 2000) {
    s_stall_reported = true;
    mesh_log_line(MLOG_BOOT, "[gui] STALL: panel pixel write not finished after 2 s\n");
  }
}
#endif

// LVGL calls this while it waits for a buffer to come back.
static void waitCb(lv_disp_drv_t* drv) {
  ackFlush(drv);
#ifdef OFFBAND_GUI_PERF
  noteWait(s_flush_inflight);
#endif
}

static uint32_t s_frames = 0;
static uint32_t s_frame_ms_total = 0;
static uint32_t s_frame_ms_max = 0;

// Called by LVGL after each refresh with how long it took.
static void monitorCb(lv_disp_drv_t* drv, uint32_t time_ms, uint32_t px) {
  (void)drv;
  s_frames++;
  s_frame_ms_total += time_ms;
  if (time_ms > s_frame_ms_max) s_frame_ms_max = time_ms;
#ifdef OFFBAND_GUI_PERF
  // #1534: a slow frame, with its size, separates a big redraw from a stall.
  if (time_ms > 150) mesh_log_line(MLOG_BOOT, "[gui] slow frame: %lums, %lu px\n", (unsigned long)time_ms, (unsigned long)px);
#else
  (void)px;
#endif
}

void lvglTakeFrameStats(uint32_t* frames, uint32_t* avg_ms, uint32_t* max_ms) {
  *frames = s_frames;
  *avg_ms = s_frames ? s_frame_ms_total / s_frames : 0;
  *max_ms = s_frame_ms_max;
  s_frames = 0;
  s_frame_ms_total = 0;
  s_frame_ms_max = 0;
}

bool lvglBegin(GuiPanel& panel) {
  s_panel = &panel;
  const uint32_t px = uint32_t(panel.width()) * kDrawBufLines;
  const size_t bytes = px * sizeof(lv_color_t);

#ifdef GUI_PANEL_EINK
  // The e-paper flush copies pixels into the panel's frame buffer with the
  // CPU, so nothing DMAs from these buffers: PSRAM serves them and the 30 KB
  // of internal RAM stays free (#2515). Internal RAM only if PSRAM can't.
  // scripts/check_lvgl_buffers.py holds both branches in place.
  void* b1 = heap_caps_malloc_prefer(bytes, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  void* b2 = heap_caps_malloc_prefer(bytes, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                     MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
  // The colour panel's SPI driver DMAs straight from these: internal RAM only.
  void* b1 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  void* b2 = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#endif
  // Where each buffer landed, every boot: a fallback to internal RAM, or a
  // failure, is the first thing a #2515-like report needs to show.
  mesh_log_line(MLOG_BOOT, "[gui] lvgl bufs %uB: b1=%s b2=%s\n", (unsigned)bytes,
                !b1 ? "FAILED" : esp_ptr_external_ram(b1) ? "psram" : "internal",
                !b2 ? "FAILED" : esp_ptr_external_ram(b2) ? "psram" : "internal");
  // One buffer is enough to draw: LVGL then waits for each flush to finish
  // before it draws into the buffer again, so the screen is a little slower,
  // not dark. Giving up when only the second buffer failed left the color
  // T-Deck with no GUI at all (#2651). Only no buffer at all is a failure.
  // scripts/check_lvgl_buffers.py fails CI if the both-or-nothing test returns.
  if (!b1) {
    b1 = b2;
    b2 = nullptr;
  }
  if (!b1) {
    return false;
  }
  if (!b2) {
    mesh_log_line(MLOG_BOOT, "[gui] lvgl single buffer: only one %uB draw buffer fit; drawing is slower\n",
                  (unsigned)bytes);
  }
  if (!panel.begin(bytes)) {
    heap_caps_free(b1);
    heap_caps_free(b2);
    return false;
  }
  s_buf_bytes = (b2 ? 2 : 1) * bytes;

  lv_init();
  lv_disp_draw_buf_init(&s_draw_buf, b1, b2, px);
  lv_disp_drv_init(&s_disp_drv);
  s_disp_drv.hor_res = panel.width();
  s_disp_drv.ver_res = panel.height();
  s_disp_drv.flush_cb = flushCb;
  s_disp_drv.wait_cb = waitCb;
  s_disp_drv.monitor_cb = monitorCb;
  s_disp_drv.draw_buf = &s_draw_buf;
  lv_disp_drv_register(&s_disp_drv);
  return true;
}

static lv_indev_drv_t s_indev_drv;
static TouchSource* s_touch = nullptr;
static TouchMapping s_mapping = {};
static lv_point_t s_last = {0, 0};
static bool s_any_touch = false;
// A failed read keeps a held press for a few polls, then lets it go
// (TouchFrame.h, kReleaseAfterFailedReads).
static FailedReadGuard s_guard;

// The chip's point as LVGL's.
static void toScreen(const TouchPoint& p, uint16_t* x, uint16_t* y) {
  *x = p.x;
  *y = p.y;
  mapTouch(s_mapping, x, y);       // to portrait panel coordinates
  rotateTouch(s_rotation, x, y);   // to where LVGL draws now (Epic H)
}

#ifdef GUI_PANEL_EINK
static bool touchPressed() { return s_guard.pressed(); }

// One read of the chip, kept for later. A failed read keeps nothing: the reads
// after it decide, as they would have anyway.
static void queueTouch(uint32_t now) {
  TouchPoint p{};
  const bool ok = s_touch && s_touch->read(&p);
  if (!ok) return;
  s_queue.offer(p, now);
  // LVGL hears of this press only later: it counts as use now, so the screen
  // doesn't dim or sleep under it.
  if (p.pressed) lv_disp_trig_activity(nullptr);
  #ifdef OFFBAND_GUI_PERF
  if (s_running != EinkPush::None && p.pressed) {
    if (!s_busy_first.pressed) s_busy_first = p;
    s_busy_last = p;
  }
  #endif
}

// The keyboard is read on every pass of a refresh, so its 10-event FIFO can't
// overflow; touch at LVGL's own input period.
static void readDuringRefresh() {
  static uint32_t s_last_read = 0;
  const uint32_t now = millis();
  if (now - s_last_read >= LV_INDEV_DEF_READ_PERIOD) {
    s_last_read = now;
  #ifdef OFFBAND_GUI_PERF
    s_busy_reads++;
  #endif
    queueTouch(now);
  }
  if (s_busy_client) s_busy_client();
}

// Runs a refresh to its end, for the paints that must be on the glass before
// the panel or the board goes dark. The keyboard is still read: a key read
// here wakes the screen once it is off, and Enter on a dark screen only wakes
// it. Touch isn't: a touch now is the one that wakes the panel after it
// sleeps, and LVGL must not also replay it on the lock screen.
static void finishRefresh() {
  GuiPanel::Refresh r;
  while ((r = s_panel->service()) == GuiPanel::Refresh::Running) {
    if (s_busy_client) s_busy_client();
    delay(1);
  }
  endRefresh(r);
}

// Whether what LVGL has under this read differs from what the glass shows:
// drawn since the last refresh, or changed and about to be drawn.
static bool notOnGlass(const TouchPoint& p) {
  uint16_t x, y;
  toScreen(p, &x, &y);
  if (s_pacer.dirty().contains(int16_t(x), int16_t(y))) return true;
  const lv_disp_t* d = lv_disp_get_default();
  const lv_point_t at = {lv_coord_t(x), lv_coord_t(y)};
  for (uint16_t i = 0; d && i < d->inv_p; i++) {
    if (!d->inv_area_joined[i] && _lv_area_is_point_on(&d->inv_areas[i], &at, 0)) return true;
  }
  return false;
}

// Whether the oldest kept read is a press that has to wait: for a key typed
// before it, or for the glass to show what it would land on (GlassHold).
static bool keepPressBack(uint32_t now) {
  TouchPoint p{};
  uint32_t ms = 0, key_ms = 0;
  if (s_replay.holding() || s_guard.pressed() || !s_queue.peek(&p, &ms) || !p.pressed) return false;
  if (s_key_waiting && s_key_waiting(&key_ms) && keyGoesFirst(true, key_ms, true, ms)) return true;
  s_glass_hold.tick(now);
  if (!s_glass_hold.keepBack(notOnGlass(p), now)) return false;
  s_pacer.keyed();   // the refresh it waits for takes the short gap
  return true;
}
#endif

void lvglSetBusyClient(void (*client)()) { s_busy_client = client; }

void lvglSetKeyWaiting(bool (*waiting)(uint32_t* at)) {
#ifdef GUI_PANEL_EINK
  s_key_waiting = waiting;
#else
  (void)waiting;
#endif
}

bool lvglRefreshing() {
#ifdef GUI_PANEL_EINK
  return s_running != EinkPush::None;
#else
  return false;
#endif
}

bool lvglTouchWaiting(uint32_t* at) {
#ifdef GUI_PANEL_EINK
  return s_queue.peek(nullptr, at);
#else
  (void)at;
  return false;
#endif
}

void lvglNoteKey() {
#ifdef GUI_PANEL_EINK
  s_pacer.keyed();
  #ifdef OFFBAND_GUI_PERF
  if (!s_key_ms) s_key_ms = millis() | 1u;   // never 0, which means none
  #endif
#endif
}

#ifdef OFFBAND_GUI_PERF
// Diag builds (#1764): one line per press that was meant as a drag. Beyond
// the meter's rate and travel it says what LVGL did with it: whether it ever
// chose something to scroll, and what the finger landed on. A drag on an
// object that isn't clickable, with no scrollable ancestor, finds nothing to
// scroll (the lists Epic T #1785 made clickable).
static DragMeter s_drag;
static bool s_drag_scrolled = false;
static bool s_drag_seen_act = false;
static char s_drag_act[40] = "";
static uint8_t s_drag_lines = 0;
static constexpr uint8_t kDragMaxLines = 60;

static void dragMeterRead(uint16_t x, uint16_t y) {
  const uint32_t now = millis();
  if (!s_drag.active()) {
    s_drag.begin(x, y, now);
    s_drag_scrolled = false;
    s_drag_seen_act = false;
    snprintf(s_drag_act, sizeof s_drag_act, "none");
  } else {
    s_drag.move(x, y, now);
  }
  if (!s_indev) return;
  if (lv_indev_get_scroll_obj(s_indev)) s_drag_scrolled = true;
  // LVGL sets the pressed object after it takes the first pressed read, so it
  // is read on the next one.
  lv_obj_t* act = s_indev->proc.types.pointer.act_obj;
  if (!s_drag_seen_act && act) {
    s_drag_seen_act = true;
    // Generations up to the first ancestor that could scroll vertically: the
    // SCROLLABLE flag (on by default on nearly everything) and content beyond
    // its top or bottom, as LVGL's own scroll search requires. -1: none.
    int range_up = -1;
    int gen = 0;
    for (lv_obj_t* o = act; o && gen < 16; o = lv_obj_get_parent(o), gen++) {
      if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) &&
          (lv_obj_get_scroll_top(o) > 0 || lv_obj_get_scroll_bottom(o) > 0)) {
        range_up = gen;
        break;
      }
    }
    snprintf(s_drag_act, sizeof s_drag_act, "click=%d scroll_range_up=%d",
             int(lv_obj_has_flag(act, LV_OBJ_FLAG_CLICKABLE)), range_up);
  }
}

static void dragMeterRelease() {
  if (!s_drag.active()) return;
  const DragMeter::Summary s = s_drag.end();
  if (!DragMeter::isDrag(s) || s_drag_lines >= kDragMaxLines) return;
  s_drag_lines++;
  mesh_log_line(MLOG_BOOT,
                "[gui] drag ms=%lu reads=%u rps=%u moved=%u net=%d,%d path=%u max_step=%u lvgl_scrolled=%d act %s\n",
                (unsigned long)s.ms, unsigned(s.reads), unsigned(s.reads_per_s), unsigned(s.moved_reads), int(s.dx),
                int(s.dy), unsigned(s.path), unsigned(s.max_step), int(s_drag_scrolled), s_drag_act);
}
#endif

static void touchReadCb(lv_indev_drv_t* drv, lv_indev_data_t* data) {
  (void)drv;
  TouchPoint p{};
  bool ok;
  bool queued = false;
  uint32_t taken_ms = 0;
#ifdef GUI_PANEL_EINK
  // What a refresh caught goes first, oldest first, in this one pass: LVGL
  // calls again at once while continue_reading is set. A long hold is
  // replayed over the reads that follow instead (TouchReplay).
  if (keepPressBack(millis())) {
    queueTouch(millis());   // behind what is waiting
    data->continue_reading = false;
    data->point = s_last;
    data->state = LV_INDEV_STATE_RELEASED;   // as LVGL last saw it
    return;
  }
  bool more = false;
  bool restamp = false;
  uint32_t press_stamp = 0;
  queued = s_replay.next(millis(), &p, &taken_ms, &more, &restamp, &press_stamp);
  // A press LVGL took before the refresh: its long-press clock counts only
  // the time the finger was down (TouchReplay::next).
  if (restamp && s_indev) s_indev->proc.pr_timestamp = press_stamp;
  data->continue_reading = queued && more;
  // A long hold is handed over across several passes: the chip is still read
  // on each, behind it.
  if (queued && !more && !s_queue.empty()) queueTouch(millis());
  if (s_queue.empty() && !s_replay.holding()) s_glass_hold.drained();
#endif
  if (queued) {
    ok = true;
  } else {
    ok = s_touch && s_touch->read(&p);
  }
  (void)taken_ms;
  // #2430: whether the press now starting was made during a refresh and replayed after
  // it. It landed on whatever the refresh drew, not on what the finger was aimed at.
  if (ok && p.pressed && !s_guard.pressed()) s_press_caught = queued;
#ifdef OFFBAND_GUI_PERF
  const bool press_edge = ok && p.pressed && !s_guard.pressed();
  #ifdef GUI_PANEL_EINK
  if (press_edge) s_press_ms = queued ? taken_ms : millis();
  #endif
#endif
#ifdef OFFBAND_GUI_PERF
  // #2168 (E): how long a finger stays down in a tap. A screen change waits
  // for the lift, so this is the part of a tap's delay no code can see.
  {
    static uint32_t s_down_ms = 0;
    static uint8_t s_ups = 0;
    const uint32_t t = queued ? taken_ms : millis();
    if (ok && p.pressed && !s_guard.pressed()) s_down_ms = t;
    if (ok && !p.pressed && s_guard.pressed() && s_down_ms && s_ups < 30) {
      s_ups++;
      mesh_log_line(MLOG_BOOT, "[gui] touch up after %lu ms%s\n", (unsigned long)(t - s_down_ms),
                    queued ? " (caught in a refresh)" : "");
    }
  }
#endif
#if defined(GUI_PANEL_EINK) && defined(GUI_OPT_TAP_GAP)
  // #2168 prototype: a tap's screen waits the key gap, not the full one, as
  // a key's does (#2164). The bench saw taps within a second of a refresh
  // wait out the rest of its 1000 ms gap.
  if (ok && p.pressed && !s_guard.pressed()) s_pacer.keyed();
#endif
  s_guard.update(ok, p.pressed);
  if (ok) {
    if (p.pressed) {
      uint16_t x, y;
      toScreen(p, &x, &y);
#ifdef OFFBAND_GUI_PERF
      // Diag builds: the first presses, raw and as LVGL gets them, so a bench
      // tap settles any mapping question (#1730).
      static uint8_t s_logged = 0;
      if (press_edge && s_logged < 30) {
        s_logged++;
        mesh_log_line(MLOG_BOOT, "[gui] touch raw=%u,%u -> %u,%u rot=%u%s\n", unsigned(p.x), unsigned(p.y), unsigned(x),
                      unsigned(y), unsigned(s_rotation), queued ? " (caught in a refresh)" : "");
      }
#endif
      s_last.x = lv_coord_t(x);
      s_last.y = lv_coord_t(y);
      s_any_touch = true;
#ifdef OFFBAND_GUI_PERF
      dragMeterRead(x, y);
#endif
    }
  }
#ifdef OFFBAND_GUI_PERF
  if (!s_guard.pressed()) dragMeterRelease();
#endif
  data->point = s_last;
  data->state = s_guard.pressed() ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void lvglAttachTouch(TouchSource& touch, const TouchMapping& mapping) {
  s_touch = &touch;
  s_mapping = mapping;
  lv_indev_drv_init(&s_indev_drv);
  s_indev_drv.type = LV_INDEV_TYPE_POINTER;
  s_indev_drv.read_cb = touchReadCb;
#ifdef GUI_PANEL_EINK
  einkScrollAttach(&s_indev_drv);   // a drag stops where the finger does
#endif
  s_indev = lv_indev_drv_register(&s_indev_drv);
}

bool lvglLastTouch(uint16_t* x, uint16_t* y) {
  if (!s_any_touch) return false;
  *x = uint16_t(s_last.x);
  *y = uint16_t(s_last.y);
  return true;
}

bool lvglPressCaughtInRefresh() { return s_press_caught; }

void lvglLoop() {
  ackFlush(&s_disp_drv);
  lv_timer_handler();
#ifdef GUI_PANEL_EINK
  if (!s_panel) return;
  if (s_running == EinkPush::None) {
    refreshIfDue();
    return;
  }
  readDuringRefresh();
  const GuiPanel::Refresh r = s_panel->service();
  if (r != GuiPanel::Refresh::Running) endRefresh(r);
#endif
}

uint32_t lvglPaintBeforeSleep() {
#ifdef GUI_PANEL_EINK
  if (!s_panel || !s_panel->isOn()) return 0;
  const uint32_t t0 = millis();
  // A refresh already on its way ends first: nothing may be sent into it.
  if (s_running != EinkPush::None) finishRefresh();
  lv_refr_now(nullptr);   // what changed, into the frame buffer
  const EinkPush kind = s_pacer.beforeSleep();
  const bool painted = kind != EinkPush::None && startRefresh(kind);
  if (painted) finishRefresh();
  // What was pressed before the screen went dark is not for the lock screen.
  s_replay.clear();
  s_glass_hold.drained();
  return painted ? millis() - t0 : 0;
#else
  return 0;
#endif
}

// Epic H: the panel turned by MADCTL, LVGL told the new resolution, and
// touches mapped the same way. The draw buffers are sized in pixels, so they
// serve either orientation.
void lvglSetRotation(uint16_t rotation, uint8_t portrait_madctl) {
  if (!s_panel) return;
  const Layout l = layoutFor(rotation);
#ifdef GUI_PANEL_EINK
  // No MADCTL: the panel turns each pixel as it's drawn. The whole screen is redrawn
  // in the new orientation, so it goes out as one full refresh.
  (void)portrait_madctl;
  s_panel->setRotation(l.rotation);
  s_pacer.requestFull();
#else
  // Let the last frame finish first; a frame takes tens of ms, so 200 ms
  // means the transfer is stuck, and turning anyway beats hanging the loop.
  const uint32_t t0 = millis();
  while (s_flush_inflight && millis() - t0 < 200) ackFlush(&s_disp_drv);
  s_panel->panel().setMadctl(madctlFor(l.rotation, portrait_madctl));
#endif
  s_rotation = l.rotation;
  // A touch held across the turn is in the old coordinates: drop it.
  s_guard.release();
#ifdef GUI_PANEL_EINK
  s_replay.clear();
  s_glass_hold.drained();
#endif
  s_last = {0, 0};
  s_disp_drv.hor_res = l.w;
  s_disp_drv.ver_res = l.h;
  lv_disp_t* d = lv_disp_get_default();
  if (d) {
    lv_disp_drv_update(d, &s_disp_drv);
    lv_obj_invalidate(lv_scr_act());
  }
}

size_t lvglDrawBufBytes() { return s_buf_bytes; }

}  // namespace gui
}  // namespace offband
