#pragma once

// The small LVGL helpers every GuiShell screen file builds with (Screens.cpp,
// SetupScreens.cpp). Moved here from Screens.cpp when Setup (Epic G) took
// its own file; unchanged.

#include <lvgl.h>
#include <string.h>

#include <MeshLog.h>
#include <helpers/gui/GuiIcons.h>
#include <helpers/gui/GuiTheme.h>
#include <helpers/gui/GuiViews.h>
#include <helpers/gui/LabelWrap.h>
#include <helpers/gui/hw/GuiFonts.h>

namespace shell {

using offband::gui::FontRole;

// The status strip is 20 px in every layout class. The rest of the screen's
// geometry is GuiShell::_lay (Epic H): class A portrait or class B landscape.
constexpr int16_t kStatusH = 20;

// An e-paper panel (T-Deck Pro, GUI_PANEL_EINK) prints each pixel black or
// white at one cutoff (EinkFrame.h), and always in the high-contrast theme.
// Partial opacity doesn't survive that, and neither does a theme pick, so a
// cue drawn with either needs another form there (#2258, #2259).
#ifdef GUI_PANEL_EINK
constexpr bool kEinkPanel = true;
#else
constexpr bool kEinkPanel = false;
#endif

// A scrim's opacity. Black under a sheet or a notice dims the screen on a lit
// panel; e-paper prints black as paper and the dimmed ink as full ink, so a
// part-black scrim changes nothing there. It covers instead, and what's open
// stands alone on blank paper (#2259).
inline lv_opa_t scrimOpa(lv_opa_t lit) { return kEinkPanel ? lv_opa_t(LV_OPA_COVER) : lit; }

// The param of a CLICKED that a button (USR hold) sent rather than a touch.
inline const char* byButton() {
  static const char kByButton[] = "button";
  return kByButton;
}

// Names a step that held the loop past 100 ms (bench, #1534: taps lost to
// a 981 ms stall during search). One line, when it happens.
struct SlowStep {
  const char* what;
  int detail;
  uint32_t t0;
  SlowStep(const char* w, int d = 0) : what(w), detail(d), t0(lv_tick_get()) {}
  ~SlowStep() {
    const uint32_t ms = lv_tick_elaps(t0);
    if (ms > 100) mesh_log_line(MLOG_BOOT, "[gui] slow %s (%d): %lums\n", what, detail, (unsigned long)ms);
  }
};

inline lv_color_t c(uint32_t rgb) { return lv_color_hex(rgb & 0xFFFFFF); }

inline lv_obj_t* box(lv_obj_t* parent, lv_coord_t w, lv_coord_t h) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, w, h);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
  return o;
}

// Text as the fonts can draw it (displayText): emoji-steering characters
// dropped, and a stand-in for a character the fonts lack.
inline void userText(lv_obj_t* l, const char* s, size_t len) {
  static char buf[offband::gui::kMsgTextMax * 2 + 1];   // off the stack; the GUI is single-threaded
  offband::gui::displayText(s, len, buf, sizeof buf);
  lv_label_set_text(l, buf);
}
inline void userText(lv_obj_t* l, const char* s) { userText(l, s, strlen(s)); }

// The GUI's own words go through userText() too: an en dash or an arrow in
// them drew an empty box (#2891).
inline lv_obj_t* label(lv_obj_t* parent, FontRole role, uint32_t rgb, const char* text = "") {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, offband::gui::font(role), 0);
  lv_obj_set_style_text_color(l, c(rgb), 0);
  userText(l, text);
  return l;
}

// Epic Look (#2623): a color icon as an LVGL image. One descriptor per icon
// and size, filled on first use and kept (a function-local static in an
// inline function is one object program-wide). The pixels stay in flash.
static_assert(LV_COLOR_DEPTH == 16 && LV_COLOR_16_SWAP == 1,
              "GuiIconData.cpp is packed for 16-bit swapped color; regenerate for another lv_conf");
inline const lv_img_dsc_t* lvIcon(offband::gui::IconId id, offband::gui::IconSize size,
                                  offband::gui::IconStyle style = offband::gui::IconPlain) {
  using namespace offband::gui;
  static lv_img_dsc_t d[IconCount][IconStyleCount][IconSizeCount];
  const IconBitmap* b = iconBitmap(id, size, style);
  if (!b) return nullptr;
  lv_img_dsc_t& x = d[id][style][size];
  if (!x.data) {
    x.header.always_zero = 0;
    x.header.w = b->w;
    x.header.h = b->h;
    x.header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA;
    x.data_size = uint32_t(b->w) * b->h * kIconBytesPerPx;
    x.data = b->px;
  }
  return &x;
}

// The icon `id` as the theme draws it: a color image where the theme has
// colorIcons (every theme but Mono HC, and never on e-paper), otherwise the
// same emoji as a one-color glyph in `role` and `ink`, as before Epic Look.
// The image is sized to `size`; the glyph to its font. `on_fill`: it sits on
// a tile the theme fills with a category color, so in a theme that fills
// tiles (Tinted) it takes the white-outlined set (option C).
inline lv_obj_t* iconView(lv_obj_t* parent, const offband::gui::ThemeTokens& t, offband::gui::IconId id,
                          offband::gui::IconSize size, FontRole role, uint32_t ink, bool on_fill = false) {
  using offband::gui::IconOnFill;
  using offband::gui::IconPlain;
  const lv_img_dsc_t* img =
      (t.colorIcons && !kEinkPanel) ? lvIcon(id, size, on_fill && t.filledTiles ? IconOnFill : IconPlain) : nullptr;
  if (img) {
    lv_obj_t* im = lv_img_create(parent);
    lv_img_set_src(im, img);
    return im;
  }
  const char* g = offband::gui::iconGlyph(id);
  return label(parent, role, ink, g ? g : "");
}

// userText() into a one-line label, sized from one measure of the text: a
// label with a fixed size is never asked its size during layout (#2168).
// Call after the label's font is set.
inline void lineUserText(lv_obj_t* l, const char* s) {
  static char buf[offband::gui::kMsgTextMax * 2 + 1];
  offband::gui::displayText(s, strlen(s), buf, sizeof buf);
  lv_point_t sz;
  lv_txt_get_size(&sz, buf, lv_obj_get_style_text_font(l, LV_PART_MAIN),
                  lv_obj_get_style_text_letter_space(l, LV_PART_MAIN),
                  lv_obj_get_style_text_line_space(l, LV_PART_MAIN), LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  lv_obj_set_size(l, sz.x, sz.y);
  lv_label_set_text(l, buf);
}

// userText() into a label that wraps at max_w (LabelWrap.h wrapText).
inline void wrapUserText(lv_obj_t* l, const char* s, size_t len, lv_coord_t max_w) {
  static char buf[offband::gui::kMsgTextMax * 2 + 1];
  offband::gui::displayText(s, len, buf, sizeof buf);
  offband::gui::wrapText(l, buf, max_w);
}

// A label held to one line, cut with "…". LVGL only cuts a label whose
// height is fixed; with a content height it wraps instead (bench, #1501).
inline void oneLine(lv_obj_t* l, FontRole role) {
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_height(l, lv_font_get_line_height(offband::gui::font(role)));
}

// A row's text (#2872): the column that takes the width the row's other
// children leave, and one line in it, cut with "…".
inline lv_obj_t* rowText(lv_obj_t* row) {
  lv_obj_t* col = box(row, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  return col;
}
inline lv_obj_t* rowLine(lv_obj_t* col, FontRole role, uint32_t ink, const char* text) {
  lv_obj_t* l = label(col, role, ink, text);
  lv_obj_set_width(l, LV_PCT(100));
  oneLine(l, role);
  return l;
}

inline lv_obj_t* line(lv_obj_t* parent, const lv_point_t* pts, uint16_t n, uint32_t rgb) {
  lv_obj_t* l = lv_line_create(parent);
  lv_line_set_points(l, pts, n);
  lv_obj_set_style_line_width(l, 1, 0);
  lv_obj_set_style_line_color(l, c(rgb), 0);
  lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
  return l;
}

// A row's four signal bars (ObScreen: 11x9, heights 3/6/9/12 of 12). The caller colors them.
inline void rowBars(lv_obj_t* parent, lv_obj_t** out) {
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

// The "‹" back mark, 10 x 20.
inline const lv_point_t* chevronPoints() {
  static const lv_point_t k[] = {{7, 4}, {2, 10}, {7, 16}};
  return k;
}

}  // namespace shell
