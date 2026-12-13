#pragma once

// #1230: layout for the badge screens in the owner's design (the QCC mockups).
// #1237: measured in pixels, not characters. The body face (Org_01) is proportional,
// so BadgeFonts.h says what each character measures and this decides where text goes.
// Pure, so it is unit-tested natively; the screens draw what it decides.
//
// Text here is display-ready: one byte per character, as translateUTF8ToBlocks()
// leaves it.

#include <stddef.h>
#include <helpers/GpsPowerMode.h>   // #1557: GpsMode / GpsActivity for the GPS row
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../TimeZones.h"
#include "BadgeFonts.h"
#include "ScreenOff.h"   // #1245: the auto-off arithmetic, shared with every ui-new board

namespace badgeui {

constexpr int kScreenPx = 128;      // the panel
constexpr int kScreenRowsPx = 64;
constexpr int kEdgePx = 1;          // the margin anything flush right keeps
// #1669: a channel message's sender tag. Widened from 30 px / 5 characters on the owner's
// call, 2026-10-19, after a tester asked for more of the node name: "name @ 10 characters."
//
// 60 px is 10 characters at the 6 px nominal advance the old 30/5 pairing implies, and it
// costs ~10 characters off the FIRST line of each message only -- continuation rows clear
// kContIndentChars below, not the whole tag column.
//
// ⚠ THE BODY FACE IS PROPORTIONAL on the badge. bodyFaceFor(kTextMedium) returns Org_01,
// so a character count alone does NOT bound the pixel width -- a name of wide glyphs can
// exceed its reservation and paint over the message text. That hazard existed at 5
// characters too; nothing had hit it because 5 wide glyphs only just fit 30 px.
//
// So kTagChars and kTagPx are BOTH limits and the render honours whichever binds first:
// at most kTagChars characters, and never wider than kTagPx. A wide 10-character name
// therefore shows 8 or 9 rather than overlapping.
constexpr int kTagPx = 60;
constexpr int kTagChars = 10;       // the owner's figure; the pixel cap above still wins
constexpr int kGapPx = 2;           // between that tag and its text
constexpr int kMarkPx = 8;          // my message's status mark, at the right edge

// #1669: how far a channel message's CONTINUATION rows are indented, in characters.
//
// #1685 took them from the full tag column (62 px) to the left edge, which a tester
// confirmed works and then asked to soften: "maybe there is a setting in between that
// would be better. Can you try indenting maybe 4 character widths on messages that span
// more than one line?" This is that setting.
//
// Characters rather than pixels because that is how it was asked for, and it survives a
// face change. It is unambiguous here despite the body face being proportional: a space
// and the face's nominal advance are both 6 px in bodyFace() AND in fixedFace(), so four
// characters is 24 px either way. The indent is measured with the face in hand rather
// than baked in, so a future face gets its own 4 characters and not a stale 24.
constexpr int kContIndentChars = 4;

// The hanging indent in pixels for a given face. f.missing is the face's advance for a
// glyph it has no entry for, which is also its nominal cell width -- the same number a
// space measures. Kept as a function so the two call sites cannot disagree.
inline int contIndentPx(const Face& f) { return kContIndentChars * f.missing; }
constexpr int kCycleStops = 4;      // SW1's cycle: Messages, Contacts, Nearby, Status

// How many rows of a face fit in `px` of screen.
inline int rowsFor(const Face& f, int px = kScreenRowsPx) { return px / f.row_px; }

// #1238: the Text size setting, which the owner asked for in three steps. Only the body
// text changes; the detail lines -- the Status rows, a selected message's detail and the
// footers -- stay in the smallest face at every step, as the mixed layout does.
enum TextSize : uint8_t { kTextLarge = 0, kTextMedium = 1, kTextSmall = 2, kTextSteps = 3 };

// #1244: what a badge boots into before anyone changes it -- the owner asked for the
// large size. NodePrefs ships this as a raw byte, so the enum's order is load-bearing:
// reorder it and a badge flashed from empty comes up in a different face.
//
// #1362: this is now the NAVIGATION default. Message screens carry their own setting,
// defaulting to medium on the badge, because large is right for a menu row read at a
// glance and wrong for a message, where it costs too many characters per line on a
// 128x64 panel. The message default is a build flag rather than a constant here:
// sixty-one variants compile these screens, and only the badge was asked to change.
constexpr uint8_t kDefaultTextSize = kTextLarge;

// #1244: a size we never wrote -- a corrupt or pre-#1238 preference -- reads as the
// shipped default, not as a second one. Before this, an unknown value came back Org_01
// while a fresh badge booted large, which is two answers to the same question.
inline const Face& bodyFaceFor(int size) {
  if (size == kTextMedium) return bodyFace();      // Org_01, proportional
  if (size == kTextSmall) return metaFace();       // TomThumb throughout
  return fixedFace();                              // large: the display's own 6 x 8
}
static_assert(kDefaultTextSize == kTextLarge,
              "bodyFaceFor() falls through to the large face, so that must be the default");

inline const Face& detailFace() { return metaFace(); }

// #1953: how large the Status screen's BLE PIN is. One size on every badge, because the
// firmware can't tell which panel it has: these OLED controllers report neither panel size
// nor physical dimensions, and a keyboard is no stand-in, since one can be added to a
// pyramid. Owner, 2026-11-02.
constexpr int kPinCellPx = 8;       // the built-in face's cell height
constexpr int kPinDigits = 6;

// The PIN's top edge at a scale of the built-in 6 x 8 face.
constexpr int pinFootY(int scale) { return kScreenRowsPx - kPinCellPx * scale; }

// Double size only where it fits under the rows above it and the rule between. It fits
// today, even with the breadcrumb and the tallest title (rows end at 47). This is here so a
// row added to that screen shrinks the PIN instead of the PIN painting over the row.
constexpr int pinScale(int rows_end_y) {
  return (rows_end_y + 1 <= pinFootY(2)) ? 2 : 1;
}

// #1370: the title bar is chrome, not content. The owner: pinning the titles to the same
// size between surfaces shows consistency. So a title is always drawn in the NAVIGATION
// face, whatever face the surface below it uses for its body.
//
// That makes the row arithmetic two-faced. `rowY(f, row) = row * f.row_px` was right only
// while a title's height WAS a body row's height on every screen; with a large title over
// a medium body, content row 1 would start at 7 px while the title occupies 0..7 -- a one
// pixel overlap, two at the small face. Content rows therefore start below the TITLE's
// height and advance by the BODY's.
inline const Face& titleFaceFor(int nav_size) { return bodyFaceFor(nav_size); }

// y of a row on a screen with a title bar: row 0 is the title itself, rows 1.. are the
// content beneath it. Screens with no title bar -- the full-screen compose editor -- keep
// using rowY(), because for them row 0 really is content.
inline int rowYUnderTitle(const Face& title, const Face& body, int row) {
  return row <= 0 ? 0 : title.row_px + (row - 1) * body.row_px;
}

// How many content rows fit under the title bar.
inline int rowsUnderTitle(const Face& title, const Face& body) {
  return (kScreenRowsPx - title.row_px) / body.row_px;
}

inline const char* textSizeName(int size) {
  if (size == kTextLarge) return "large";
  if (size == kTextSmall) return "small";
  return "medium";
}

// #1245: the Screen off setting. The owner: fifteen seconds is too short by default, and
// it needs a setting. The stored value is seconds rather than a step index, so it means
// something on its own -- and 0 means "whatever the board was compiled with", which is
// what every board but the badge keeps, since the badge is the only one with the row.
static constexpr uint16_t kScreenOffSteps[] = {15, 30, 60, 120, 300};
constexpr int kScreenOffStepCount = 5;
constexpr uint16_t kDefaultScreenOffSecs = 60;
static_assert(kDefaultScreenOffSecs == kScreenOffSteps[2], "the default has to be a step");

// The next step up, wrapping back to the shortest. A value that is not one of the steps
// -- set from the phone, or left by an older build -- lands on the first one, so the row
// always cycles from somewhere the owner chose.
inline uint16_t nextScreenOffSecs(uint16_t secs) {
  for (int i = 0; i < kScreenOffStepCount; i++) {
    if (kScreenOffSteps[i] == secs) return kScreenOffSteps[(i + 1) % kScreenOffStepCount];
  }
  return kScreenOffSteps[0];
}

// #1788: may a client store this Screen off value? Exactly the steps the row cycles
// through. The row never offers 0 (the compiled default) or anything between steps, so
// neither does the wire: a client reaches what the badge's own screen reaches, no more.
inline bool isScreenOffStep(uint16_t secs) {
  for (int i = 0; i < kScreenOffStepCount; i++) {
    if (kScreenOffSteps[i] == secs) return true;
  }
  return false;
}

// #1788: a text size the two text rows can land on.
inline bool isTextSize(uint8_t size) { return size < kTextSteps; }

// The arithmetic behind the row -- how long the display actually waits -- is every
// ui-new board's, not the badge's, and lives in ScreenOff.h beside it.

// "15s", "30s", "1m", "2m", "5m", and for a value from elsewhere the plainest thing that
// is true of it. 0 has no time to show: the board's compiled default stands in for it
// before this is ever called.
inline void screenOffName(uint16_t secs, char* out, size_t n) {
  if (secs == 0) snprintf(out, n, "-");
  else if (secs < 60) snprintf(out, n, "%us", (unsigned)secs);
  else if (secs % 60 == 0) snprintf(out, n, "%um", (unsigned)(secs / 60));
  else snprintf(out, n, "%um%us", (unsigned)(secs / 60), (unsigned)(secs % 60));
}

// "now", "4m", "2h", "3d": how old something `secs` old is. "old" past 99 days.
inline void formatAge(uint32_t secs, char* out, size_t n) {
  if (secs < 60) snprintf(out, n, "now");
  else if (secs < 3600) snprintf(out, n, "%um", (unsigned)(secs / 60));
  else if (secs < 86400) snprintf(out, n, "%uh", (unsigned)(secs / 3600));
  else if (secs < 100u * 86400u) snprintf(out, n, "%ud", (unsigned)(secs / 86400));
  else snprintf(out, n, "old");
}

// #1233: when something at `t` happened, as a row shows it. With a time zone set and a
// `trusted` clock, today's times read as the clock does ("13:07", the design's); anything
// older, or with no zone yet, reads as an age. The clock is trusted once the phone or the
// GPS has set it since boot: until then it runs from the newest contact's last-heard
// time, which can be hours or days behind, and only an age is true.
inline void formatWhen(int zone, uint32_t t, uint32_t now, bool trusted, char* out, size_t n) {
  namespace tz = offband::tz;
  if (trusted && tz::isSet(zone) && tz::clockSet(now) && tz::clockSet(t) && t <= now && tz::sameLocalDay(zone, t, now)) {
    tz::clock(zone, t, out, n);
  } else {
    formatAge(now > t ? now - t : 0, out, n);
  }
}

// #1235: one coordinate as the GPS screen shows it, "39.1031N": four decimals (about
// 11 m), rounded. `e6` is millionths of a degree, as the location provider reports it.
// A value that rounds to zero takes the positive hemisphere's letter.
inline int formatDegrees(long e6, char pos, char neg, char* out, size_t n) {
  const unsigned long mag = e6 < 0 ? 0UL - (unsigned long)e6 : (unsigned long)e6;
  const unsigned long t = (mag + 50) / 100;   // ten-thousandths of a degree
  return snprintf(out, n, "%lu.%04lu%c", t / 10000, t % 10000, (e6 < 0 && t != 0) ? neg : pos);
}

// "39.1031N  84.5120W": at most 19 characters.
inline void formatPosition(long lat_e6, long lon_e6, char* out, size_t n) {
  char lat[16], lon[16];
  formatDegrees(lat_e6, 'N', 'S', lat, sizeof(lat));
  formatDegrees(lon_e6, 'E', 'W', lon, sizeof(lon));
  snprintf(out, n, "%s  %s", lat, lon);
}

// "265m" from millimeters, rounded; below sea level, "-86m".
inline void formatAltitude(long alt_mm, char* out, size_t n) {
  const unsigned long mag = alt_mm < 0 ? 0UL - (unsigned long)alt_mm : (unsigned long)alt_mm;
  const unsigned long m = (mag + 500) / 1000;
  snprintf(out, n, "%s%lum", (alt_mm < 0 && m != 0) ? "-" : "", m);
}

// #1235: the GPS in a few words, for the GPS screen's title and Settings' GPS row:
// "off"; "No GPS Module" (the owner's wording) while it's on and no module answered;
// "no fix"; "fix 9", or "fix" before any satellites are counted. A fix proves there's
// a module, whatever the check said.
inline void formatGpsState(bool on, bool module, bool fix, long sats, char* out, size_t n) {
  if (!on) snprintf(out, n, "off");
  else if (fix && sats > 0) snprintf(out, n, "fix %ld", sats);
  else if (fix) snprintf(out, n, "fix");
  else if (!module) snprintf(out, n, "No GPS Module");
  else snprintf(out, n, "no fix");
}

// #1557: a duration in the fewest characters that still reads as a duration, for the GPS
// row's "next try in ..." value. 21 columns is the whole budget for label and value
// together, so "4h" earns its place over "4 hours".
//
// Rounds UP, deliberately: a row that says "1m" when 70 s remain, then still says "1m"
// ten seconds later, reads as stuck. Rounding up means the number only ever decreases.
// #2430: the one implementation is offband::formatGpsWait(), shared with the GUI.
inline void formatShortDuration(uint32_t secs, char* out, size_t n) {
  offband::formatGpsWait(secs, out, n);
}

// #2430: the GPS screen's first line while the receiver is unpowered, from the SETTING.
// "GPS is off" only when it is set Off. Under Power save the line below already says when
// the next try is, so this one stays empty; set On with no power is a fault, said as one.
inline const char* gpsDarkLine(offband::GpsMode m) {
  switch (m) {
    case offband::GpsMode::Off:       return " GPS is off";
    case offband::GpsMode::PowerSave: return "";
    case offband::GpsMode::On:        return " GPS has no power";
  }
  return "";
}

// #1557: the GPS row. The mode is the LABEL, so a person reads what it is set to; what it
// is doing right now is the VALUE on the right.
//
// Power save needs its own words for "between fixes" and "has given up for now" -- #1553
// measured that the badge cannot fix indoors, and a conference attendee will sit in the
// backed-off state for hours. A row that said only "Power save" there would read as a
// fault.
inline void formatGpsModeLabel(offband::GpsMode m, char* out, size_t n) {
  snprintf(out, n, "GPS: %s", offband::gpsModeName(m));
}

// The row's VALUE is kept short on purpose: "GPS: Power save" is already 15 of the 21
// columns, so the value gets 4. A test pins that -- the first draft read
// "GPS: Power save  no sky, 8h" at 27 columns and would have clipped on the badge.
//
// So the value says only which of the four things is happening, and the sentence that
// explains a long wait goes on its own body line, where there is room for words.
inline void formatGpsModeValue(offband::GpsActivity a, uint32_t wait_remaining_s,
                               char* out, size_t n) {
  switch (a) {
    case offband::GpsActivity::Off:       snprintf(out, n, "off"); return;
    case offband::GpsActivity::On:        snprintf(out, n, "on"); return;
    case offband::GpsActivity::Searching: snprintf(out, n, "seek"); return;
    case offband::GpsActivity::Sleeping:
    case offband::GpsActivity::BackedOff:
      formatShortDuration(wait_remaining_s, out, n);
      return;
  }
  snprintf(out, n, "");
}

// The body line for Power save, which is where "it has given up for now" gets said in
// words. Empty while searching or outside Power save -- there is nothing to explain then,
// and the body's other lines (position, altitude, time) want the space.
//
// Backed off is the state a conference attendee indoors will sit in for hours (#1553
// measured that the badge cannot fix inside), so it has to read as a condition rather than
// as a fault.
inline void formatGpsPowerSaveLine(offband::GpsActivity a, uint32_t wait_remaining_s,
                                   char* out, size_t n) {
  char when[8];
  switch (a) {
    case offband::GpsActivity::Sleeping:
      formatShortDuration(wait_remaining_s, when, sizeof(when));
      snprintf(out, n, " next try in %s", when);
      return;
    case offband::GpsActivity::BackedOff:
      formatShortDuration(wait_remaining_s, when, sizeof(when));
      snprintf(out, n, " no sky; next try %s", when);
      return;
    default:
      if (n > 0) out[0] = '\0';
      return;
  }
}

// "17:07:42": the time of day, UTC, from UTC seconds.
inline void formatUtcTime(uint32_t t, char* out, size_t n) {
  const uint32_t s = t % 86400;
  snprintf(out, n, "%02u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
}

struct Span {
  uint16_t start, len;
};

inline int spanPx(const Face& f, const char* text, const Span& s) {
  int px = 0;
  for (uint16_t i = 0; i < s.len; i++) px += charPx(f, text[s.start + i]);
  return px;
}

// Splits text into lines, the first at most `first_px` wide and the rest at most
// `rest_px`. A line breaks at its last space if it has one, else mid-word; spaces at a
// break are dropped. Returns the line count, at most max_lines. A box too narrow for even
// one character still takes one per line, so the wrap always advances; the screen clips
// what won't fit.
//
// #1685: the two widths exist because an incoming channel message's sender tag occupies
// the left kTagPx of its FIRST row only. Reserving that column on every row -- which is
// what a single-width wrap forces -- left the bottom-left of the screen permanently blank
// and cost ~5 characters on every continuation line. A tester photographed it.
inline int wrapHanging(const Face& f, const char* text, int first_px, int rest_px,
                       Span* out, int max_lines) {
  const int total = (int)strlen(text);
  int pos = 0, n = 0;
  while (n < max_lines) {
    while (pos < total && text[pos] == ' ') pos++;
    if (pos >= total) break;
    const int width_px = (n == 0) ? first_px : rest_px;
    int fit = 0, used = 0;   // characters that fit on this line
    while (pos + fit < total) {
      const int w = charPx(f, text[pos + fit]);
      if (used + w > width_px) break;
      used += w;
      fit++;
    }
    int len, next;
    if (pos + fit >= total) {              // the rest fits
      len = total - pos;
      next = total;
    } else if (text[pos + fit] == ' ') {   // it breaks exactly at a space
      len = fit;
      next = pos + fit + 1;
    } else {
      int sp = -1;
      for (int i = fit; i > 0; i--) {
        if (text[pos + i - 1] == ' ') {
          sp = i - 1;
          break;
        }
      }
      if (sp > 0) {
        len = sp;
        next = pos + sp + 1;
      } else {                             // one word, wider than the line
        len = fit > 0 ? fit : 1;
        next = pos + len;
      }
    }
    while (len > 0 && text[pos + len - 1] == ' ') len--;
    out[n].start = (uint16_t)pos;
    out[n].len = (uint16_t)len;
    n++;
    pos = next;
  }
  return n;
}

// The uniform-width wrap, which is every caller but the channel thread.
inline int wrap(const Face& f, const char* text, int width_px, Span* out, int max_lines) {
  return wrapHanging(f, text, width_px, width_px, out, max_lines);
}

// One message, for the thread layout. `sender` is empty in a DM.
struct MsgView {
  bool outgoing;
  const char* sender;
  const char* text;
};

enum class RowKind : uint8_t { Text, Meta };

// One screen row of a thread.
struct Row {
  uint8_t msg;      // index into the MsgView array
  RowKind kind;
  bool first;       // the message's first row: an incoming channel message's tag goes here
  bool last;        // its last text row: my message's status mark goes here
  bool caret;       // the message is selected: a caret at the left edge
  int16_t x_px;     // where the text starts
  Span span;        // into the message's text
};

// Lays a thread's messages (oldest first) out as rows, oldest first.
// - An incoming channel message has its sender's tag in the left kTagPx of its first
//   row, and its text after that ON THAT ROW ONLY. Continuation rows reclaim the tag
//   column and run the full width (#1685) -- the tag is drawn once, so reserving its
//   column on every row blanked the bottom-left of the screen for nothing.
// - An incoming DM has one sender, so no tag: its text starts at the left edge.
// - My messages are flush right, clear of the status mark at the edge.
// - The selected message (or -1) has a caret at the left on each row, with everything
//   else shifted clear of it, then one Meta row the screen fills in.
// Returns the row count, at most max_rows.
inline int layoutThread(const Face& f, const MsgView* msgs, int count, bool channel, int selected,
                        Row* out, int max_rows) {
  const int caret_px = charPx(f, '>') + 1;
  int n = 0;
  for (int m = 0; m < count && n < max_rows; m++) {
    const bool sel = (m == selected);
    const int shift = sel ? caret_px : 0;
    // Two origins and two widths: the first row may start clear of the sender tag, every
    // row after it starts where the message itself does. They differ only for an incoming
    // channel message, which is the only case that draws a tag.
    int x, width, rest_x, rest_width;
    if (msgs[m].outgoing) {
      x = 0;   // each line is placed flush right below
      width = kScreenPx - kMarkPx - kEdgePx - shift;
      rest_x = x;
      rest_width = width;
    } else if (channel) {
      x = kTagPx + kGapPx + shift;
      width = kScreenPx - kEdgePx - x;
      // #1685 reclaimed the tag column; #1669 leaves a 4-character hanging indent on it
      // so a wrapped message still reads as one block instead of running flush left.
      rest_x = shift + contIndentPx(f);
      rest_width = kScreenPx - kEdgePx - rest_x;
    } else {
      x = shift;
      width = kScreenPx - kEdgePx - x;
      rest_x = x;
      rest_width = width;
    }
    Span spans[16];
    const int lines = wrapHanging(f, msgs[m].text, width, rest_width, spans, 16);
    for (int i = 0; i < lines && n < max_rows; i++) {
      Row& r = out[n++];
      r.msg = (uint8_t)m;
      r.kind = RowKind::Text;
      r.first = (i == 0);
      r.last = (i == lines - 1);
      r.caret = sel;
      r.x_px = msgs[m].outgoing
                   ? (int16_t)(kScreenPx - kMarkPx - kEdgePx - spanPx(f, msgs[m].text, spans[i]))
                   : (int16_t)(i == 0 ? x : rest_x);
      r.span = spans[i];
    }
    if (sel && n < max_rows) {
      Row& r = out[n++];
      r.msg = (uint8_t)m;
      r.kind = RowKind::Meta;
      r.first = r.last = false;
      r.caret = false;
      r.x_px = 0;
      r.span = {0, 0};
    }
  }
  return n;
}

// The first row to show, `visible` rows at a time. With nothing selected the newest
// rows sit at the bottom; a selected message scrolls into view, as low as it can sit.
inline int threadTop(const Row* rows, int n, int visible, int selected) {
  int top = n > visible ? n - visible : 0;
  if (selected >= 0) {
    for (int i = 0; i < n; i++) {
      if (rows[i].msg == selected) {
        if (i < top) top = i;
        break;
      }
    }
  }
  return top;
}

// The first list item to show, `rows` at a time, keeping one item of context above
// the selection.
inline int listTop(int sel, int count, int rows) {
  int top = sel - 1;
  if (top > count - rows) top = count - rows;
  if (top < 0) top = 0;
  return top;
}

// A selected row too wide for its box holds still, slides left until its end shows,
// holds again, and starts over.
constexpr uint32_t kMarqueeHoldMs = 1000;
constexpr uint32_t kMarqueeMsPerPx = 40;   // 25 px a second

// How many pixels to slide a `text_px` row in a `box_px` box, `ms` into its marquee.
inline int marqueeOffset(int text_px, int box_px, uint32_t ms) {
  if (text_px <= box_px) return 0;
  const uint32_t travel = (uint32_t)(text_px - box_px);
  const uint32_t slide = travel * kMarqueeMsPerPx;
  const uint32_t t = ms % (kMarqueeHoldMs + slide + kMarqueeHoldMs);
  if (t < kMarqueeHoldMs) return 0;
  if (t < kMarqueeHoldMs + slide) return (int)((t - kMarqueeHoldMs) / kMarqueeMsPerPx);
  return (int)travel;
}

}  // namespace badgeui
