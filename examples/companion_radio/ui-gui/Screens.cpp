#include "Screens.h"

#include <string.h>

#include <MeshLog.h>
#include <helpers/ChannelKeys.h>
#include <helpers/TimeZones.h>
#include <helpers/gui/BottomStack.h>
#include <helpers/gui/LabelWrap.h>
#include <helpers/gui/LookMap.h>
#include <helpers/gui/LvRestyle.h>
#include <helpers/gui/ScrollBody.h>
#include <helpers/gui/SignalLevel.h>
#include <helpers/gui/hw/GuiFonts.h>

#include "ShellWidgets.h"

using namespace offband::gui;
using namespace shell;

extern "C" const lv_img_dsc_t ob_logo_64;   // the Offband mark (boot and lock)

namespace {

#ifdef OFFBAND_GUI_PERF
// #2168: where a rebuild's time goes, one log line per rebuild. rebuild()
// laps its phases; the list builders add their item count and the time of
// their item loop and of the layout they force. All in ms (lv_tick).
struct RebuildSpans {
  uint32_t t0, mark;
  uint32_t clean = 0, status = 0, body = 0, tabs = 0, focus = 0;
  uint32_t items = 0, item_loop = 0, layout = 0;
  void lap(uint32_t* into) {
    const uint32_t now = lv_tick_get();
    *into += now - mark;
    mark = now;
  }
};
RebuildSpans* s_rb = nullptr;   // the rebuild in progress, for the builders

struct RebuildLog {
  RebuildSpans s;
  int detail;
  explicit RebuildLog(int d) : detail(d) {
    s.t0 = s.mark = lv_tick_get();
    s_rb = &s;
  }
  ~RebuildLog() {
    s_rb = nullptr;
    mesh_log_line(MLOG_BOOT,
                  "[gui] rebuild %d: total=%lu clean=%lu status=%lu body=%lu tabs=%lu focus=%lu items=%lu "
                  "item_loop=%lu layout=%lu\n",
                  detail, (unsigned long)lv_tick_elaps(s.t0), (unsigned long)s.clean, (unsigned long)s.status,
                  (unsigned long)s.body, (unsigned long)s.tabs, (unsigned long)s.focus, (unsigned long)s.items,
                  (unsigned long)s.item_loop, (unsigned long)s.layout);
  }
};
  #define RB_LAP(field) \
    do {                \
      if (s_rb) s_rb->lap(&s_rb->field); \
    } while (0)
  #define RB_ADD(field, v) \
    do {                   \
      if (s_rb) s_rb->field += (v); \
    } while (0)
#else
  #define RB_LAP(field) \
    do {                \
    } while (0)
  #define RB_ADD(field, v) \
    do {                   \
    } while (0)
#endif

const char* const kByButton = byButton();

// E-paper keeps the lock screen on the glass while the panel sleeps, and
// nothing refreshes it there: it draws nothing that changes, so no clock,
// date, zone or battery (owner, #2218). A lit panel ticks its clock.
#ifdef GUI_PANEL_EINK
constexpr bool kLockStatic = true;
#else
constexpr bool kLockStatic = false;
#endif

// Tab icons, 16 px, after the design's stroke icons. lv_line keeps the
// pointer, so the point lists live for the program.
const lv_point_t kHome[] = {{2, 7}, {8, 2}, {14, 7}, {14, 14}, {2, 14}, {2, 7}};
const lv_point_t kHomeDoor[] = {{6, 14}, {6, 10}, {10, 10}, {10, 14}};
const lv_point_t kChat[] = {{2, 3}, {14, 3}, {14, 11}, {6, 11}, {3, 14}, {3, 11}, {2, 11}, {2, 3}};
const lv_point_t kNodes[] = {{4, 4}, {12, 5}, {7, 12}, {4, 4}};
// DMs (Epic Z, mockup 1): a person, head and shoulders, with a speech bubble.
const lv_point_t kDmHead[] = {{4, 4}, {6, 4}, {7, 5}, {7, 7}, {6, 8}, {4, 8}, {3, 7}, {3, 5}, {4, 4}};
const lv_point_t kDmBody[] = {{1, 15}, {1, 13}, {3, 11}, {7, 11}, {9, 13}, {9, 15}};
const lv_point_t kDmBubble[] = {{9, 1}, {15, 1}, {15, 6}, {13, 6}, {11, 8}, {11, 6}, {9, 6}, {9, 1}};
const lv_point_t kMap[] = {{1, 3}, {5, 2}, {10, 3}, {15, 2}, {15, 13}, {10, 14}, {5, 13}, {1, 14}, {1, 3}};
const lv_point_t kMapFold1[] = {{5, 2}, {5, 13}};
const lv_point_t kMapFold2[] = {{10, 3}, {10, 14}};
// The gear: a hub ring and eight short teeth outside it.
const lv_point_t kTeeth[8][2] = {{{8, 1}, {8, 4}},   {{8, 12}, {8, 15}}, {{1, 8}, {4, 8}},   {{12, 8}, {15, 8}},
                                 {{3, 3}, {5, 5}},   {{11, 11}, {13, 13}}, {{13, 3}, {11, 5}}, {{3, 13}, {5, 11}}};
const lv_point_t kBell[] = {{3, 10}, {3, 6}, {5, 3}, {9, 3}, {11, 6}, {11, 10}, {12, 11}, {2, 11}, {3, 10}};
const lv_point_t kBellClapper[] = {{6, 13}, {8, 13}};
const lv_point_t kBellSlash[] = {{1, 1}, {13, 13}};
const lv_point_t kChevron[] = {{7, 4}, {2, 10}, {7, 16}};   // the "‹" back mark
// Empty-state icons, 34 px: one bubble (a thread), two bubbles (the list).
const lv_point_t kBubble[] = {{5, 7}, {29, 7}, {29, 22}, {14, 22}, {8, 27}, {8, 22}, {5, 22}, {5, 7}};
const lv_point_t kBubbleA[] = {{4, 9}, {20, 9}, {20, 19}, {11, 19}, {7, 22}, {7, 19}, {4, 19}, {4, 9}};
const lv_point_t kBubbleB[] = {{24, 13}, {30, 13}, {30, 23}, {27, 23}, {27, 26}, {23, 23}, {17, 23}, {17, 22}};

// The bell in the conversation header and on muted rows: bell for All, "@"
// for Mentions, bell with a slash for Off (spec v0.3 "Channel notifications").
void bellIcon(lv_obj_t* parent, NotifyMode mode, uint32_t rgb) {
  lv_obj_t* ic = box(parent, 14, 14);
  if (mode == NotifyMode::Mentions) {
    lv_obj_t* at = label(ic, FontRole::Body, rgb, "@");
    lv_obj_center(at);
    return;
  }
  line(ic, kBell, 9, rgb);
  line(ic, kBellClapper, 2, rgb);
  if (mode == NotifyMode::Off) line(ic, kBellSlash, 2, rgb);
}

const char* const kTabName[] = {"HOME", "CHAT", "DMS", "NODES", "MAP", "SETUP"};
static_assert(sizeof kTabName / sizeof kTabName[0] == kTabCount, "one name per tab");
const char* const kCellName[] = {"RADIO", "HEARD", "UNREAD", "GPS", "BATTERY", "AIRTIME"};

void dot(lv_obj_t* parent, int16_t x, int16_t y, uint32_t rgb, int16_t d = 4) {
  lv_obj_t* o = box(parent, d, d);
  lv_obj_set_pos(o, x - d / 2, y - d / 2);
  lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, c(rgb), 0);
}

void tabIcon(lv_obj_t* parent, Tab tab, uint32_t rgb) {
  lv_obj_t* ic = box(parent, 16, 16);
  switch (tab) {
    case Tab::Home:
      line(ic, kHome, 6, rgb);
      line(ic, kHomeDoor, 4, rgb);
      break;
    case Tab::Chat:
      line(ic, kChat, 8, rgb);
      break;
    case Tab::Dms:
      line(ic, kDmHead, 9, rgb);
      line(ic, kDmBody, 6, rgb);
      line(ic, kDmBubble, 8, rgb);
      break;
    case Tab::Nodes:
      line(ic, kNodes, 4, rgb);
      dot(ic, 4, 4, rgb);
      dot(ic, 12, 5, rgb);
      dot(ic, 7, 12, rgb);
      break;
    case Tab::Map:
      line(ic, kMap, 9, rgb);
      line(ic, kMapFold1, 2, rgb);
      line(ic, kMapFold2, 2, rgb);
      break;
    default: {
      for (const auto& tooth : kTeeth) line(ic, tooth, 2, rgb);
      lv_obj_t* hub = box(ic, 8, 8);
      lv_obj_center(hub);
      lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_border_width(hub, 1, 0);
      lv_obj_set_style_border_color(hub, c(rgb), 0);
      break;
    }
  }
}

}  // namespace

void GuiShell::begin(const ThemeTokens& t, Look look, ShellModel* model) {
  _model = model;
  _group = lv_group_create();
  // Swipes, on the screen object, which outlives every rebuild: up unlocks
  // Lock; right leaves Compose (spec: Back is "‹ or swipe right"). The
  // keyboard doesn't pass its own drags up, so a slide between keys isn't a
  // swipe.
  lv_obj_t* scr = lv_scr_act();
  lv_obj_add_flag(scr, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(
      scr,
      [](lv_event_t* e) {
        GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
        const lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
        if (self->_locked && dir == LV_DIR_TOP) {
          self->later([](GuiShell* s) { s->showTab(s->_tab); });
        } else if (self->_composing && dir == LV_DIR_RIGHT) {
          self->later([](GuiShell* s) { s->leaveCompose(); });
        }
      },
      LV_EVENT_GESTURE, this);
  setTheme(t, look);
}

// Runs fn after the current LVGL event: a rebuild deletes the object LVGL
// is still dispatching to.
// One switch can be pending: a second tap before it runs replaces it (the
// latest choice wins) rather than scheduling a second rebuild.
void GuiShell::later(void (*fn)(GuiShell*)) {
  const bool scheduled = _pending_fn != nullptr;
  _pending_fn = fn;
  if (scheduled) return;
  lv_async_call(
      [](void* p) {
        GuiShell* self = static_cast<GuiShell*>(p);
        void (*run)(GuiShell*) = self->_pending_fn;
        self->_pending_fn = nullptr;
        if (run) run(self);
      },
      this);
}

void GuiShell::openThread(int thread) {
  _thread = thread;
  _jump_unread = 0;
#ifdef GUI_OPT_LAZY
  _lazy_rows = 0;   // a thread opens on its newest messages
#endif
  if (thread >= 0) {
    _focus_thread = thread;
    // Before threadOpened marks it read: how many to jump back over.
    const Thread* th = _model->store().threadAt(thread);
    if (th && _model->guiPrefs().jump_to_unread) _jump_unread = th->unread;
    _model->threadOpened(thread);
  }
  _shown_rev = _model->store().revision();
  rebuild();
}

void GuiShell::setTheme(const ThemeTokens& t, Look look) {
  _t = t;
  _look = lookTokens(look);
  sdNotice(false, 0, 0);   // redrawn in the new colors on the next tick
  hideBanner();            // drawn in the old colors; the message is still in its list
  rebuild();
}

void GuiShell::setLayout(const Layout& l) {
  _lay = l;
  sdNotice(false, 0, 0);   // redrawn at the new size on the next tick
  hideBanner();            // placed for the old size
  if (_model) rebuild();   // before begin() only the layout is kept
}

lv_obj_t* GuiShell::host(lv_obj_t* scr) {
  if (!landscape()) return scr;
  lv_obj_t* h = box(scr, _lay.content_w, _lay.h);
  lv_obj_set_pos(h, _lay.content_x, 0);
  return h;
}

// A sheet's backdrop (dims the screen below the status strip; a tap on it
// closes the sheet) and the sheet panel, whose top corners take the Look's
// radius. Class B starts the panel right of the rail (ObScreen landscape).
lv_obj_t* GuiShell::sheetBackdrop() {
  lv_obj_t* b = box(lv_layer_top(), _lay.w, _lay.h - kStatusH);
  lv_obj_set_pos(b, 0, kStatusH);
  lv_obj_set_style_bg_opa(b, scrimOpa(LV_OPA_50), 0);
  lv_obj_set_style_bg_color(b, lv_color_black(), 0);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  return b;
}

lv_obj_t* GuiShell::sheetPanel(lv_obj_t* backdrop) {
  const int16_t r = _look.pill_chips ? 12 : 0;
  lv_obj_t* sheet = box(backdrop, _lay.w - _lay.sheet_left, LV_SIZE_CONTENT);
  lv_obj_align(sheet, LV_ALIGN_BOTTOM_RIGHT, 0, r);
  lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(sheet, c(_t.bg3), 0);
  lv_obj_set_style_radius(sheet, r, 0);
  lv_obj_set_style_border_side(sheet, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(sheet, 1, 0);
  lv_obj_set_style_border_color(sheet, c(_t.line), 0);
  lv_obj_set_style_pad_bottom(sheet, r + (landscape() ? 5 : 6), 0);
  lv_obj_set_flex_flow(sheet, LV_FLEX_FLOW_COLUMN);
  lv_obj_add_flag(sheet, LV_OBJ_FLAG_CLICKABLE);   // a tap on the sheet isn't a backdrop tap
  return sheet;
}

// The SD copy notice (Epic I #1705, owner-approved mockup 6): on the top
// layer, over whatever screen is up, while the first copy (or a catch-up)
// runs long enough to notice. The radio keeps receiving underneath.
void GuiShell::sdNotice(bool show, uint16_t done, uint16_t total) {
  if (!show) {
    if (_sdn) lv_obj_del(_sdn);
    _sdn = _sdn_bar = _sdn_count = nullptr;
    return;
  }
  if (!_sdn) {
    _sdn = box(lv_layer_top(), _lay.w, _lay.h - kStatusH);
    lv_obj_set_pos(_sdn, 0, kStatusH);
    lv_obj_set_style_bg_opa(_sdn, scrimOpa(LV_OPA_70), 0);
    lv_obj_set_style_bg_color(_sdn, lv_color_black(), 0);
    lv_obj_add_flag(_sdn, LV_OBJ_FLAG_CLICKABLE);   // taps don't reach the screen under it
    lv_obj_t* p = box(_sdn, _lay.w - 24, LV_SIZE_CONTENT);
    lv_obj_center(p);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(p, c(_t.bg3), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, c(_t.line), 0);
    lv_obj_set_style_radius(p, 8, 0);
    lv_obj_set_style_pad_all(p, 10, 0);
    lv_obj_set_style_pad_row(p, 6, 0);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    label(p, FontRole::Body, _t.ink, "Copying messages to the SD card");
    lv_obj_t* track = box(p, LV_PCT(100), 8);
    lv_obj_set_style_border_width(track, 1, 0);
    lv_obj_set_style_border_color(track, c(_t.line), 0);
    lv_obj_set_style_radius(track, 3, 0);
    _sdn_bar = box(track, 0, LV_PCT(100));
    lv_obj_set_style_bg_opa(_sdn_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(_sdn_bar, c(_t.sig), 0);
    _sdn_count = label(p, FontRole::Meta, _t.dim, "");
    lv_obj_t* hint = label(p, FontRole::Label, _t.ink2, "The radio keeps receiving. Leave the card in until this finishes.");
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
  }
  const uint16_t pct = total ? uint16_t(uint32_t(done) * 100 / total) : 0;
  lv_obj_set_width(_sdn_bar, LV_PCT(pct > 100 ? 100 : pct));
  lv_label_set_text_fmt(_sdn_count, "%u of %u", unsigned(done), unsigned(total));
}

// ------------------------------------------------------------------ banner

namespace {
constexpr uint32_t kBannerMs = 4000;   // mockup 9: "about 4 seconds"
constexpr lv_coord_t kBannerH = 40;
}   // namespace

void GuiShell::offerBanner(uint32_t seq, bool mentions_self, uint32_t now) {
  // Never on the lock screen (#2218), and never over something being typed.
  if (_locked || _composing || _set_text || _login || _searching || chanTyping()) return;
  const MsgStore& s = _model->store();
  const MsgRecord* m = s.msg(seq);
  if (!m || m->own) return;
  const int t = m->thread;
  const Thread* th = s.threadAt(t);
  if (!th) return;
  const ThreadKind kind = ThreadKind(th->kind);
  const Banner b = bannerFor(kind, _model->threadMode(t), mentions_self);
  if (b == Banner::None) return;
  if (threadTab() && _thread == t) return;   // already reading it
  bannerBar(_t.line);

  if (kind == ThreadKind::Channel) {
    lv_obj_t* tile = box(_banner, 22, 22);
    lv_obj_set_style_border_width(tile, 1, 0);
    lv_obj_set_style_border_color(tile, c(_t.line), 0);
    lv_obj_set_style_radius(tile, _look.pill_chips ? 6 : 0, 0);
    lv_obj_center(label(tile, FontRole::BodySmall, _t.ink2, "#"));
  } else {
    typeTile(_banner, kind == ThreadKind::Room ? NodeKind::Room : NodeKind::Chat);
  }
  lv_obj_t* col = box(_banner, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_t* name = label(col, FontRole::Body, _t.ink);
  userText(name, th->name);
  lv_obj_set_width(name, LV_PCT(100));
  oneLine(name, FontRole::Body);
  // The first line of the message; a channel's or room's carries who wrote it.
  char line1[kMsgTextMax + kMsgSenderLen + 3];
  size_t len = 0;
  if (m->sender[0]) len = size_t(snprintf(line1, sizeof line1, "%s: ", m->sender));
  if (len >= sizeof line1) len = sizeof line1 - 1;
  for (size_t i = 0; i < m->text_len && len + 1 < sizeof line1 && m->text[i] != '\n'; i++) line1[len++] = m->text[i];
  line1[len] = '\0';
  lv_obj_t* pv = label(col, FontRole::BodySmall, _t.ink2);
  userText(pv, line1);
  lv_obj_set_width(pv, LV_PCT(100));
  oneLine(pv, FontRole::BodySmall);
  label(_banner, FontRole::Label, _t.sig, "Open \xE2\x80\xBA");   // "Open ›"

  _banner_thread = t;
  _banner_until = now + kBannerMs;
}

// The bar both banners share, replacing any that shows. `edge`: its bottom line's color.
void GuiShell::bannerBar(uint32_t edge) {
  hideBanner();   // a newer message replaces the one showing
  const lv_coord_t x = landscape() ? _lay.content_x : 0;
  const lv_coord_t w = landscape() ? _lay.content_w : _lay.w;
  _banner = box(lv_layer_top(), w, kBannerH);
  lv_obj_set_pos(_banner, x, kStatusH);
  lv_obj_set_style_bg_opa(_banner, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(_banner, c(_t.bg3), 0);
  // E-paper: a plain bordered bar, drawn once and cleared once (mockup 11).
  lv_obj_set_style_border_width(_banner, 1, 0);
  lv_obj_set_style_border_side(_banner, _t.flat ? LV_BORDER_SIDE_FULL : LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_color(_banner, c(_t.flat ? _t.ink : edge), 0);
  lv_obj_set_style_pad_hor(_banner, 8, 0);
  lv_obj_set_flex_flow(_banner, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(_banner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(_banner, 6, 0);
  // A tap opens it. It is never in the focus group, so it takes no focus and
  // no button press but Open (action()).
  lv_obj_add_flag(_banner, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(
      _banner,
      [](lv_event_t* e) {
        static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->openBanner(); });
      },
      LV_EVENT_CLICKED, this);
  _banner_req = false;
}

// A request's "?" tile, in the warning color (mockups 5 and 10); ink on e-paper.
lv_obj_t* GuiShell::requestTile(lv_obj_t* parent) {
  lv_obj_t* tile = box(parent, 22, 22);
  lv_obj_set_style_border_width(tile, 1, 0);
  lv_obj_set_style_border_color(tile, c(_t.flat ? _t.ink : _t.warn), 0);
  lv_obj_set_style_radius(tile, _look.pill_chips ? 6 : 0, 0);
  lv_obj_center(label(tile, FontRole::BodySmall, _t.flat ? _t.ink : _t.warn, "?"));
  return tile;
}

void GuiShell::offerRequestBanner(const char* name, uint32_t now) {
  _req_dirty = true;   // the list changed, whether or not a banner can show
  if (_locked || _composing || _set_text || _login || _searching || chanTyping()) return;
  if (!name || !name[0]) return;
  bannerBar(_t.warn);
  requestTile(_banner);
  lv_obj_t* col = box(_banner, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_t* nl = label(col, FontRole::Body, _t.ink);
  userText(nl, name);
  lv_obj_set_width(nl, LV_PCT(100));
  oneLine(nl, FontRole::Body);
  label(col, FontRole::BodySmall, _t.ink2, "wants to message you");
  label(_banner, FontRole::Label, _t.flat ? _t.ink : _t.warn, "View \xE2\x80\xBA");   // "View ›"
  _banner_req = true;
  textf(_banner_name, sizeof _banner_name, "%s", name);
  _banner_thread = -1;
  _banner_until = now + kBannerMs;
}

void GuiShell::bannerTick(uint32_t now) {
  if (_banner && (_locked || int32_t(now - _banner_until) >= 0)) hideBanner();
}

void GuiShell::readRequests() {
  _nreq = _model->introRequests(_reqs, kReqShown);
  if (_nreq > kReqShown) _nreq = kReqShown;
  // FNV-1a over each key and its count; an empty list is 0, the value it starts at, so
  // a radio with no requests never redraws for them.
  uint32_t h = 0;
  if (_nreq) {
    h = 2166136261u;
    auto mix = [&h](uint8_t b) { h = (h ^ b) * 16777619u; };
    for (size_t i = 0; i < _nreq; i++) {
      for (uint8_t b : _reqs[i].key) mix(b);
      mix(_reqs[i].held);
    }
    if (!h) h = 1;
  }
  _req_sig = h;
}

void GuiShell::requestsTick(uint32_t now) {
  if (!_req_dirty && now - _req_polled < kReqPollMs) return;
  _req_polled = now;
  _req_dirty = false;
  const uint32_t before = _req_sig;
  readRequests();
  if (_req_sig == before) return;
  tabBadge(Tab::Dms);
  // The sheet's request answered elsewhere (the client accepted or declined it): close it.
  if (_sheet == Sheet::Request) {
    bool still = false;
    for (size_t i = 0; i < _nreq && !still; i++) still = memcmp(_reqs[i].key, _req_open.key, 32) == 0;
    if (!still) closeSheet();
  }
  if (!_locked && _tab == Tab::Dms && _thread < 0 && _sheet == Sheet::None) rebuild();
}

void GuiShell::hideBanner() {
  if (_banner) lv_obj_del(_banner);
  _banner = nullptr;
}

// Its conversation, under its own tab, with that tab selected (ruling 6).
void GuiShell::openBanner() {
  const int t = _banner_thread;
  const bool req = _banner_req;
  hideBanner();
  if (req) {   // mockup 10: DMs, Requests on top, that sender's row in focus
    if (_locked || _composing || _set_text || _login || _searching || chanTyping()) return;
    readRequests();
    _req_focus = false;
    for (size_t i = 0; i < _nreq; i++) {
      if (strcmp(_reqs[i].name, _banner_name) == 0) {
        memcpy(_req_focus_key, _reqs[i].key, sizeof _req_focus_key);
        _req_focus = true;
        break;
      }
    }
    if (!_req_focus && _nreq) {   // renamed or gone since: the first request
      memcpy(_req_focus_key, _reqs[0].key, sizeof _req_focus_key);
      _req_focus = true;
    }
    if (_tab == Tab::Dms) {
      _thread = -1;
      rebuild();
    } else {
      showTab(Tab::Dms);
    }
    return;
  }
  const Thread* th = _model->store().threadAt(t);
  // Typing began while it showed: the draft is kept, the banner just goes.
  if (!th || _locked || _composing || _set_text || _login || _searching || chanTyping()) return;
  showTab(tabFor(ThreadKind(th->kind)));
  openThread(t);
}

void GuiShell::showLock() {
  if (_locked) return;
  _locked = true;
  // A switch still waiting to run (a tap just before the lock) would undo it.
  _pending_fn = nullptr;
  // rebuild() closes the sheets, the popover and the key preview; the SD
  // notice and the banner are the things left on the top layer.
  sdNotice(false, 0, 0);
  hideBanner();   // nothing of a message on the lock screen (#2218)
  rebuild();
}

void GuiShell::showTab(Tab tab) {
  if (!_locked && tab == _tab) return;
  if (tab != _tab && isThreadTab(tab)) _thread = -1;   // the tab opens on the list
  if (tab != _tab && tab == Tab::Nodes) resetNodes();
  if (tab != _tab && tab == Tab::Map) resetMap();
  if (tab != _tab && tab == Tab::Setup) resetSetup();
  if (tab != _tab && _tab == Tab::Setup) _model->savePrefsNow();   // leaving Settings keeps its changes
  _locked = false;
  _tab = tab;
  rebuild();
}

// Coming to Map from another tab: the radar at 3 km, nothing selected
// (mockup 3), and no detail left open from an earlier visit.
void GuiShell::resetMap() {
  _detail = _login = _login_sent = false;
  _radar_step = kRadarStartStep;
  _radar_sel_set = false;
}

// Coming to Nodes from another tab: the list, the first batch (a DM from a
// detail left Nodes with the detail, or search, still set).
void GuiShell::resetNodes() {
  _node_cap = kNodeBatch;
  _detail = _login = _login_sent = false;
  _searching = _search_kb = _search_wheel = false;
}

// Focus is drawn as a 2 px signal outline, the same on every item.
void GuiShell::focusable(lv_obj_t* o) {
  lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
#ifdef GUI_OPT_NO_CLICK_FOCUS
  // #2168 prototype: a finger doesn't move the focus outline (keys and USR
  // still do). On e-paper the outline moving at the press was a refresh of
  // its own before the tap's screen came.
  lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICK_FOCUSABLE);
#endif
  lv_obj_set_style_outline_color(o, c(_t.sig), LV_STATE_FOCUSED);
  lv_obj_set_style_outline_width(o, 2, LV_STATE_FOCUSED);
  lv_obj_set_style_outline_pad(o, -2, LV_STATE_FOCUSED);
  lv_group_add_obj(_group, o);
}

void GuiShell::rebuild() {
#ifdef GUI_OPT_ONE_REBUILD
  _rebuilds++;
#endif
  SlowStep slow("rebuild tab", _searching ? 10 + int(_tab) : _composing ? 20 + int(_tab) : int(_tab));
#ifdef OFFBAND_GUI_PERF
  // The same detail as the slow line, plus 100 for an open conversation.
  RebuildLog rb_log((_searching ? 10 + int(_tab) : _composing ? 20 + int(_tab) : int(_tab)) +
                    (threadTab() && _thread >= 0 && !_composing ? 100 : 0));
#endif
  lv_obj_t* scr = lv_scr_act();
  closeSheet();   // it lives on the top layer, outside the rebuilt screen
  closeSetSheet();
  _set_save = nullptr;
  _set_body = nullptr;
  lv_group_remove_all_objs(_group);
  lv_obj_clean(scr);
  RB_LAP(clean);
  lv_obj_set_style_bg_color(scr, c(_t.bg), 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  _name = _key = _advert = _advert_label = nullptr;
  _lock_clock = _lock_sub = _lock_zone = _lock_ampm = nullptr;
  for (auto& v : _value) v = nullptr;
  for (auto& v : _cell_name) v = nullptr;
  for (auto& s : _sub) s = nullptr;
  _cell5_card = _cell5_icon = nullptr;
  _cell5_sensors = false;

  _kb = _draft_box = _draft_label = _caret = _counter = nullptr;
  _chips = _hint_send = _hint_mods = nullptr;
  _nmention = 0;
  _query_label = _match_label = _search_list = _wheel_strip = nullptr;
  _login_field = _login_status = nullptr;
  _set_text_label = nullptr;
  _chan_field = _chan_note = _chan_count = nullptr;
  for (auto& k : _key_obj) k = nullptr;
  if (_key_preview) {
    lv_obj_del(_key_preview);
    _key_preview = nullptr;
  }
  // Every path below, the lock screen's included, starts from a clean screen, so the
  // tab bar and lists are gone here. The lock screen returning before this once left
  // the badges pointing into the deleted bar, and a message arriving while locked
  // wrote through them (WR8 panic, Z5 bench 2026-12-29).
  _msg_list = _jump_newest = nullptr;
  _focus_row = nullptr;
  _node_count = nullptr;
  _node_list = _node_clear = nullptr;
  forgetTabs();
  for (auto& r : _node_row_obj) r = nullptr;
  for (auto& b : _act_btn) b = nullptr;   // a node's detail buttons; refreshActs skips null

  if (_locked) {
    _status.closePopover();
    buildLock(scr);
    RB_LAP(body);
    return;
  }
  // Compose, Name, login and search take the whole screen below the status
  // bar in class A. In class B they take the area right of the rail, and the
  // rail stays, drawn but inert (ObScreen landscape: the rail is on every
  // shell screen).
  const bool adding_channel = _chan != ChanStep::None && _tab == Tab::Chat;
  const bool own_screen = _composing || (_set_text && _tab == Tab::Setup) || (_login && detailTab()) ||
                          (_searching && !_detail && _tab == Tab::Nodes) || adding_channel;
  if (own_screen) {
    _status.build(scr, _t, [](void* m) { static_cast<ShellModel*>(m)->loraPopover(); }, _model);
    RB_LAP(status);
    lv_obj_t* h = host(scr);
    if (_composing) buildCompose(h);
    else if (adding_channel) buildAddChannel(h);                 // Epic R: a channel, step by step
    else if (_set_text && _tab == Tab::Setup) buildSetText(h);   // Node › Name, typed
    else if (_login && detailTab()) buildLogin(h);               // the login sheet, over a node's detail
    else buildSearch(h);                                         // Nodes search (ObScreen: no tab bar)
    RB_LAP(body);
    if (landscape()) buildTabs(scr);
    RB_LAP(tabs);
    return;
  }
  _node_shown = 0;
  if (threadTab()) _shown_rev = _model->store().revision();
  _status.build(scr, _t, [](void* m) { static_cast<ShellModel*>(m)->loraPopover(); }, _model);
  RB_LAP(status);
  // Radio takes the tab bar's place for its pinned Save (mockup 2). Class B
  // has no tab bar: the rail stays and Radio keeps the content area.
  const bool full = fullScreenSetup() && !landscape();
  lv_obj_t* content = box(host(scr), _lay.content_w, full ? _lay.h - kStatusH : _lay.content_h);
  lv_obj_set_pos(content, 0, kStatusH);
  if (_tab == Tab::Home) buildHome(content);
  else if (threadTab() && _thread >= 0) buildConversation(content);
  else if (threadTab()) buildChats(content);   // Chat's channels, or DMs
  else if (detailTab() && _detail) buildDetail(content);   // from Nodes, or from the radar
  else if (_tab == Tab::Nodes) buildNodes(content);
  else if (_tab == Tab::Map) buildRadar(content);
  else if (_tab == Tab::Setup) buildSetup(content);
  else buildPlaceholder(content);
  RB_LAP(body);
  if (!full) buildTabs(scr);
  RB_LAP(tabs);

  // Back on the list, the row that was open (or focused) keeps the focus.
  if (_focus_row) {
    lv_group_focus_obj(_focus_row);
    lv_obj_scroll_to_view(_focus_row, LV_ANIM_OFF);
  }
  RB_LAP(focus);
}

void GuiShell::buildHome(lv_obj_t* content) {
  lv_obj_set_style_pad_all(content, 8, 0);
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(content, 7, 0);

  // Header: name and key on the left, the role tag on the right.
  lv_obj_t* head = box(content, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_t* who = box(head, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(who, LV_FLEX_FLOW_COLUMN);
  _name = label(who, FontRole::Title, _t.ink);
  _key = label(who, FontRole::Meta, _t.dim);
  lv_obj_t* tag = box(head, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_align(tag, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
  lv_obj_set_style_border_width(tag, 1, 0);
  lv_obj_set_style_border_color(tag, c(_t.sig), 0);
  lv_obj_set_style_pad_hor(tag, 5, 0);
  lv_obj_set_style_pad_ver(tag, 2, 0);
  label(tag, FontRole::Label, _t.sig, "COMPANION");

  // The six cells. Modern (Epic Look #2623): separate cards with the card
  // corner, an icon beside each name, and in a filled theme the category's
  // fill with tileInk text. Classic: the 2x3 hairline grid, as drawn before.
  const bool cards = _look.cards;
  const int16_t cols = landscape() ? 3 : 2;   // class B: three across, two rows of 220 px
  // The grid's holder grows to fill what's spare, which pins Send advert to
  // the bottom. A separate spacer did that, but as a flex child it cost a
  // row gap even when nothing was spare (owner 2026-12-26: "Shrink the cards
  // so Send advert fits"; SendAdvertFitsWithoutScrollingHome).
  lv_obj_t* holder = box(content, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(holder, 1);
  lv_obj_t* grid = box(holder, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  if (cards) {
    lv_obj_set_style_pad_row(grid, kHomeCardGap, 0);
    lv_obj_set_style_pad_column(grid, kHomeCardGap, 0);
  } else {
    lv_obj_set_style_border_side(grid, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(grid, 1, 0);
    lv_obj_set_style_border_color(grid, c(_t.line), 0);
  }
  // Classic: LVGL takes the border off both sides of the content box
  // whatever border_side says, so the hairline costs 2 px of width, not 1.
  // At 1, three landscape cells came to 255 px in a 254 px box and wrapped
  // to three rows (found by SendAdvertFitsWithoutScrollingHome).
  const int16_t cell_w =
      cards ? (_lay.content_w - 16 - kHomeCardGap * (cols - 1)) / cols : (_lay.content_w - 16 - 2) / cols;
  for (int i = 0; i < 6; i++) {
    lv_obj_t* cell = box(grid, cell_w, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(cell, 6, 0);
    lv_obj_set_style_pad_ver(cell, cards ? 3 : 4, 0);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    if (cards) {
      lv_obj_set_style_radius(cell, _look.card_radius, 0);
      styleCard(cell, kHomeCellCat[i]);
    } else {
      lv_obj_set_style_border_side(cell, LV_BORDER_SIDE_RIGHT | LV_BORDER_SIDE_BOTTOM, 0);
      lv_obj_set_style_border_width(cell, 1, 0);
      lv_obj_set_style_border_color(cell, c(_t.line), 0);
    }
    const bool filled = cards && _t.filledTiles;
    const uint32_t name_ink = filled ? _t.tileInk : _t.dim;
    const uint32_t value_ink = filled ? _t.tileInk : _t.ink;
    // The icon beside the name, in every theme and both looks (owner
    // 2026-12-26: "Yes to all three" -- Home cards get an icon, and Classic
    // uses the color icons too; it changes shapes, not icons).
    // The row is the name's height, and the 16 px icon spills 2 px into the
    // padding above and the value's leading below: sized to the icon, every
    // cell grew 4 px and Send advert dropped off the screen.
    lv_obj_t* name_row = box(cell, LV_PCT(100), lv_font_get_line_height(font(FontRole::Label)));
    lv_obj_add_flag(name_row, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    lv_obj_set_flex_flow(name_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(name_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(name_row, 4, 0);
    // On a fill only as a card: Classic's cells stay unfilled even in Tinted.
    lv_obj_t* ic = iconView(name_row, _t, kHomeCellIcon[i], IconSmall, FontRole::BodySmall, name_ink, cards);
    if (i == 5) {
      _cell5_card = cards ? cell : nullptr;   // only a card changes fill with the sensors swap
      _cell5_icon = ic;
    }
    _cell_name[i] = label(name_row, FontRole::Label, name_ink, kCellName[i]);
    _value[i] = label(cell, FontRole::Data, value_ink);
    if (i == 5) {   // Epic M: with a sensor found, a tap opens Setup › Sensors
      lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(
          cell,
          [](lv_event_t* e) {
            GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
            if (!self->_home_sensors) return;
            self->later([](GuiShell* g) {
              g->showTab(Tab::Setup);
              g->setOpen(SetPage::Sensors);
            });
          },
          LV_EVENT_CLICKED, this);
    }
    _sub[i] = label(cell, FontRole::Label, filled ? _t.tileInk : _t.ink2);
    lv_obj_set_width(_sub[i], LV_PCT(100));
    oneLine(_sub[i], FontRole::Label);
  }

  // Send advert, pinned to the bottom of the content by the growing holder.
  _advert = box(content, LV_PCT(100), 36);
  lv_obj_set_style_border_width(_advert, 1, 0);
  lv_obj_set_style_border_color(_advert, c(_t.line), 0);
  lv_obj_set_style_radius(_advert, _look.radius, 0);
  lv_obj_set_style_bg_color(_advert, c(_t.sig), 0);
  _advert_label = label(_advert, FontRole::Body, _t.sig, "Send advert");
  lv_obj_center(_advert_label);
  focusable(_advert);
  lv_obj_add_event_cb(
      _advert, [](lv_event_t* e) { static_cast<GuiShell*>(lv_event_get_user_data(e))->_model->sendAdvert(); },
      LV_EVENT_CLICKED, this);
  _advert_shown = AdvertButton::State::Idle;
}

// Tabs whose screens come in later Epics.
void GuiShell::buildPlaceholder(lv_obj_t* content) {
  // Every tab has its screen today; a new tab draws this until it has one.
  lv_obj_t* l = label(content, FontRole::Body, _t.dim, "");
  lv_obj_center(l);
}

// The tabs: class A's bar along the bottom, or class B's 48 px rail down the
// left below the status strip (ObScreen landscape: the active tab's mark is
// on its left edge instead of its top).
//
// Epic Z (#2633): tabs keep the size they had when five filled the bar
// (kTabsInView), and the bar is a strip that scrolls when there are more.
// The selected tab is always whole in view (stripOffset), and a fade with an
// arrow marks an edge where tabs are hidden. Nothing here names how many tabs
// there are.
namespace {
constexpr int16_t kTabsInView = 5;   // the window, not the tab count: it sets a tab's size
constexpr int16_t kCueW = 18;        // the edge cue's depth into the bar
}  // namespace

int16_t GuiShell::tabPx() const {
  return landscape() ? int16_t((_lay.h - kStatusH) / kTabsInView) : int16_t(_lay.w / kTabsInView);
}

int16_t GuiShell::tabWindow() const { return landscape() ? int16_t(_lay.h - kStatusH) : int16_t(_lay.w); }

// Each cue shows only where tabs are hidden. Called after every scroll.
void GuiShell::tabCues() {
  if (!_tab_strip) return;
  const int16_t off = int16_t(landscape() ? lv_obj_get_scroll_y(_tab_strip) : lv_obj_get_scroll_x(_tab_strip));
  const bool before = offband::gui::hiddenBefore(off);
  const bool after = offband::gui::hiddenAfter(off, kTabCount, tabPx(), tabWindow());
  if (_tab_cue_before) (before ? lv_obj_clear_flag : lv_obj_add_flag)(_tab_cue_before, LV_OBJ_FLAG_HIDDEN);
  if (_tab_cue_after) (after ? lv_obj_clear_flag : lv_obj_add_flag)(_tab_cue_after, LV_OBJ_FLAG_HIDDEN);
}

// A badge's number, or the badge hidden at zero. Chat counts its channels;
// DMs its direct and room threads plus the requests waiting, as the client's does.
void GuiShell::tabBadge(Tab tab) {
  lv_obj_t* b = _tab_badge[uint8_t(tab)];
  if (!b) return;
  using offband::gui::ThreadList;
  uint32_t n = offband::gui::listUnread(_model->store(), tab == Tab::Chat ? ThreadList::Chat : ThreadList::Dms);
  if (tab == Tab::Dms) n += uint32_t(_nreq);
  if (!n) {
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  char buf[8];
  offband::gui::badgeText(uint16_t(n > 0xFFFF ? 0xFFFF : n), buf, sizeof buf);
  lv_label_set_text(lv_obj_get_child(b, 0), buf);
  lv_obj_clear_flag(b, LV_OBJ_FLAG_HIDDEN);
}

void GuiShell::updateTabBadges() {
  const uint32_t rev = _model->store().revision();
  if (rev == _badge_rev) return;
  _badge_rev = rev;
  tabBadge(Tab::Chat);
  tabBadge(Tab::Dms);
}

namespace {
// The edge cue: a short fade into the bar's color, drawn as three bands of
// rising opacity (LVGL 8 has no alpha gradient), with the arrow on top. On
// e-paper the bands would dither, so it is one solid band there.
lv_obj_t* tabCue(lv_obj_t* parent, const offband::gui::ThemeTokens& t, bool rail, bool at_end, int16_t len) {
  lv_obj_t* cue = box(parent, rail ? len : kCueW, rail ? kCueW : len);
  lv_obj_set_flex_flow(cue, rail ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  static const lv_opa_t kBands[] = {LV_OPA_40, LV_OPA_70, LV_OPA_COVER};
  const int n = kEinkPanel ? 1 : 3;
  for (int i = 0; i < n; i++) {
    const int k = kEinkPanel ? 2 : (at_end ? i : 2 - i);   // opaque at the bar's edge
    lv_obj_t* band = box(cue, rail ? len : kCueW / n, rail ? kCueW / n : len);
    lv_obj_set_style_bg_color(band, c(t.bg2), 0);
    lv_obj_set_style_bg_opa(band, kBands[k], 0);
  }
  // The arrow is drawn, not a glyph: the fonts carry "›" but not "‹" or the
  // up and down marks the rail needs.
  static const lv_point_t kRight[] = {{0, 0}, {4, 5}, {0, 10}};
  static const lv_point_t kLeft[] = {{4, 0}, {0, 5}, {4, 10}};
  static const lv_point_t kDown[] = {{0, 0}, {5, 4}, {10, 0}};
  static const lv_point_t kUp[] = {{0, 4}, {5, 0}, {10, 4}};
  const lv_point_t* pts = rail ? (at_end ? kDown : kUp) : (at_end ? kRight : kLeft);
  lv_obj_t* arrow = line(cue, pts, 3, t.ink2);
  lv_obj_set_style_line_width(arrow, 2, 0);
  lv_obj_add_flag(arrow, LV_OBJ_FLAG_IGNORE_LAYOUT);
  lv_obj_align(arrow, rail ? (at_end ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_TOP_MID)
                           : (at_end ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID),
               rail ? 0 : (at_end ? -3 : 3), rail ? (at_end ? -3 : 3) : 0);
  return cue;
}
}  // namespace

void GuiShell::buildTabs(lv_obj_t* parent) {
  const bool rail = landscape();
  const int16_t rail_h = int16_t(_lay.h - kStatusH);
  const int16_t tab_px = tabPx();
  lv_obj_t* bar = rail ? box(parent, _lay.rail_w, rail_h) : box(parent, _lay.w, _lay.tab_h);
  lv_obj_set_pos(bar, 0, rail ? kStatusH : _lay.h - _lay.tab_h);
  lv_obj_set_style_bg_color(bar, c(_t.bg2), 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_set_style_border_side(bar, rail ? LV_BORDER_SIDE_RIGHT : LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(bar, 1, 0);
  lv_obj_set_style_border_color(bar, c(rail ? _t.line : _t.line2), 0);

  // The strip scrolls inside the bar; the cues sit over it and stay put.
  lv_obj_t* strip = rail ? box(bar, _lay.rail_w - 1, rail_h) : box(bar, _lay.w, _lay.tab_h);
  lv_obj_set_flex_flow(strip, rail ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
  lv_obj_add_flag(strip, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(strip, rail ? LV_DIR_VER : LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(strip, LV_SCROLLBAR_MODE_OFF);
  lv_obj_clear_flag(strip, LV_OBJ_FLAG_SCROLL_ELASTIC);
  _tab_strip = strip;

  lv_obj_t* active = nullptr;
  for (uint8_t i = 0; i < kTabCount; i++) {
    const bool on = i == uint8_t(_tab);
    const uint32_t rgb = on ? _t.sig : _t.dim;
    // Focus reaching a tab (buttons, trackball, keys) scrolls the strip the
    // least distance that shows it, as LVGL's scroll-on-focus does by default.
    lv_obj_t* t = rail ? box(strip, _lay.rail_w - 1, tab_px) : box(strip, tab_px, _lay.tab_h);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(t, 2, 0);
    if (on) {
      lv_obj_set_style_bg_color(t, c(_t.wash), 0);
      lv_obj_set_style_bg_opa(t, lv_opa_t(_t.wash >> 24), 0);
      lv_obj_set_style_border_side(t, rail ? LV_BORDER_SIDE_LEFT : LV_BORDER_SIDE_TOP, 0);
      lv_obj_set_style_border_width(t, 2, 0);
      lv_obj_set_style_border_color(t, c(_t.sig), 0);
      active = t;
    }
    tabIcon(t, Tab(i), rgb);
    label(t, FontRole::Label, rgb, kTabName[i]);
    if (Tab(i) == Tab::Chat || Tab(i) == Tab::Dms) {
      // The unread pill, top right of the icon (mockup 1). Hidden at zero.
      lv_obj_t* b = box(t, LV_SIZE_CONTENT, 12);
      lv_obj_add_flag(b, LV_OBJ_FLAG_IGNORE_LAYOUT);
      lv_obj_set_pos(b, (rail ? _lay.rail_w - 1 : tab_px) / 2 + 3, 3);
      lv_obj_set_style_min_width(b, 14, 0);
      lv_obj_set_style_pad_hor(b, 3, 0);
      lv_obj_set_style_radius(b, 6, 0);
      lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
      // On e-paper the selected tab is inked black, so its pill inverts.
      const bool inv = kEinkPanel && on;
      lv_obj_set_style_bg_color(b, c(inv ? _t.sigInk : _t.sig), 0);
      lv_obj_t* num = label(b, FontRole::Meta, inv ? _t.sig : _t.sigInk);
      lv_obj_center(num);
      _tab_badge[i] = b;
      tabBadge(Tab(i));
    }
    // Beside Compose, search, login or Name (class B only) the rail is drawn
    // but inert: a stray tap next to the keyboard must not throw away what's
    // typed, and login's sheet stays modal. ‹ leaves, as in portrait.
    const bool own = _composing || _set_text || _login || _searching;
    _tab_obj[i] = t;
    if (own) continue;
    focusable(t);
    lv_obj_add_event_cb(
        t,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_pending_tab = Tab(lv_obj_get_index(lv_event_get_target(e)));
#ifdef GUI_OPT_TAB_ON_PRESS
          // The rebuild puts a new tab under the finger, and LVGL hands it a
          // press of its own: on the bench, Setup rebuilt four times in one
          // hold. A tab that's already shown (and not leaving a conversation)
          // does nothing; any other press rebuilds, so the pointer is ignored
          // until the finger lifts. Waiting first would also have frozen a
          // drag that started on the shown tab.
          if (self->_pending_tab == self->_tab && !(self->threadTab() && self->_thread >= 0) && !self->_locked)
            return;
          if (lv_indev_t* in = lv_indev_get_act()) lv_indev_wait_release(in);
#endif
          self->later([](GuiShell* s) {
            if (isThreadTab(s->_pending_tab)) s->_thread = -1;   // the tab opens on the list
            if (s->_pending_tab == Tab::Nodes && s->_tab != Tab::Nodes) s->resetNodes();
            if (s->_pending_tab == Tab::Map && s->_tab != Tab::Map) s->resetMap();
            if (s->_pending_tab == Tab::Setup && s->_tab != Tab::Setup) s->resetSetup();
            if (s->_pending_tab != Tab::Setup && s->_tab == Tab::Setup) s->_model->savePrefsNow();
            s->_locked = false;
            s->_tab = s->_pending_tab;
            s->rebuild();
          });
        },
#ifdef GUI_OPT_TAB_ON_PRESS
        // #2168 prototype: a tab switches when the finger lands, not when it
        // lifts (about 200 ms later on the bench). A tab can't be dragged.
        LV_EVENT_PRESSED, this);
#else
        LV_EVENT_CLICKED, this);
#endif
  }
  _badge_rev = _model->store().revision();

  // The strip starts where it was left, then moves the least distance that
  // shows the selected tab whole.
  lv_obj_update_layout(strip);
  _tab_off = offband::gui::stripOffset(_tab_off, uint8_t(_tab), kTabCount, tab_px, tabWindow());
  if (rail) lv_obj_scroll_to_y(strip, _tab_off, LV_ANIM_OFF);
  else lv_obj_scroll_to_x(strip, _tab_off, LV_ANIM_OFF);
  _tab_cue_before = tabCue(bar, _t, rail, false, rail ? int16_t(_lay.rail_w - 1) : _lay.tab_h);
  _tab_cue_after = tabCue(bar, _t, rail, true, rail ? int16_t(_lay.rail_w - 1) : _lay.tab_h);
  lv_obj_align(_tab_cue_before, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_obj_align(_tab_cue_after, rail ? LV_ALIGN_BOTTOM_LEFT : LV_ALIGN_TOP_RIGHT, 0, 0);
  tabCues();
  // A swipe, or focus moving along the bar, keeps where it stopped and its cues.
  lv_obj_add_event_cb(
      strip,
      [](lv_event_t* e) {
        GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
        lv_obj_t* s = lv_event_get_target(e);
        self->_tab_off = int16_t(self->landscape() ? lv_obj_get_scroll_y(s) : lv_obj_get_scroll_x(s));
        self->tabCues();
      },
      LV_EVENT_SCROLL, this);
  if (active && !(_composing || _set_text || _login || _searching)) lv_group_focus_obj(active);
}

// Lock (#2218, owner 2026-11-20): nothing private on it, so no message
// text, sender or unread count, on any panel. A lit panel shows the clock,
// the date line and the zone; e-paper shows the node's name (kLockStatic).
void GuiShell::buildLock(lv_obj_t* scr) {
  lv_obj_t* col = box(scr, _lay.w - 24, LV_SIZE_CONTENT);
  lv_obj_align(col, LV_ALIGN_CENTER, 0, -14);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(col, 4, 0);
  // The Offband lockup, as the boot screen draws it: the mark in the signal
  // color over the wordmark (owner, 2026-11-21). Static, so it sits on e-paper
  // while the panel sleeps as well as the name does.
  lv_obj_t* mark = lv_img_create(col);
  lv_img_set_src(mark, &ob_logo_64);
  lv_obj_set_style_img_recolor(mark, c(_t.sig), 0);
  lv_obj_set_style_img_recolor_opa(mark, LV_OPA_COVER, 0);
  // Landscape: scaled to the layout's mark size on a lit panel. Not on
  // e-paper: a scaled mark's grey edges come out ragged through the 1-bit
  // threshold, and with no clock the full mark fits in landscape anyway.
  const int16_t native = int16_t(ob_logo_64.header.w);
  if (!kLockStatic && _lay.logo < native) {
    lv_img_set_zoom(mark, uint16_t(256 * _lay.logo / native));
    lv_img_set_size_mode(mark, LV_IMG_SIZE_MODE_REAL);
  }
  lv_obj_t* word = label(col, FontRole::Title, _t.ink, "offband");
  lv_obj_set_style_pad_bottom(word, 10, 0);   // the lockup apart from what's below it
  if (kLockStatic) {
    lv_obj_t* name = label(col, FontRole::Title, _t.ink);
    userText(name, _model->nodeName());
    lv_obj_set_width(name, LV_PCT(100));
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    oneLine(name, FontRole::Title);
  } else {
    lv_obj_t* clock_row = box(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(clock_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(clock_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(clock_row, 4, 0);
    _lock_clock = label(clock_row, FontRole::Clock, _t.ink, "--:--");
    _lock_ampm = label(clock_row, FontRole::Title, _t.ink2, "");
    lv_obj_set_style_pad_bottom(_lock_ampm, 8, 0);
    _lock_sub = label(col, FontRole::BodySmall, _t.ink2);
    _lock_zone = label(col, FontRole::Label, _t.dim);   // the zone, or "UTC · set a time zone" (#1610)
  }

  // Every way to unlock (#2218): with a keyboard, Enter does too.
  lv_obj_t* hint = label(scr, FontRole::BodySmall, _t.dim,
                         _hw_kb ? "USR, Enter or swipe up to unlock" : "Press USR or swipe up to unlock");
  lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -14);
}

bool GuiShell::action(Action a) {
  if (_locked) {
    // USR unlocks (click or hold); AUX (Prev, Back) does nothing here.
    if (a == Action::Next || a == Action::Open) {
      showTab(_tab);
      return true;
    }
    return false;
  }
  // While the banner shows, Open is its press; every other press goes to the
  // screen behind it (mockup 9). A sheet keeps all of its presses.
  if (_banner && a == Action::Open && _sheet == Sheet::None) {
    openBanner();
    return true;
  }
  // A sheet takes the buttons while it's up: USR and AUX move, USR hold
  // picks, AUX hold closes (spec: "USER moves, PRG picks", remapped).
  if (_sheet != Sheet::None) {
    switch (a) {
      case Action::Next:
        sheetHot((_sheet_hot + 1) % _sheet_count);
        return true;
      case Action::Prev:
        sheetHot((_sheet_hot + _sheet_count - 1) % _sheet_count);
        return true;
      case Action::Open:
        sheetPick(_sheet_hot);
        return true;
      case Action::Back:
        closeSheet();
        return true;
      default:
        return false;
    }
  }
  // Setup: its pages and edit sheets (SetupScreens.cpp).
  if ((_tab == Tab::Setup || _ss != SetSheet::None) && setAction(a)) return true;
  // Adding a channel (Epic R, ChannelScreens.cpp).
  if (_chan != ChanStep::None && _tab == Tab::Chat && chanAction(a)) return true;
  // The login sheet: a key cursor as in Compose; Back closes it.
  if (_login && detailTab()) {
    switch (a) {
      case Action::Next:
        stepKey(1);
        return true;
      case Action::Prev:
        stepKey(-1);
        return true;
      case Action::Open:
        if (_hot >= 0) pressKey(_hot);
        return true;
      case Action::Back:
        closeLogin();
        return true;
      default:
        return false;
    }
  }
  // Node detail: Back returns to the list (or the radar); the actions take
  // the focus.
  if (_detail && detailTab() && a == Action::Back) {
    closeDetail();
    return true;
  }
  // The radar (mockup 1): USR the next node, nearest first, AUX the
  // previous; USR hold opens the selected one. Back goes Home as anywhere.
  if (_tab == Tab::Map && !_detail) {
    switch (a) {
      case Action::Next:
        radarStep(1);
        return true;
      case Action::Prev:
        radarStep(-1);
        return true;
      case Action::Open:
        radarOpen();
        return true;
      default:
        break;
    }
  }
  // Nodes search. The wheel (mockup 1): USR next, AUX back one, USR hold
  // adds the letter or acts on ⌫ / Done, AUX hold leaves search. The
  // keyboard: a key cursor as in Compose. Results alone: the list's focus.
  if (_searching && _tab == Tab::Nodes) {
    if (a == Action::Back) {
      closeSearch();
      return true;
    }
    if (_search_wheel) {
      if (a == Action::Next) _wheel.next();
      else if (a == Action::Prev) _wheel.prev();
      else if (a == Action::Open) wheelPick();
      else return false;
      if (_search_wheel && _wheel_strip) buildWheel(nullptr);   // redraw the strip
      return true;
    }
    if (_search_kb) {
      switch (a) {
        case Action::Next:
          stepKey(1);
          return true;
        case Action::Prev:
          stepKey(-1);
          return true;
        case Action::Open:
          if (_hot >= 0) pressKey(_hot);
          return true;
        default:
          return false;
      }
    }
  }
  // Compose: USR and AUX walk a cursor over the keys, USR hold presses it,
  // AUX hold leaves (the draft is dropped).
  if (_composing) {
    switch (a) {
      case Action::Next:
        stepKey(1);
        return true;
      case Action::Prev:
        stepKey(-1);
        return true;
      case Action::Open:
        if (_hot >= 0) pressKey(_hot);
        return true;
      case Action::Back:
        leaveCompose();
        return true;
      default:
        return false;
    }
  }
  // In a conversation USR and AUX scroll the messages; USR hold writes;
  // Back leaves.
  if (threadTab() && _thread >= 0 && _msg_list) {
    switch (a) {
      case Action::Next:
        lv_obj_scroll_by_bounded(_msg_list, 0, -60, LV_ANIM_ON);
        return true;
      case Action::Prev:
        lv_obj_scroll_by_bounded(_msg_list, 0, 60, LV_ANIM_ON);
        return true;
      case Action::Open: {
        // A channel asks first: write, or its notifications (owner pick a).
        const Thread* th = _model->store().threadAt(_thread);
        if (th && ThreadKind(th->kind) == ThreadKind::Channel) openSheet(Sheet::Menu);
        else openCompose(_thread);
        return true;
      }
      case Action::Back:
        if (_status.popoverOpen()) _status.closePopover();
        else openThread(-1);
        return true;
      default:
        return false;
    }
  }
  switch (a) {
    case Action::Next:
      // Stepping past the last built node row builds the next batch first.
      if (_tab == Tab::Nodes && _node_shown && lv_group_get_focused(_group) == _node_row_obj[_node_shown - 1]) {
        appendNodeRows();
      }
      lv_group_focus_next(_group);
      if (lv_obj_t* f = lv_group_get_focused(_group)) lv_obj_scroll_to_view(f, LV_ANIM_ON);
      return true;
    case Action::Prev:
      lv_group_focus_prev(_group);
      if (lv_obj_t* f = lv_group_get_focused(_group)) lv_obj_scroll_to_view(f, LV_ANIM_ON);
      return true;
    case Action::Open: {
      lv_obj_t* f = lv_group_get_focused(_group);
      // The param marks a button press, for handlers that differ by input
      // (Nodes search: the wheel for buttons, the keyboard for touch).
      if (f) lv_event_send(f, LV_EVENT_CLICKED, const_cast<char*>(kByButton));
      return true;
    }
    case Action::Back:
      if (_status.popoverOpen()) {
        _status.closePopover();
        return true;
      }
      if (_tab != Tab::Home) {
        showTab(Tab::Home);
        return true;
      }
      return false;
    default:
      return false;
  }
}

void GuiShell::updateHome(const HomeData& d) {
  if (_locked || _tab != Tab::Home || !_name) return;
  // LVGL redraws a label only when its text actually changes.
  auto set = [](lv_obj_t* l, const char* s) {
    if (strcmp(lv_label_get_text(l), s) != 0) {
      lv_label_set_text(l, s);
      return true;
    }
    return false;
  };
  set(_name, d.name);
  set(_key, d.key);
#ifdef OFFBAND_GUI_PERF
  // #2168: Home refreshed a cell row every ~2 s on the bench. Which cells
  // change, counted and named at most every 30 s.
  static uint16_t s_changes[12] = {};
  static uint32_t s_since = 0;
  for (int i = 0; i < 6; i++) {
    if (set(_value[i], d.cells[i].value)) s_changes[2 * i]++;
    if (set(_sub[i], d.cells[i].sub)) s_changes[2 * i + 1]++;
  }
  if (lv_tick_elaps(s_since) >= 30000) {
    static const char* const kField[12] = {"radio", "radio.sub", "heard", "heard.sub", "unread", "unread.sub",
                                           "gps",   "gps.sub",   "batt",  "batt.sub",  "air",    "air.sub"};
    char line[160];
    size_t k = 0;
    for (int i = 0; i < 12 && k < sizeof line - 24; i++)
      if (s_changes[i]) k += size_t(snprintf(line + k, sizeof line - k, " %s=%u", kField[i], unsigned(s_changes[i])));
    if (k) mesh_log_line(MLOG_BOOT, "[gui] home changes in 30 s:%s\n", line);
    memset(s_changes, 0, sizeof s_changes);
    s_since = lv_tick_get();
  }
#else
  for (int i = 0; i < 6; i++) {
    set(_value[i], d.cells[i].value);
    set(_sub[i], d.cells[i].sub);
  }
#endif
  _home_sensors = d.sensors;
  if (_cell_name[5]) set(_cell_name[5], d.sensors ? "SENSORS" : kCellName[5]);
  if (_cell5_icon && d.sensors != _cell5_sensors) {   // Epic Look: its icon (and card) follow
    _cell5_sensors = d.sensors;
    if (_cell5_card) styleCard(_cell5_card, d.sensors ? kHomeSensorsCat : kHomeCellCat[5]);
    const IconId id = d.sensors ? kHomeSensorsIcon : kHomeCellIcon[5];
    if (lv_obj_check_type(_cell5_icon, &lv_img_class)) {
      const bool on_fill = _cell5_card && _t.filledTiles;
      lv_img_set_src(_cell5_icon, lvIcon(id, IconSmall, on_fill ? IconOnFill : IconPlain));
    } else {
      lv_label_set_text(_cell5_icon, iconGlyph(id));
    }
  }
}

// A card's fill and edge (Epic Look #2623): the category's fill in a theme
// that fills tiles, otherwise bg2 with a hairline, so a card still reads as
// one on the darker field. Flat themes (Mono HC) keep the hairline only.
void GuiShell::styleCard(lv_obj_t* card, TileCat cat) {
  if (_t.filledTiles) {
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, c(_t.tile[cat]), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    return;
  }
  if (!_t.flat) {
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, c(_t.bg2), 0);
  }
  lv_obj_set_style_border_width(card, 1, 0);
  lv_obj_set_style_border_color(card, c(_t.line), 0);
}

void GuiShell::setAdvertState(AdvertButton::State s) {
  if (!_advert || s == _advert_shown) return;
  _advert_shown = s;
  switch (s) {
    case AdvertButton::State::Sent:
      lv_obj_set_style_bg_opa(_advert, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(_advert, c(_t.sig), 0);
      lv_obj_set_style_text_color(_advert_label, c(_t.sigInk), 0);
      lv_label_set_text(_advert_label, "Advert sent ✓");
      break;
    case AdvertButton::State::NotSent:
      lv_obj_set_style_bg_opa(_advert, LV_OPA_TRANSP, 0);
      lv_obj_set_style_text_color(_advert_label, c(_t.warn), 0);
      lv_label_set_text(_advert_label, "Not sent, try again");
      break;
    case AdvertButton::State::Idle:
      lv_obj_set_style_bg_opa(_advert, LV_OPA_TRANSP, 0);
      lv_obj_set_style_text_color(_advert_label, c(_t.sig), 0);
      lv_label_set_text(_advert_label, "Send advert");
      break;
  }
}

void GuiShell::updateLock(const LockData& d) {
  if (!_locked || !_lock_clock) return;
  // "9:07 PM": the digits in the clock font, "PM" beside them.
  char digits[12];
  textf(digits, sizeof digits, "%s", d.clock);
  char* space = strchr(digits, ' ');
  const char* ampm = space ? space + 1 : "";
  if (space) *space = '\0';
  if (strcmp(lv_label_get_text(_lock_clock), digits) != 0) lv_label_set_text(_lock_clock, digits);
  if (_lock_ampm && strcmp(lv_label_get_text(_lock_ampm), ampm) != 0) lv_label_set_text(_lock_ampm, ampm);
  if (strcmp(lv_label_get_text(_lock_sub), d.sub) != 0) lv_label_set_text(_lock_sub, d.sub);
  if (_lock_zone && strcmp(lv_label_get_text(_lock_zone), d.zone) != 0) {
    lv_label_set_text(_lock_zone, d.zone);
    lv_obj_set_style_text_color(_lock_zone, c(d.zone_unset ? _t.warn : _t.dim), 0);
  }
}

// ------------------------------------------------- Chats and Conversation

namespace {

// A header row: 32 px with a hairline under it (ObScreen Chats/Convo).
lv_obj_t* header(lv_obj_t* parent, const ThemeTokens& t) {
  lv_obj_t* h = box(parent, LV_PCT(100), 32);
  lv_obj_set_style_pad_hor(h, 8, 0);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_set_style_border_color(h, c(t.line), 0);
  lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(h, 6, 0);
  return h;
}

// The empty states (owner-approved mockups 8a, 8b).
// One bubble (a thread), two (a list), or a ring with you at its centre (the
// radar, Epic F mockup 4).
enum class EmptyIcon : uint8_t { Bubble, Bubbles, Radar };

// Returns the hint's box (null without a hint), for a caller whose hint is
// a button.
lv_obj_t* emptyState(lv_obj_t* parent, const ThemeTokens& t, EmptyIcon icon, const char* title, const char* sub,
                     const char* hint) {
  lv_obj_t* col = box(parent, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_center(col);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(col, 5, 0);
  lv_obj_set_style_pad_hor(col, 22, 0);
  lv_obj_t* ic = box(col, 34, 34);
  if (icon == EmptyIcon::Bubbles) {
    line(ic, kBubbleA, 8, t.line);
    line(ic, kBubbleB, 8, t.line);
  } else if (icon == EmptyIcon::Bubble) {
    line(ic, kBubble, 8, t.line);
  } else {
    lv_obj_set_style_radius(ic, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ic, 2, 0);
    lv_obj_set_style_border_color(ic, c(t.line), 0);
    lv_obj_t* me = box(ic, 6, 6);
    lv_obj_center(me);
    lv_obj_set_style_bg_opa(me, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(me, c(t.line), 0);
  }
  label(col, FontRole::Title, t.ink2, title);
  lv_obj_t* s = label(col, FontRole::BodySmall, t.dim, sub);
  lv_obj_set_width(s, LV_PCT(100));
  lv_label_set_long_mode(s, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(s, LV_TEXT_ALIGN_CENTER, 0);
  if (!hint) return nullptr;
  box(col, 1, 3);   // with the row gap, 8 px above the hint (LVGL 8 has no margins)
  lv_obj_t* hb = box(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_style_border_width(hb, 1, 0);
  lv_obj_set_style_border_color(hb, c(t.line), 0);
  lv_obj_set_style_radius(hb, 3, 0);
  lv_obj_set_style_pad_hor(hb, 6, 0);
  lv_obj_set_style_pad_ver(hb, 2, 0);
  label(hb, FontRole::Meta, t.sig, hint);
  return hb;
}

}  // namespace

void GuiShell::buildChats(lv_obj_t* content) {
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  const MsgStore& s = _model->store();

  // Chat lists channels; DMs lists people and rooms (Epic Z, ruling 1).
  const bool dms = _tab == Tab::Dms;
  lv_obj_t* h = header(content, _t);
  label(h, FontRole::Title, _t.ink, dms ? "DMs" : "Chats");
  lv_obj_t* grow = box(h, 1, 1);
  lv_obj_set_flex_grow(grow, 1);
  // "+" adds a channel, as "+" on the Offband client's Channels does (#2222).
  // A message to a node starts from Nodes, as it does from the client's
  // Contacts, so DMs has no "+".
  auto start = [](lv_event_t* e) {
    static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->openAddChannel(); });
  };
  if (!dms) {
    lv_obj_t* plus = box(h, 24, 24);
    label(plus, FontRole::Title, _t.sig, "+");
    lv_obj_center(lv_obj_get_child(plus, 0));
    focusable(plus);
    lv_obj_add_event_cb(plus, start, LV_EVENT_CLICKED, this);
  }

  uint16_t order[64];
  size_t n = listOrder(s, dms ? ThreadList::Dms : ThreadList::Chat, order, 64);
  // A channel this radio has left keeps its thread (messages point at it by
  // index, and rejoining finds the same chat), but isn't listed (Epic R #1750).
  size_t kept = 0;
  for (size_t i = 0; i < n; i++) {
    const Thread* th = s.threadAt(order[i]);
    uint8_t key[kChannelKeyLen];
    memcpy(key, th->key, kChannelKeyLen);
    if (ThreadKind(th->kind) == ThreadKind::Channel && !_model->channelHeld(key)) continue;
    order[kept++] = order[i];
  }
  n = kept;
  lv_obj_t* list = box(content, LV_PCT(100), 0);
  lv_obj_set_flex_grow(list, 1);
  if (dms) readRequests();   // drawn as they are now, not as at the last poll
  if (n == 0 && dms && _nreq == 0) {   // Epic Z mockup 5: nothing to press, Nodes is where one starts
    emptyState(list, _t, EmptyIcon::Bubbles, "No direct messages yet", "Open a node in Nodes to send one.",
               nullptr);
    return;
  }
  if (n == 0 && !dms) {
    // The box looked like a button and did nothing (tester bench, #1730); it
    // is one now, the same as "+" (mockup 2).
    lv_obj_t* go = emptyState(list, _t, EmptyIcon::Bubbles, "No channels yet",
                              "Channels you join show up here.", "+ Add Channel");
    if (go) {
      focusable(go);
      lv_obj_add_event_cb(go, start, LV_EVENT_CLICKED, this);
      lv_group_focus_obj(go);
    }
    return;
  }
  makeScrollable(list);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);

  // Epic Z mockup 5: Requests on top, then Messages. Neither heading without requests.
  auto section = [this](lv_obj_t* parent, const char* text, size_t count) {
    lv_obj_t* sec = box(parent, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(sec, 8, 0);
    lv_obj_set_style_pad_top(sec, 5, 0);
    lv_obj_set_style_pad_bottom(sec, 2, 0);
    lv_obj_set_flex_flow(sec, LV_FLEX_FLOW_ROW);
    lv_obj_t* tl = label(sec, FontRole::Label, _t.flat ? _t.ink : _t.dim, text);
    lv_obj_set_flex_grow(tl, 1);
    if (count) lv_label_set_text_fmt(label(sec, FontRole::Meta, _t.flat ? _t.ink : _t.dim), "%u", unsigned(count));
  };
  if (dms && _nreq) {
    section(list, "REQUESTS", _nreq);
    for (size_t i = 0; i < _nreq; i++) requestRow(list, i);
    _req_focus = false;   // applied by requestRow, once
    if (n) section(list, "MESSAGES", 0);
  }

  char preview[96];
  const uint32_t rb_loop = lv_tick_get();
  RB_ADD(items, n);
  for (size_t i = 0; i < n; i++) {
    const int t = order[i];
    const Thread* th = s.threadAt(t);
    // 44 px as drawn: 5 + 17 (name) + 1 + 15 (preview) + 5 + the hairline.
    lv_obj_t* row = box(list, LV_PCT(100), 44);
    lv_obj_set_style_pad_hor(row, 8, 0);
    lv_obj_set_style_pad_ver(row, 5, 0);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, c(_t.line2), 0);
    lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(t + 1)));
    // DMs: the person's or room's type tile, left of both lines (mockup 5).
    lv_obj_t* lines = row;
    if (dms) {
      lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
      lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_column(row, 6, 0);
      typeTile(row, ThreadKind(th->kind) == ThreadKind::Room ? NodeKind::Room : NodeKind::Chat);
      lines = box(row, 0, LV_SIZE_CONTENT);
      lv_obj_set_flex_grow(lines, 1);
    }
    // The two lines stack: neither can be drawn over the other, whatever
    // it holds (bench, #1501: a wrapped preview grew up over the name).
    lv_obj_set_flex_flow(lines, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(lines, 1, 0);

    // Line 1: name, the muted bell, and the unread badge on the right.
    lv_obj_t* top = box(lines, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 4, 0);
    // The name takes what the bell and badge leave, cut with "…".
    lv_obj_t* name = label(top, FontRole::Body, _t.ink);
    userText(name, th->name);
    lv_obj_set_width(name, 0);
    lv_obj_set_flex_grow(name, 1);
    oneLine(name, FontRole::Body);
    if (_model->threadMode(t) == NotifyMode::Off) bellIcon(top, NotifyMode::Off, _t.dim);
    if (th->unread) {
      lv_obj_t* badge = box(top, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
      lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(badge, c(_t.sig), 0);
      lv_obj_set_style_radius(badge, _look.pill_chips ? 8 : 0, 0);
      lv_obj_set_style_pad_hor(badge, 5, 0);
      lv_obj_t* num = label(badge, FontRole::Meta, _t.sigInk);
      lv_label_set_text_fmt(num, "%u", unsigned(th->unread));
    }

    // Line 2: the newest message.
    chatPreview(s, t, preview, sizeof preview);
    lv_obj_t* pv = label(lines, FontRole::BodySmall, _t.ink2);
    userText(pv, preview);
    lv_obj_set_width(pv, LV_PCT(100));
    oneLine(pv, FontRole::BodySmall);

    focusable(row);
    if (t == _focus_thread) _focus_row = row;
    lv_obj_add_event_cb(
        row,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_pending_thread = int(intptr_t(lv_obj_get_user_data(lv_event_get_target(e)))) - 1;
          self->later([](GuiShell* g) { g->openThread(g->_pending_thread); });
        },
        LV_EVENT_CLICKED, this);
  }
  RB_ADD(item_loop, lv_tick_elaps(rb_loop));
  (void)rb_loop;
}

// One request in DMs (mockup 5): "{name} wants to message you", then "Key" and the
// first 12 hex digits with how many messages wait, the client's words.
void GuiShell::requestRow(lv_obj_t* list, size_t i) {
  const IntroReq& r = _reqs[i];
  lv_obj_t* row = box(list, LV_PCT(100), 44);
  lv_obj_set_style_pad_hor(row, 8, 0);
  lv_obj_set_style_pad_ver(row, 5, 0);
  lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(row, 1, 0);
  lv_obj_set_style_border_color(row, c(_t.line2), 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 6, 0);
  requestTile(row);
  lv_obj_t* lines = box(row, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(lines, 1);
  lv_obj_set_flex_flow(lines, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(lines, 1, 0);
  char t1[64], kl[24], wl[32], t2[64];
  introRequestTitle(r.name, t1, sizeof t1);
  introKeyLine(r.key, kl, sizeof kl);
  introWaitingLine(r.held, wl, sizeof wl);
  textf(t2, sizeof t2, "%s \xC2\xB7 %s", kl, wl);   // "Key 3fa91c07be42 · 2 messages waiting"
  lv_obj_t* nl = label(lines, FontRole::Body, _t.ink);
  userText(nl, t1);
  lv_obj_set_width(nl, LV_PCT(100));
  oneLine(nl, FontRole::Body);
  // Label, not Meta: the mono face cuts the key and count to "…" on a 240 px row.
  lv_obj_t* sl = label(lines, FontRole::Label, _t.flat ? _t.ink : _t.dim, t2);
  lv_obj_set_width(sl, LV_PCT(100));
  oneLine(sl, FontRole::Label);
  label(row, FontRole::Body, _t.dim, "\xE2\x80\xBA");   // "›"
  focusable(row);
  lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(i)));
  lv_obj_add_event_cb(
      row,
      [](lv_event_t* e) {
        GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
        self->_pending_thread = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target(e))));
        self->later([](GuiShell* g) { g->openRequestSheet(size_t(g->_pending_thread)); });
      },
      LV_EVENT_CLICKED, this);
  if (_req_focus && memcmp(r.key, _req_focus_key, 32) == 0) _focus_row = row;
}

void GuiShell::buildConversation(lv_obj_t* content) {
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  const MsgStore& s = _model->store();
  const Thread* th = s.threadAt(_thread);
  if (!th) {   // gone (evicted or deleted): back to the list
    _thread = -1;
    buildChats(content);
    return;
  }
  const bool channel = ThreadKind(th->kind) == ThreadKind::Channel;

  // Header: back, name, route, and the bell on channels.
  lv_obj_t* h = header(content, _t);
  lv_obj_t* back = box(h, 10, 20);
  line(back, kChevron, 3, _t.sig);
  lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(back, 8);
  lv_obj_add_event_cb(
      back,
      [](lv_event_t* e) {
        static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->openThread(-1); });
      },
      LV_EVENT_CLICKED, this);
  lv_obj_t* name = label(h, FontRole::Title, _t.ink);
  userText(name, th->name);
  lv_obj_set_width(name, 0);
  lv_obj_set_flex_grow(name, 1);   // takes what the route and bell leave
  oneLine(name, FontRole::Title);
  char route[32];
  _model->routeMeta(_thread, route, sizeof route);
  label(h, FontRole::Meta, _t.dim, route);
  if (channel) {
    lv_obj_t* bell = box(h, 24, 24);
    lv_obj_set_flex_flow(bell, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    bellIcon(bell, _model->threadMode(_thread), _t.ink2);
    lv_obj_add_flag(bell, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(bell, 6);
    lv_obj_add_event_cb(
        bell, [](lv_event_t* e) { static_cast<GuiShell*>(lv_event_get_user_data(e))->openSheet(Sheet::Notify); },
        LV_EVENT_CLICKED, this);
  }

  // Messages, oldest at the top, the newest resting on the compose bar.
  _msg_list = box(content, LV_PCT(100), 0);
  lv_obj_set_flex_grow(_msg_list, 1);
  // Clickable as well as scrollable: the bubbles aren't clickable, and LVGL
  // starts a drag only on an object its hit test finds (ScrollBody.h, #1671).
  // Without it the history never scrolled by touch (#2113 bench).
  lv_obj_add_flag(_msg_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scrollbar_mode(_msg_list, LV_SCROLLBAR_MODE_OFF);
  lv_obj_set_style_pad_hor(_msg_list, 8, 0);
  lv_obj_set_style_pad_ver(_msg_list, 6, 0);
  lv_obj_set_style_pad_row(_msg_list, 7, 0);
  lv_obj_set_flex_flow(_msg_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(_msg_list, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

  uint32_t seqs[40];
  const size_t n = s.threadMessages(_thread, seqs, 40);
  if (n == 0) {
    char sub[64];
    snprintf(sub, sizeof sub, "Messages with %s are kept on this device.", th->name);
    emptyState(_msg_list, _t, EmptyIcon::Bubble, "No messages yet", sub, nullptr);
  }
  const int zone = _model->zone();
  const int16_t max_w = (_lay.content_w - 16) * 88 / 100;
  // Messages & alerts › Jump to oldest unread: where the reading starts.
  const int first_unread = _jump_unread ? (_jump_unread >= n ? 0 : int(n - _jump_unread)) : -1;
  lv_obj_t* jump_to = nullptr;
  const uint32_t rb_loop = lv_tick_get();
  RB_ADD(items, n);
#ifdef GUI_OPT_INPLACE
  _rows = 0;
  _route_shown[0] = 0;
  _model->routeMeta(_thread, _route_shown, sizeof _route_shown);
  textf(_name_shown, sizeof _name_shown, "%s", th->name);
#endif
  size_t from = 0;
#ifdef GUI_OPT_LAZY
  {
    // The newest kLazyFirst, or as many as a redraw had, or back to the
    // oldest unread when the thread opens there.
    // Rows loaded by scrolling up are kept only for a redraw that keeps the
    // reader's place in history; any other redraw shows the newest (bench:
    // back from the message screen rebuilt every loaded row, 470-481 ms).
    if (_keep_scroll < 0) _lazy_rows = 0;
    size_t want = kLazyFirst > _lazy_rows ? kLazyFirst : _lazy_rows;
    if (first_unread >= 0 && n - size_t(first_unread) > want) want = n - size_t(first_unread);
    from = n > want ? n - want : 0;
    _lazy_quiet = false;   // a fresh list: an update that gave up left it set
    _lazy_rows = uint8_t(n - from);
    _lazy_first_seq = n ? seqs[from] : 0;
  }
#endif
  for (size_t i = from; i < n; i++) {
    lv_obj_t* wrap = messageRow(_msg_list, seqs[i], channel, th, zone, max_w);
    if (!wrap) continue;
    if (int(i) == first_unread) jump_to = wrap;
#ifdef GUI_OPT_INPLACE
    _row_seq[_rows] = seqs[i];
    _row_sig[_rows] = rowSig(seqs[i]);
    _rows++;
#endif
  }
  RB_ADD(item_loop, lv_tick_elaps(rb_loop));
  (void)rb_loop;
  buildConversationTail(content, jump_to);
}

// One message: its meta line and its bubble, appended to `list`. Null if the
// store no longer holds it.
lv_obj_t* GuiShell::messageRow(lv_obj_t* list, uint32_t seq, bool channel, const Thread* th, int zone,
                               int16_t max_w) {
  const MsgStore& s = _model->store();
  {
    const MsgRecord* m = s.msg(seq);
    if (!m) return nullptr;
    const bool own = m->own != 0;
    lv_obj_t* wrap = box(list, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_START, own ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
                          own ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(wrap, 2, 0);

    char when[12], meta[48], line_text[96];
    formatClock(zone, m->time, when, sizeof when, _model->guiPrefs().clock_12h);
    if (own) deliveryMeta(*m, channel, _model->dmAttempt(seq), kDmAttempts, meta, sizeof meta);
    else incomingMeta(m->hops, meta, sizeof meta);
    const char* from = own ? "You" : (channel || ThreadKind(th->kind) == ThreadKind::Room) ? m->sender : th->name;
    metaLine(from, when, meta, line_text, sizeof line_text);
#ifdef GUI_OPT_LABEL_ORDER
    // The color before the text: a style set after it measures the text again.
    lv_obj_t* ml = label(wrap, FontRole::Label, own && Delivery(m->delivery) == Delivery::Failed ? _t.bad : _t.dim);
  #ifdef GUI_OPT_FIXED_LABEL
    lineUserText(ml, line_text);
  #else
    userText(ml, line_text);
  #endif
#else
    lv_obj_t* ml = label(wrap, FontRole::Label, _t.dim);
    userText(ml, line_text);
    if (own && Delivery(m->delivery) == Delivery::Failed) lv_obj_set_style_text_color(ml, c(_t.bad), 0);
#endif

    // The bubble. Modern: filled, rounded, with a squared corner as the tail
    // (LVGL draws one radius for all four corners). Classic: a square box.
    lv_obj_t* bub = box(wrap, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(bub, _look.own_msg_outline ? 6 : 8, 0);
    lv_obj_set_style_pad_ver(bub, _look.own_msg_outline ? 3 : 4, 0);
    const bool failed = own && Delivery(m->delivery) == Delivery::Failed;
    const bool sending = own && Delivery(m->delivery) == Delivery::Sending;
    // E-paper (#2259): a sending bubble can't fade, and a failed one can't be
    // red. So weight does it: a filled bubble went out, a thin outline is
    // still sending (Modern), a heavy outline wasn't delivered. The meta line
    // above names the state in words on every panel.
    const bool hollow_sending = sending && kEinkPanel && !_look.own_msg_outline;
    const lv_coord_t failed_border = kEinkPanel ? 2 : 1;
    uint32_t ink = own ? _t.sigInk : _t.ink;
    if (_look.own_msg_outline) {
      lv_obj_set_style_border_width(bub, failed ? failed_border : 1, 0);
      lv_obj_set_style_border_color(bub, c(failed ? _t.bad : own ? _t.sig : _t.line), 0);
      if (own) {
        lv_obj_set_style_bg_opa(bub, lv_opa_t(_t.wash >> 24), 0);
        lv_obj_set_style_bg_color(bub, c(_t.wash), 0);
      }
      ink = _t.ink;
    } else if (hollow_sending) {
      lv_obj_set_style_border_width(bub, 1, 0);
      lv_obj_set_style_border_color(bub, c(_t.sig), 0);
      lv_obj_set_style_radius(bub, _look.bubble_radius, 0);
      ink = _t.ink;
    } else if (failed) {
      lv_obj_set_style_border_width(bub, failed_border, 0);
      lv_obj_set_style_border_color(bub, c(_t.bad), 0);
      lv_obj_set_style_radius(bub, _look.bubble_radius, 0);
      ink = _t.ink;
    } else {
      const uint32_t fill = own ? _t.sig : _t.bg3;
      lv_obj_set_style_bg_opa(bub, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(bub, c(fill), 0);
      lv_obj_set_style_radius(bub, _look.bubble_radius, 0);
      if (_t.flat && !own) {
        lv_obj_set_style_border_width(bub, 1, 0);
        lv_obj_set_style_border_color(bub, c(_t.line), 0);
      }
      if (_look.bubble_tail) {
        lv_obj_t* tail = box(bub, _look.bubble_tail, _look.bubble_tail);
        lv_obj_add_flag(tail, LV_OBJ_FLAG_FLOATING);   // out of the bubble's size calculation
        lv_obj_set_style_bg_opa(tail, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(tail, c(fill), 0);
        lv_obj_set_style_radius(tail, 2, 0);
        lv_obj_align(tail, own ? LV_ALIGN_BOTTOM_RIGHT : LV_ALIGN_BOTTOM_LEFT, own ? 8 : -8, 4);
      }
    }
    if (sending && !kEinkPanel) lv_obj_set_style_opa(bub, LV_OPA_60, 0);
    // A DM that wasn't delivered: hold the bubble to send it again (mockup 6).
    if (failed) {
      lv_obj_add_flag(bub, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(bub, reinterpret_cast<void*>(uintptr_t(seq)));
      lv_obj_add_event_cb(
          bub,
          [](lv_event_t* e) {
            GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
            self->_model->resend(uint32_t(uintptr_t(lv_obj_get_user_data(lv_event_get_target(e)))));
          },
          LV_EVENT_LONG_PRESSED, this);
    }
    lv_obj_t* txt = label(bub, FontRole::BodySmall, ink);
    // max_width alone clips a long message to one line (LabelWrap.h).
#if defined(GUI_OPT_LABEL_ORDER) || defined(GUI_OPT_FIXED_LABEL)
    wrapUserText(txt, m->text, m->text_len, max_w - 16);
#else
    userText(txt, m->text, m->text_len);
    wrapAt(txt, max_w - 16);
#endif
    // Epic Z mockups 7 and 8: your DM to someone who doesn't know this radio. The client's
    // text under the bubble, with its mark; on e-paper the mark alone, in ink (mockup 11).
    // The fonts carry neither of the mockup's ⌕ and ⊘, so the clock and the no-entry sign
    // stand in for them.
    bool refused = false;
    const char* req = own && !channel ? introStatus(*m, _model->utcNow(), &refused) : nullptr;
    if (req) {
      char rl[80];
      textf(rl, sizeof rl, "%s %s", refused ? "\xE2\x9B\x94" : "\xF0\x9F\x95\x93", req);   // ⛔ / 🕓
      lv_obj_t* il = label(wrap, FontRole::Label, _t.flat ? _t.ink : refused ? _t.bad : _t.warn, rl);
      wrapAt(il, max_w);
    }
    return wrap;
  }
}

void GuiShell::buildConversationTail(lv_obj_t* content, lv_obj_t* jump_to) {
  // Resting on the compose bar while it fits, and the whole history in reach
  // once it doesn't (BottomStack.h: bottom alignment alone left an
  // overflowing thread unscrollable, #2113 bench).
  // The list is laid out and scrolled below, once the compose bar under it
  // has taken its 42 px: done here, the scroll reached a bottom that the bar
  // then moved, so a new message landed 42 px below the view, and from then
  // on the thread read as scrolled up and stopped following (bench,
  // 2026-11-22).

  // The compose bar (Compose itself is D5).
  lv_obj_t* bar = box(content, LV_PCT(100), 42);
  lv_obj_set_style_pad_hor(bar, 6, 0);
  lv_obj_set_style_pad_ver(bar, 4, 0);
  lv_obj_set_style_pad_column(bar, 4, 0);
  lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(bar, 1, 0);
  lv_obj_set_style_border_color(bar, c(_t.line), 0);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  lv_obj_t* can = box(bar, 40, 34);
  lv_obj_set_style_border_width(can, 1, 0);
  lv_obj_set_style_border_color(can, c(_t.line), 0);
  lv_obj_set_style_radius(can, _look.radius, 0);
  lv_obj_center(label(can, FontRole::BodySmall, _t.sig, "Can"));
  lv_obj_t* field = box(bar, 0, 34);
  lv_obj_set_flex_grow(field, 1);
  lv_obj_set_style_border_width(field, 1, 0);
  lv_obj_set_style_border_color(field, c(_t.line), 0);
  lv_obj_set_style_radius(field, _look.radius, 0);
  lv_obj_set_style_pad_hor(field, 8, 0);
  lv_obj_t* hint = label(field, FontRole::BodySmall, _t.dim, "Tap to type…");
  lv_obj_align(hint, LV_ALIGN_LEFT_MID, 0, 0);
  // Tapping the field, or Can (whose chips sit above the keys), opens Compose.
  for (lv_obj_t* o : {field, can}) {
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        o,
        [](lv_event_t* e) {
          static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->openCompose(g->_thread); });
        },
        LV_EVENT_CLICKED, this);
  }

  // At the newest, it follows: the newest message shows. Scrolled up into
  // history, a redraw keeps the reader where they were (Epic D gate). On
  // opening, Jump to oldest unread places that message at the top.
  const uint32_t rb_layout = lv_tick_get();
  bottomStack(_msg_list);   // lays out the whole screen, the bar included
  if (_keep_scroll >= 0) lv_obj_scroll_to_y(_msg_list, _keep_scroll, LV_ANIM_OFF);
  else if (jump_to) lv_obj_scroll_to_y(_msg_list, lv_obj_get_y(jump_to) - 6, LV_ANIM_OFF);
  else lv_obj_scroll_to_y(_msg_list, LV_COORD_MAX, LV_ANIM_OFF);
  _keep_scroll = -1;
  _jump_unread = 0;   // only on opening
  RB_ADD(layout, lv_tick_elaps(rb_layout));
  (void)rb_layout;

  // Scrolled up into the history: one tap back to the newest message (owner,
  // #2113 B6 bench). It floats over the list's foot, out of the column.
  _jump_newest = box(content, LV_SIZE_CONTENT, 28);
  lv_obj_add_flag(_jump_newest, LV_OBJ_FLAG_FLOATING | LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_pad_hor(_jump_newest, 10, 0);
  lv_obj_set_style_radius(_jump_newest, _look.radius, 0);
  lv_obj_set_style_bg_opa(_jump_newest, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(_jump_newest, c(_t.sig), 0);
  lv_obj_set_ext_click_area(_jump_newest, 6);
  lv_obj_center(label(_jump_newest, FontRole::BodySmall, _t.sigInk, "Newest"));
  const uint32_t rb_layout2 = lv_tick_get();
  lv_obj_update_layout(content);
  RB_ADD(layout, lv_tick_elaps(rb_layout2));
  (void)rb_layout2;
  lv_obj_align_to(_jump_newest, _msg_list, LV_ALIGN_BOTTOM_RIGHT, -8, -8);
  lv_obj_add_event_cb(
      _jump_newest,
      [](lv_event_t* e) {
        GuiShell* g = static_cast<GuiShell*>(lv_event_get_user_data(e));
        if (!g->_msg_list) return;
        lv_obj_scroll_to_y(g->_msg_list, LV_COORD_MAX, LV_ANIM_OFF);   // one refresh, not an animation
        g->showJumpNewest();
      },
      LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(
      _msg_list,
      [](lv_event_t* e) {
        GuiShell* g = static_cast<GuiShell*>(lv_event_get_user_data(e));
#ifdef GUI_OPT_LAZY
        g->loadOlder();
#endif
        g->showJumpNewest();
      },
      LV_EVENT_SCROLL_END, this);
  showJumpNewest();
}

// Shown only while the thread is scrolled up; set only on a change, since
// each redraw is a panel refresh on e-paper (LvRestyle.h).
void GuiShell::showJumpNewest() {
  if (_jump_newest) setHiddenIfNew(_jump_newest, !readingHistory(_msg_list));
}

// ---------------------------------------------------------------- Compose

namespace {
const char* const kDefaultCanned[kCannedReplies] = {"On my way", "Copy that", "Check-in OK", "Need help"};
}  // namespace

// Canned reply i: what Setup saved, or the design's default.
const char* GuiShell::cannedFor(int i) {
  const char* text = _model->cannedText(i);
  return text && text[0] ? text : kDefaultCanned[i];
}

// The keyboard area's top: four rows of the layout class's keys and their
// gaps above the screen's foot (179 in class A, 127 in class B).
int16_t GuiShell::kbTop() const {
  // A hardware keyboard: no keys. Compose keeps a hint line at the foot; the
  // other fields run to the bottom.
  if (_hw_kb) return int16_t(keyHinted() ? _lay.h - kKeyHintH : _lay.h);
  return int16_t(_lay.h - keyboardHeight(_lay.key_h) - 4);
}

// The fields that keep a one-line key hint with a hardware keyboard: Compose
// (mockup 2, #1727), and joining a hashtag or entering a key (Epic R mockup 10).
bool GuiShell::keyHinted() const {
  return _composing || _chan == ChanStep::Hashtag || _chan == ChanStep::KeyEntry;
}

void GuiShell::setHardwareKeyboard(bool on) {
  if (on == _hw_kb) return;
  _hw_kb = on;
  _hot = -1;   // no on-screen key is held across the switch
  if (_composing || _login || _set_text || (_searching && _search_kb) || chanTyping()) rebuild();
}

void GuiShell::openCompose(int thread) {
  if (thread < 0 || !_model->store().threadAt(thread)) return;
  _thread = thread;
  _composing = true;
  _draft.start(_model->composeBudget(thread));
  _page.select(KeyPage::Letters);
  _shift = ShiftState();
  _shift.autoCap("", 0);
  _hot = -1;
  rebuild();
}

void GuiShell::leaveCompose() {
  _composing = false;
  _shown_rev = _model->store().revision();
  rebuild();
}

void GuiShell::buildCompose(lv_obj_t* scr) {
  const Thread* th = _model->store().threadAt(_thread);
  // Header: "To <name>" and the byte counter.
  lv_obj_t* h = box(scr, _lay.content_w, 28);
  lv_obj_set_pos(h, 0, kStatusH);
  lv_obj_set_style_pad_hor(h, 8, 0);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_set_style_border_color(h, c(_t.line2), 0);
  lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(h, 4, 0);
  // Class B (mockup 5): a shorter draft and chips, so both fit above the
  // landscape keyboard.
  const int16_t chip_h = landscape() ? 22 : 24, gap = landscape() ? 4 : 6;
  // With a hardware keyboard the draft takes the keys' room (mockup 2).
  const int16_t keys_h = landscape() ? 34 : 48;
  const int16_t room = int16_t(kbTop() - (kStatusH + 28 + gap) - gap - chip_h - gap);
  const int16_t draft_h = _hw_kb && room > keys_h ? room : keys_h;
  // Back, as the spec gives it ("‹ or swipe right"): the bench found no way
  // out of Compose by touch (#1501).
  lv_obj_t* back = box(h, 10, 20);
  line(back, kChevron, 3, _t.sig);
  lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(back, 10);
  lv_obj_add_event_cb(
      back,
      [](lv_event_t* e) {
        static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->leaveCompose(); });
      },
      LV_EVENT_CLICKED, this);
  label(h, FontRole::Body, _t.dim, "To");
  lv_obj_t* to = label(h, FontRole::Body, _t.ink);
  userText(to, th ? th->name : "");
  lv_obj_set_width(to, 0);
  lv_obj_set_flex_grow(to, 1);
  oneLine(to, FontRole::Body);
  _counter = label(h, FontRole::Meta, _t.dim);

  // The draft: a signal-bordered box on the wash, scrolling as it fills.
  _draft_box = box(scr, _lay.content_w - 16, draft_h);
  lv_obj_set_pos(_draft_box, 8, kStatusH + 28 + gap);
  lv_obj_set_style_border_width(_draft_box, 1, 0);
  lv_obj_set_style_border_color(_draft_box, c(_t.sig), 0);
  lv_obj_set_style_bg_opa(_draft_box, lv_opa_t(_t.wash >> 24), 0);
  lv_obj_set_style_bg_color(_draft_box, c(_t.wash), 0);
  lv_obj_set_style_radius(_draft_box, _look.radius, 0);
  lv_obj_set_style_pad_hor(_draft_box, 7, 0);
  lv_obj_set_style_pad_ver(_draft_box, 5, 0);
  makeScrollable(_draft_box);
  _draft_label = label(_draft_box, FontRole::Body, _t.ink);
  lv_obj_set_width(_draft_label, LV_PCT(100));
  lv_label_set_long_mode(_draft_label, LV_LABEL_LONG_WRAP);
  _caret = box(_draft_box, 1, lv_font_get_line_height(font(FontRole::Body)) - 2);
  lv_obj_add_flag(_caret, LV_OBJ_FLAG_FLOATING);
  lv_obj_set_style_bg_opa(_caret, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(_caret, c(_t.sig), 0);

  // The chip row: the canned replies (the "Can" list; the design's four
  // until Setup edits them), or the mention suggestions while an "@" is open.
  _chips = box(scr, _lay.content_w - 16, chip_h);
  lv_obj_set_pos(_chips, 8, kStatusH + 28 + gap + draft_h + gap);
  lv_obj_set_flex_flow(_chips, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(_chips, 4, 0);
  _nmention = 0;
  fillChips();

  buildKeyboard(scr);
  refreshDraft();
}

// One chip in the row; `first` marks the one a hardware keyboard's Enter takes.
static lv_obj_t* chipBox(lv_obj_t* row, int16_t h, const ThemeTokens& t, const LookTokens& look, bool first) {
  lv_obj_t* chip = box(row, LV_SIZE_CONTENT, h);
  lv_obj_set_style_border_width(chip, first ? 2 : 1, 0);
  lv_obj_set_style_border_color(chip, c(first ? t.sig : t.line), 0);
  lv_obj_set_style_radius(chip, look.pill_chips ? 12 : 0, 0);
  lv_obj_set_style_pad_hor(chip, 6, 0);
  lv_obj_add_flag(chip, LV_OBJ_FLAG_CLICKABLE);
  return chip;
}

// Both kinds of chip act after the tap's event: what they do redraws this
// row, and the chip taking the tap must not be deleted inside it.
void GuiShell::fillChips() {
  if (!_chips) return;
  lv_obj_clean(_chips);
  const int16_t h = lv_obj_get_height(_chips);
  if (_nmention == 0) {
    for (int i = 0; i < kCannedReplies; i++) {
      const char* text = cannedFor(i);
      lv_obj_t* chip = chipBox(_chips, h, _t, _look, false);
      lv_obj_t* cl = label(chip, FontRole::BodySmall, _t.ink2);
      userText(cl, text);
      lv_obj_center(cl);
      lv_obj_set_user_data(chip, const_cast<char*>(text));
      lv_obj_add_event_cb(
          chip,
          [](lv_event_t* e) {
            GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
            self->_chip_text = static_cast<const char*>(lv_obj_get_user_data(lv_event_get_target(e)));
            self->later([](GuiShell* g) { g->insertText(g->_chip_text); });
          },
          LV_EVENT_CLICKED, this);
    }
    return;
  }
  // A suggestion: "@" and the name, cut with "…" past half the row so a long
  // name leaves room for another.
  const lv_coord_t cap = (lv_obj_get_width(_chips) - 4) / 2 - 12;
  const lv_font_t* f = font(FontRole::BodySmall);
  for (size_t i = 0; i < _nmention; i++) {
    lv_obj_t* chip = chipBox(_chips, h, _t, _look, _hw_kb && i == 0);
    lv_obj_t* cl = label(chip, FontRole::BodySmall, _t.ink);
    char shown[kMentionNameLen + 2];
    snprintf(shown, sizeof shown, "@%s", _mention[i]);
    userText(cl, shown);
    lv_point_t size;
    lv_txt_get_size(&size, lv_label_get_text(cl), f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (size.x > cap) {
      lv_obj_set_width(cl, cap);
      oneLine(cl, FontRole::BodySmall);
    }
    lv_obj_center(cl);
    lv_obj_set_user_data(chip, reinterpret_cast<void*>(intptr_t(i)));
    lv_obj_add_event_cb(
        chip,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_mention_take = int(reinterpret_cast<intptr_t>(lv_obj_get_user_data(lv_event_get_target(e))));
          self->later([](GuiShell* g) { g->takeMention(g->_mention_take); });
        },
        LV_EVENT_CLICKED, this);
  }
}

// What the draft's open "@" matches: this channel's recent senders, then
// chat contacts. A DM or a room has no mentions; neither does a draft with
// no open "@". The row is redrawn only when the suggestions change.
void GuiShell::refreshMentions() {
  if (!_chips) return;
  const Thread* th = _model->store().threadAt(_thread);
  const char* picks[kMentionShown] = {};
  size_t n = 0, at = 0;
  if (th && th->kind == uint8_t(ThreadKind::Channel) && openMention(_draft.text(), _draft.length(), &at)) {
    const char* recent[RecentSenders::kCap];
    const size_t nrecent = _model->recentSenders(_thread, recent, RecentSenders::kCap);
    size_t nrows = 0;
    const NodeRow* rows = _model->nodeRows(&nrows);
    if (!rows) nrows = 0;
    n = mentionPicks(_draft.text() + at + 1, _draft.length() - at - 1, recent, nrecent, rows, nrows,
                     _model->nodeName(), picks, kMentionShown);
  }
  bool same = n == _nmention && (n == 0 || at == _mention_at);
  for (size_t i = 0; same && i < n; i++) same = strcmp(picks[i], _mention[i]) == 0;
  if (same) return;
  for (size_t i = 0; i < n; i++) snprintf(_mention[i], sizeof _mention[i], "%s", picks[i]);
  _nmention = n;
  _mention_at = at;
  fillChips();
  if (_hint_send) lv_label_set_text(_hint_send, n ? "mention" : "send");
}

// Suggestion i goes in as "@[Name] " in place of what was typed after "@".
void GuiShell::takeMention(int i) {
  if (!_composing || i < 0 || size_t(i) >= _nmention) return;
  if (!applyMention(_draft, _mention_at, _mention[i])) return;   // doesn't fit: the draft stays as it is
  const Shift before = _shift.state();
  _shift.autoCap(_draft.text(), _draft.length());
  if (_shift.state() != before) buildKeys();
  refreshDraft();
}

// The keyboard, for Compose and for Nodes search: one area takes every touch
// and snaps it to the nearest key, so a tap in a gap still lands (mockup 7a).
void GuiShell::buildKeyboard(lv_obj_t* scr) {
  if (_hw_kb) {
    _nkeys = 0;
    if (keyHinted()) buildKeyHint(scr);
    return;
  }
  const int16_t top = kbTop();
  _kb = box(scr, _lay.content_w, _lay.h - top + 2);
  lv_obj_set_pos(_kb, 0, top - 2);
  lv_obj_set_style_bg_opa(_kb, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(_kb, c(_t.bg2), 0);
  lv_obj_set_style_border_side(_kb, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(_kb, 1, 0);
  lv_obj_set_style_border_color(_kb, c(_t.line2), 0);
  lv_obj_add_flag(_kb, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(_kb, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(
      _kb,
      [](lv_event_t* e) {
        GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
        const lv_event_code_t code = lv_event_get_code(e);
        if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
          lv_point_t p;
          lv_indev_get_point(lv_indev_get_act(), &p);
          // The keys are in host coordinates: right of the rail in class B.
          self->setHotKey(nearestKey(self->_keys, self->_nkeys, int16_t(p.x - self->_lay.content_x), p.y), true);
        } else if (code == LV_EVENT_RELEASED) {
          const int k = self->_hot;
          self->setHotKey(-1, false);
          if (k >= 0) self->pressKey(k);
        } else if (code == LV_EVENT_PRESS_LOST) {
          self->setHotKey(-1, false);
        }
      },
      LV_EVENT_ALL, this);
  buildKeys();
}

// Compose with a hardware keyboard (mockup 2): the two keys that aren't
// obvious, on one line at the foot.
void GuiShell::buildKeyHint(lv_obj_t* scr) {
  lv_obj_t* h = box(scr, _lay.content_w, kKeyHintH);
  lv_obj_set_pos(h, 0, _lay.h - kKeyHintH);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_set_style_border_color(h, c(_t.line2), 0);
  lv_obj_set_style_pad_hor(h, 8, 0);
  lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(h, 4, 0);
  if (!_composing) {   // joining a channel (Epic R mockup 10)
    label(h, FontRole::BodySmall, _t.ink2, "Enter");
    label(h, FontRole::BodySmall, _t.dim, "join");
  } else {
    label(h, FontRole::BodySmall, _t.ink2, "Enter");
    _hint_send = label(h, FontRole::BodySmall, _t.dim, "send");   // "mention" while suggestions show (#2234)
    lv_obj_set_style_pad_right(_hint_send, 8, 0);
    label(h, FontRole::BodySmall, _t.ink2, "⌫");
    label(h, FontRole::BodySmall, _t.dim, "on empty: back");
  }
  // Sticky keys (Epic Q #1740, mockup 3): the latched modifiers, at the right.
  lv_obj_t* gap = box(h, 0, 1);
  lv_obj_set_flex_grow(gap, 1);
  _hint_mods = box(h, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(_hint_mods, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(_hint_mods, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(_hint_mods, 4, 0);
  drawLatchedMods();
}

void GuiShell::setLatchedMods(uint8_t bits) {
  if (bits == _latched) return;
  _latched = bits;
  drawLatchedMods();
}

// Outlined: for the next key only. Filled: locked. Nothing when none waits.
void GuiShell::drawLatchedMods() {
  if (!_hint_mods) return;
  lv_obj_clean(_hint_mods);
  static const char* const kMark[3] = {"⇧", "SYM", "ALT"};
  for (uint8_t i = 0; i < 3; i++) {
    const bool once = _latched & (1u << i);
    const bool locked = _latched & (1u << (i + 4));
    if (!once && !locked) continue;
    lv_obj_t* m = box(_hint_mods, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(m, 4, 0);
    lv_obj_set_style_radius(m, 3, 0);
    lv_obj_set_style_border_width(m, 1, 0);
    lv_obj_set_style_border_color(m, c(_t.sig), 0);
    if (locked) {
      lv_obj_set_style_bg_color(m, c(_t.sig), 0);
      lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    }
    label(m, FontRole::BodySmall, locked ? _t.bg : _t.sig, kMark[i]);
  }
}

// The keys of the current page, labeled for the shift state.
void GuiShell::buildKeys() {
  if (!_kb || _hw_kb) return;
  SlowStep slow("keys page", int(_page.page()));
  if (_key_preview) {   // it belongs to a key that's about to go
    lv_obj_del(_key_preview);
    _key_preview = nullptr;
  }
  lv_obj_clean(_kb);
  for (auto& k : _key_obj) k = nullptr;
  const int16_t top = kbTop();
  _nkeys = pageLayout(_page.page(), _lay.content_w, top, _keys, 40, _lay.key_w, _lay.key_h);
  const bool caps = _page.page() == KeyPage::Letters && _shift.state() != Shift::Off;
  for (size_t i = 0; i < _nkeys; i++) {
    const KeyRect& k = _keys[i];
    lv_obj_t* o = box(_kb, k.w, k.h);
    lv_obj_set_pos(o, k.x, k.y - (top - 2));
    lv_obj_set_style_radius(o, 4, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, c(_t.bg3), 0);
    const bool send = strcmp(k.label, "Send") == 0;
    const bool shift = strcmp(k.label, "⇧") == 0;
    uint32_t ink = _t.ink;
    if (send) {
      lv_obj_set_style_bg_color(o, c(_t.sig), 0);
      ink = _t.sigInk;
    } else if (shift && _shift.state() == Shift::Once) {
      lv_obj_set_style_bg_color(o, c(_t.ink2), 0);
      ink = _t.bg;
    } else if (shift && _shift.state() == Shift::Lock) {
      lv_obj_set_style_bg_color(o, c(_t.sig), 0);
      lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
      lv_obj_set_style_border_width(o, 3, 0);
      lv_obj_set_style_border_color(o, c(_t.sigInk), 0);
      ink = _t.sigInk;
    } else if (!typesLabel(k.label)) {
      ink = _t.ink2;
    }
    char text[8];
    // Search's keyboard ends its entry with Done (ObScreen kbRowsFind).
    snprintf(text, sizeof text, "%s",
             send && _chan == ChanStep::PrivName  ? "Done"
             : send && chanTyping()               ? "Join"
             : send && _login                     ? "Log in"
             : send && (_searching || _set_text)  ? "Done"
                                                  : k.label);
    if (caps && text[0] >= 'a' && text[0] <= 'z' && !text[1]) text[0] = char(text[0] - 'a' + 'A');
    lv_obj_t* l = label(o, typesLabel(k.label) ? FontRole::Body : FontRole::BodySmall, ink, text);
    lv_obj_center(l);
    _key_obj[i] = o;
  }
  if (_hot >= int(_nkeys)) _hot = -1;
  if (_hot >= 0) setHotKey(_hot, false);
}

// The button cursor over the on-screen keys: one key on (dir 1) or back
// (-1), wrapping. With a hardware keyboard there are no keys, and stepping
// must do nothing: a modulo by zero is a divide fault, a reboot on the ESP32
// (T-Deck, #1730).
void GuiShell::stepKey(int dir) {
  if (_nkeys == 0) return;
  const int n = int(_nkeys);
  if (dir > 0) setHotKey(_hot < 0 ? 0 : (_hot + 1) % n, false);
  else setHotKey(_hot <= 0 ? n - 1 : _hot - 1, false);
}

// Highlights key i (-1: none). With `preview`, a finger is down: the key's
// character pops up above it (mockup 7a).
void GuiShell::setHotKey(int i, bool preview) {
  if (_hot >= 0 && _hot < int(_nkeys) && _key_obj[_hot]) {
    lv_obj_set_style_outline_width(_key_obj[_hot], 0, 0);
  }
  _hot = i;
  if (_key_preview) {
    lv_obj_del(_key_preview);
    _key_preview = nullptr;
  }
  if (i < 0 || !_key_obj[i]) return;
  lv_obj_set_style_outline_width(_key_obj[i], 1, 0);
  lv_obj_set_style_outline_color(_key_obj[i], c(_t.sig), 0);
  if (!preview || !typesLabel(_keys[i].label)) return;
  const KeyRect& k = _keys[i];
  _key_preview = box(lv_layer_top(), 36, 46);
  // Keys are laid out in the host (right of the rail in class B); the
  // preview is on the top layer, in screen coordinates.
  lv_obj_set_pos(_key_preview, _lay.content_x + k.x + k.w / 2 - 18, k.y - 50);
  lv_obj_set_style_bg_opa(_key_preview, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(_key_preview, c(_t.bg3), 0);
  lv_obj_set_style_border_width(_key_preview, 1, 0);
  lv_obj_set_style_border_color(_key_preview, c(_t.sig), 0);
  lv_obj_set_style_radius(_key_preview, 6, 0);
  char text[8];
  snprintf(text, sizeof text, "%s", k.label);
  if (_page.page() == KeyPage::Letters && _shift.state() != Shift::Off && text[0] >= 'a' && text[0] <= 'z') {
    text[0] = char(text[0] - 'a' + 'A');
  }
  lv_obj_center(label(_key_preview, FontRole::Title, _t.ink, text));
}

// No capitals of their own: a log-in, a search (matching ignores case) and a
// name. A hashtag keeps the case it's typed in, and a channel key is hex, so
// they get none either (Epic R #1747).
bool GuiShell::plainField() const {
  return _login || _searching || _set_text || _chan == ChanStep::Hashtag || _chan == ChanStep::KeyEntry;
}

void GuiShell::pressKey(int i) {
  if (i < 0 || i >= int(_nkeys)) return;
  SlowStep slow("key", i);
  const char* l = _keys[i].label;
  const KeyPage page_before = _page.page();
  const Shift shift_before = _shift.state();
  // Search types into the query: no capitals of its own (matching ignores
  // case), and Done puts the keyboard away, keeping the results.
  ComposeBuffer& buf = chanTyping() ? _chan_buf : _set_text ? _set_buf : _login ? _login_pw : _searching ? _query : _draft;
  const bool plain = plainField();

  if (strcmp(l, "Send") == 0) {
    submitText();
    return;
  }
  if (strcmp(l, "⇧") == 0) {
    _shift.tap(lv_tick_get());
  } else if (strcmp(l, "⌫") == 0) {
    buf.backspace();
    if (!plain) _shift.autoCap(buf.text(), buf.length());
  } else if (strcmp(l, "?123") == 0) {
    _page.select(KeyPage::Symbols);
  } else if (strcmp(l, "=\\<") == 0) {
    _page.select(KeyPage::Symbols2);
  } else if (strcmp(l, "ABC") == 0) {
    _page.select(KeyPage::Letters);
  } else {
    char ch[8];
    snprintf(ch, sizeof ch, "%s", strcmp(l, "space") == 0 ? " " : l);
    if (page_before == KeyPage::Letters && shift_before != Shift::Off && ch[0] >= 'a' && ch[0] <= 'z') {
      ch[0] = char(ch[0] - 'a' + 'A');
    }
    if (chanTyping() && !chanAccepts(ch[0])) {
      // not taken: a space in a hashtag, a non-hex key
    } else if (buf.insert(ch, strlen(ch))) {
      _shift.typedLetter();
      if (!plain) _shift.autoCap(buf.text(), buf.length());
      _page.typed(ch[0]);
    }
  }
  if (_page.page() != page_before || _shift.state() != shift_before) buildKeys();
  refreshText();
}

void GuiShell::submitText() {
  if (chanTyping()) {   // Join / Done (Epic R)
    chanSubmit();
    return;
  }
  if (_set_text) {   // "Done": the name is kept
    later([](GuiShell* g) { g->closeSetText(true); });
    return;
  }
  if (_login) {   // "Log in"
    _login_ok_at = 0;
    _login_sent = _model->startNodeAct(_detail_key, NodeAct::Login, _login_pw.text());
    _login_at = lv_tick_get();
    if (!_login_sent && _login_status) lv_label_set_text(_login_status, "Not sent");
    return;
  }
  if (_searching) {
    _search_kb = false;
    later([](GuiShell* g) { g->rebuild(); });
    return;
  }
  if (_draft.length() == 0) return;
  if (_model->sendText(_thread, _draft.text(), _draft.length())) {
    // Leave after this event: the rebuild deletes the keyboard taking it.
    later([](GuiShell* g) { g->leaveCompose(); });
    return;
  }
  _not_sent_at = lv_tick_get();   // the counter reads "Not sent" for 2 s
  refreshDraft();
}

void GuiShell::refreshText() {
  if (chanTyping()) refreshChanField();
  else if (_set_text) refreshSetText();
  else if (_login) refreshLoginField();
  else if (_searching) querySoon();
  else refreshDraft();
}

// The keyboard applies its own Shift, so a typed key goes in as it came and
// the on-screen keys' shift is left alone. A keyboard that reports its Shift
// also gets sentence-start capitals (#2167).
ComposeBuffer* GuiShell::keyField() {
  const bool search_typing = _searching && _tab == Tab::Nodes && (_search_kb || _search_wheel);
  if (!(_set_text || _login || search_typing || _composing || chanTyping())) return nullptr;
  return chanTyping() ? &_chan_buf : _set_text ? &_set_buf : _login ? &_login_pw : _searching ? &_query : &_draft;
}

bool GuiShell::replaceTyped(char was, char now) {
  if (_locked || _sheet != Sheet::None) return false;
  ComposeBuffer* buf = keyField();
  if (!buf || buf != _kb_typed_buf || buf->edits() != _kb_typed_edits || !buf->length()) return false;
  const char last = buf->text()[buf->length() - 1];
  // sentenceCase() may have made the letter a capital on its way in.
  const char lower = (last >= 'A' && last <= 'Z') ? char(last - 'A' + 'a') : last;
  const char was_lower = (was >= 'A' && was <= 'Z') ? char(was - 'A' + 'a') : was;
  if (lower != was_lower) return false;
  if (chanTyping() && !chanAccepts(now)) return false;   // keep the letter: the field won't take the symbol
  buf->backspace();
  if (!buf->insert(&now, 1)) buf->insert(&last, 1);   // can't happen one-for-one, but never lose the letter
  _kb_typed_buf = nullptr;   // one swap per letter
  refreshText();
  return true;
}

bool GuiShell::typeKey(KeyKind k, char ch, bool tapped_shift) {
  _kb_typed_buf = nullptr;   // any key ends the last letter's chance of a swap
  if (_locked || _sheet != Sheet::None) return false;
  // In an open conversation, 1-4 start a reply with that canned text in the
  // draft; Enter sends it, or it can be edited first (owner, 2026-10-21).
  const int canned = k == KeyKind::Char ? cannedSlotForKey(uint8_t(ch)) : -1;
  if (canned >= 0 && threadTab() && _thread >= 0 && !_composing && !_set_text && !_login && !_searching &&
      _chan == ChanStep::None) {
    openCompose(_thread);
    if (!_composing) return false;   // the thread is gone: not taken
    insertText(cannedFor(canned));
    return true;
  }
  // Any other typed character in an open conversation starts the reply with
  // it, so typing before tapping the field loses nothing (owner, 2026-12-27).
  // Enter and Backspace keep their meaning there.
  if (k == KeyKind::Char && threadTab() && _thread >= 0 && !_composing && !_set_text && !_login &&
      !_searching && _chan == ChanStep::None) {
    openCompose(_thread);
    if (!_composing) return false;   // the thread is gone: not taken
  }
  ComposeBuffer* field_buf = keyField();
  if (!field_buf) return false;
  ComposeBuffer& buf = *field_buf;
  // Only the message draft keeps an empty field's Backspace (#2166).
  const FieldKind field = &buf == &_draft ? FieldKind::Message : FieldKind::Other;
  if (!fieldTakesKey(k, field, buf.length() == 0)) return false;   // empty, not a message: Back
  switch (k) {
    case KeyKind::Enter:
      // With suggestions showing, Enter takes the first and doesn't send, as
      // a chat app's autocomplete does (#2234); Enter again sends.
      if (&buf == &_draft && _nmention > 0) takeMention(0);
      else submitText();
      return true;
    case KeyKind::Backspace:
      // An empty draft: taken, and nothing changes, so a quick delete that
      // ran past the start stays in the message (owner, #2166).
      if (!buf.backspace()) return true;
      break;
    case KeyKind::Char:
      if (_kb_sentence_caps && !plainField()) ch = sentenceCase(ch, tapped_shift, buf.text(), buf.length());
      if (chanTyping() && !chanAccepts(ch)) return true;   // spent: not a key this field takes
      if (!buf.insert(&ch, 1)) return true;   // full: the key is spent, nothing changes
      _kb_typed_buf = &buf;
      _kb_typed_edits = buf.edits();
      break;
    default:
      return false;
  }
  refreshText();
  return true;
}

// A canned chip: its text goes in after what's typed, a space between.
void GuiShell::insertText(const char* text) {
  if (!text) return;
  if (_draft.length() && _draft.text()[_draft.length() - 1] != ' ') _draft.insert(" ", 1);
  _draft.insertText(text);
  const Shift before = _shift.state();
  _shift.autoCap(_draft.text(), _draft.length());
  if (_shift.state() != before) buildKeys();
  refreshDraft();
}

void GuiShell::refreshDraft() {
  if (!_draft_label) return;
  refreshMentions();
  userText(_draft_label, _draft.text());
  char buf[24];
  const bool not_sent = _not_sent_at && lv_tick_elaps(_not_sent_at) < 2000;
  if (not_sent) snprintf(buf, sizeof buf, "Not sent");
  else _draft.counter(buf, sizeof buf);
  lv_label_set_text(_counter, buf);
  lv_obj_set_style_text_color(
      _counter, c(not_sent ? _t.warn : _draft.counterTone() == Tone::Warn ? _t.warn : _t.dim), 0);
  // The caret sits after the last character; the box keeps it in view.
  lv_obj_update_layout(_draft_box);
  lv_point_t p;
  lv_label_get_letter_pos(_draft_label, _lv_txt_get_encoded_length(lv_label_get_text(_draft_label)), &p);
  lv_obj_set_pos(_caret, p.x + 1, p.y + 1);
  lv_obj_scroll_to_view(_caret, LV_ANIM_OFF);
}

#ifdef GUI_OPT_INPLACE
// What a row's look depends on beyond its seq: an incoming message never
// changes; an own one shows its delivery, echoes and DM attempt.
uint32_t GuiShell::rowSig(uint32_t seq) {
  const MsgRecord* m = _model->store().msg(seq);
  if (!m) return 0;
  if (!m->own) return 1;
  return 2u | uint32_t(m->delivery) << 8 | uint32_t(m->echoes) << 16 | uint32_t(_model->dmAttempt(seq)) << 24;
}

// The open conversation brought up to date without a rebuild: rows gone from
// the top deleted, changed rows replaced, new ones appended. False when the
// change is one the rows can't absorb; the caller rebuilds.
bool GuiShell::conversationInPlace() {
  if (!_msg_list || _rows == 0 || _composing) return false;
  const MsgStore& s = _model->store();
  const Thread* th = s.threadAt(_thread);
  if (!th) return false;
  char route[sizeof _route_shown];
  route[0] = 0;
  _model->routeMeta(_thread, route, sizeof route);
  if (strcmp(route, _route_shown) != 0) return false;
  // The header shows the thread's name, and a DM's incoming rows do too: a
  // renamed contact needs them all redrawn.
  if (strcmp(th->name, _name_shown) != 0) return false;
  uint32_t all[kRowsMax];
  const size_t n_all = s.threadMessages(_thread, all, kRowsMax);
  if (n_all == 0) return false;
  // The rows shown are the newest messages from `j` on (all of them, unless
  // older ones are still unbuilt, GUI_OPT_LAZY).
  size_t j = 0;
  while (j < n_all && all[j] != _row_seq[0]) j++;
  size_t d = 0;   // shown rows that left the top of the 40
  if (j == n_all) {
    j = 0;
    while (d < _rows && _row_seq[d] != all[0]) d++;
    if (d == _rows) return false;
  }
  const uint32_t* seqs = all + j;
  const size_t n = n_all - j;
  const size_t kept = _rows - d;
  if (kept > n) return false;
  for (size_t i = 0; i < kept; i++)
    if (seqs[i] != _row_seq[d + i]) return false;
  bool changed = d > 0 || n > kept;
  uint32_t sig[kRowsMax];
  for (size_t i = 0; i < n; i++) {
    sig[i] = rowSig(seqs[i]);
    if (i < kept && sig[i] != _row_sig[d + i]) changed = true;
  }
  if (!changed) return true;   // another thread, or a read mark: nothing here moved

  const bool channel = ThreadKind(th->kind) == ThreadKind::Channel;
  const int zone = _model->zone();
  const int16_t max_w = (_lay.content_w - 16) * 88 / 100;
  const lv_coord_t keep = readingHistory(_msg_list) ? lv_obj_get_scroll_y(_msg_list) : -1;
#ifdef GUI_OPT_LAZY
  _lazy_quiet = true;   // cleared below; a failed step returns into a rebuild
#endif
  for (size_t i = 0; i < d; i++) lv_obj_del(lv_obj_get_child(_msg_list, 0));
  for (size_t i = 0; i < kept; i++) {
    if (sig[i] == _row_sig[d + i]) continue;
    lv_obj_t* old = lv_obj_get_child(_msg_list, int32_t(i));
    lv_obj_t* row = messageRow(_msg_list, seqs[i], channel, th, zone, max_w);
    if (!row) return false;
    lv_obj_move_to_index(row, int32_t(i));
    lv_obj_del(old);
  }
  for (size_t i = kept; i < n; i++)
    if (!messageRow(_msg_list, seqs[i], channel, th, zone, max_w)) return false;
  for (size_t i = 0; i < n; i++) {
    _row_seq[i] = seqs[i];
    _row_sig[i] = sig[i];
  }
  _rows = uint8_t(n);
#ifdef GUI_OPT_LAZY
  _lazy_rows = _rows;
  _lazy_first_seq = _row_seq[0];
#endif
  // As a rebuild leaves it: the reader's place kept, else the newest showing.
  bottomStack(_msg_list);
  lv_obj_scroll_to_y(_msg_list, keep >= 0 ? keep : LV_COORD_MAX, LV_ANIM_OFF);
#ifdef GUI_OPT_LAZY
  _lazy_quiet = false;
#endif
  showJumpNewest();
  return true;
}
#endif

#ifdef GUI_OPT_LAZY
// Scrolled to the top with older messages unbuilt: the next kLazyChunk go in
// above, and the view stays on the message it showed.
void GuiShell::loadOlder() {
  if (!_msg_list || _thread < 0 || _composing || _lazy_quiet) return;
  struct Quiet {
    bool& q;
    explicit Quiet(bool& b) : q(b) { q = true; }
    ~Quiet() { q = false; }
  } quiet(_lazy_quiet);
  if (lv_obj_get_scroll_top(_msg_list) > kReadingHistoryPx) return;
  const MsgStore& s = _model->store();
  const Thread* th = s.threadAt(_thread);
  if (!th) return;
  uint32_t seqs[40];
  const size_t n = s.threadMessages(_thread, seqs, 40);
  size_t f = 0;
  while (f < n && seqs[f] != _lazy_first_seq) f++;
  if (f == n || f == 0) return;   // nothing older, or the first row is gone (an update rebuilds)
  const size_t add = f < kLazyChunk ? f : kLazyChunk;
  const bool channel = ThreadKind(th->kind) == ThreadKind::Channel;
  const int zone = _model->zone();
  const int16_t max_w = (_lay.content_w - 16) * 88 / 100;
  lv_obj_t* anchor = lv_obj_get_child(_msg_list, 0);
  const lv_coord_t before = anchor ? anchor->coords.y1 : 0;
  for (size_t i = 0; i < add; i++) {
    lv_obj_t* row = messageRow(_msg_list, seqs[f - add + i], channel, th, zone, max_w);
    if (!row) return;
    lv_obj_move_to_index(row, int32_t(i));
  }
  bottomStack(_msg_list);
  if (anchor) lv_obj_scroll_to_y(_msg_list, lv_obj_get_scroll_y(_msg_list) + (anchor->coords.y1 - before), LV_ANIM_OFF);
#ifdef GUI_OPT_INPLACE
  if (_rows + add <= kRowsMax) {
    memmove(_row_seq + add, _row_seq, _rows * sizeof _row_seq[0]);
    memmove(_row_sig + add, _row_sig, _rows * sizeof _row_sig[0]);
    for (size_t i = 0; i < add; i++) {
      _row_seq[i] = seqs[f - add + i];
      _row_sig[i] = rowSig(seqs[f - add + i]);
    }
    _rows = uint8_t(_rows + add);
  } else {
    // Can't happen while _rows counts the rows shown (at most the 40 read
    // above). If it ever did, the record no longer matches the list: forget
    // it, so the next update rebuilds instead of editing the wrong rows.
    _rows = 0;
  }
#endif
  _lazy_rows = uint8_t(_lazy_rows + add);
  _lazy_first_seq = seqs[f - add];
}
#endif

void GuiShell::updateChats() {
  if (_locked || !threadTab()) return;
  const MsgStore& s = _model->store();
  if (s.revision() == _shown_rev) return;
  if (_composing) {   // the draft isn't disturbed; the thread redraws on leaving
    _shown_rev = s.revision();
    return;
  }
  // A message that lands in the open conversation is read as it arrives.
  if (_thread >= 0) {
    const Thread* th = s.threadAt(_thread);
    if (th && th->unread) _model->threadOpened(_thread);
#ifdef GUI_OPT_INPLACE
    if (conversationInPlace()) {
      _shown_rev = s.revision();
      return;
    }
#endif
    // More than a few pixels above the bottom means reading history.
    if (readingHistory(_msg_list)) _keep_scroll = lv_obj_get_scroll_y(_msg_list);
  } else if (lv_obj_t* f = lv_group_get_focused(_group)) {
    // Keep the focused row focused across the redraw. Rows carry thread + 1,
    // so 0 (tabs, "+") means "not a row".
    if (const intptr_t ud = intptr_t(lv_obj_get_user_data(f))) _focus_thread = int(ud - 1);
  }
  _shown_rev = s.revision();
  rebuild();
}

// ----------------------------------------------------------- bottom sheets

namespace {
const char* const kModeTitle[3] = {"All messages", "Mentions only", "Off"};
}  // namespace

// A bottom sheet over the conversation, as drawn (ObScreen ntSheet): a dim
// backdrop below the status bar, the sheet on bg3 with the Look's top
// corners, a title, and 38 px rows; the chosen row in signal on the wash
// with a ✓.
void GuiShell::openSheet(Sheet kind) {
  closeSheet();
  const Thread* th = _model->store().threadAt(_thread);
  if (!th) return;
  _sheet = kind;
  const NotifyMode mode = _model->threadMode(_thread);

  _sheet_obj = sheetBackdrop();
  lv_obj_add_event_cb(
      _sheet_obj,
      [](lv_event_t* e) {
        // A tap on the backdrop (not a row) closes it.
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
          static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->closeSheet(); });
        }
      },
      LV_EVENT_CLICKED, this);

  // Modern: the radius rounds the top corners; the sheet runs past the
  // screen's bottom by that much, so its bottom corners stay square.
  lv_obj_t* sheet = sheetPanel(_sheet_obj);

  char title[64], raw[64];
  snprintf(raw, sizeof raw, "%s%s", kind == Sheet::Notify ? "Notifications · " : "", th->name);
  displayText(raw, strlen(raw), title, sizeof title);
  lv_obj_t* tl = label(sheet, FontRole::Body, _t.ink, title);
  lv_obj_set_style_pad_left(tl, 12, 0);
  lv_obj_set_style_pad_top(tl, 10, 0);
  lv_obj_set_style_pad_bottom(tl, 6, 0);
  lv_obj_set_width(tl, LV_PCT(100));
  oneLine(tl, FontRole::Body);
  lv_obj_set_height(tl, lv_font_get_line_height(font(FontRole::Body)) + 16);

  // The design's "Only @<name> and replies" promised replies, which MeshCore
  // can't tell apart (owner pick a, 2026-10-16).
  const char* mention = "Only when you're @mentioned";
  // The Sound row's sub-line: the channel's own tune, or "Default (…)" naming the
  // Channel message tune it falls back to (mockup 5).
  char soundSub[offband::kMaxSlotName + 16] = "";
  if (kind == Sheet::Menu) {
    uint8_t stored = offband::kChannelTuneUnset;
    char nm[offband::kMaxSlotName + 1];
    if (_model->channelTune(_thread, &stored) && stored != offband::kChannelTuneUnset) {
      _model->tuneLabel(offband::decodeChannelTune(stored), nm, sizeof nm);
    } else {
      nm[0] = '\0';
    }
    if (nm[0]) {
      textf(soundSub, sizeof soundSub, "%s", nm);
    } else {
      _model->tuneLabel(_model->eventTune(offband::ToneEvent::ChannelMessage), nm, sizeof nm);
      textf(soundSub, sizeof soundSub, "Default (%s)", nm[0] ? nm : "Silent");
    }
  }
  if (kind == Sheet::Notify) {
    _sheet_count = 3;
  } else {
    // Epic R mockup 8: Write, Notifications, Channel key (a private channel
    // only: Public's and a hashtag's aren't secret), Leave channel.
    uint8_t key[kChannelKeyLen];
    bool priv = false;
    const bool held = _model->channelOf(_thread, key, &priv);
    _sheet_count = 0;
    _menu_rows[_sheet_count++] = MenuWrite;
    _menu_rows[_sheet_count++] = MenuNotify;
    // #2616 mockup 5: hidden when it would never play -- buzzer off, or the channel's
    // notifications Off (MyMesh then never calls notifyChannel()).
    if (held && _model->tunesOn() && _model->buzzerOn() && mode != NotifyMode::Off) {
      _menu_rows[_sheet_count++] = MenuSound;
    }
    if (held && priv) _menu_rows[_sheet_count++] = MenuKey;
    // #1896: Public can't be left (owner, 2026-10-28); the radio refuses it too.
    const bool is_public = held && memcmp(key, offband::kPublicChannelKey, kChannelKeyLen) == 0;
    if (held && !is_public) _menu_rows[_sheet_count++] = MenuLeave;
  }
  for (uint8_t i = 0; i < _sheet_count; i++) {
    const bool chosen = kind == Sheet::Notify && i == uint8_t(mode);
    lv_obj_t* row = box(sheet, LV_PCT(100), landscape() ? 30 : 38);   // ObScreen landscape: 30 px, no sub-line
    lv_obj_set_style_pad_hor(row, 12, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 9, 0);
    if (chosen) {
      lv_obj_set_style_bg_opa(row, lv_opa_t(_t.wash >> 24), 0);
      lv_obj_set_style_bg_color(row, c(_t.wash), 0);
    }
    const uint32_t ink = chosen ? _t.sig : _t.ink;
    const char* name;
    const char* sub;
    if (kind == Sheet::Notify) {
      bellIcon(row, NotifyMode(i), ink);
      name = kModeTitle[i];
      sub = i == 0 ? "Alert on every message" : i == 1 ? mention : "Unread count only, no alert";
    } else {
      switch (_menu_rows[i]) {
        case MenuWrite: name = "Write message"; sub = "Open the keyboard"; break;
        case MenuNotify: name = "Notifications"; sub = kModeTitle[uint8_t(mode)]; break;
        case MenuSound: name = "Sound"; sub = soundSub; break;
        case MenuKey: name = "Channel key"; sub = "Show it to share"; break;
        default: name = "Leave channel"; sub = "Remove it from this radio"; break;
      }
    }
    const bool leave_row = kind == Sheet::Menu && _menu_rows[i] == MenuLeave;
    lv_obj_t* col = box(row, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_t* nl = label(col, FontRole::Body, leave_row ? _t.bad : ink, name);   // mockup 8: Leave in red
    lv_obj_set_width(nl, LV_PCT(100));
    oneLine(nl, FontRole::Body);
    if (_lay.hints) {
      lv_obj_t* sl = label(col, FontRole::Label, _t.dim);
      userText(sl, sub);
      lv_obj_set_width(sl, LV_PCT(100));
      oneLine(sl, FontRole::Label);
    }
    if (chosen) label(row, FontRole::Body, _t.sig, "✓");

    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(row, reinterpret_cast<void*>(intptr_t(i)));
    lv_obj_add_event_cb(
        row,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_sheet_hot = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target(e))));
          self->later([](GuiShell* g) { g->sheetPick(g->_sheet_hot); });
        },
        LV_EVENT_CLICKED, this);
    _sheet_rows[i] = row;
  }
  sheetHot(kind == Sheet::Notify ? int(mode) : 0);
}

// The one-time zone prompt (Epic L, mockup 5, owner pick 5a): two buttons,
// Not now first. It counts as shown once it opens, so a tap on the backdrop
// or Back is a Not now too.
bool GuiShell::offerZone(int zone) {
  if (_locked || _composing || _login || _set_text || _sheet != Sheet::None || _ss != SetSheet::None) return false;
  _sheet = Sheet::Zone;
  _sheet_zone = zone;
  _model->guiPrefs().zone_asked = 1;
  _model->prefsChanged();

  _sheet_obj = sheetBackdrop();
  lv_obj_add_event_cb(
      _sheet_obj,
      [](lv_event_t* e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
          static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->closeSheet(); });
        }
      },
      LV_EVENT_CLICKED, this);
  lv_obj_t* sheet = sheetPanel(_sheet_obj);

  const char* name = offband::tz::zone(zone).name;
  char t[48], src[48], sub[160];
  textf(t, sizeof t, "Use %s time?", name);
  zoneSource(zone, _model->gpsLiveFix(), src, sizeof src);
  textf(sub, sizeof sub, "%s The clock shows UTC until a zone is set. You can change it in Display.", src);
  lv_obj_t* tl = label(sheet, FontRole::Body, _t.ink, t);
  lv_obj_set_style_pad_left(tl, 12, 0);
  lv_obj_set_style_pad_top(tl, 10, 0);
  lv_obj_t* sl = label(sheet, FontRole::Label, _t.dim, sub);
  lv_obj_set_width(sl, LV_PCT(100));
  lv_label_set_long_mode(sl, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_pad_hor(sl, 12, 0);
  lv_obj_set_style_pad_bottom(sl, 6, 0);

  lv_obj_t* br = box(sheet, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_hor(br, 12, 0);
  lv_obj_set_style_pad_top(br, 6, 0);
  lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(br, 6, 0);
  textf(t, sizeof t, "Use %s", name);
  for (uint8_t i = 0; i < 2; i++) {
    const bool pri = i == 1;
    lv_obj_t* b = box(br, 0, 32);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_style_radius(b, _look.radius, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, c(pri ? _t.sig : _t.line), 0);
    if (pri) {
      lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(b, c(_t.sig), 0);
    }
    lv_obj_t* bl = label(b, FontRole::Body, pri ? _t.sigInk : _t.ink, pri ? t : "Not now");
    lv_obj_center(bl);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(b, reinterpret_cast<void*>(intptr_t(i)));
    lv_obj_add_event_cb(
        b,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_sheet_hot = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target(e))));
          self->later([](GuiShell* g) { g->sheetPick(g->_sheet_hot); });
        },
        LV_EVENT_CLICKED, this);
    _sheet_rows[i] = b;
  }
  _sheet_count = 2;
  sheetHot(0);
  // Written now, not when idle: an RST soon after must not bring it back.
  _model->savePrefsNow();
  mesh_log_line(MLOG_BOOT, "[gui] zone prompt: %s\n", name);
  return true;
}

// A request's sheet (Epic Z mockup 6): its name, key and count, then Accept and Decline,
// stacked a full row each so a slip doesn't land on Decline. Focus starts on Accept.
// Back closes it and changes nothing.
void GuiShell::openRequestSheet(size_t i) {
  if (_locked || _composing || i >= _nreq) return;
  closeSheet();
  _sheet = Sheet::Request;
  _req_open = _reqs[i];
  _sheet_obj = sheetBackdrop();
  lv_obj_add_event_cb(
      _sheet_obj,
      [](lv_event_t* e) {
        if (lv_event_get_target(e) == lv_event_get_current_target(e)) {
          static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->closeSheet(); });
        }
      },
      LV_EVENT_CLICKED, this);
  lv_obj_t* sheet = sheetPanel(_sheet_obj);

  char t[64], kl[24], wl[32];
  introRequestTitle(_req_open.name, t, sizeof t);
  introKeyLine(_req_open.key, kl, sizeof kl);
  introWaitingLine(_req_open.held, wl, sizeof wl);
  lv_obj_t* tl = label(sheet, FontRole::Body, _t.ink);
  userText(tl, t);
  lv_obj_set_width(tl, LV_PCT(100));
  lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_pad_hor(tl, 12, 0);
  lv_obj_set_style_pad_top(tl, 10, 0);
  lv_obj_t* kk = label(sheet, FontRole::Meta, _t.flat ? _t.ink : _t.dim, kl);
  lv_obj_set_style_pad_hor(kk, 12, 0);
  lv_obj_t* ww = label(sheet, FontRole::Label, _t.flat ? _t.ink : _t.ink2, wl);
  lv_obj_set_style_pad_hor(ww, 12, 0);
  // Accept refused by a full contact list: said here, and the request stays.
  _req_note = label(sheet, FontRole::Label, _t.flat ? _t.ink : _t.bad, "Contact list is full");
  lv_obj_set_style_pad_hor(_req_note, 12, 0);
  lv_obj_add_flag(_req_note, LV_OBJ_FLAG_HIDDEN);

  lv_obj_t* br = box(sheet, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_hor(br, 12, 0);
  lv_obj_set_style_pad_top(br, 6, 0);
  lv_obj_set_flex_flow(br, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(br, 6, 0);
  for (uint8_t k = 0; k < 2; k++) {
    const bool accept = k == 0;
    lv_obj_t* b = box(br, LV_PCT(100), 34);
    lv_obj_set_style_radius(b, _look.radius, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, c(accept ? _t.sig : _t.flat ? _t.ink : _t.bad), 0);
    if (accept) {
      lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(b, c(_t.sig), 0);
    }
    lv_obj_t* bl = label(b, FontRole::Body, accept ? _t.sigInk : _t.flat ? _t.ink : _t.bad, accept ? "Accept" : "Decline");
    lv_obj_center(bl);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(b, reinterpret_cast<void*>(intptr_t(k)));
    lv_obj_add_event_cb(
        b,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_sheet_hot = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target(e))));
          self->later([](GuiShell* g) { g->sheetPick(g->_sheet_hot); });
        },
        LV_EVENT_CLICKED, this);
    _sheet_rows[k] = b;
  }
  _sheet_count = 2;
  sheetHot(0);
}

void GuiShell::closeSheet() {
  if (!_sheet_obj) return;
  lv_obj_del(_sheet_obj);
  _sheet_obj = nullptr;
  _req_note = nullptr;
  for (auto& r : _sheet_rows) r = nullptr;
  _sheet = Sheet::None;
}

// The button cursor: a signal outline on the row it rests on.
void GuiShell::sheetHot(int i) {
  for (uint8_t k = 0; k < _sheet_count; k++) {
    if (_sheet_rows[k]) lv_obj_set_style_outline_width(_sheet_rows[k], k == i ? 2 : 0, 0);
    if (_sheet_rows[k]) lv_obj_set_style_outline_pad(_sheet_rows[k], -2, 0);
    if (_sheet_rows[k]) lv_obj_set_style_outline_color(_sheet_rows[k], c(_t.sig), 0);
  }
  _sheet_hot = i;
}

void GuiShell::sheetPick(int i) {
  const Sheet kind = _sheet;
  if (kind == Sheet::Request) {
    uint8_t key[32];
    memcpy(key, _req_open.key, sizeof key);
    if (i == 0) {
      // Accept: the client's add. The held messages land in their thread, which opens.
      if (!_model->acceptIntro(key)) {
        if (_req_note) lv_obj_clear_flag(_req_note, LV_OBJ_FLAG_HIDDEN);
        return;   // the request stays; so does the sheet, saying why
      }
      closeSheet();
      _req_dirty = true;
      const int t = _model->openDm(key);
      if (t >= 0) {
        openThread(t);
      } else {
        rebuild();
      }
    } else {
      // Decline: the client's 0x22. Their radio is told "declined". No confirm, as there.
      closeSheet();
      _model->declineIntro(key);
      _req_dirty = true;
      rebuild();
    }
    return;
  }
  if (kind == Sheet::Notify) {
    _model->setThreadMode(_thread, NotifyMode(i));
    rebuild();   // closes the sheet; the header bell shows the new mode
  } else if (kind == Sheet::Leave) {
    closeSheet();
    if (i == 1) {   // Leave; 0 is Cancel
      _model->leaveChannel(_leave_thread);
      openThread(-1);   // back to Chats, where the channel no longer is
    }
  } else if (kind == Sheet::Menu && i < _sheet_count && _menu_rows[i] == MenuKey) {
    closeSheet();
    showChannelKey();
  } else if (kind == Sheet::Menu && i < _sheet_count && _menu_rows[i] == MenuSound) {
    const Thread* th = _model->store().threadAt(_thread);
    char raw[64];
    snprintf(raw, sizeof raw, "%s · sound", th ? th->name : "Channel");
    displayText(raw, strlen(raw), _ss_tune_title, sizeof _ss_tune_title);
    closeSheet();
    openTuneSheet(TuneFor::Channel, 0, _thread);
  } else if (kind == Sheet::Menu && i < _sheet_count && _menu_rows[i] == MenuLeave) {
    closeSheet();
    openLeaveSheet();
  } else if (kind == Sheet::Menu) {
    if (i == 0) openCompose(_thread);   // rebuild closes the sheet
    else openSheet(Sheet::Notify);
  } else if (kind == Sheet::Zone) {
    if (i == 1) {
      _model->setZone(_sheet_zone);
      _model->savePrefsNow();   // as the prompt's flag: kept through an RST
      mesh_log_line(MLOG_BOOT, "[gui] zone set from the prompt: %s\n", offband::tz::zone(_sheet_zone).name);
    }
    rebuild();   // closes the sheet; the clocks redraw in the zone
  }
}

// ------------------------------------------------------------------ Nodes

namespace {

const char* const kChipLabel[5] = {"All", "Chat", "Rpt", "Room", "Sens"};

// The type a node kind draws as, or NodeTypeCount for one with no type tile
// icon (Other draws "?").
uint8_t kindType(NodeKind k) {
  switch (k) {
    case NodeKind::Chat: return NodeCompanion;
    case NodeKind::Repeater: return NodeRepeater;
    case NodeKind::Room: return NodeRoom;
    case NodeKind::Sensor: return NodeSensor;
    default: return NodeTypeCount;
  }
}

uint32_t kindTint(const ThemeTokens& t, NodeKind k) {
  switch (k) {
    case NodeKind::Chat: return t.nodeType[NodeCompanion];
    case NodeKind::Repeater: return t.nodeType[NodeRepeater];
    case NodeKind::Room: return t.nodeType[NodeRoom];
    case NodeKind::Sensor: return t.nodeType[NodeSensor];
    default: return t.dim;
  }
}

// The row's four signal bars (ObScreen: 11x9, heights 3/6/9/12 of 12).
void rowBars(lv_obj_t* parent, lv_obj_t** out) {
  lv_obj_t* bars = box(parent, 11, 9);
  lv_obj_set_flex_flow(bars, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(bars, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_column(bars, 1, 0);
  static const int16_t kH[4] = {2, 4, 7, 9};
  for (int i = 0; i < 4; i++) {
    out[i] = box(bars, 2, kH[i]);
    lv_obj_set_style_bg_opa(out[i], LV_OPA_COVER, 0);
  }
}

// Bars by margin over the radio's demodulation floor, as the status bar.
// updateNodes calls this every second: a bar is touched only when its color
// changes, or e-paper refreshes every second (LvRestyle.h).
void colorBars(lv_obj_t** bar, bool known, float snr, uint8_t sf, const ThemeTokens& t) {
  const uint8_t n = known ? signalBars(snr, sf) : 0;
  const SignalRole role = signalRole(n);
  const uint32_t lit = role == SignalRole::Ok ? t.ok : role == SignalRole::Warn ? t.warn : t.bad;
  for (int i = 0; i < 4; i++) setBgColorIfNew(bar[i], c(i < n ? lit : t.line));
}

}  // namespace

// One node row (ObScreen nodes): 38 px, the type tile, name and "2 hops ·
// 4m", the unread badge, bars and SNR, a chevron. Children, in order: tile,
// text (name, sub), [badge], bars, SNR, chevron; updateNodes relies on it.
// A node's type tile (Nodes list, radar sheet): typeTile[type] at
// typeTileOpa behind the type's icon, the color image where the theme draws
// them (Epic Look #2623). The older themes keep the bright type color at 14%;
// Tinted is the category fill at 45% (owner's choice 4). Flat themes outline
// the tile in the tint and draw the one-color glyph, as before.
lv_obj_t* GuiShell::typeTile(lv_obj_t* parent, NodeKind kind) {
  const uint32_t tint = kindTint(_t, kind);
  const uint8_t type = kindType(kind);
  lv_obj_t* tile = box(parent, 22, 22);
  lv_obj_set_style_radius(tile, kind == NodeKind::Chat && _look.pill_chips ? LV_RADIUS_CIRCLE
                                : _look.pill_chips                         ? 6
                                                                           : 0,
                          0);
  if (_t.flat) {
    lv_obj_set_style_border_width(tile, 1, 0);
    lv_obj_set_style_border_color(tile, c(tint), 0);
  } else {
    lv_obj_set_style_bg_opa(tile, _t.typeTileOpa, 0);
    lv_obj_set_style_bg_color(tile, c(type < NodeTypeCount ? _t.typeTile[type] : tint), 0);
  }
  lv_obj_t* ic = type < NodeTypeCount
                     ? iconView(tile, _t, kNodeTypeIcon[type], IconSmall, FontRole::BodySmall, tint, !_t.flat)
                                      : label(tile, FontRole::BodySmall, tint, "?");
  lv_obj_center(ic);
  return tile;
}

lv_obj_t* GuiShell::nodeRow(lv_obj_t* list, const NodeRow& r) {
  char buf[32];
  lv_obj_t* row = box(list, LV_PCT(100), 38);
  lv_obj_set_style_pad_hor(row, 8, 0);
  lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(row, 1, 0);
  lv_obj_set_style_border_color(row, c(_t.line2), 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 6, 0);

  typeTile(row, r.kind);

  lv_obj_t* tx = box(row, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(tx, 1);
  lv_obj_set_flex_flow(tx, LV_FLEX_FLOW_COLUMN);
  lv_obj_t* nm = label(tx, FontRole::Body, _t.ink);
  userText(nm, r.name);
  lv_obj_set_width(nm, LV_PCT(100));
  oneLine(nm, FontRole::Body);
  rowSub(r, buf, sizeof buf);
  lv_obj_t* sub = label(tx, FontRole::Meta, _t.dim, buf);
  lv_obj_set_width(sub, LV_PCT(100));
  oneLine(sub, FontRole::Meta);

  if (r.unread) {
    lv_obj_t* badge = box(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(badge, c(_t.sig), 0);
    lv_obj_set_style_radius(badge, _look.pill_chips ? 8 : 0, 0);
    lv_obj_set_style_pad_hor(badge, 5, 0);
    badgeText(r.unread, buf, sizeof buf);
    label(badge, FontRole::Meta, _t.sigInk, buf);
  }
  lv_obj_t* bars[4];
  rowBars(row, bars);
  colorBars(bars, r.snr_known, r.snr_db, _model->radioSf(), _t);
  if (r.snr_known) rowSnr(r.snr_db, buf, sizeof buf);
  else buf[0] = '\0';
  label(row, FontRole::Meta, _t.ink2, buf);
  lv_obj_t* chev = box(row, 6, 12);
  static const lv_point_t kNext[] = {{1, 1}, {5, 6}, {1, 11}};
  line(chev, kNext, 3, _t.dim);
  return row;
}

void GuiShell::buildNodes(lv_obj_t* content) {
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  size_t total = 0;
  const NodeRow* rows = _model->nodeRows(&total);
  const bool filtered = _node_filter != TypeFilter::All || _node_unread;
  if (_node_cap > kNodeRowsShown) _node_cap = kNodeRowsShown;
  _node_shown = nodeOrder(rows, total, _node_filter, _node_unread, "", _node_order, _node_cap);
  size_t matches = 0;
  for (size_t i = 0; i < total; i++) matches += passesFilter(rows[i], _node_filter, _node_unread);

  // Header: title, count, and the search pill (search itself is E3).
  lv_obj_t* h = box(content, LV_PCT(100), 32);
  lv_obj_set_style_pad_left(h, 8, 0);
  lv_obj_set_style_pad_right(h, 6, 0);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_set_style_border_color(h, c(_t.line), 0);
  lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(h, 6, 0);
  label(h, FontRole::Title, _t.ink, "Nodes");
  char count[24];
  nodeCount(matches, total, filtered, count, sizeof count);
  _node_count = label(h, FontRole::Meta, _t.dim, count);
  lv_obj_t* grow = box(h, 1, 1);
  lv_obj_set_flex_grow(grow, 1);
  lv_obj_t* search = box(h, 86, 26);
  lv_obj_set_style_border_width(search, 1, 0);
  lv_obj_set_style_border_color(search, c(_t.line), 0);
  lv_obj_set_style_radius(search, _look.pill_chips ? 13 : 0, 0);
  lv_obj_set_style_pad_hor(search, 7, 0);
  lv_obj_set_flex_flow(search, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(search, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(search, 5, 0);
  label(search, FontRole::BodySmall, _t.dim, "\xF0\x9F\x94\x8D");   // 🔍
  label(search, FontRole::BodySmall, _t.dim, "Search");
  focusable(search);
  // A touch opens the keyboard; a USR hold opens the letter wheel (spec:
  // "Button-only: … a letter wheel").
  lv_obj_add_event_cb(
      search,
      [](lv_event_t* e) {
        GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
        if (lv_event_get_param(e) == kByButton) self->later([](GuiShell* g) { g->openSearch(true); });
        else self->later([](GuiShell* g) { g->openSearch(false); });
      },
      LV_EVENT_CLICKED, this);

  // Chips: the five types, then Unread at the right.
  lv_obj_t* chips = box(content, LV_PCT(100), 30);
  lv_obj_set_style_pad_hor(chips, 6, 0);
  lv_obj_set_style_border_side(chips, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(chips, 1, 0);
  lv_obj_set_style_border_color(chips, c(_t.line2), 0);
  lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(chips, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(chips, 3, 0);
  const lv_coord_t chip_r = _look.pill_chips ? 10 : 0;
  for (uint8_t i = 0; i < 5; i++) {
    const bool on = uint8_t(_node_filter) == i;
    lv_obj_t* ch = box(chips, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(ch, 5, 0);
    lv_obj_set_style_pad_ver(ch, 3, 0);
    lv_obj_set_style_radius(ch, chip_r, 0);
    lv_obj_set_style_border_width(ch, 1, 0);
    lv_obj_set_style_border_color(ch, c(on ? _t.sig : _t.line), 0);
    if (on) {
      lv_obj_set_style_bg_opa(ch, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(ch, c(_t.sig), 0);
    }
    label(ch, FontRole::Label, on ? _t.sigInk : _t.ink2, kChipLabel[i]);
    lv_obj_set_user_data(ch, reinterpret_cast<void*>(uintptr_t(i)));
    focusable(ch);
    lv_obj_add_event_cb(
        ch,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_node_filter = TypeFilter(uintptr_t(lv_obj_get_user_data(lv_event_get_current_target(e))));
          self->_node_cap = kNodeBatch;
          self->later([](GuiShell* g) { g->rebuild(); });
        },
        LV_EVENT_CLICKED, this);
  }
  lv_obj_t* spacer = box(chips, 1, 1);
  lv_obj_set_flex_grow(spacer, 1);
  lv_obj_t* un = box(chips, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_hor(un, 5, 0);
  lv_obj_set_style_pad_ver(un, 3, 0);
  lv_obj_set_style_radius(un, chip_r, 0);
  lv_obj_set_style_border_width(un, 1, 0);
  lv_obj_set_style_border_color(un, c(_node_unread ? _t.sig : _t.line), 0);
  lv_obj_set_flex_flow(un, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(un, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(un, 4, 0);
  lv_obj_t* dot = box(un, 6, 6);
  lv_obj_set_style_radius(dot, _look.pill_chips ? LV_RADIUS_CIRCLE : 0, 0);
  lv_obj_set_style_border_width(dot, 1, 0);
  lv_obj_set_style_border_color(dot, c(_t.sig), 0);
  if (_node_unread) {
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(dot, c(_t.sig), 0);
  }
  label(un, FontRole::Label, _node_unread ? _t.sig : _t.ink2, "Unread");
  focusable(un);
  lv_obj_add_event_cb(
      un,
      [](lv_event_t* e) {
        // Unread on shows companions with unread DMs (Chat); off resets both.
        GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
        self->_node_unread = !self->_node_unread;
        self->_node_filter = self->_node_unread ? TypeFilter::Chat : TypeFilter::All;
        self->_node_cap = kNodeBatch;
        self->later([](GuiShell* g) { g->rebuild(); });
      },
      LV_EVENT_CLICKED, this);

  // The rows.
  lv_obj_t* list = box(content, LV_PCT(100), 0);
  lv_obj_set_flex_grow(list, 1);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  if (_node_shown == 0) {
    if (_node_unread) {
      lv_obj_t* f = label(list, FontRole::BodySmall, _t.dim, "No unread DMs · Clear");
      lv_obj_set_width(f, LV_PCT(100));
      lv_obj_set_style_text_align(f, LV_TEXT_ALIGN_CENTER, 0);
      lv_obj_set_style_pad_top(f, 8, 0);
    } else {
      emptyState(list, _t, EmptyIcon::Bubbles, emptyTitle(_node_filter),
                 "Nodes appear as their adverts are heard. Send an advert from Home so others find you.", nullptr);
    }
  } else {
    makeScrollable(list);
    // Near the end of what's built, build the next batch.
    lv_obj_add_event_cb(
        list,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          if (lv_obj_get_scroll_bottom(lv_event_get_target(e)) < 60) {
            self->later([](GuiShell* g) { g->appendNodeRows(); });
          }
        },
        LV_EVENT_SCROLL_END, this);
  }
  _node_list = list;
  for (size_t i = 0; i < _node_shown; i++) {
    const NodeRow& r = rows[_node_order[i]];
    lv_obj_t* row = nodeRow(list, r);
    lv_obj_set_user_data(row, reinterpret_cast<void*>(uintptr_t(i + 1)));
    focusable(row);
    rowOpens(row, i, r.key);
    _node_row_obj[i] = row;
    if (_focus_key_set && r.key && memcmp(r.key, _focus_key, 6) == 0) _focus_row = row;
  }

  // The unread view says what it shows, with Clear (as drawn).
  if (_node_unread && _node_shown) {
    lv_obj_t* f = label(list, FontRole::BodySmall, _t.dim, "Only companions with unread DMs · Clear");
    lv_obj_set_width(f, LV_PCT(100));
    lv_obj_set_style_text_align(f, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_ver(f, 8, 0);
  }
  if (_node_unread) {   // Clear: the footer's tap target, also in the focus order
    lv_obj_t* clear = lv_obj_get_child(list, -1);
    lv_obj_add_flag(clear, LV_OBJ_FLAG_CLICKABLE);
    focusable(clear);
    _node_clear = clear;
    lv_obj_add_event_cb(
        clear,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_node_unread = false;
          self->_node_filter = TypeFilter::All;
          self->later([](GuiShell* g) { g->rebuild(); });
        },
        LV_EVENT_CLICKED, this);
  }
}

void GuiShell::updateNodes(uint32_t now_ms) {
  // Search: its results redraw once typing pauses (querySoon), not on the
  // list's timer.
  if (_searching && !_detail) {
    if (_search_due && int32_t(now_ms - _search_due) >= 0) {
      _search_due = 0;
      refreshSearch();
    }
    return;
  }
  if (_locked || _composing || _tab != Tab::Nodes || _sheet != Sheet::None || _detail) return;
  if (int32_t(now_ms - _node_refresh_at) < 0) return;
  _node_refresh_at = now_ms + 1000;

  size_t total = 0;
  const NodeRow* rows = _model->nodeRows(&total);
  uint16_t order[kNodeRowsShown];
  const size_t shown = nodeOrder(rows, total, _node_filter, _node_unread, "", order, _node_cap);
  bool same = shown == _node_shown;
  for (size_t i = 0; same && i < shown; i++) same = order[i] == _node_order[i];
  for (size_t i = 0; same && i < shown; i++) {
    // A badge appearing or going changes the row's layout: rebuild for that.
    const bool has_badge = lv_obj_get_child_cnt(_node_row_obj[i]) == 6;
    same = has_badge == (rows[order[i]].unread != 0);
  }

  if (!same) {
    // The order moved (a node was heard): rebuild, but not more than every
    // 5 s, and keep the focused row.
    if (int32_t(now_ms - _node_rebuild_at) < 0) return;
    _node_rebuild_at = now_ms + 5000;
    lv_obj_t* f = lv_group_get_focused(_group);
    const uintptr_t ud = f ? uintptr_t(lv_obj_get_user_data(f)) : 0;
    _focus_key_set = false;
    if (ud && ud <= _node_shown && f == _node_row_obj[ud - 1] && rows[_node_order[ud - 1]].key) {
      memcpy(_focus_key, rows[_node_order[ud - 1]].key, 6);
      _focus_key_set = true;
    }
    rebuild();
    return;
  }

  // Same rows: refresh the second line, bars and SNR in place.
  char buf[32];
  for (size_t i = 0; i < shown; i++) {
    const NodeRow& r = rows[order[i]];
    lv_obj_t* row = _node_row_obj[i];
    lv_obj_t* tx = lv_obj_get_child(row, 1);
    rowSub(r, buf, sizeof buf);
    lv_obj_t* sub = lv_obj_get_child(tx, 1);
    if (strcmp(lv_label_get_text(sub), buf) != 0) lv_label_set_text(sub, buf);
    const uint32_t base = r.unread ? 3 : 2;   // tile, text, [badge], bars, snr, chevron
    lv_obj_t* barbox = lv_obj_get_child(row, base);
    lv_obj_t* bars[4];
    for (int b = 0; b < 4; b++) bars[b] = lv_obj_get_child(barbox, b);
    colorBars(bars, r.snr_known, r.snr_db, _model->radioSf(), _t);
    if (r.snr_known) rowSnr(r.snr_db, buf, sizeof buf);
    else buf[0] = '\0';
    lv_obj_t* snr = lv_obj_get_child(row, base + 1);
    if (strcmp(lv_label_get_text(snr), buf) != 0) lv_label_set_text(snr, buf);
  }
}

// ---------------------------------------------------------- Nodes search

void GuiShell::openSearch(bool wheel) {
  if (_hw_kb) wheel = false;   // a hardware keyboard types the query: no letter wheel
  _searching = true;
  _search_wheel = wheel;
  _search_kb = !wheel;
  mesh_log_line(MLOG_BOOT, "[gui] search open: %s\n", wheel ? "wheel (button)" : "keyboard (touch)");
  _query.start(64);   // room for a whole public key in hex
  _search_rows = _model->nodeRows(&_search_total);   // once per search, not per key
  _search_due = 0;
  _wheel.reset();
  _page.select(KeyPage::Letters);
  _shift = ShiftState();   // no capitals of its own: matching ignores case
  _hot = -1;
  rebuild();
}

// The next batch of rows, added to the built list. The focus order stays
// rows-then-footer-then-tabs: the footer and tabs leave the group and
// rejoin after the new rows. If the order moved meanwhile, it rebuilds.
void GuiShell::appendNodeRows() {
  if (!_node_list || _tab != Tab::Nodes || _searching || _node_shown >= kNodeRowsShown) return;
  size_t total = 0;
  const NodeRow* rows = _model->nodeRows(&total);
  const size_t cap = _node_cap + kNodeBatch < kNodeRowsShown ? _node_cap + kNodeBatch : kNodeRowsShown;
  uint16_t order[kNodeRowsShown];
  const size_t n = nodeOrder(rows, total, _node_filter, _node_unread, "", order, cap);
  if (n <= _node_shown) return;   // nothing more to show
  for (size_t i = 0; i < _node_shown; i++) {
    if (order[i] != _node_order[i]) {
      _node_cap = cap;
      rebuild();
      return;
    }
  }
  if (_node_clear) lv_group_remove_obj(_node_clear);
  for (lv_obj_t* t : _tab_obj) {
    if (t) lv_group_remove_obj(t);
  }
  for (size_t i = _node_shown; i < n; i++) {
    lv_obj_t* row = nodeRow(_node_list, rows[order[i]]);
    if (_node_clear) lv_obj_move_to_index(row, lv_obj_get_index(_node_clear));
    lv_obj_set_user_data(row, reinterpret_cast<void*>(uintptr_t(i + 1)));
    focusable(row);
    rowOpens(row, i, rows[order[i]].key);
    _node_row_obj[i] = row;
    _node_order[i] = order[i];
  }
  if (_node_clear) lv_group_add_obj(_group, _node_clear);
  for (lv_obj_t* t : _tab_obj) {
    if (t) lv_group_add_obj(_group, t);
  }
  _node_shown = n;
  _node_cap = cap;
}

void GuiShell::closeSearch() {
  _node_cap = kNodeBatch;
  _searching = _search_kb = _search_wheel = false;
  rebuild();
}

// ObScreen nodesfind: the field takes the header row (signal border on the
// wash, caret, ×), the match line under it, results, and the keyboard or
// the wheel pinned at the bottom.
void GuiShell::buildSearch(lv_obj_t* scr) {
  lv_obj_t* h = box(scr, _lay.content_w, 32);
  lv_obj_set_pos(h, 0, kStatusH);
  lv_obj_set_style_pad_hor(h, 8, 0);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_set_style_border_color(h, c(_t.line), 0);
  lv_obj_t* field = box(h, LV_PCT(100), 26);
  lv_obj_center(field);
  lv_obj_set_style_border_width(field, 1, 0);
  lv_obj_set_style_border_color(field, c(_t.sig), 0);
  lv_obj_set_style_bg_opa(field, lv_opa_t(_t.wash >> 24), 0);
  lv_obj_set_style_bg_color(field, c(_t.wash), 0);
  lv_obj_set_style_radius(field, _look.pill_chips ? 13 : 0, 0);
  lv_obj_set_style_pad_hor(field, 7, 0);
  lv_obj_set_flex_flow(field, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(field, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(field, 5, 0);
  label(field, FontRole::BodySmall, _t.dim, "\xF0\x9F\x94\x8D");   // 🔍
  _query_label = label(field, FontRole::Body, _t.ink);
  lv_obj_t* caret = box(field, 1, 12);
  lv_obj_set_style_bg_opa(caret, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(caret, c(_t.sig), 0);
  lv_obj_t* grow = box(field, 1, 1);
  lv_obj_set_flex_grow(grow, 1);
  // ×: leaves search. Drawn as two short lines (no × in the mono font here).
  lv_obj_t* x = box(field, 10, 10);
  static const lv_point_t kX1[] = {{1, 1}, {9, 9}};
  static const lv_point_t kX2[] = {{9, 1}, {1, 9}};
  line(x, kX1, 2, _t.dim);
  line(x, kX2, 2, _t.dim);
  lv_obj_add_flag(x, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(x, 10);
  lv_obj_add_event_cb(
      x, [](lv_event_t* e) { static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->closeSearch(); }); },
      LV_EVENT_CLICKED, this);
  // With the keyboard away, a tap on the field brings it back.
  if (!_search_kb) {
    lv_obj_add_flag(field, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        field,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_search_kb = true;
          self->_search_wheel = false;
          self->later([](GuiShell* g) { g->rebuild(); });
        },
        LV_EVENT_CLICKED, this);
  }

  // Class B (mockup 6): the wheel runs across the top, under the field, and
  // the matches list below it.
  const bool wheel_top = landscape() && _search_wheel;
  const int16_t below = int16_t(kStatusH + 32 + (wheel_top ? kWheelH : 0));
  _match_label = label(scr, FontRole::Label, _t.dim);
  lv_obj_set_pos(_match_label, 8, below + 4);

  const int16_t top = int16_t(below + 18);
  const int16_t bottom = _search_kb ? int16_t(kbTop() - 2) : (_search_wheel && !wheel_top) ? int16_t(_lay.h - kWheelH) : _lay.h;
  _search_list = box(scr, _lay.content_w, bottom - top);
  lv_obj_set_pos(_search_list, 0, top);
  lv_obj_set_flex_flow(_search_list, LV_FLEX_FLOW_COLUMN);
  makeScrollable(_search_list);

  if (_search_kb) buildKeyboard(scr);
  if (_search_wheel) buildWheel(scr);
  refreshSearch();
}

void GuiShell::querySoon() {
  if (_query_label) userText(_query_label, _query.text());
  _search_due = lv_tick_get() + 250;
  if (_search_due == 0) _search_due = 1;
}

// The query, the match line and the results.
void GuiShell::refreshSearch() {
  if (!_query_label || !_search_list) return;
  SlowStep slow("search results", int(_query.length()));
  userText(_query_label, _query.text());
  const size_t total = _search_total;
  const NodeRow* rows = _search_rows;
  size_t matches = 0;
  for (size_t i = 0; i < total; i++) {
    matches += passesFilter(rows[i], _node_filter, _node_unread) && searchMatches(rows[i], _query.text());
  }
  char line_text[48];
  matchLine(matches, _node_filter, line_text, sizeof line_text);
  for (char* p = line_text; *p; p++) {   // caps, as drawn (9 px, +0.1em)
    if (*p >= 'a' && *p <= 'z') *p = char(*p - 'a' + 'A');
  }
  lv_label_set_text(_match_label, line_text);

  lv_obj_clean(_search_list);
  // While typing only what fits above the keyboard or wheel is built (about
  // 3 rows); all of them once Done puts it away.
  const size_t cap = (_search_kb || _search_wheel) ? 6 : kNodeRowsShown;
  _node_shown = nodeOrder(rows, total, _node_filter, _node_unread, _query.text(), _node_order, cap);
  mesh_log_line(MLOG_BOOT, "[gui] search \"%s\": %u matches\n", _query.text(), unsigned(matches));
  if (matches == 0 && _query.length()) {
    char none[112];
    textf(none, sizeof none, "No node name contains \"%s\", and no key starts with it.", _query.text());
    lv_obj_t* l = label(_search_list, FontRole::BodySmall, _t.dim);
    userText(l, none);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(l, 16, 0);
    return;
  }
  // With the keyboard or the wheel up, the buttons type; the rows join the
  // focus order only once Done has put them away.
  const bool rows_focusable = !_search_kb && !_search_wheel;
  for (size_t i = 0; i < _node_shown; i++) {
    lv_obj_t* row = nodeRow(_search_list, rows[_node_order[i]]);
    lv_obj_set_user_data(row, reinterpret_cast<void*>(uintptr_t(i + 1)));
    if (rows_focusable) focusable(row);
    rowOpens(row, i, rows[_node_order[i]].key);
  }
}

// The wheel strip (mockup 1): the current entry boxed in the middle, three
// either side, and the hint. With scr null it redraws the existing strip.
void GuiShell::buildWheel(lv_obj_t* scr) {
  if (scr) {
    const bool top = landscape();   // class B: under the field (mockup 6)
    _wheel_strip = box(scr, _lay.content_w, kWheelH);
    lv_obj_set_pos(_wheel_strip, 0, top ? kStatusH + 32 : _lay.h - kWheelH);
    lv_obj_set_style_bg_opa(_wheel_strip, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(_wheel_strip, c(_t.bg2), 0);
    lv_obj_set_style_border_side(_wheel_strip, top ? LV_BORDER_SIDE_BOTTOM : LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(_wheel_strip, 1, 0);
    lv_obj_set_style_border_color(_wheel_strip, c(_t.line), 0);
    // A touch on the wheel switches to the keyboard.
    lv_obj_add_flag(_wheel_strip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        _wheel_strip,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_search_wheel = false;
          self->_search_kb = true;
          self->later([](GuiShell* g) { g->rebuild(); });
        },
        LV_EVENT_CLICKED, this);
  }
  if (!_wheel_strip) return;
  lv_obj_clean(_wheel_strip);
  lv_obj_t* row = box(_wheel_strip, _lay.content_w, 46);
  lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 4);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 4, 0);
  for (int off = -3; off <= 3; off++) {
    const char* l = _wheel.labelAt(off);
    const bool control = strlen(l) > 1 && strcmp(l, "⌫") != 0;   // "space", "Done"
    if (off == 0) {
      lv_obj_t* cur = box(row, LV_SIZE_CONTENT, 42);
      lv_obj_set_style_min_width(cur, 36, 0);
      lv_obj_set_style_pad_hor(cur, 4, 0);
      lv_obj_set_style_border_width(cur, 1, 0);
      lv_obj_set_style_border_color(cur, c(_t.sig), 0);
      lv_obj_set_style_bg_opa(cur, lv_opa_t(_t.wash >> 24), 0);
      lv_obj_set_style_bg_color(cur, c(_t.wash), 0);
      lv_obj_set_style_radius(cur, 6, 0);
      lv_obj_center(label(cur, control ? FontRole::Body : FontRole::Title, _t.ink, l));
    } else {
      const bool near = off == -1 || off == 1;
      label(row, control ? FontRole::Label : near ? FontRole::Body : FontRole::BodySmall, near ? _t.ink2 : _t.dim, l);
    }
  }
  lv_obj_t* hint = label(_wheel_strip, FontRole::Label, _t.dim, "USR next · AUX back one · USR hold add · AUX hold done");
  lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -4);
}

// USR hold on the wheel: add the letter, delete one, or Done (keeps the
// results; the rows then take the buttons).
void GuiShell::wheelPick() {
  switch (_wheel.pick()) {
    case LetterWheel::Pick::Char: {
      const char ch = char(_wheel.ch() >= 'A' && _wheel.ch() <= 'Z' ? _wheel.ch() - 'A' + 'a' : _wheel.ch());
      _query.insert(&ch, 1);
      querySoon();
      break;
    }
    case LetterWheel::Pick::Backspace:
      _query.backspace();
      querySoon();
      break;
    case LetterWheel::Pick::Done:
      _search_wheel = false;
      rebuild();
      break;
  }
}

// ----------------------------------------------------------- Node detail

namespace {
void upcase(char* s) {
  for (; *s; s++) {
    if (*s >= 'a' && *s <= 'z') *s = char(*s - 'a' + 'A');
  }
}
}  // namespace

// A row opens its node's detail: by touch, or USR hold on the focused row.
void GuiShell::rowOpens(lv_obj_t* row, size_t i, const uint8_t* key) {
  if (!key || i >= kNodeRowsShown) return;
  memcpy(_row_keys[i], key, 32);
  lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(
      row,
      [](lv_event_t* e) {
        GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
        const uintptr_t ud = uintptr_t(lv_obj_get_user_data(lv_event_get_current_target(e)));
        if (ud == 0 || ud > kNodeRowsShown) return;
        memcpy(self->_detail_key, self->_row_keys[ud - 1], 32);
        self->later([](GuiShell* g) { g->openDetail(g->_detail_key); });
      },
      LV_EVENT_CLICKED, this);
}

void GuiShell::openDetail(const uint8_t* key) {
  if (key != _detail_key) memcpy(_detail_key, key, 32);
  _detail = true;
  _login = _login_sent = false;
  _act_focus = 0;
  _model->detailOpened(_detail_key);
  rebuild();
}

// Back to where the detail was opened from: the list, on its row, or search.
void GuiShell::closeDetail() {
  _detail = _login = _login_sent = false;
  memcpy(_focus_key, _detail_key, 6);
  _focus_key_set = true;
  rebuild();
}

void GuiShell::openLogin() {
  _login = true;
  _login_sent = false;
  _login_ok_at = 0;
  _login_pw.start(kPasswordLen - 1);
  // Remembered from the last good login on this device (owner pick a).
  if (const char* pw = _model->savedPassword(_detail_key)) _login_pw.insert(pw, strlen(pw));
  _page.select(KeyPage::Letters);
  _shift = ShiftState();   // passwords are typed as they are
  _hot = -1;
  rebuild();
}

void GuiShell::closeLogin() {
  _login = _login_sent = false;
  rebuild();
}

// ObScreen node detail, extended by mockups 2-6: back to Nodes, the kind
// line, name, key, the grid, the path (and a trace's SNRs), and the actions
// pinned at the bottom.
void GuiShell::buildDetail(lv_obj_t* content) {
  NodeDetail d;
  if (!_model->nodeDetail(_detail_key, &d)) {   // the contact went: back where it was opened from
    _detail = _login = false;
    if (_tab == Tab::Map) buildRadar(content);
    else buildNodes(content);
    return;
  }
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  _detail_kind = d.row.kind;

  lv_obj_t* h = box(content, LV_PCT(100), 28);
  lv_obj_set_style_pad_hor(h, 8, 0);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_set_style_border_color(h, c(_t.line), 0);
  lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(h, 6, 0);
  lv_obj_t* back = box(h, 10, 20);
  line(back, kChevron, 3, _t.sig);
  label(h, FontRole::BodySmall, _t.ink2, _tab == Tab::Map ? "Map" : "Nodes");   // where Back goes
  lv_obj_add_flag(h, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(
      h, [](lv_event_t* e) { static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->closeDetail(); }); },
      LV_EVENT_CLICKED, this);

  lv_obj_t* b = box(content, LV_PCT(100), 0);
  lv_obj_set_flex_grow(b, 1);
  lv_obj_set_style_pad_hor(b, 8, 0);
  // Tight enough that a repeater's six cells, the path and a trace's SNRs
  // fit the 150 px between header and buttons (bench #1534: the SNR line
  // sat below the edge).
  lv_obj_set_style_pad_ver(b, 3, 0);
  lv_obj_set_style_pad_row(b, 2, 0);
  lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
  // Clickable too, or a drag on its read-only lines finds nothing to scroll
  // (ScrollBody.h, #1671).
  lv_obj_add_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_scrollbar_mode(b, LV_SCROLLBAR_MODE_OFF);

  char buf[96];
  detailKind(d.row.kind, d.row.out_path_len, d.row.snr_known, d.row.snr_db, buf, sizeof buf);
  upcase(buf);
  label(b, FontRole::Label, _t.sig, buf);
  lv_obj_t* name = label(b, FontRole::Title, _t.ink);
  userText(name, d.row.name);
  lv_obj_set_width(name, LV_PCT(100));
  oneLine(name, FontRole::Title);
  keySummary(d.key, buf, sizeof buf);
  label(b, FontRole::Meta, _t.dim, buf);

  // The grid, three across: what was heard, and the status once a Ping
  // answers (dashes before).
  ActView ping;
  _model->nodeActState(NodeAct::Ping, &ping);
  const bool pinged = ping.state == ActView::Ok;
  Cell cells[6];
  const size_t n = detailCells(d.row, d.rssi, pinged ? ping.body : nullptr, pinged ? ping.len : 0,
                               pinged ? ping.rtt_ms : 0, cells, 6);
  lv_obj_t* grid = box(b, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_top(grid, 1, 0);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_border_side(grid, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT, 0);
  lv_obj_set_style_border_width(grid, 1, 0);
  lv_obj_set_style_border_color(grid, c(_t.line), 0);
  for (size_t i = 0; i < n; i++) {
    lv_obj_t* cell = box(grid, (_lay.content_w - 16 - 1) / 3, LV_SIZE_CONTENT);
    lv_obj_set_style_border_side(cell, LV_BORDER_SIDE_RIGHT | LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(cell, 1, 0);
    lv_obj_set_style_border_color(cell, c(_t.line), 0);
    lv_obj_set_style_pad_hor(cell, 5, 0);
    lv_obj_set_style_pad_ver(cell, 1, 0);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    upcase(cells[i].key);
    label(cell, FontRole::Label, _t.dim, cells[i].key);
    const bool dash = strcmp(cells[i].value, "—") == 0;
    label(cell, dash ? FontRole::Meta : FontRole::Data, dash ? _t.dim : _t.ink, cells[i].value);
  }

  if (d.path[0]) {
    lv_obj_t* p = label(b, FontRole::Meta, _t.ink2);
    userText(p, d.path);
    lv_obj_set_width(p, LV_PCT(100));
    lv_label_set_long_mode(p, LV_LABEL_LONG_WRAP);
  }
  ActView tr;
  _model->nodeActState(NodeAct::Trace, &tr);
  if (tr.state == ActView::Ok) {
    traceSnrLine(tr.body, tr.len, buf, sizeof buf);
    if (buf[0]) {
      lv_obj_t* snr = label(b, FontRole::Meta, _t.dim, buf);
      // The newest result shows even if the body runs past its height.
      lv_obj_update_layout(b);
      lv_obj_scroll_to_view(snr, LV_ANIM_OFF);
    }
    mesh_log_line(MLOG_BOOT, "[gui] trace line: \"%s\" (%u bytes)\n", buf, unsigned(tr.len));
  }

  // The actions (mockups 2-6): the primary across, the others under it.
  static const NodeAct kRpt[] = {NodeAct::Login, NodeAct::Trace, NodeAct::Ping};
  static const NodeAct kSens[] = {NodeAct::Ping, NodeAct::Trace};
  static const NodeAct kChat[] = {NodeAct::Count, NodeAct::Share, NodeAct::Trace};   // Count: DM
  const NodeAct* plan = kChat;
  _act_count = 3;
  if (d.row.kind == NodeKind::Repeater || d.row.kind == NodeKind::Room) plan = kRpt;
  else if (d.row.kind == NodeKind::Sensor) {
    plan = kSens;
    _act_count = 2;
  }
  lv_obj_t* acts = box(content, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_style_pad_hor(acts, 8, 0);
  lv_obj_set_style_pad_top(acts, 3, 0);
  lv_obj_set_style_pad_bottom(acts, 4, 0);
  lv_obj_set_style_pad_row(acts, 4, 0);
  // Class B (ObScreen landscape, mockup 7): one row, the primary twice as wide.
  const bool one_row = landscape();
  lv_obj_set_flex_flow(acts, one_row ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_column(acts, 4, 0);
  const int16_t btn_h = one_row ? 30 : 34;
  lv_obj_t* second = nullptr;
  for (uint8_t i = 0; i < _act_count; i++) {
    lv_obj_t* parent = acts;
    if (i > 0 && !one_row) {
      if (!second) {
        second = box(acts, LV_PCT(100), 34);
        lv_obj_set_flex_flow(second, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(second, 4, 0);
      }
      parent = second;
    }
    lv_obj_t* btn = box(parent, (i == 0 && !one_row) ? LV_PCT(100) : 0, btn_h);
    if (one_row) lv_obj_set_flex_grow(btn, i == 0 ? 2 : 1);
    else if (i > 0) lv_obj_set_flex_grow(btn, 1);
    lv_obj_set_style_radius(btn, _look.radius, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_center(label(btn, FontRole::Body, _t.ink));
    lv_obj_set_user_data(btn, reinterpret_cast<void*>(uintptr_t(i)));
    _act_btn[i] = btn;
    _act_kind[i] = plan[i];
    _act_off[i] = plan[i] == NodeAct::Trace && !d.can_trace;   // no route to trace
    if (_act_off[i]) continue;
    focusable(btn);
    lv_obj_add_event_cb(
        btn,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          self->_pending_act = uint8_t(uintptr_t(lv_obj_get_user_data(lv_event_get_current_target(e))));
          self->later([](GuiShell* g) { g->actPressed(g->_act_kind[g->_pending_act]); });
        },
        LV_EVENT_CLICKED, this);
  }
  for (uint8_t i = _act_count; i < 3; i++) _act_btn[i] = nullptr;
  refreshActs(_detail_now);
  _detail_sig = detailSignature();
  const uint8_t f = _act_focus < _act_count && !_act_off[_act_focus] ? _act_focus : 0;
  _focus_row = _act_btn[f];
}

// The buttons' text and look from where each action stands (mockup 6).
void GuiShell::refreshActs(uint32_t now_ms) {
  const NodeKind kind = _detail_kind;
  for (uint8_t i = 0; i < _act_count; i++) {
    lv_obj_t* btn = _act_btn[i];
    if (!btn) continue;
    const NodeAct a = _act_kind[i];
    ActView v{};
    if (a != NodeAct::Count) _model->nodeActState(a, &v);
    char text[32];
    bool pri = i == 0, ok = false, bad = false, busy = false;
    switch (a) {
      case NodeAct::Count:
        textf(text, sizeof text, "DM");
        break;
      case NodeAct::Login:
        ok = v.state == ActView::Ok;
        textf(text, sizeof text, "%s", ok ? "Logged in ✓" : kind == NodeKind::Room ? "Log in" : "Admin login");
        break;
      case NodeAct::Share: {
        const bool recent = int32_t(now_ms - v.done_ms) < 2000;   // "Shared ✓" for 2 s
        ok = v.state == ActView::Ok && recent;
        bad = v.state == ActView::Failed && recent;
        textf(text, sizeof text, "%s", ok ? "Shared ✓" : bad ? "Not sent" : "Share contact");
        break;
      }
      default: {   // Ping, Trace
        const bool is_ping = a == NodeAct::Ping;
        busy = v.state == ActView::Busy;
        ok = v.state == ActView::Ok;
        bad = v.state == ActView::Failed;
        if (busy) textf(text, sizeof text, "%s", is_ping ? "Pinging…" : "Tracing…");
        else if (bad) textf(text, sizeof text, "No reply");
        else if (ok) {   // the round trip on both (owner pick a, 2026-10-17)
          const unsigned t = (v.rtt_ms + 50) / 100;
          textf(text, sizeof text, "%s ✓ %u.%u s", is_ping ? "Ping" : "Trace", t / 10, t % 10);
        } else textf(text, sizeof text, "%s", is_ping ? "Ping" : "Trace");
        break;
      }
    }
    uint32_t ink = _t.ink, border = _t.line;
    bool fill = false;
    if (_act_off[i]) {
      ink = _t.dim;
      border = _t.line2;
    } else if (bad) {
      ink = border = _t.bad;
    } else if (pri) {
      fill = true;
      ink = _t.sigInk;
      border = _t.sig;
    } else if (ok) {
      ink = border = _t.sig;
    } else if (busy) {
      ink = _t.dim;
    }
    // Every 250 ms: only what changed, so e-paper doesn't refresh on each pass.
    setBgOpaIfNew(btn, fill ? LV_OPA_COVER : LV_OPA_TRANSP);
    setBgColorIfNew(btn, c(_t.sig));
    setBorderColorIfNew(btn, c(border));
    lv_obj_t* l = lv_obj_get_child(btn, 0);
    setTextColorIfNew(l, c(ink));
    if (strcmp(lv_label_get_text(l), text) != 0) lv_label_set_text(l, text);
  }
}

void GuiShell::actPressed(NodeAct a) {
  if (!_detail) return;
  if (a == NodeAct::Login) {
    openLogin();
    return;
  }
  if (a == NodeAct::Count) {   // DM: its conversation, with Compose up (mockup 2)
    const int t = _model->openDm(_detail_key);
    if (t < 0) return;
    _detail = false;
    const Thread* th = _model->store().threadAt(t);
    _tab = th ? tabFor(ThreadKind(th->kind)) : Tab::Dms;   // a person or a room: DMs (Epic Z)
    _focus_thread = t;
    _model->threadOpened(t);
    openCompose(t);
    return;
  }
  _model->startNodeAct(_detail_key, a, nullptr);
  refreshActs(_detail_now);
}

// What the detail's body shows: a result landing, or the node heard anew.
uint32_t GuiShell::detailSignature() {
  uint32_t h = 2166136261u;
  auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
  for (NodeAct a : {NodeAct::Ping, NodeAct::Trace}) {
    ActView v;
    _model->nodeActState(a, &v);
    mix(v.state == ActView::Ok ? v.done_ms + 1 : 0);
  }
  NodeDetail d;
  if (_model->nodeDetail(_detail_key, &d)) {
    mix(d.row.heard ? d.row.heard_age_s / 60 + 1 : 0);
    mix(d.row.snr_known ? uint32_t(int32_t(d.row.snr_db * 4)) : 0x7FFF);
    mix(d.row.unread);
    mix(d.row.out_path_len);
    mix(uint32_t(d.rssi));
  } else {
    mix(0xDEAD);
  }
  return h;
}

// The login sheet (mockup 5) over the detail: the title, the masked
// password, how the login stands, and the keyboard with "Log in" as Send.
void GuiShell::buildLogin(lv_obj_t* scr) {
  NodeDetail d;
  if (!_model->nodeDetail(_detail_key, &d)) {
    _login = _detail = false;
    rebuild();
    return;
  }
  lv_obj_t* content = box(scr, _lay.content_w, _lay.content_h);
  lv_obj_set_pos(content, 0, kStatusH);
  buildDetail(content);
  lv_group_remove_all_objs(_group);   // the sheet takes the buttons

  lv_obj_t* scrim = box(scr, _lay.content_w, _lay.h - kStatusH);
  lv_obj_set_pos(scrim, 0, kStatusH);
  lv_obj_set_style_bg_opa(scrim, scrimOpa(LV_OPA_50), 0);
  lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
  lv_obj_add_flag(scrim, LV_OBJ_FLAG_CLICKABLE);   // a tap above the sheet closes it
  lv_obj_add_event_cb(
      scrim, [](lv_event_t* e) { static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->closeLogin(); }); },
      LV_EVENT_CLICKED, this);

  const int16_t top = int16_t(kbTop() - 2 - 84);
  lv_obj_t* sheet = box(scr, _lay.content_w, _lay.h - top);
  lv_obj_set_pos(sheet, 0, top);
  lv_obj_set_style_bg_opa(sheet, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(sheet, c(_t.bg3), 0);
  lv_obj_set_style_border_side(sheet, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_style_border_width(sheet, 1, 0);
  lv_obj_set_style_border_color(sheet, c(_t.line), 0);
  lv_obj_set_style_radius(sheet, 12, 0);
  lv_obj_add_flag(sheet, LV_OBJ_FLAG_CLICKABLE);   // taps on the sheet stay on it

  char title[64];
  textf(title, sizeof title, "%s · %s", d.row.kind == NodeKind::Room ? "Log in" : "Admin login", d.row.name);
  lv_obj_t* t = label(sheet, FontRole::Body, _t.ink);
  userText(t, title);
  lv_obj_set_width(t, _lay.content_w - 24);
  oneLine(t, FontRole::Body);
  lv_obj_set_pos(t, 12, 9);

  _login_field = box(sheet, _lay.content_w - 24, 32);
  lv_obj_set_pos(_login_field, 12, 30);
  lv_obj_set_style_border_width(_login_field, 1, 0);
  lv_obj_set_style_border_color(_login_field, c(_t.sig), 0);
  lv_obj_set_style_bg_opa(_login_field, lv_opa_t(_t.wash >> 24), 0);
  lv_obj_set_style_bg_color(_login_field, c(_t.wash), 0);
  lv_obj_set_style_radius(_login_field, _look.radius, 0);
  lv_obj_set_style_pad_hor(_login_field, 9, 0);
  lv_obj_set_flex_flow(_login_field, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(_login_field, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(_login_field, 4, 0);

  _login_status = label(sheet, FontRole::BodySmall, _t.dim);
  lv_obj_set_pos(_login_status, 12, 66);

  buildKeyboard(scr);
  refreshLoginField();
}

// One dot a character (the fonts carry no bullet), then the caret.
void GuiShell::refreshLoginField() {
  if (!_login_field) return;
  lv_obj_clean(_login_field);
  for (size_t i = 0; i < _login_pw.length(); i++) {
    lv_obj_t* d = box(_login_field, 6, 6);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(d, c(_t.ink), 0);
  }
  lv_obj_t* caret = box(_login_field, 1, 14);
  lv_obj_set_style_bg_opa(caret, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(caret, c(_t.sig), 0);
}

void GuiShell::updateDetail(uint32_t now_ms) {
  _detail_now = now_ms;
  if (_locked || _composing || !detailTab() || !_detail || _sheet != Sheet::None) return;

  if (_login) {
    if (!_login_status || !_login_sent) return;
    ActView v;
    _model->nodeActState(NodeAct::Login, &v);
    char s[40] = "";
    if (v.state == ActView::Busy) {
      const unsigned t = lv_tick_elaps(_login_at) / 100;
      textf(s, sizeof s, "Logging in… %u.%u s", t / 10, t % 10);
    } else if (v.state == ActView::Ok) {
      // "Logged in ✓", then the sheet closes and a Ping fills the grid.
      textf(s, sizeof s, "Logged in ✓");
      if (!_login_ok_at) {
        _login_ok_at = lv_tick_get() | 1;
      } else if (lv_tick_elaps(_login_ok_at) >= 1000) {
        closeLogin();
        _model->startNodeAct(_detail_key, NodeAct::Ping, nullptr);
        return;
      }
    } else if (v.state == ActView::Failed) {
      textf(s, sizeof s, "%s", v.login_refused ? "Wrong password" : "No reply");
    }
    // On every loop pass while the login is out: only a change of state.
    setTextColorIfNew(_login_status, c(v.state == ActView::Failed ? _t.bad
                                       : v.state == ActView::Ok   ? _t.sig
                                                                  : _t.dim));
    if (strcmp(lv_label_get_text(_login_status), s) != 0) lv_label_set_text(_login_status, s);
    return;
  }

  if (int32_t(now_ms - _detail_at) < 0) return;
  _detail_at = now_ms + 250;
  uint32_t sig;
  {
    SlowStep slow("detail check");
    sig = detailSignature();
  }
  if (sig != _detail_sig) {
    lv_obj_t* f = lv_group_get_focused(_group);
    for (uint8_t i = 0; i < _act_count; i++) {
      if (f && f == _act_btn[i]) _act_focus = i;
    }
    rebuild();
    return;
  }
  refreshActs(now_ms);
}

// ------------------------------------------------------------------ Map

namespace {

// Every contact row's distance and bearing from this device, for the radar's
// pick. Off the stack; the GUI is single-threaded.
constexpr size_t kRadarRowsMax = 512;
RadarItem s_radar_items[kRadarRowsMax];
uint16_t s_radar_bearing[kRadarRowsMax];

size_t radarItems(const NodeRow* rows, size_t total, GeoPos own) {
  const size_t n = total < kRadarRowsMax ? total : kRadarRowsMax;
  for (size_t i = 0; i < n; i++) {
    const GeoPos p{rows[i].lat_e6, rows[i].lon_e6};
    s_radar_items[i].has_pos = hasPos(p);
    s_radar_items[i].dist_m = s_radar_items[i].has_pos ? distanceM(own, p) : 0;
    s_radar_bearing[i] = s_radar_items[i].has_pos ? bearingDeg(own, p) : 0;
  }
  return n;
}

// The plot: a square that fits between the header (28) and the sheet (36),
// 6 px clear all round, as drawn (184 in class A). Class B: under the header,
// beside the selection strip (mockup 8). Set by buildRadar; one radar shows
// at a time, and the axes' points must outlive their lines.
int16_t s_plot = 184;
lv_point_t s_axis_v[2], s_axis_h[2];
const lv_point_t kDiamond[] = {{3, 0}, {6, 3}, {3, 6}, {0, 3}, {3, 0}};

// A pin, 7 px, in the Nodes shapes and tints: companion a dot, repeater a
// diamond, room a square, sensor a hollow ring.
lv_obj_t* radarPin(lv_obj_t* plot, NodeKind kind, int16_t cx, int16_t cy, const ThemeTokens& t) {
  const uint32_t tint = kindTint(t, kind);
  lv_obj_t* p = box(plot, 7, 7);
  lv_obj_set_pos(p, cx - 3, cy - 3);
  switch (kind) {
    case NodeKind::Repeater: {
      lv_obj_t* d = line(p, kDiamond, 5, tint);
      lv_obj_set_style_line_width(d, 2, 0);
      break;
    }
    case NodeKind::Room:
      lv_obj_set_style_radius(p, 2, 0);
      lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(p, c(tint), 0);
      break;
    case NodeKind::Sensor:
      lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_border_width(p, 2, 0);
      lv_obj_set_style_border_color(p, c(tint), 0);
      break;
    default:
      lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
      lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
      lv_obj_set_style_bg_color(p, c(tint), 0);
      break;
  }
  return p;
}

}  // namespace

// ObScreen radar, with the gap mockups: the header with the scale where
// Tiles | Radar was, the plot, and the selection sheet (or its hint).
void GuiShell::buildRadar(lv_obj_t* content) {
  SlowStep slow("radar", int(_radar_step));
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);

  lv_obj_t* h = box(content, LV_PCT(100), 28);
  lv_obj_set_style_pad_hor(h, 8, 0);
  lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(h, 1, 0);
  lv_obj_set_style_border_color(h, c(_t.line), 0);
  lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  label(h, FontRole::Title, _t.ink, "Map");
  lv_obj_t* grow = box(h, 1, 1);
  lv_obj_set_flex_grow(grow, 1);
  // The scale: a tap goes to the next step (mockup 2).
  lv_obj_t* sc = box(h, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_style_border_width(sc, 1, 0);
  lv_obj_set_style_border_color(sc, c(_t.line), 0);
  lv_obj_set_style_radius(sc, _look.radius, 0);
  lv_obj_set_style_pad_hor(sc, 6, 0);
  lv_obj_set_style_pad_ver(sc, 2, 0);
  char buf[48];
  ringText(_radar_step, buf, sizeof buf);
  label(sc, FontRole::Meta, _t.ink2, buf);
  lv_obj_add_flag(sc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_ext_click_area(sc, 6);
  lv_obj_add_event_cb(
      sc,
      [](lv_event_t* e) {
        GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
        self->_radar_step = nextStep(self->_radar_step);
        self->later([](GuiShell* g) { g->rebuild(); });
      },
      LV_EVENT_CLICKED, this);

  GeoPos own;
  if (!_model->ownPos(&own)) {   // mockup 4
    lv_obj_t* body = box(content, LV_PCT(100), 0);
    lv_obj_set_flex_grow(body, 1);
    emptyState(body, _t, EmptyIcon::Radar, "No position yet",
               "The radar needs this device's position. It appears with a GPS fix, or set one in Setup.", nullptr);
    _radar_sig = radarSignature();
    return;
  }
  size_t total = 0;
  const NodeRow* rows = _model->nodeRows(&total);
  const size_t n = rows ? radarItems(rows, total, own) : 0;
  const uint32_t outer = radarStepM(_radar_step);
  uint16_t shown[kRadarPins];
  size_t beyond = 0, beyond_max = 0;
  const size_t k = radarPick(s_radar_items, n, outer, shown, kRadarPins, &beyond);
  uint16_t any[1];
  const bool in_range = radarPick(s_radar_items, n, radarStepM(kRadarStepCount - 1), any, 1, &beyond_max) > 0;

  // The selection, by key: a row of the full list, drawn or not.
  int sel_row = -1;
  for (size_t i = 0; _radar_sel_set && i < n; i++) {
    if (s_radar_items[i].has_pos && rows[i].key && memcmp(rows[i].key, _radar_sel, 32) == 0) sel_row = int(i);
  }
  if (sel_row < 0) _radar_sel_set = false;

  // The plot: three rings, the axes, N, the corner note, the pins, you.
  const bool side = landscape();
  s_plot = int16_t(side ? _lay.content_h - 28 - 8 : _lay.content_h - 28 - 36 - 12);
  const int16_t kPlot = s_plot, kPlotR = int16_t(s_plot / 2 - 4);   // pins stay inside the outer ring's stroke
  s_axis_v[0] = {lv_coord_t(kPlot / 2), 0};
  s_axis_v[1] = {lv_coord_t(kPlot / 2), kPlot};
  s_axis_h[0] = {0, lv_coord_t(kPlot / 2)};
  s_axis_h[1] = {kPlot, lv_coord_t(kPlot / 2)};
  lv_obj_t* body = content;
  if (side) {
    body = box(content, LV_PCT(100), 0);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_ROW);
  }
  lv_obj_t* area = side ? box(body, kPlot + 12, LV_PCT(100)) : box(body, LV_PCT(100), 0);
  if (!side) lv_obj_set_flex_grow(area, 1);
  lv_obj_t* plot = box(area, kPlot, kPlot);
  lv_obj_center(plot);
  for (int f = 3; f >= 1; f--) {
    const lv_coord_t d = kPlot * f / 3;
    lv_obj_t* ring = box(plot, d, d);
    lv_obj_center(ring);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 1, 0);
    lv_obj_set_style_border_color(ring, c(_t.line), 0);
  }
  line(plot, s_axis_v, 2, _t.line2);
  line(plot, s_axis_h, 2, _t.line2);
  lv_obj_t* north = label(area, FontRole::Label, _t.sig, "N");
  lv_obj_align_to(north, plot, LV_ALIGN_OUT_TOP_MID, 0, 4);
  beyondText(beyond, _radar_step, buf, sizeof buf);
  if (buf[0]) {
    lv_obj_t* note = label(area, FontRole::Meta, _t.dim, buf);
    lv_obj_align(note, LV_ALIGN_BOTTOM_LEFT, 3, -1);
  }

  LabelBox boxes[kRadarPins];
  int16_t px[kRadarPins], py[kRadarPins];
  int sel_shown = -1;
  const lv_font_t* lf = font(FontRole::Label);
  for (size_t i = 0; i < k; i++) {
    const uint16_t r = shown[i];
    const PlotPt pt = plotPoint(s_radar_items[r].dist_m, s_radar_bearing[r], outer, kPlotR);
    px[i] = int16_t(kPlot / 2 + pt.x);
    py[i] = int16_t(kPlot / 2 + pt.y);
    if (int(r) == sel_row) sel_shown = int(i);
    lv_point_t sz;
    lv_txt_get_size(&sz, rows[r].name, lf, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    // Right of the pin, or left of it where the plot's edge would cut it.
    const int16_t w = int16_t(sz.x + 4), lh = int16_t(sz.y);
    const int16_t x = px[i] + 6 + w > kPlot ? int16_t(px[i] - 6 - w) : int16_t(px[i] + 6);
    boxes[i] = LabelBox{x, int16_t(py[i] - lh / 2), w, lh};
  }
  bool show[kRadarPins];
  placeLabels(boxes, k, sel_shown, show);
  for (size_t i = 0; i < k; i++) {
    const NodeRow& r = rows[shown[i]];
    lv_obj_t* pin = radarPin(plot, r.kind, px[i], py[i], _t);
    if (int(i) == sel_shown) {
      lv_obj_set_style_outline_width(pin, 2, 0);
      lv_obj_set_style_outline_pad(pin, 2, 0);
      lv_obj_set_style_outline_color(pin, c(_t.sig), 0);
    }
    // A tap selects (a pin is small: the touch area reaches 8 px round it).
    if (r.key) memcpy(_radar_keys[i], r.key, 32);
    lv_obj_set_user_data(pin, reinterpret_cast<void*>(uintptr_t(i + 1)));
    lv_obj_add_flag(pin, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(pin, 8);
    lv_obj_add_event_cb(
        pin,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          const uintptr_t ud = uintptr_t(lv_obj_get_user_data(lv_event_get_current_target(e)));
          if (ud == 0 || ud > kRadarPins) return;
          memcpy(self->_radar_sel, self->_radar_keys[ud - 1], 32);
          self->_radar_sel_set = true;
          self->later([](GuiShell* g) { g->rebuild(); });
        },
        LV_EVENT_CLICKED, this);
    if (!show[i]) continue;
    const bool sel = int(i) == sel_shown;
    lv_obj_t* l = label(plot, FontRole::Label, sel ? _t.ink : _t.ink2);
    userText(l, r.name);
    lv_obj_set_pos(l, boxes[i].x + (sel ? 0 : 2), boxes[i].y);
    if (sel) {
      lv_obj_set_style_bg_opa(l, LV_OPA_80, 0);
      lv_obj_set_style_bg_color(l, c(_t.bg), 0);
      lv_obj_set_style_pad_hor(l, 2, 0);
      lv_obj_set_style_radius(l, 3, 0);
    }
  }
  lv_obj_t* me = box(plot, 9, 9);   // you: a signal square on the background
  lv_obj_set_pos(me, kPlot / 2 - 4, kPlot / 2 - 4);
  lv_obj_set_style_bg_opa(me, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(me, c(_t.sig), 0);
  lv_obj_set_style_border_width(me, 2, 0);
  lv_obj_set_style_border_color(me, c(_t.bg), 0);

  // The sheet (mockup 1), or what selects (mockups 3 and 5). Class B: a strip
  // beside the plot (mockup 8), the selection on top and the zoom at its foot.
  lv_obj_t* sh;
  lv_obj_t* who = nullptr;   // class B: the tile and name's row
  lv_obj_t* sig = nullptr;   // class B: the bars and SNR's row
  if (side) {
    lv_obj_t* strip = box(body, 0, LV_PCT(100));
    lv_obj_set_flex_grow(strip, 1);
    lv_obj_set_style_pad_all(strip, 6, 0);
    lv_obj_set_style_pad_left(strip, 0, 0);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(strip, 4, 0);
    sh = box(strip, LV_PCT(100), 0);
    lv_obj_set_flex_grow(sh, 1);
    lv_obj_set_flex_flow(sh, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(sh, 3, 0);
    // + steps in to a smaller ring, − out to a larger one; each stops at its end.
    for (int dir = -1; dir <= 1; dir += 2) {
      lv_obj_t* zb = box(strip, LV_PCT(100), 24);
      lv_obj_set_style_radius(zb, _look.radius, 0);
      lv_obj_set_style_border_width(zb, 1, 0);
      lv_obj_set_style_border_color(zb, c(_t.line), 0);
      lv_obj_center(label(zb, FontRole::Body, _t.ink, dir < 0 ? "+" : "−"));
      lv_obj_add_flag(zb, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_set_user_data(zb, reinterpret_cast<void*>(intptr_t(dir + 2)));
      lv_obj_add_event_cb(
          zb,
          [](lv_event_t* e) {
            GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
            const int d = int(intptr_t(lv_obj_get_user_data(lv_event_get_current_target(e)))) - 2;
            if (d < 0 && self->_radar_step > 0) self->_radar_step--;
            else if (d > 0 && self->_radar_step + 1 < kRadarStepCount) self->_radar_step++;
            else return;
            self->later([](GuiShell* g) { g->rebuild(); });
          },
          LV_EVENT_CLICKED, this);
    }
  } else {
    sh = box(content, LV_PCT(100), 36);
    lv_obj_set_style_pad_hor(sh, 8, 0);
    lv_obj_set_style_bg_opa(sh, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(sh, c(_t.bg2), 0);
    lv_obj_set_style_border_side(sh, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(sh, 1, 0);
    lv_obj_set_style_border_color(sh, c(_t.line), 0);
    lv_obj_set_flex_flow(sh, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(sh, 6, 0);
  }
  if (sel_row < 0) {
    if (!side) lv_obj_set_flex_align(sh, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* hint = label(sh, FontRole::BodySmall, _t.dim,
                           in_range ? "USR or tap a pin to select" : "No nodes with a position within 30 km");
    if (side) {
      lv_obj_set_width(hint, LV_PCT(100));
      lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    }
    _radar_sig = radarSignature();
    return;
  }
  if (side) {
    who = box(sh, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(who, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(who, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(who, 4, 0);
  } else {
    lv_obj_set_flex_align(sh, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  }
  const NodeRow& r = rows[sel_row];
  typeTile(who ? who : sh, r.kind);
  lv_obj_t* tx = side ? sh : box(sh, 0, LV_SIZE_CONTENT);
  if (!side) {
    lv_obj_set_flex_grow(tx, 1);
    lv_obj_set_flex_flow(tx, LV_FLEX_FLOW_COLUMN);
  }
  lv_obj_t* nm = label(who ? who : tx, FontRole::Body, _t.ink);
  userText(nm, r.name);
  lv_obj_set_width(nm, side ? 0 : LV_PCT(100));
  if (side) lv_obj_set_flex_grow(nm, 1);
  oneLine(nm, FontRole::Body);
  sheetSub(r.out_path_len, s_radar_items[sel_row].dist_m, s_radar_bearing[sel_row], buf, sizeof buf);
  lv_obj_t* sub = label(tx, FontRole::Meta, _t.dim, buf);
  if (side) {
    lv_obj_set_width(sub, LV_PCT(100));
    lv_label_set_long_mode(sub, LV_LABEL_LONG_WRAP);
    sig = box(sh, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(sig, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sig, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(sig, 4, 0);
  }
  lv_obj_t* bars[4];
  rowBars(sig ? sig : sh, bars);
  colorBars(bars, r.snr_known, r.snr_db, _model->radioSf(), _t);
  if (r.snr_known) rowSnr(r.snr_db, buf, sizeof buf);
  else buf[0] = '\0';
  label(sig ? sig : sh, FontRole::Meta, _t.ink2, buf);
  lv_obj_t* chev = box(who ? who : sh, 6, 12);
  static const lv_point_t kNext[] = {{1, 1}, {5, 6}, {1, 11}};
  line(chev, kNext, 3, _t.dim);
  lv_obj_add_flag(sh, LV_OBJ_FLAG_CLICKABLE);   // a tap opens the node
  lv_obj_add_event_cb(
      sh, [](lv_event_t* e) { static_cast<GuiShell*>(lv_event_get_user_data(e))->later([](GuiShell* g) { g->radarOpen(); }); },
      LV_EVENT_CLICKED, this);
  _radar_sig = radarSignature();
}

// The next or previous node with a position within 30 km, nearest first,
// zoomed so it shows (mockup 2).
void GuiShell::radarStep(int dir) {
  GeoPos own;
  if (!_model->ownPos(&own)) return;
  size_t total = 0;
  const NodeRow* rows = _model->nodeRows(&total);
  if (!rows) return;
  const size_t n = radarItems(rows, total, own);
  uint16_t order[kRadarPins];
  size_t beyond = 0;
  const size_t k = radarPick(s_radar_items, n, radarStepM(kRadarStepCount - 1), order, kRadarPins, &beyond);
  if (k == 0) return;
  int cur = -1;
  for (size_t i = 0; _radar_sel_set && i < k; i++) {
    if (rows[order[i]].key && memcmp(rows[order[i]].key, _radar_sel, 32) == 0) cur = int(i);
  }
  const int next = cur < 0 ? (dir > 0 ? 0 : int(k) - 1) : (cur + dir + int(k)) % int(k);
  const NodeRow& r = rows[order[next]];
  if (!r.key) return;
  memcpy(_radar_sel, r.key, 32);
  _radar_sel_set = true;
  const int st = stepFor(s_radar_items[order[next]].dist_m);
  if (st >= 0) _radar_step = size_t(st);
  rebuild();
}

// USR hold or a tap on the sheet: the selected node's detail, over the
// Map tab, so Back returns here.
void GuiShell::radarOpen() {
  if (!_radar_sel_set) return;
  size_t total = 0;
  const NodeRow* rows = _model->nodeRows(&total);
  for (size_t i = 0; rows && i < total; i++) {
    if (rows[i].key && memcmp(rows[i].key, _radar_sel, 32) == 0) {
      openDetail(rows[i].key);
      return;
    }
  }
  _radar_sel_set = false;   // the contact went: the sheet goes back to its hint
  rebuild();
}

// What the radar draws: your position to ~10 m, the scale, the selection,
// and each shown node's place to ~1% of the ring.
uint32_t GuiShell::radarSignature() {
  uint32_t h = 2166136261u;
  auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
  mix(uint32_t(_radar_step));
  mix(_radar_sel_set ? (uint32_t(_radar_sel[0]) << 8 | _radar_sel[1]) + 1 : 0);
  GeoPos own;
  if (!_model->ownPos(&own)) return h ^ 0xDEAD;
  mix(uint32_t(own.lat_e6 / 100));
  mix(uint32_t(own.lon_e6 / 100));
  size_t total = 0;
  const NodeRow* rows = _model->nodeRows(&total);
  if (!rows) return h;
  const size_t n = radarItems(rows, total, own);
  const uint32_t outer = radarStepM(_radar_step);
  uint16_t shown[kRadarPins];
  size_t beyond = 0;
  const size_t k = radarPick(s_radar_items, n, outer, shown, kRadarPins, &beyond);
  mix(uint32_t(k));
  mix(uint32_t(beyond));
  for (size_t i = 0; i < k; i++) {
    mix(shown[i]);
    mix(s_radar_items[shown[i]].dist_m * 100 / outer);
    mix(s_radar_bearing[shown[i]] / 4);
  }
  return h;
}

// Every 2 s while the radar is up: a redraw only if something it shows moved.
void GuiShell::updateRadar(uint32_t now_ms) {
  if (_locked || _composing || _tab != Tab::Map || _detail || _sheet != Sheet::None) return;
  if (int32_t(now_ms - _radar_at) < 0) return;
  _radar_at = now_ms + 2000;
  uint32_t sig;
  {
    SlowStep slow("radar check");
    sig = radarSignature();
  }
  if (sig != _radar_sig) rebuild();
}
