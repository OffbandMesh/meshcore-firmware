// #1230: the badge's inbox and thread screens. See BadgeScreens.h.

#if OFFBAND_SCREEN_UI

#include "BadgeScreens.h"

#include <stdio.h>
#include <string.h>
#include <helpers/ui/KeyNav.h>   // #1590: backsOut(), so a screen cannot swallow an exit
#include <helpers/ChannelNotify.h>   // #606: the per-channel notify cycle and its labels
#include <helpers/ui/VoltsText.h>   // #2669: the one on-screen battery voltage form
#include "BadgeUi.h"
#include "UITask.h"
#include "target.h"
#ifdef PIN_BUZZER
  #include "../TuneSlotStore.h"   // #1474: the custom tune slots
#endif

using namespace badgeui;
using Store = MyMesh::BadgeMsgStore;
using offband::BadgeSend;

// #1244: NodePrefs ships a raw byte and BadgeLayout names the size it stands for. This
// is the only place that sees both, so it is where they are held together.
static_assert(DEFAULT_UI_TEXT_SIZE == badgeui::kDefaultTextSize,
              "NodePrefs ships a different text size than BadgeLayout's default names");
// #1362: the message size is a build flag, so unlike the navigation default it has no
// named constant to agree with -- but it still indexes the same three faces, and
// bodyFaceFor() silently answers "large" for anything out of range. A variant that sets
// it to 3 would ship a badge whose Settings row says "medium" while the screen draws
// large, so the value is pinned to the enum here, at compile time, for every variant.
static_assert(DEFAULT_UI_MSG_TEXT_SIZE < badgeui::kTextSteps,
              "DEFAULT_UI_MSG_TEXT_SIZE must be one of BadgeLayout's TextSize steps");

#ifndef BATT_MIN_MILLIVOLTS
  #define BATT_MIN_MILLIVOLTS 3000
#endif
#ifndef BATT_MAX_MILLIVOLTS
  #define BATT_MAX_MILLIVOLTS 4200
#endif

namespace {

// #1237, #1238: the badge's faces. Body carries the lists, threads and titles, and steps
// with the owner's Text size setting. Meta carries the Status screen's lines, a selected
// message's detail and the footers, and stays the smallest face at every step, where its
// extra room counts for more than its size costs.
//
// Each screen takes them at the top of its draw, so a change shows on the next frame.
//
// #1362: the body face splits by surface. Navigation screens -- Contacts, Nearby,
// Status, Settings, Battery, Zone picker, GPS, and the shared settings row -- read the
// navigation size. The message screens, Inbox and Thread, read their own, because large
// reads well as a menu row and badly as a message, where characters per line is what
// matters on a 128x64 panel.
const Face& uiNavBody() { return bodyFaceFor(the_mesh.getNodePrefs()->ui_text_size); }
const Face& uiMsgBody() { return bodyFaceFor(the_mesh.getNodePrefs()->ui_msg_text_size); }
const Face& uiMeta() { return detailFace(); }

// #1370: the title bar is chrome and is pinned to the navigation face on every screen --
// the owner's point, that chrome changing size between surfaces reads as instability
// while content changing size is the feature.
const Face& uiTitleFace() { return titleFaceFor(the_mesh.getNodePrefs()->ui_text_size); }

// y of a content row on a screen that has a title bar. Only differs from the face's own
// pitch when the title is a different face, i.e. on the message screens -- a navigation
// screen's title IS its body face, so this reproduces the old arithmetic exactly there.
// Screens with no title bar (the full-screen compose editor) keep using rowY().
int uiRowY(const Face& body, int row) { return rowYUnderTitle(uiTitleFace(), body, row); }

// The rows under a title bar, in the given body face.
//
// #1362: this takes the face rather than reading the pref itself, and there is
// deliberately no no-argument overload. Every caller has to name which surface it is,
// so a screen cannot silently size its rows with one face and draw them with the other
// -- the compiler enumerates the call sites instead of leaving it to review.
int uiListRows(const Face& body) { return rowsUnderTitle(uiTitleFace(), body); }

// #1233: when `t` happened, as message rows show it: today's clock time once a time
// zone is set and the phone or GPS has set the clock (the design's "12:04"), else an age.
void whenOf(uint32_t t, char* out, size_t n) {
  formatWhen(the_mesh.getNodePrefs()->ui_tz, t, rtc_clock.getCurrentTime(), the_mesh.badgeClockTrusted(), out, n);
}

// #1246: the badge's own endpoints, read through the averaged voltage. Empty is the
// voltage the badge actually shuts itself down at, so 0% means the badge is about to
// stop rather than "a third left"; full is a voltage a charged cell holds once the
// charger lets go, so full reads 100 and stays there.
// #1254: the top of the scale is this cell's, learned or pinned, not the compiled
// constant -- which is why it comes in as an argument rather than off a macro.
int batteryPct(uint16_t mv, uint16_t full_mv) {
  return offband::batteryPercent(mv, BATT_MIN_MILLIVOLTS, full_mv);
}

bool printable(uint8_t key) { return key >= 32 && key < 127; }

bool before(uint32_t now_ms, uint32_t until_ms) { return until_ms != 0 && (int32_t)(now_ms - until_ms) < 0; }

// One row in the Settings grammar (design 3a): the label from the left, the value flush
// right, the whole row lit when selected.
void listRow(DisplayDriver& d, int row, const char* label, const char* value, bool selected) {
  const Face& kBody = uiNavBody();
  char left[28];
  snprintf(left, sizeof(left), " %s", label);
  if (selected) fillRow(d, kBody, row);
  line(d, kBody, row, left, selected);
  if (value[0] != 0) lineRight(d, kBody, row, value, selected);
}

// #1235: the GPS while it's on, else null. MicroNMEA keeps its last fix after the GPS
// is turned off, which would otherwise read as current.
LocationProvider* liveGps(UITask* task) {
#if ENV_INCLUDE_GPS == 1
  if (task->getGPSState()) return sensors.getLocationProvider();
#else
  (void)task;
#endif
  return nullptr;
}

// #1235: whether a GPS module answered the sensor manager's check. A build that can't
// tell counts as having one, so it never claims the module is missing.
bool gpsModuleFound() {
#if ENV_INCLUDE_GPS == 1
  return sensors.gpsDetected();
#else
  return true;
#endif
}

}  // namespace

// ---- Inbox ------------------------------------------------------------------------

int InboxScreen::items(Item* out, int max) const {
  Store& store = the_mesh.badgeStore();
  uint8_t order[MyMesh::kBadgeConvos];
  const int n = store.ordered(order, MyMesh::kBadgeConvos);
  int k = 0;
  for (int i = 0; i < n && k < max; i++) out[k++] = {(int16_t)order[i], -1};
  for (int s = 0; s < MAX_GROUP_CHANNELS && k < max; s++) {
    ChannelDetails ch;
    if (the_mesh.getChannel(s, ch) && ch.name[0] != 0 && store.find(Store::Channel, ch.channel.secret) < 0) {
      out[k++] = {-1, (int16_t)s};
    }
  }
  return k;
}

// Who a row is: a conversation's kind and key, or for a channel the store hasn't seen
// yet, its secret, which is the key the store will give it.
bool InboxScreen::identity(const Item& item, uint8_t& kind, uint8_t* key) {
  if (item.convo >= 0) {
    const Store::Convo* v = the_mesh.badgeStore().convoAt(item.convo);
    if (v == nullptr) return false;
    kind = v->kind;
    memcpy(key, v->key, PUB_KEY_SIZE);
    return true;
  }
  ChannelDetails ch;
  if (!the_mesh.getChannel(item.slot, ch)) return false;
  kind = Store::Channel;
  memcpy(key, ch.channel.secret, PUB_KEY_SIZE);
  return true;
}

// Rows reorder as messages arrive; the selection stays on its conversation. If that's
// gone, it stays at the same position.
void InboxScreen::follow(const Item* list, int count) {
  uint8_t kind, key[PUB_KEY_SIZE];
  for (int i = 0; i < count; i++) {
    if (identity(list[i], kind, key) && kind == _sel_kind && memcmp(key, _sel_key, PUB_KEY_SIZE) == 0) {
      _sel = i;
      return;
    }
  }
  if (_sel >= count) _sel = count - 1;
  if (_sel < 0) _sel = 0;
  if (count > 0) identity(list[_sel], _sel_kind, _sel_key);
}

void InboxScreen::select(const Item* list, int count, int sel) {
  if (count == 0) return;
  _sel = sel < 0 ? 0 : (sel >= count ? count - 1 : sel);
  identity(list[_sel], _sel_kind, _sel_key);
  _marquee_from = millis();
}

void InboxScreen::open(const Item& item, char first_key) {
  int c = item.convo;
  if (c < 0) {   // a channel with nothing in it yet
    ChannelDetails ch;
    if (!the_mesh.getChannel(item.slot, ch)) return;
    c = the_mesh.badgeStore().convo(Store::Channel, ch.channel.secret, ch.name);
    if (c < 0) {
      _task->showAlert("Inbox full", 1000);
      return;
    }
  }
  _task->gotoThread(c, first_key);
}

void InboxScreen::flash() {
  Store& store = the_mesh.badgeStore();
  uint32_t newest = 0;
  _flash_convo = -1;
  for (int i = 0; i < MyMesh::kBadgeConvos; i++) {
    const Store::Convo* v = store.convoAt(i);
    if (v != nullptr && v->last_seq > newest) {
      newest = v->last_seq;
      _flash_convo = i;
    }
  }
  _flash_until = millis() + 1000;
}

// One inbox row: name on the left; the unread count and age on the right (design 1a,
// 1c). Selected or flashing, it inverts. A selected row too long to show whole
// becomes one string that scrolls (design 2a). Returns whether it is scrolling.
bool InboxScreen::drawItem(DisplayDriver& d, int row, const Item& item, bool selected, uint32_t now_ms) {
  const Face& kBody = uiMsgBody();   // #1362: a message surface
  Store& store = the_mesh.badgeStore();
  const char* name = "";
  char sigil = '#';
  bool pinned = false, muted = false, active = false;
  uint16_t unread = 0;
  uint32_t last_time = 0;
  ChannelDetails ch;
  if (item.convo >= 0) {
    const Store::Convo* v = store.convoAt(item.convo);
    if (v == nullptr) return false;
    name = v->name;
    sigil = (v->kind == Store::Channel) ? '#' : '@';
    pinned = v->pinned;
    muted = v->muted;
    unread = v->unread;
    active = v->last_seq != 0;
    last_time = v->last_time;
  } else if (the_mesh.getChannel(item.slot, ch)) {
    name = ch.name;
  }

  char shown[32], left[40], count[5] = "", age[6] = "";
  d.translateUTF8ToBlocks(shown, name, sizeof(shown));
  // #1237: the pinned mark is drawn, not printed, so the name starts clear of it.
  snprintf(left, sizeof(left), "%s%c%s", pinned ? "  " : " ", sigil, shown);
  if (unread > 99) snprintf(count, sizeof(count), "99+");
  else if (unread > 0) snprintf(count, sizeof(count), "%u", (unsigned)unread);
  if (muted) snprintf(age, sizeof(age), "muted");
  else if (active) whenOf(last_time, age, sizeof(age));

  const int y = uiRowY(kBody, row);   // #1370: under a pinned title bar
  const bool inverted = selected || (item.convo == _flash_convo && before(now_ms, _flash_until));
  const int age_x = kScreenPx - kEdgePx - textPx(kBody, age);
  const int count_end = age[0] != 0 ? age_x - 3 : kScreenPx - kEdgePx;
  const int right_x = count[0] != 0 ? count_end - textPx(kBody, count) - 2 : (age[0] != 0 ? age_x : kScreenPx);
  if (inverted) fillRowAtY(d, kBody, y);   // #1370: the row's real y, not the face pitch

  if (selected && textPx(kBody, left) + 4 > right_x) {
    char all[64];
    snprintf(all, sizeof(all), "%s   %s%s%s", left, count, count[0] != 0 ? " new   " : "", age);
    const int width = textPx(kBody, all);
    textAt(d, kBody, -marqueeOffset(width, kScreenPx, now_ms - _marquee_from), y, all, true);
    if (pinned) markPin(d, 0, y);
    return width > kScreenPx;
  }

  left[fitPx(kBody, left, right_x - 4)] = 0;   // a gap between name and count
  textAt(d, kBody, 0, y, left, inverted);
  if (pinned) markPin(d, 0, y);
  if (count[0] != 0) countBox(d, kBody, count_end, y, count, inverted);
  if (age[0] != 0) textAt(d, kBody, age_x, y, age, inverted);   // a muted row says "muted" here
  return false;
}

int InboxScreen::render(DisplayDriver& d) {
  const Face& kBody = uiMsgBody();   // #1362: a message surface
  const int kListRows = uiListRows(kBody);
  Store& store = the_mesh.badgeStore();
  Item list[kMaxItems];
  const int count = items(list, kMaxItems);
  follow(list, count);

  // The design: a fresh badge shows what the radio is doing, not an apology.
  if (count == 0) return _task->renderStatusAs(d, " Messages", 0);

  // Rows under the title: seven, or six while the cycle's breadcrumb takes the first.
  // When more follow, the last is cut in half: the design's way of saying so without
  // spending a row.
  const bool crumb = _task->breadcrumbShown();
  const int first_row = crumb ? 2 : 1;
  const int rows = kListRows - (crumb ? 1 : 0);
  // #1989: with the focus on the screens no row is lit, and the list shows from its top.
  const int hl = _task->listFocused() ? _sel : -1;
  int top = listTop(hl < 0 ? 0 : hl, count, rows);
  const bool more_below = count - top > rows;
  if (more_below) top = listTop(hl < 0 ? 0 : hl, count, rows - 1);

  char right[20] = "";
  if (crumb) {
    cycleTitle(right, sizeof(right), 0);
  } else {
    const unsigned unread = store.totalUnread();
    if (unread > 99) snprintf(right, sizeof(right), "99+ new");
    else if (unread > 0) snprintf(right, sizeof(right), "%u new", unread);
  }
  // #1370: the title bar is chrome -- the navigation face, whatever the body uses.
  const Face& kTitle = uiTitleFace();
  fillRow(d, kTitle, 0);
  line(d, kTitle, 0, " Messages", true);
  // The battery sits at the edge, then the scroll marks, then the count.
  int right_edge = kScreenPx - 14;
  battery(d, kScreenPx - 12, 1, batteryPct(_task->smoothedBattMilliVolts(), _task->battFullMilliVolts()));
  if (!crumb && more_below) {
    markDown(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  if (!crumb && top > 0) {
    markUp(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  // #1370: the count and the breadcrumb sit IN the title bar, so they are chrome too.
  // Drawn in kBody they rendered in the message face beside a title in the navigation
  // face -- two fonts in one bar, and `textPx` measured the wrong face, so the right
  // edge was misplaced as well (adversarial review, #1370).
  if (right[0] != 0) textAt(d, kTitle, right_edge - textPx(kTitle, right), 0, right, true);
  if (crumb) breadcrumb(d, kTitle, 1, 0);

  const uint32_t now_ms = millis();
  bool scrolling = false;
  for (int r = 0; r < rows && top + r < count; r++) {
    scrolling |= drawItem(d, first_row + r, list[top + r], top + r == hl, now_ms);
  }
  if (more_below) {
    dark(d);
    d.fillRect(0, kScreenRowsPx - 4, kScreenPx, 4);   // the bottom half of the last row
    lit(d);
  }
  if (scrolling) return 80;
  if (_task->breadcrumbFading()) return 250;   // redraw when the breadcrumb goes
  if (before(now_ms, _flash_until)) return (int)(_flash_until - now_ms) + 10;
  return 1000;
}

bool InboxScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  Item list[kMaxItems];
  const int count = items(list, kMaxItems);
  follow(list, count);

  if (_task->buttonModel()) {   // SW1: the screens, or the list (#1989)
    const keynav::ListTapResult t =
        keynav::listTap(key, _task->hasKeyboard(), _task->listFocused(), _sel, count);
    switch (t.action) {
      case keynav::ListTap::EnterList: _task->enterList(); select(list, count, t.sel); break;
      case keynav::ListTap::Select:    select(list, count, t.sel); break;
      case keynav::ListTap::Open:      open(list[t.sel], 0); break;
      case keynav::ListTap::LeaveList: _task->leaveList(); break;
      case keynav::ListTap::CycleNext: _task->cycle(1); break;
      case keynav::ListTap::CyclePrev: _task->cycle(-1); break;
      default: break;
    }
    return true;
  }
  switch (key) {
    case KEY_UP:
      if (_sel > 0) select(list, count, _sel - 1);
      return true;
    case KEY_DOWN:
      if (_sel + 1 < count) select(list, count, _sel + 1);
      return true;
    case KEY_ENTER:
      if (count > 0) open(list[_sel], 0);
      return true;
    case KEY_LEFT:    // the keyboard's way round the same cycle
      _task->cycle(-1);
      return true;
    case KEY_RIGHT:
      _task->cycle(1);
      return true;
#if defined(QCC_BADGE_SELFTEST)
    case KEY_TAB:     // #1207: the diag key test
      _task->gotoKeyTest();
      return true;
#endif
    default:
      break;
  }
  if (printable(key) && count > 0) {   // typing starts a reply to the selected row
    open(list[_sel], (char)key);
    return true;
  }
  return false;
}

// ---- Thread -----------------------------------------------------------------------

void ThreadScreen::begin(int convo) {
  Store& store = the_mesh.badgeStore();
  const Store::Convo* v = store.convoAt(convo);
  if (v == nullptr) return;
  const bool same = _convo >= 0 && v->kind == _kind && memcmp(v->key, _key, PUB_KEY_SIZE) == 0;
  _convo = convo;
  _kind = v->kind;
  memcpy(_key, v->key, PUB_KEY_SIZE);
  _unread_at_entry = v->unread;
  _entered_at = millis();
  _sel_seq = 0;
  _note_until = 0;
  _kbd_open = false;   // #2847: a conversation opens on its messages
  if (!same) {
    _line.start(v->kind == Store::Channel ? compose::budget(true, strlen(the_mesh.getNodeName()), MAX_TEXT_LEN)
                                          : MAX_TEXT_LEN);
  }
  store.setOpen(convo);
}

void ThreadScreen::note(const char* text) {
  _note = text;
  _note_until = millis() + 2000;
}

void ThreadScreen::leave() {
  _kbd_open = false;
  the_mesh.badgeStore().setOpen(-1);
  _task->gotoHomeScreen();
}

void ThreadScreen::send() {
  switch (the_mesh.uiSendTo(_convo, _line.text())) {
    // #1419: the send confirmation the owner asked for. It fires on accepted-for-send,
    // not on delivery -- an ack has its own event and arrives much later, and the thing
    // worth confirming here is that the keypress did something.
    case MyMesh::UiSend::Sent:    _line.clear(); _task->notify(UIEventType::sent); break;
    case MyMesh::UiSend::Gone:    note(" no longer here"); break;
    case MyMesh::UiSend::NotSent: note(" not sent"); break;
    case MyMesh::UiSend::Busy:    note(" busy, try again"); break;
  }
}

bool ThreadScreen::failedSelected() const {
  const Store::Msg* m = the_mesh.badgeStore().msg(_sel_seq);
  return m != nullptr && m->outgoing && m->status == BadgeSend::Failed;
}

// Enter on a failed DM sends it again.
void ThreadScreen::resend() {
  if (!failedSelected()) return;
  if (the_mesh.uiResend(_sel_seq)) {
    _sel_seq = 0;
  } else {
    note(" not sent");
  }
}

void ThreadScreen::selectOlder() {
  const int n = the_mesh.badgeStore().thread(_convo, _seqs, kShow);
  if (n == 0) return;
  int i = n;
  for (int k = 0; k < n; k++) {
    if (_seqs[k] == _sel_seq) i = k;
  }
  if (i > 0) _sel_seq = _seqs[i - 1];
  _entered_at = millis() - 2000;   // the name bar gives way
}

void ThreadScreen::selectNewer() {
  if (_sel_seq == 0) return;
  const int n = the_mesh.badgeStore().thread(_convo, _seqs, kShow);
  for (int k = 0; k < n; k++) {
    if (_seqs[k] == _sel_seq) {
      _sel_seq = (k + 1 < n) ? _seqs[k + 1] : 0;   // past the newest: nothing selected
      return;
    }
  }
  _sel_seq = 0;
}

void ThreadScreen::drawRow(DisplayDriver& d, int screen_row, const Row& r, bool channel) {
  const Face& kBody = uiMsgBody();   // #1362: a message surface
  const Face& kMeta = uiMeta();
  const int y = uiRowY(kBody, screen_row);   // #1370: under a pinned title bar
  const Store::Msg* m = the_mesh.badgeStore().msg(_seqs[r.msg]);
  if (m == nullptr) return;
  if (r.caret) textAt(d, kBody, 0, y, ">");

  if (r.kind == RowKind::Meta) {   // design 1a "Message selected": one line of detail
    char meta[32], age[6];
    whenOf(m->time, age, sizeof(age));
    if (m->outgoing) {
      switch (m->status) {
        case BadgeSend::Sending:   snprintf(meta, sizeof(meta), "sending"); break;
        case BadgeSend::Delivered:   // a DM's ACK, or a repeater heard passing a channel send on
          snprintf(meta, sizeof(meta), "%s %s", channel ? "repeated" : "delivered", age);
          break;
        case BadgeSend::Failed:    snprintf(meta, sizeof(meta), "failed  Enter=resend"); break;
        default:                   snprintf(meta, sizeof(meta), "sent %s", age); break;
      }
      // #1237: the detail line is the meta face, which leaves room for all of it.
      textAt(d, kMeta, kScreenPx - kEdgePx - textPx(kMeta, meta), y + 1, meta);
    } else {
      // Radio hops, as the design counts them: 1 is heard directly. A direct-routed
      // packet (0xFF) doesn't say how many.
      char hops[8];
      if (m->hops == 0xFF) snprintf(hops, sizeof(hops), "direct");
      else snprintf(hops, sizeof(hops), "%uhop%s", (unsigned)m->hops + 1, m->hops == 0 ? "" : "s");
      if (m->rssi != 0) snprintf(meta, sizeof(meta), "%s %s %d", age, hops, (int)m->rssi);
      else snprintf(meta, sizeof(meta), "%s %s", age, hops);
      textAt(d, kMeta, (channel ? kTagPx + kGapPx : 0) + 2, y + 1, meta);
    }
    return;
  }

  const MsgView& v = _views[r.msg];
  if (r.first && !v.outgoing && channel) {
    const int x = r.caret ? charPx(kBody, '>') + 1 : 0;
    lit(d);
    d.fillRect(x, y, textPx(kBody, _tag[r.msg]) + 2, kBody.row_px);
    textAt(d, kBody, x + 1, y, _tag[r.msg], true);
  }
  char text[64];
  const size_t len = r.span.len < sizeof(text) - 1 ? r.span.len : sizeof(text) - 1;
  memcpy(text, v.text + r.span.start, len);
  text[len] = 0;
  textAt(d, kBody, r.x_px, y, text);
  if (r.last && v.outgoing) {   // sending shows three dots; only a dead send shows a cross
    const int x = kScreenPx - kMarkPx;
    if (m->status == BadgeSend::Delivered) markTick(d, x, y);
    else if (m->status == BadgeSend::Sending) sendingDots(d, x, y);
    else if (m->status == BadgeSend::Failed) markCross(d, x, y);
  }
}

// The compose line under a dotted rule. The room left shows once typing starts.
void ThreadScreen::drawCompose(DisplayDriver& d, int row) {
  const Face& kBody = uiMsgBody();   // #1362: a message surface
  const int y = uiRowY(kBody, row);   // #1370: under a pinned title bar
  dottedRule(d, y);
  if (before(millis(), _note_until)) {
    textAt(d, kBody, 0, y + 1, _note);
    return;
  }
  char buf[40];
  snprintf(buf, sizeof(buf), "> %s", _line.tail(kInlineChars));
  textAt(d, kBody, 0, y + 1, buf);
  if ((millis() / 500) % 2 == 0) {
    lit(d);
    d.fillRect(textPx(kBody, buf), y + 1, 1, kBody.row_px - 2);
  }
  if (_line.length() > 0) {
    char room[6];
    snprintf(room, sizeof(room), "%d", _line.remaining());
    textAt(d, kBody, kScreenPx - textPx(kBody, room) - kEdgePx, y + 1, room);
  }
}

// Past one line the editor takes the screen; its footer keeps the destination and the
// room left (design 1a, "Compose full").
void ThreadScreen::drawEditor(DisplayDriver& d, const char* name) {
  const Face& kBody = uiMsgBody();   // #1362: a message surface
  // #1370: the editor is full screen with NO title bar -- its row 0 really is content,
  // and its "-1" is the footer, not a title. So it keeps the face's own pitch and must
  // not go through uiListRows()/uiRowY(), which both assume a title bar above.
  const int kListRows = rowsFor(kBody) - 1;
  const char* text = _line.text();
  const int indent = textPx(kBody, "> ");
  const int width = kScreenPx - kEdgePx - indent;
  Span spans[16];
  const int n = wrap(kBody, text, width, spans, 16);
  const int rows = kListRows;          // the rows above the footer
  const int first = n > rows ? n - rows : 0;
  int cursor_x = indent, cursor_y = 0;
  for (int i = first; i < n; i++) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%s%.*s", i == 0 ? "> " : "  ", (int)spans[i].len, text + spans[i].start);
    const int y = rowY(kBody, i - first);
    textAt(d, kBody, 0, y, buf);
    if (i == n - 1) {   // after the last character typed, trailing spaces included
      cursor_x = indent + textPx(kBody, text + spans[i].start);
      if (cursor_x > kScreenPx - 2) cursor_x = kScreenPx - 2;
      cursor_y = y;
    }
  }
  if ((millis() / 500) % 2 == 0) {
    lit(d);
    d.fillRect(cursor_x, cursor_y, 1, kBody.row_px - 1);
  }
  const int foot_y = rowY(kBody, rows);
  dottedRule(d, foot_y);
  char room[6], footer[28];
  snprintf(room, sizeof(room), "%d", _line.remaining());
  snprintf(footer, sizeof(footer), " %s", name);
  footer[fitPx(kBody, footer, kScreenPx - textPx(kBody, room) - 6)] = 0;
  textAt(d, kBody, 0, foot_y + 1, footer);
  textAt(d, kBody, kScreenPx - textPx(kBody, room) - kEdgePx, foot_y + 1, room);
}

int ThreadScreen::render(DisplayDriver& d) {
  const Face& kBody = uiMsgBody();   // #1362: a message surface
  const int kListRows = uiListRows(kBody);
  Store& store = the_mesh.badgeStore();
  const Store::Convo* v = store.convoAt(_convo);
  if (v == nullptr) {
    _kbd_open = false;
    _task->gotoHomeScreen();
    return 100;
  }
  store.setOpen(_convo);   // on screen, so whatever arrives here is read

  if (_kbd_open) {   // #2847
    drawKeyboard(d);
    return 500;   // the cursor blinks
  }

  const bool channel = v->kind == Store::Channel;
  char shown[32], name[36];
  d.translateUTF8ToBlocks(shown, v->name, sizeof(shown));
  snprintf(name, sizeof(name), "%c%s", channel ? '#' : '@', shown);

  if ((int)_line.length() > kInlineChars) {
    drawEditor(d, name);
    return 500;   // the cursor blinks
  }

  const uint32_t now = millis();
  const bool entry = now - _entered_at < 2000;

  const int n = store.thread(_convo, _seqs, kShow);
  int sel = -1;
  for (int i = 0; i < n; i++) {
    const Store::Msg* m = store.msg(_seqs[i]);
    d.translateUTF8ToBlocks(_txt[i], m->text, sizeof(_txt[i]));
    char tag[Store::kSenderLen];
    d.translateUTF8ToBlocks(tag, m->sender, sizeof(tag));
    // #1669: up to badgeui::kTagChars characters, and never wider than the kTagPx the
    // layout reserves. The body face is proportional, so the character cap alone would
    // not stop a name of wide glyphs painting over the message text -- fitPx() answers
    // how many actually fit, and the smaller of the two limits applies.
    int tag_chars = fitPx(kBody, tag, badgeui::kTagPx);
    if (tag_chars > badgeui::kTagChars) tag_chars = badgeui::kTagChars;
    if (tag_chars > (int)sizeof(_tag[i]) - 1) tag_chars = (int)sizeof(_tag[i]) - 1;
    snprintf(_tag[i], sizeof(_tag[i]), "%.*s", tag_chars, tag);
    _views[i] = {m->outgoing, _tag[i], _txt[i]};
    if (_seqs[i] == _sel_seq) sel = i;
  }
  if (sel < 0) _sel_seq = 0;   // it was evicted

  // The thread's rows, newest at the bottom: under the name bar for the first 2 s,
  // then above the compose line.
  const int nrows = layoutThread(kBody, _views, n, channel, sel, _rows, kMaxRows);
  const int visible = kListRows;
  const int top = threadTop(_rows, nrows, visible, sel);
  const int count = nrows - top < visible ? nrows - top : visible;
  const int first = (entry ? 1 : 0) + (visible - count);

  if (entry) {
    char left[40], right[16] = "";
    snprintf(left, sizeof(left), " %s", name);
    if (_unread_at_entry > 0) {
      snprintf(right, sizeof(right), "%u unread", (unsigned)_unread_at_entry);
    }
#ifdef PIN_BUZZER
    // #1525: the tune goes in this slot when there is no unread count to show. Both want
    // the same space and the bar is only up for 2 s, so one has to yield.
    //
    // The unread count wins because it is the only place that number is ever shown and
    // it is gone the moment you look away; the tune is persistent state with another way
    // to see it -- press Right, which is what the '>' is telling you. A busy channel
    // therefore does not advertise the key, which is the known cost of putting a hint in
    // a bar that exists to show a name.
    else {
      tuneHint(right, sizeof(right));
    }
#endif
    bar(d, uiTitleFace(), 0, left, right);   // #1370: chrome, pinned to the nav face
  }
  for (int r = 0; r < count; r++) drawRow(d, first + r, _rows[top + r], channel);
  if (n == 0) textAt(d, kBody, 0, uiRowY(kBody, 3), " nothing here yet");   // #1370
  if (!entry) drawCompose(d, kListRows);
  return entry ? (int)(2000 - (now - _entered_at)) + 10 : 500;
}

#ifdef PIN_BUZZER
// #1525: the channel slot behind this conversation.
//
// The store keys a conversation by its secret, and that is exactly what identifies a
// channel, so findChannelIdx answers directly rather than this screen keeping a slot
// number that could go stale when channels are edited from the phone.
int ThreadScreen::channelSlot() const {
  if (_kind != Store::Channel) return -1;
  mesh::GroupChannel g;
  memcpy(g.secret, _key, sizeof(g.secret));
  return the_mesh.findChannelIdx(g);
}

void ThreadScreen::openTunePicker() {
  const int slot = channelSlot();
  if (slot < 0) {
    // A DM, or a channel that is no longer in the table. Say so rather than appearing
    // to do nothing -- the key has no other meaning here to fall back on.
    note(_kind == Store::Channel ? "no channel" : "channels only");
    return;
  }
  _task->gotoTonePickerForChannel((uint8_t)slot, _convo);
}

// #606: cycle this channel's notification mode -- Default -> All -> Mentions -> Off.
//
// CYCLED IN PLACE, not a picker screen, matching how Settings cycles the device-wide
// scope. Four values do not earn a screen, and the badge's own idiom for a small enum is
// already a cycle with a note.
//
// This writes the SAME byte the client writes over 0xC5 CHNOTIFY. One pref per channel,
// no second store -- the owner's ruling, and the reason this is a cycle over the channel
// record rather than a badge-local setting that would then disagree with the app.
void ThreadScreen::cycleNotify() {
  const int slot = channelSlot();
  if (slot < 0) {
    // A DM, or a channel no longer in the table. Say so rather than appearing to do
    // nothing, exactly as the tune picker does -- the key has no fallback meaning here.
    note(_kind == Store::Channel ? "no channel" : "channels only");
    return;
  }
  ChannelDetails ch;
  if (!the_mesh.getChannel((uint8_t)slot, ch)) { note("no channel"); return; }

  const uint8_t want = offband::nextChannelNotify(ch.notify);
  if (!the_mesh.setChannelNotify((uint8_t)slot, want)) { note("not saved"); return; }

  // Re-read rather than trusting `want`, so the note shows what the device HOLDS. Same
  // discipline as the 0xC5 reply, and for the same reason: a user who is told "Off" and
  // still hears the channel has been lied to by the thing they just used.
  //
  // AND IF THE RE-READ FAILS, SAY SO rather than falling back to `want`. An earlier
  // version did fall back, which made this comment a lie in exactly the failure path the
  // comment is about -- reporting a state it had not been able to confirm. There is no
  // value in guessing here: the write may well have landed, but "probably Off" is not
  // something a notification setting may claim.
  ChannelDetails after;
  if (!the_mesh.getChannel((uint8_t)slot, after)) { note("unknown"); return; }
  note(offband::channelNotifyLabel(after.notify));
}

// The entry bar's hint: ">Knock" for a conversation with its own tune, ">Default" for one
// that follows the global channel tune. The '>' is the key: Right opens it.
void ThreadScreen::tuneHint(char* out, size_t cap) const {
  if (cap == 0) return;
  out[0] = '\0';
  const int slot = channelSlot();
  if (slot < 0) return;
  ChannelDetails ch;
  if (!the_mesh.getChannel((uint8_t)slot, ch)) return;
  if (ch.tune == offband::kChannelTuneUnset) {
    snprintf(out, cap, ">Default");
    return;
  }
  char name[offband::kMaxSlotName + 1];
  const uint8_t inherited =
      offband::effectiveTone(the_mesh.getNodePrefs(), offband::ToneEvent::ChannelMessage);
  const uint8_t id = offband::resolveChannelTune(ch.tune, inherited);
  // Named after what it will SOUND like, which for a stored id this build cannot resolve
  // is the inherited tune -- the byte is still there (#1523) and a build that knows the
  // id will name it again. Deliberately NOT ">Default" in that case: the conversation has
  // made a choice, and a bar that said otherwise would misreport the state someone is
  // about to edit. "Default" means one thing only: nothing is set.
  if (offband::tuneLabel(the_mesh.dataStore(), id, name, sizeof(name)) == 0) {
    snprintf(out, cap, ">Default");
    return;
  }
  snprintf(out, cap, ">%.6s", name);
}
#endif

// #2847: the on-screen keyboard, over the whole screen. The compose line is on top, then
// the 4 x 10 grid on a 13 px pitch in the display's own 6 x 8 face. The key under the
// cursor is drawn dark on a lit block; Space spans five cells and is one key.
void ThreadScreen::drawKeyboard(DisplayDriver& d) {
  // The top row is this screen's bar, so it takes the pinned title face like every other
  // bar (#1370). Every title face is at most 8 px tall, so it clears the rule at y = 9.
  const Face& kTitle = uiTitleFace();
  const Face& f = fixedFace();   // the grid: a fixed 6 px cell fits ten across
  constexpr int kGridTop = 12;
  constexpr int kPitch = 13;

  char buf[40];
  if (before(millis(), _note_until)) {
    snprintf(buf, sizeof(buf), "%s", _note);
    textAt(d, kTitle, 0, 0, buf);
  } else {
    snprintf(buf, sizeof(buf), ">%s", _line.tail(kKbdLineChars));
    textAt(d, kTitle, 0, 0, buf);
    if ((millis() / 500) % 2 == 0) {
      lit(d);
      d.fillRect(textPx(kTitle, buf), 0, 1, kTitle.row_px - 1);
    }
    char room[6];
    snprintf(room, sizeof(room), "%d", _line.remaining());
    textAt(d, kTitle, kScreenPx - textPx(kTitle, room) - kEdgePx, 0, room);
  }
  dottedRule(d, 9);

  const gridkbd::Page page = _kbd.page();
  for (int r = 0; r < gridkbd::kRows; r++) {
    const int y = kGridTop + r * kPitch;
    for (int c = 0; c < gridkbd::kCols;) {
      const gridkbd::Cell cell = gridkbd::cellAt(r, c);
      int end = c + 1;
      while (r == gridkbd::kActionRow && end < gridkbd::kCols && gridkbd::cellAt(r, end) == cell) end++;
      char label[8] = "";
      switch (cell) {
        case gridkbd::Cell::Char:      label[0] = gridkbd::pageRow(page, r)[c]; label[1] = 0; break;
        case gridkbd::Cell::Shift:     snprintf(label, sizeof(label), "^"); break;
        case gridkbd::Cell::Sym:       snprintf(label, sizeof(label), page == gridkbd::Page::Symbols ? "ab" : "#1"); break;
        case gridkbd::Cell::Space:     snprintf(label, sizeof(label), "space"); break;
        case gridkbd::Cell::Backspace: snprintf(label, sizeof(label), "<-"); break;
        case gridkbd::Cell::Send:      snprintf(label, sizeof(label), "OK"); break;
        case gridkbd::Cell::Back:      snprintf(label, sizeof(label), "x"); break;
      }
      const int x0 = c * kScreenPx / gridkbd::kCols;
      const int x1 = end * kScreenPx / gridkbd::kCols;
      const bool here = _kbd.row() == r && _kbd.col() >= c && _kbd.col() < end;
      if (here) {
        lit(d);
        d.fillRect(x0, y - 2, x1 - x0, f.row_px + 3);
      }
      textAt(d, f, x0 + (x1 - x0 - textPx(f, label)) / 2, y, label, here);
      c = end;
    }
  }
}

// #2847: the joystick in a conversation. With the keyboard shut: up and down select a
// message, a press resends a selected failed DM (as Enter does on the badge) or opens the
// keyboard, Menu drops a selection and then leaves, and left and right keep their tune
// and notify jobs. With it open, the joystick drives the keyboard and Menu shuts it.
// Shutting it, either way, keeps the draft. Only a keyboard key ever reaches _line.
bool ThreadScreen::joystickInput(uint8_t key) {
  if (_kbd_open) {
    switch (key) {
      case KEY_UP:
      case KEY_DOWN:
      case KEY_LEFT:
      case KEY_RIGHT:
        _kbd.move(key);
        return true;
      case KEY_ENTER: {
        const gridkbd::Press p = _kbd.press(_line.length());
        if (p.kind == gridkbd::Kind::Key) {
          if (_line.apply(p.key)) _note_until = 0;   // typing clears a note, as on the badge
        } else if (p.kind == gridkbd::Kind::Send) {
          send();
          if (_line.length() == 0) _kbd_open = false;   // sent: back to the messages
        } else if (p.kind == gridkbd::Kind::Close) {
          _kbd_open = false;
        }
        return true;
      }
      case KEY_CANCEL:
        _kbd_open = false;
        return true;
      default:
        return true;
    }
  }
  switch (key) {
    case KEY_UP:
      selectOlder();
      return true;
    case KEY_DOWN:
      selectNewer();
      return true;
    case KEY_ENTER:
      if (failedSelected()) {
        resend();
      } else {
        _kbd.reset();
        _kbd_open = true;
      }
      return true;
    case KEY_CANCEL:
      if (_sel_seq != 0) _sel_seq = 0; else leave();
      return true;
#ifdef PIN_BUZZER
    case KEY_RIGHT:
      openTunePicker();
      return true;
    case KEY_LEFT:
      cycleNotify();
      return true;
#endif
    default:
      return true;
  }
}

bool ThreadScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  if (keynav::effective(_task->keySource()) == keynav::KeySource::Joystick) return joystickInput(key);
  // A plugged-in keyboard takes over from the grid, so its arrows never move a selection
  // behind a grid still drawn over it. The draft is the same line either way.
  if (_task->inputFromKeyboard()) _kbd_open = false;
  if (!_task->inputFromKeyboard()) {   // SW1: a click leaves. A hold does nothing here:
    // #1951: a triple click is Back on every other screen, so it leaves here too. It
    // arrives as KEY_CANCEL, and a keyboard's Esc takes the case below instead.
    if (key == KEY_NEXT || keynav::backsOut(key)) leave();  // the design keeps a hold for
    return true;                       // the supporter card, and a stray one mustn't send
  }                                    // a half-typed message
  switch (key) {
    case KEY_UP:
      selectOlder();
      return true;
    case KEY_DOWN:
      selectNewer();
      return true;
    case KEY_ENTER:   // a selected failed DM goes first; the draft stays for later
      if (failedSelected()) resend();
      else if (_line.length() > 0) send();
      return true;
    case KEY_CANCEL:   // Esc drops a selection first, then leaves; the draft stays
      if (_sel_seq != 0) _sel_seq = 0; else leave();
      return true;
#ifdef PIN_BUZZER
    case KEY_RIGHT:   // #1525: this conversation's tune
      // Left and Right are the only keys this screen does not already spend: Up/Down
      // select a message, Enter sends or resends, Esc backs out, and every printable is
      // typing. They reach _line.apply() today, which rejects them as non-printable, so
      // nothing is being taken away. No letter could ever be a shortcut here.
      openTunePicker();
      return true;
    case KEY_LEFT:    // #606: this channel's notification mode
      // The other half of the pair the #1525 comment above reserved. Right answers "what
      // does this channel sound like", Left answers "should it sound at all" -- the two
      // questions a conversation has about its own noise, on the two free keys.
      cycleNotify();
      return true;
#endif
    default:
      break;
  }
  if (_line.apply(key)) {
    _sel_seq = 0;
    _note_until = 0;
    _entered_at = millis() - 2000;
  }
  return true;
}

// ---- Contacts (#1231) -----------------------------------------------------------------

// Chat contacts, most recently heard first. Only the newest kMax are kept; each by its
// whole key, since the phone can move contacts between slots at any time.
void ContactsScreen::reload() {
  _count = 0;
  _total = 0;
  const int n = the_mesh.getNumContacts();
  for (int i = 0; i < n; i++) {
    ContactInfo c;
    // The first MAX_ANON_CONTACTS slots of the table hold transient anonymous peers.
    if (!the_mesh.getContactByIdx(MAX_ANON_CONTACTS + i, c) || c.type != ADV_TYPE_CHAT) continue;
    _total++;
    int pos = _count;
    while (pos > 0 && _list[pos - 1].heard < c.lastmod) pos--;
    if (pos >= kMax) continue;
    for (int k = (_count < kMax ? _count : kMax - 1); k > pos; k--) _list[k] = _list[k - 1];
    _list[pos].heard = c.lastmod;
    memcpy(_list[pos].key, c.id.pub_key, PUB_KEY_SIZE);
    if (_count < kMax) _count++;
  }
  for (int i = 0; i < _count; i++) {   // the selection stays with its contact
    if (memcmp(_list[i].key, _sel_key, PUB_KEY_SIZE) == 0) {
      _sel = i;
      _loaded_at = millis();
      return;
    }
  }
  select(_sel);
  _loaded_at = millis();
}

void ContactsScreen::select(int sel) {
  if (_count == 0) {
    _sel = 0;
    return;
  }
  _sel = sel < 0 ? 0 : (sel >= _count ? _count - 1 : sel);
  memcpy(_sel_key, _list[_sel].key, PUB_KEY_SIZE);
}

void ContactsScreen::open(char first_key) {
  if (_count == 0) return;
  const ContactInfo* c = the_mesh.lookupContactByPubKey(_list[_sel].key, PUB_KEY_SIZE);
  if (c == nullptr) return;   // deleted since the last reload
  const int convo = the_mesh.badgeStore().convo(Store::Contact, c->id.pub_key, c->name);
  if (convo < 0) {
    _task->showAlert("Inbox full", 1000);
    return;
  }
  _task->gotoThread(convo, first_key);
}

int ContactsScreen::render(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  if (millis() - _loaded_at > 5000) reload();
  const bool crumb = _task->breadcrumbShown();
  const int first_row = crumb ? 2 : 1;
  const int rows = kListRows - (crumb ? 1 : 0);
  const int hl = _task->listFocused() ? _sel : -1;   // #1989: as Messages
  int top = listTop(hl < 0 ? 0 : hl, _count, rows);
  const bool more_below = _count - top > rows;
  if (more_below) top = listTop(hl < 0 ? 0 : hl, _count, rows - 1);

  char right[16];
  if (crumb) cycleTitle(right, sizeof(right), 1);
  else snprintf(right, sizeof(right), "%d", _total);
  bar(d, kBody, 0, " Contacts", "");
  int right_edge = kScreenPx - kEdgePx;
  if (!crumb && more_below) {
    markDown(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  if (!crumb && top > 0) {
    markUp(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  textAt(d, kBody, right_edge - textPx(kBody, right), 0, right, true);
  if (crumb) breadcrumb(d, kBody, 1, 1);

  if (_count == 0) {
    line(d, kBody, first_row + 1, " nobody heard yet");
    return _task->breadcrumbFading() ? 250 : 5000;
  }
  const uint32_t now = rtc_clock.getCurrentTime();
  for (int r = 0; r < rows && top + r < _count; r++) {
    const Entry& e = _list[top + r];
    const ContactInfo* c = the_mesh.lookupContactByPubKey(e.key, PUB_KEY_SIZE);
    const int row = first_row + r;
    const bool selected = (top + r == hl);
    char shown[32], left[34], age[6], info[16];
    d.translateUTF8ToBlocks(shown, c != nullptr ? c->name : "?", sizeof(shown));
    snprintf(left, sizeof(left), " @%s", shown);
    const uint32_t secs = now > e.heard ? now - e.heard : 0;
    formatAge(secs, age, sizeof(age));
    const bool stale = secs >= kStaleSecs;
    if (stale) {
      // The design: quiet nodes read "stale" rather than disappear. It also dims them,
      // which a 1-bit panel can only do by knocking out pixels, and that left the text
      // unreadable on the owner's badge, so the word does it alone.
      if (strcmp(age, "old") == 0) snprintf(info, sizeof(info), "stale");
      else snprintf(info, sizeof(info), "stale %s", age);
    } else if (c != nullptr && c->out_path_len != OUT_PATH_UNKNOWN) {
      snprintf(info, sizeof(info), "%uhop %s", (unsigned)(c->out_path_len & 63) + 1, age);
    } else {
      snprintf(info, sizeof(info), "%s", age);
    }
    const int info_x = kScreenPx - kEdgePx - textPx(kBody, info);
    left[fitPx(kBody, left, info_x - 4)] = 0;
    if (selected) fillRow(d, kBody, row);
    textAt(d, kBody, 0, rowY(kBody, row), left, selected);
    textAt(d, kBody, info_x, rowY(kBody, row), info, selected);
  }
  if (more_below) {
    dark(d);
    d.fillRect(0, kScreenRowsPx - 4, kScreenPx, 4);
    lit(d);
  }
  return _task->breadcrumbFading() ? 250 : 1000;
}

bool ContactsScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  if (_task->buttonModel()) {   // SW1: the screens, or the list (#1989)
    const keynav::ListTapResult t =
        keynav::listTap(key, _task->hasKeyboard(), _task->listFocused(), _sel, _count);
    switch (t.action) {
      case keynav::ListTap::EnterList: _task->enterList(); select(t.sel); break;
      case keynav::ListTap::Select:    select(t.sel); break;
      case keynav::ListTap::Open:      open(0); break;
      case keynav::ListTap::LeaveList: _task->leaveList(); break;
      case keynav::ListTap::CycleNext: _task->cycle(1); break;
      case keynav::ListTap::CyclePrev: _task->cycle(-1); break;
      default: break;
    }
    return true;
  }
  switch (key) {
    case KEY_UP:
      select(_sel - 1);
      return true;
    case KEY_DOWN:
      select(_sel + 1);
      return true;
    case KEY_ENTER:
      open(0);
      return true;
    case KEY_LEFT:
      _task->cycle(-1);
      return true;
    case KEY_RIGHT:
      _task->cycle(1);
      return true;
    default:
      break;
  }
  if (printable(key)) {   // typing starts a DM to the selected contact
    open((char)key);
    return true;
  }
  return false;
}

// ---- Nearby (#1234) -------------------------------------------------------------------

namespace {

// The marker before a node's name: a person, a repeater, a room, or anything else.
char nearbyMarker(const NearbyNode& n) {
  if (!n.contact) return '*';
  switch (n.type) {
    case ADV_TYPE_CHAT:     return '@';
    case ADV_TYPE_REPEATER: return '^';
    case ADV_TYPE_ROOM:     return '&';
    default:                return '*';
  }
}

}  // namespace

// Contacts heard in the last hour, then the advert table's nodes, which include the
// ones that aren't contacts. The same node from both is one row.
void NearbyScreen::reload() {
  _list.clear();
  const uint32_t now = rtc_clock.getCurrentTime();
  const int n = the_mesh.getNumContacts();
  for (int i = 0; i < n; i++) {
    ContactInfo c;
    // The first MAX_ANON_CONTACTS slots of the table hold transient anonymous peers.
    if (!the_mesh.getContactByIdx(MAX_ANON_CONTACTS + i, c)) continue;
    if (now < c.lastmod || now - c.lastmod >= kWindowSecs) continue;
    NearbyNode node = {};
    node.heard = c.lastmod;
    memcpy(node.key, c.id.pub_key, PUB_KEY_SIZE);
    node.key_len = PUB_KEY_SIZE;
    node.type = c.type;
    node.hops = (c.out_path_len != OUT_PATH_UNKNOWN) ? (c.out_path_len & 63) : 0xFF;
    node.contact = true;
    snprintf(node.name, sizeof(node.name), "%s", c.name);
    _list.offer(node);
  }
  the_mesh.uiEachHeard([&](const AdvertPath& p) {
    if (now < p.recv_timestamp || now - p.recv_timestamp >= kWindowSecs) return;
    NearbyNode node = {};
    node.heard = p.recv_timestamp;
    memcpy(node.key, p.pubkey_prefix, sizeof(p.pubkey_prefix));
    node.key_len = sizeof(p.pubkey_prefix);
    node.hops = p.path_len & 63;
    snprintf(node.name, sizeof(node.name), "%s", p.name);
    _list.offer(node);
  });
  for (int i = 0; i < _list.count(); i++) {   // the selection stays with its node
    const NearbyNode& node = _list.at(i);
    const int k = node.key_len < _sel_key_len ? node.key_len : _sel_key_len;
    if (k > 0 && memcmp(node.key, _sel_key, (size_t)k) == 0) {
      _sel = i;
      _loaded_at = millis();
      return;
    }
  }
  select(_sel);
  _loaded_at = millis();
}

void NearbyScreen::select(int sel) {
  const int count = _list.count();
  if (count == 0) {
    _sel = 0;
    return;
  }
  _sel = sel < 0 ? 0 : (sel >= count ? count - 1 : sel);
  memcpy(_sel_key, _list.at(_sel).key, PUB_KEY_SIZE);
  _sel_key_len = _list.at(_sel).key_len;
}

// Enter on a person opens the DM thread; there's nothing to write to anyone else.
void NearbyScreen::open(char first_key) {
  if (_list.count() == 0) return;
  const NearbyNode& n = _list.at(_sel);
  if (!n.contact || n.type != ADV_TYPE_CHAT) return;
  const ContactInfo* c = the_mesh.lookupContactByPubKey(n.key, PUB_KEY_SIZE);
  if (c == nullptr) return;
  const int convo = the_mesh.badgeStore().convo(Store::Contact, c->id.pub_key, c->name);
  if (convo < 0) {
    _task->showAlert("Inbox full", 1000);
    return;
  }
  _task->gotoThread(convo, first_key);
}

int NearbyScreen::render(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  if (millis() - _loaded_at > 5000) reload();
  const int count = _list.count();
  const bool crumb = _task->breadcrumbShown();
  const int first_row = crumb ? 2 : 1;
  const int rows = kListRows - (crumb ? 1 : 0);
  const int hl = _task->listFocused() ? _sel : -1;   // #1989: as Messages
  int top = listTop(hl < 0 ? 0 : hl, count, rows);
  const bool more_below = count - top > rows;
  if (more_below) top = listTop(hl < 0 ? 0 : hl, count, rows - 1);

  char right[16];
  if (crumb) cycleTitle(right, sizeof(right), 2);
  else snprintf(right, sizeof(right), "%d", count);
  bar(d, kBody, 0, " Nearby", "");
  int right_edge = kScreenPx - kEdgePx;
  if (!crumb && more_below) {
    markDown(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  if (!crumb && top > 0) {
    markUp(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  textAt(d, kBody, right_edge - textPx(kBody, right), 0, right, true);
  if (crumb) breadcrumb(d, kBody, 1, 2);

  if (count == 0) {
    line(d, kBody, first_row + 1, " nobody heard lately");
    return _task->breadcrumbFading() ? 250 : 5000;
  }
  const uint32_t now = rtc_clock.getCurrentTime();
  for (int r = 0; r < rows && top + r < count; r++) {
    const NearbyNode& n = _list.at(top + r);
    const int row = first_row + r;
    const bool selected = (top + r == hl);
    char shown[24], left[28], age[6], info[16];
    d.translateUTF8ToBlocks(shown, n.name, sizeof(shown));
    snprintf(left, sizeof(left), " %c%s", nearbyMarker(n), shown);
    formatAge(now > n.heard ? now - n.heard : 0, age, sizeof(age));
    // Radio hops, as everywhere on the badge: 1 is heard directly.
    if (n.hops != 0xFF) snprintf(info, sizeof(info), "%uhop %s", (unsigned)n.hops + 1, age);
    else snprintf(info, sizeof(info), "%s", age);
    const int info_x = kScreenPx - kEdgePx - textPx(kBody, info);
    left[fitPx(kBody, left, info_x - 4)] = 0;
    if (selected) fillRow(d, kBody, row);
    textAt(d, kBody, 0, rowY(kBody, row), left, selected);
    textAt(d, kBody, info_x, rowY(kBody, row), info, selected);
  }
  if (more_below) {
    dark(d);
    d.fillRect(0, kScreenRowsPx - 4, kScreenPx, 4);
    lit(d);
  }
  return _task->breadcrumbFading() ? 250 : 1000;
}

bool NearbyScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  if (_task->buttonModel()) {   // SW1: the screens, or the list (#1989)
    const keynav::ListTapResult t = keynav::listTap(key, _task->hasKeyboard(), _task->listFocused(),
                                                    _sel, (int)_list.count());
    switch (t.action) {
      case keynav::ListTap::EnterList: _task->enterList(); select(t.sel); break;
      case keynav::ListTap::Select:    select(t.sel); break;
      case keynav::ListTap::Open:      open(0); break;
      case keynav::ListTap::LeaveList: _task->leaveList(); break;
      case keynav::ListTap::CycleNext: _task->cycle(1); break;
      case keynav::ListTap::CyclePrev: _task->cycle(-1); break;
      default: break;
    }
    return true;
  }
  switch (key) {
    case KEY_UP:
      select(_sel - 1);
      return true;
    case KEY_DOWN:
      select(_sel + 1);
      return true;
    case KEY_ENTER:
      open(0);
      return true;
    case KEY_LEFT:
      _task->cycle(-1);
      return true;
    case KEY_RIGHT:
      _task->cycle(1);
      return true;
    default:
      break;
  }
  if (printable(key)) {   // typing starts a DM to the selected person
    open((char)key);
    return true;
  }
  return false;
}

// ---- Status (#1231) -------------------------------------------------------------------

namespace {

// "tx 41 rx 219", with counts past 9999 in thousands so the row fits.
void counts(char* out, size_t n, uint32_t tx, uint32_t rx) {
  char a[8], b[8];
  if (tx > 9999) snprintf(a, sizeof(a), "%luk", (unsigned long)(tx / 1000)); else snprintf(a, sizeof(a), "%lu", (unsigned long)tx);
  if (rx > 9999) snprintf(b, sizeof(b), "%luk", (unsigned long)(rx / 1000)); else snprintf(b, sizeof(b), "%lu", (unsigned long)rx);
  snprintf(out, n, "tx %s rx %s", a, b);
}

}  // namespace

int StatusScreen::drawAs(DisplayDriver& d, const char* title, int pos) {
  const Face& kBody = uiNavBody();
  const Face& kMeta = uiMeta();
  const bool crumb = _task->breadcrumbShown() && _task->cyclePos() == pos;
  char right[8];
  cycleTitle(right, sizeof(right), pos);
  // Status carries the brand (design 1a); as the empty inbox it carries the inbox's
  // battery instead.
  const bool as_status = (pos == kCycleStops - 1);
  bar(d, kBody, 0, title, crumb ? right : (as_status ? "OFFBAND" : ""));
  if (!crumb && !as_status) battery(d, kScreenPx - 12, 1, batteryPct(_task->smoothedBattMilliVolts(), _task->battFullMilliVolts()));
  // #1237: the lines are the meta face. They're values, and it fits them whole.
  int y = kBody.row_px;
  if (crumb) {
    breadcrumb(d, kBody, 1, pos);
    y += kBody.row_px;
  }
  y += 1;

  char buf[48], shown[32];
  d.translateUTF8ToBlocks(shown, the_mesh.getNodeName(), sizeof(shown));
  snprintf(buf, sizeof(buf), " @%s", shown);
  textAt(d, kMeta, 0, y, buf);
  y += kMeta.row_px;

  // Uptime as h:mm:ss, and as days and hours once that would not fit.
  const unsigned long up = millis() / 1000;
  const uint8_t* id = the_mesh.self_id.pub_key;
  if (up < 100UL * 3600UL) {
    snprintf(buf, sizeof(buf), " node %02X%02X up %lu:%02lu:%02lu", id[0], id[1], up / 3600, up / 60 % 60, up % 60);
  } else {
    snprintf(buf, sizeof(buf), " node %02X%02X up %lud %luh", id[0], id[1], up / 86400, up / 3600 % 24);
  }
  textAt(d, kMeta, 0, y, buf);
  y += kMeta.row_px;
  if (!crumb) y += 2;   // the design's breathing room, given up to the breadcrumb

  // Nodes heard in the last hour, and how far the farthest is in radio hops. The scan
  // copies every contact, so it runs every 10 s rather than on every redraw.
  if (_stats_at == 0 || millis() - _stats_at >= 10000) {
    const uint32_t now = rtc_clock.getCurrentTime();
    _heard = 0;
    _farthest = 0;
    const int n = the_mesh.getNumContacts();
    for (int i = 0; i < n; i++) {
      ContactInfo c;
      if (!the_mesh.getContactByIdx(MAX_ANON_CONTACTS + i, c)) continue;
      if (now < c.lastmod || now - c.lastmod >= 3600) continue;
      _heard++;
      if (c.out_path_len != OUT_PATH_UNKNOWN && (int)(c.out_path_len & 63) + 1 > _farthest) _farthest = (c.out_path_len & 63) + 1;
    }
    _stats_at = millis() | 1;
  }
  if (_heard == 0) snprintf(buf, sizeof(buf), " no nodes this hour");
  else if (_farthest > 0) snprintf(buf, sizeof(buf), " %d node%s  %d hop%s", _heard, _heard == 1 ? "" : "s", _farthest, _farthest == 1 ? "" : "s");
  else snprintf(buf, sizeof(buf), " %d node%s", _heard, _heard == 1 ? "" : "s");
  textAt(d, kMeta, 0, y, buf);
  y += kMeta.row_px;

  const NodePrefs* prefs = the_mesh.getNodePrefs();
  snprintf(buf, sizeof(buf), " %.3f MHz SF%d", (double)prefs->freq, (int)prefs->sf);
  textAt(d, kMeta, 0, y, buf);
  snprintf(buf, sizeof(buf), "BW%.1f ", (double)prefs->bw);
  textAt(d, kMeta, kScreenPx - kEdgePx - textPx(kMeta, buf), y, buf);
  y += kMeta.row_px;

  snprintf(buf, sizeof(buf), " batt %d%%", batteryPct(_task->smoothedBattMilliVolts(), _task->battFullMilliVolts()));
  textAt(d, kMeta, 0, y, buf);
  char tx_rx[20];
  counts(tx_rx, sizeof(tx_rx), radio_driver.getPacketsSent(), radio_driver.getPacketsRecv());
  textAt(d, kMeta, kScreenPx - kEdgePx - textPx(kMeta, tx_rx), y, tx_rx);

  // The footer: the Bluetooth pairing PIN while a phone could pair, which used to be
  // Home's job on this board. #1953: someone has to read the PIN off the badge to type it
  // in, so it never uses the smallest face, whatever the text size is set to.
  y += kMeta.row_px;
  if (!_task->hasConnection() && _task->isBluetoothEnabled() && the_mesh.getBLEPin() != 0) {
    const int scale = pinScale(y);
    const int pin_y = pinFootY(scale);
    dottedRule(d, pin_y - 1);
    if (scale == 1) {
      snprintf(buf, sizeof(buf), " BT pin %06lu", (unsigned long)the_mesh.getBLEPin());
      textAt(d, fixedFace(), 0, pin_y, buf);
    } else {
      textAt(d, kMeta, 0, pin_y + kPinCellPx, " BT pin");
      snprintf(buf, sizeof(buf), "%06lu", (unsigned long)the_mesh.getBLEPin());
      d.setFace(fixedFace().id);
      d.setTextSize(scale);
      lit(d);
      d.setCursor(kScreenPx - kEdgePx - kPinDigits * fixedFace().missing * scale, pin_y);
      d.print(buf);
      d.setTextSize(1);
    }
    return crumb && _task->breadcrumbFading() ? 250 : 1000;
  }
  const int foot_y = kScreenRowsPx - kMeta.row_px;
  dottedRule(d, foot_y - 1);
  if (_task->hasConnection()) snprintf(buf, sizeof(buf), " phone connected");
  else if (!_task->isBluetoothEnabled()) snprintf(buf, sizeof(buf), " bluetooth off");
  else snprintf(buf, sizeof(buf), " quiet on the mesh");
  textAt(d, kMeta, 0, foot_y, buf);
  return crumb && _task->breadcrumbFading() ? 250 : 1000;
}

bool StatusScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  if (_task->buttonModel()) {   // SW1: a tap moves along the cycle; a hold opens Settings
    if (key == KEY_NEXT) _task->cycle(1);
    else if (key == KEY_PREV) _task->cycle(-1);
    else if (key == KEY_ENTER) _task->gotoSettings();
    return true;
  }
  switch (key) {
    case KEY_ENTER:   // #1233: Settings, which holds what the device pages did
      _task->gotoSettings();
      return true;
    case KEY_LEFT:
      _task->cycle(-1);
      return true;
    case KEY_RIGHT:
      _task->cycle(1);
      return true;
    default:
      return false;   // Esc: UITask backs out to Messages
  }
}

// ---- Settings (#1233) ------------------------------------------------------------------

void SettingsScreen::begin() {
  _gate = false;
  _shutdown_pending = false;
  _sent_until = 0;
  if (!shown(_sel)) _sel = 0;
}

bool SettingsScreen::shown(int row) {
  if (row < 0 || row >= kRows) return false;
#if ENV_INCLUDE_GPS != 1
  if (row == Gps) return false;
#endif
#ifndef PIN_BUZZER
  if (row == Tones) return false;   // #1421: nothing to choose without a buzzer
#endif
  return true;
}

void SettingsScreen::step(int dir) {
  int next = _sel;
  do {
    next = (next + dir + kRows) % kRows;
  } while (!shown(next));
  _sel = next;
}

// #1245: rows whose press steps a value rather than going somewhere or doing something.
// They share one settle-then-save, so walking a row round is one write to flash.
bool SettingsScreen::cycles(int row) {
  return row == NavTextSize || row == MsgTextSize || row == ScreenOff;
}

void SettingsScreen::act() {
  if (!cycles(_sel)) saveCycledIfPending();   // #1238: anything else may leave this screen
  switch (_sel) {
    case Bluetooth:
      if (_task->isBluetoothEnabled()) _task->disableBluetooth(); else _task->enableBluetooth();
      break;
    case NavTextSize: {   // #1238: large, medium, small, and round again
      NodePrefs* prefs = the_mesh.getNodePrefs();
      prefs->ui_text_size = (uint8_t)((prefs->ui_text_size + 1) % kTextSteps);
      _cycled_at = millis() | 1;
      _task->notify(UIEventType::ack);
      break;
    }
    case MsgTextSize: {   // #1362: the same three steps, for the message screens
      NodePrefs* prefs = the_mesh.getNodePrefs();
      prefs->ui_msg_text_size = (uint8_t)((prefs->ui_msg_text_size + 1) % kTextSteps);
      _cycled_at = millis() | 1;
      _task->notify(UIEventType::ack);
      break;
    }
    case ScreenOff:   // #1245: 15s, 30s, 1m, 2m, 5m, and round again
      _task->setAutoOffSecs(nextScreenOffSecs(_task->autoOffSecs()));
      _cycled_at = millis() | 1;
      _task->notify(UIEventType::ack);
      break;
#ifdef PIN_BUZZER
    case Tones:   // #1421
      _task->gotoTones();
      break;
#endif
    case TimeZone:
      _task->gotoZones();
      break;
    case Gps:
      _task->gotoGps();
      break;
    case Battery:
      _task->gotoBattery();
      break;
    case AdvertZeroHop:
    case AdvertFlood:
      if (the_mesh.uiAdvert(_sel == AdvertFlood)) {
        _task->notify(UIEventType::ack);
        _sent_row = _sel;
        _sent_until = millis() + 2000;
      } else {
        _task->showAlert("Advert failed", 1000);
      }
      break;
    case Hibernate:
      _gate = true;
      break;
    case DevicePages:
      _task->gotoTools();
      break;
  }
}

// The design's gate: what happens, then Enter to go ahead or Esc to back out.
int SettingsScreen::drawGate(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  bar(d, kBody, 0, " Hibernate", "");
  line(d, kBody, 1, " radio and screen off");
  line(d, kBody, 2, " until the next reset");
  line(d, kBody, 4, " messages on the badge");
  line(d, kBody, 5, " are cleared");
  fillRow(d, kBody, kListRows);
  line(d, kBody, kListRows, " Enter sleep", true);
  lineRight(d, kBody, kListRows, "Esc no", true);
  return 1000;
}

int SettingsScreen::render(DisplayDriver& d) {
  if (_gate) return drawGate(d);
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  // #1238: the rows that show, so the list can scroll. At the large text size there are
  // more of them than the screen holds.
  uint8_t list[kRows];
  int count = 0, sel = 0;
  for (int r = 0; r < kRows; r++) {
    if (!shown(r)) continue;
    if (r == _sel) sel = count;
    list[count++] = (uint8_t)r;
  }
  const int top = listTop(sel, count, kListRows);
  const bool more_below = count - top > kListRows;

  bar(d, kBody, 0, " Settings", "");
  int right_edge = kScreenPx - kEdgePx;
  if (more_below) {
    markDown(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  if (top > 0) markUp(d, right_edge - 6, 0, true);

  const NodePrefs* prefs = the_mesh.getNodePrefs();
  const bool sent = before(millis(), _sent_until);
  for (int i = 0; i < kListRows && top + i < count; i++) {
    const int r = list[top + i];
    const char* label = "";
    char value[16] = "";   // "No GPS Module" is the longest
    switch (r) {
      case Bluetooth:     label = "Bluetooth"; snprintf(value, sizeof(value), "%s", _task->isBluetoothEnabled() ? "on" : "off"); break;
      case NavTextSize:   label = "Nav text"; snprintf(value, sizeof(value), "%s", textSizeName(prefs->ui_text_size)); break;
      case MsgTextSize:   label = "Message text"; snprintf(value, sizeof(value), "%s", textSizeName(prefs->ui_msg_text_size)); break;
      case ScreenOff:     label = "Screen off"; screenOffName(_task->autoOffSecs(), value, sizeof(value)); break;
#ifdef PIN_BUZZER
      case Tones:         label = "Tones"; TonesScreen::summary(_task, value, sizeof(value)); break;
#else
      case Tones:         break;   // hidden by shown(); never reached
#endif
      case TimeZone:      label = "Time zone"; snprintf(value, sizeof(value), "%s", offband::tz::zone(prefs->ui_tz).name); break;
      case Gps:           label = "GPS"; GpsScreen::summary(_task, value, sizeof(value)); break;
      case Battery:       label = "Battery"; BatteryScreen::summary(_task, value, sizeof(value)); break;
      case AdvertZeroHop: label = "Advert zero-hop"; snprintf(value, sizeof(value), "%s", sent && _sent_row == r ? "sent" : "send"); break;
      case AdvertFlood:   label = "Advert flood"; snprintf(value, sizeof(value), "%s", sent && _sent_row == r ? "sent" : "send"); break;
      case Hibernate:     label = "Hibernate"; break;
      case DevicePages:   label = "Device pages"; break;
    }
    listRow(d, 1 + i, label, value, r == _sel);
  }
  return sent ? 250 : 1000;
}

bool SettingsScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  const bool from_button = _task->buttonModel();   // #2845: SW1's one-button model
  if (_gate) {
    if (key == KEY_ENTER) {
      // A hold on SW1 is still down: wait for its release, as the old hibernate page
      // did. A key from the keyboard can go now.
      // #2845: any physical button, the joystick's included, is still down here.
      if (!_task->inputFromKeyboard()) _shutdown_pending = true; else _task->shutdown();
    } else if (key == KEY_CANCEL || (from_button && key == KEY_NEXT)) {
      _gate = false;
    }
    return true;
  }
  if (from_button) {   // SW1 walks the list; a hold picks
    if (key == KEY_NEXT) step(1);
    else if (key == KEY_PREV) step(-1);
    else if (key == KEY_ENTER) act();
    // #1590: a back-out must NOT be swallowed. This branch used to return true for every
    // button event, so on a badge with no keyboard fitted nothing ever reached the
    // dispatcher's Esc ladder and Settings had no exit. The keyboard path below has always
    // let an unhandled key fall through; this is the same courtesy, and it keeps what was
    // cycled first, exactly as that path does (#1238).
    else if (keynav::backsOut(key)) { saveCycledIfPending(); return false; }
    return true;
  }
  switch (key) {
    case KEY_UP:    step(-1); return true;
    case KEY_DOWN:  step(1); return true;
    case KEY_ENTER: act(); return true;
    default:
      saveCycledIfPending();   // #1238: Esc leaves for Status, so keep what was cycled
      return false;
  }
}

void SettingsScreen::saveCycledIfPending() {
  if (_cycled_at == 0) return;
  _cycled_at = 0;
  the_mesh.savePrefs();
}

void SettingsScreen::poll() {
  if (_shutdown_pending && !_task->isButtonPressed()) _task->shutdown();
  // #1238, #1245: once the cycling has settled, one write covers whatever was stepped.
  if (_cycled_at != 0 && millis() - _cycled_at > kCycleSettleMs) saveCycledIfPending();
}

// ---- Battery (#1254) -------------------------------------------------------------------

void BatteryScreen::summary(UITask* task, char* out, size_t n) {
  snprintf(out, n, "%d%%",
           batteryPct(task->smoothedBattMilliVolts(), task->battFullMilliVolts()));
}

int BatteryScreen::render(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  char buf[24], part[16], volts[offband::kVoltsTextLen];
  summary(_task, part, sizeof(part));
  bar(d, kBody, 0, " Battery", part);

  // #2669: volts, the one on-screen form ("3.93 V"); the log keeps millivolts.
  offband::formatVolts(_task->smoothedBattMilliVolts(), volts, sizeof(volts));
  snprintf(buf, sizeof(buf), " reading %s", volts);
  line(d, kBody, 1, buf);

  // Where 100% is, and how the badge came by it. The preference is 0 until something is
  // learned or pinned, which is what tells "default" from the other two.
  const NodePrefs* prefs = the_mesh.getNodePrefs();
  offband::formatVolts(_task->battFullMilliVolts(), volts, sizeof(volts));
  snprintf(buf, sizeof(buf), " 100%% at %s", volts);
  line(d, kBody, 2, buf);
  snprintf(buf, sizeof(buf), " %s",
           offband::fullPointSourceName(prefs->batt_full_mv, _task->battFullIsUserSet()));
  line(d, kBody, 3, buf);

  // The actions sit at the foot, as the GPS screen's do. There is nothing to hand back
  // until something has been learned or pinned.
  if (canClear()) {
    listRow(d, kListRows - 1, "Back to auto", "", _sel == BackToAuto);
  } else {
    _sel = SetHere;
  }
  listRow(d, kListRows, "Set 100% here", "", _sel == SetHere);
  return 1000;
}

// Read from the preference, not from what the last render happened to draw -- a key can
// arrive before the first render, and a flag written by one and read by the other is
// stale exactly then.
bool BatteryScreen::canClear() const { return the_mesh.getNodePrefs()->batt_full_mv != 0; }

void BatteryScreen::act() {
  if (_sel == BackToAuto) {
    _task->clearBattFullMilliVolts();
    _task->notify(UIEventType::ack);
    _sel = SetHere;
    return;
  }
  // Pinning a reading that is not a plausible full cell would leave the bar meaningless.
  // The task decides; the screen says which way it was wrong, because "not charged" is
  // false for a reading that came back too high.
  const uint16_t mv = _task->smoothedBattMilliVolts();
  if (_task->setBattFullMilliVolts(mv)) {
    _task->notify(UIEventType::ack);
  } else {
    _task->showAlert(mv > offband::FullPointLearner::kCeilMv ? "Reading too high"
                                                             : "Not charged yet", 1200);
  }
}

bool BatteryScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  const bool from_button = _task->buttonModel();   // #2845: SW1's one-button model
  if (key == KEY_UP || key == KEY_DOWN || (from_button && (key == KEY_NEXT || key == KEY_PREV))) {
    // Two rows at most: a move goes to the other one, when it's on the screen.
    _sel = (_sel == SetHere && canClear()) ? BackToAuto : SetHere;
    return true;
  }
  if (key == KEY_ENTER) {
    act();
    return true;
  }
  // Esc: back to Settings. #1590: `return from_button` swallowed a back-out that arrived
  // FROM the button -- which on a unit with no keyboard fitted is the only kind there is,
  // so this screen had no exit at all there. Let a back-out through whatever sent it.
  if (keynav::backsOut(key)) return false;
  return from_button;
}

// ---- Time zone picker (#1233) ----------------------------------------------------------

void ZonePickerScreen::begin() {
  _suggested = GpsScreen::suggestedZone(_task);
  const int current = the_mesh.getNodePrefs()->ui_tz;
  _sel = offband::tz::isSet(current) ? current : (offband::tz::isSet(_suggested) ? _suggested : offband::tz::kUtc);
}

int ZonePickerScreen::render(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  namespace tz = offband::tz;
  const int count = tz::kZoneCount;
  int top = listTop(_sel, count, kListRows);
  const bool more_below = count - top > kListRows;
  if (more_below) top = listTop(_sel, count, kListRows - 1);
  bar(d, kBody, 0, " Time zone", "");
  int right_edge = kScreenPx - kEdgePx;
  if (more_below) {
    markDown(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  if (top > 0) markUp(d, right_edge - 6, 0, true);

  const int current = the_mesh.getNodePrefs()->ui_tz;
  const uint32_t now = rtc_clock.getCurrentTime();
  for (int r = 0; r < kListRows && top + r < count; r++) {
    const int z = top + r;
    const int row = 1 + r;
    const bool selected = (z == _sel);
    char left[16], right[16], offset[8];
    snprintf(left, sizeof(left), " %s", tz::zone(z).name);
    if (!tz::isSet(z)) {
      snprintf(right, sizeof(right), "ages");
    } else {
      tz::formatOffset(tz::offsetMinutes(z, now), offset, sizeof(offset));
      const char* mark = (z == current) ? "now " : (z == _suggested ? "gps " : "");
      snprintf(right, sizeof(right), "%s%s", mark, offset);
    }
    if (selected) fillRow(d, kBody, row);
    line(d, kBody, row, left, selected);
    lineRight(d, kBody, row, right, selected);
  }
  if (more_below) {
    dark(d);
    d.fillRect(0, kScreenRowsPx - 4, kScreenPx, 4);
    lit(d);
  }
  return 1000;
}

bool ZonePickerScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  const int count = offband::tz::kZoneCount;
  const bool from_button = _task->buttonModel();   // #2845: SW1's one-button model
  if ((from_button && key == KEY_NEXT) || key == KEY_DOWN) {
    _sel = (_sel + 1) % count;
    return true;
  }
  if ((from_button && key == KEY_PREV) || key == KEY_UP) {
    _sel = (_sel + count - 1) % count;
    return true;
  }
  if (key == KEY_ENTER) {
    NodePrefs* prefs = the_mesh.getNodePrefs();
    if (prefs->ui_tz != (uint8_t)_sel) {   // a flash write only for a change
      prefs->ui_tz = (uint8_t)_sel;
      the_mesh.savePrefs();
    }
    _task->gotoSettings();
    return true;
  }
  return false;   // Esc: back to Settings, unchanged
}

// ---- Tones (#1421) ---------------------------------------------------------------------

#ifdef PIN_BUZZER

// Settings' own row shows the DM tune: the owner's call, over a count, because a count
// is not something you would act on.
// The scope row, the six event rows, then Custom (#1468, #1476).
static constexpr int kTonesCustomRow = offband::kToneEventRowCount + 1;
static constexpr int kTonesRowCount = offband::kToneEventRowCount + 2;

void TonesScreen::summary(UITask* task, char* out, size_t n) {
  (void)task;
  const uint8_t id = offband::effectiveTone(the_mesh.getNodePrefs(),
                                            offband::ToneEvent::ContactMessage);
  // #1475: one label resolver for builtins and slots alike. A name is absent only for an
  // id that names nothing in this build -- an empty slot, or a tune from a longer table
  // after a downgrade. Say so rather than showing blank.
  char label[offband::kMaxSlotName + 1];
  offband::tuneLabel(the_mesh.dataStore(), id, label, sizeof(label));
  snprintf(out, n, "%s", label[0] != 0 ? label : "custom");
}

int TonesScreen::render(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  const int count = kTonesRowCount;
  int top = listTop(_sel, count, kListRows);
  const bool more_below = count - top > kListRows;
  if (more_below) top = listTop(_sel, count, kListRows - 1);

  bar(d, kBody, 0, " Tones", "");
  int right_edge = kScreenPx - kEdgePx;
  if (more_below) {
    markDown(d, right_edge - 6, 0, true);
    right_edge -= 7;
  }
  if (top > 0) markUp(d, right_edge - 6, 0, true);

  const NodePrefs* prefs = the_mesh.getNodePrefs();
  for (int r = 0; r < kListRows && top + r < count; r++) {
    const int i = top + r;
    if (i == kScopeRow) {
      // #1468: the gate above all six, and the only on-device way to reach it. It sits
      // first because the six rows below it cannot make a sound while it says Off.
      listRow(d, 1 + r, "Sound", offband::notifyScopeLabel(prefs->notify_scope),
              i == _sel);
      continue;
    }
    if (i == kTonesCustomRow) {
      char count[12];
      CustomTunesScreen::summary(_task, count, sizeof(count));
      listRow(d, 1 + r, "Custom", count, i == _sel);
      continue;
    }
    const offband::ToneEventRow& row = offband::kToneEventRows[i - 1];
    const uint8_t id = offband::effectiveTone(prefs, row.event);
    char label[offband::kMaxSlotName + 1];
    offband::tuneLabel(the_mesh.dataStore(), id, label, sizeof(label));
    listRow(d, 1 + r, row.label, label[0] != 0 ? label : "custom", i == _sel);
  }
  return 1000;
}

bool TonesScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  const int count = kTonesRowCount;
  const bool from_button = _task->buttonModel();   // #2845: SW1's one-button model
  if ((from_button && key == KEY_NEXT) || key == KEY_DOWN) {
    _sel = (_sel + 1) % count;
    return true;
  }
  if ((from_button && key == KEY_PREV) || key == KEY_UP) {
    _sel = (_sel + count - 1) % count;
    return true;
  }
  if (key == KEY_ENTER) {
    if (_sel == kScopeRow) {
      cycleScope();
      return true;
    }
    if (_sel == kTonesCustomRow) {
      _task->gotoCustomTunes();
      return true;
    }
    _task->gotoTonePicker(offband::kToneEventRows[_sel - 1].event);
    return true;
  }
  return false;   // Esc: back to Settings
}

// #1468. Three things have to move together, which is why this is not three lines at the
// call site: the gate, the driver, and the pref that survives a reboot. The 0xC5 handler
// already did exactly this on the way in; nothing did it on the way out, and that is what
// stranded a badge -- a client that set Off also muted the buzzer, and no gesture on the
// device could un-mute it.
void TonesScreen::cycleScope() {
  NodePrefs* prefs = the_mesh.getNodePrefs();
  const uint8_t want = offband::nextNotifyScope(prefs->notify_scope);
  const uint8_t quiet = offband::quietForScope(want);
  prefs->notify_scope = want;
  prefs->buzzer_quiet = quiet;
  const bool saved = the_mesh.savePrefs();   // #1194: false when the store could not write
  // The DRIVER, not just the pref -- the #510 lesson, logged in applyBuzzerMute's own
  // comment: recording the value and leaving the hardware muted until the next reboot is
  // the bug this call exists to prevent. Applied even when the save failed, so what the
  // badge DOES matches the value it is showing.
  _task->applyBuzzerMute(quiet != 0);
  if (!saved) {
    // Do not claim success. The scope is live for this session but will not survive a
    // reboot, and a user who was just stranded silent deserves to know that rather than
    // discover it the next time the badge comes up.
    _task->showAlert("Sound not saved", 1500);
    return;
  }
  // Audible proof the buzzer is back, on any scope that can sound. Coming off Off is
  // exactly the moment a user needs to know the badge works rather than take it on trust.
  //
  // A FIXED tune, not the user's Ack tune. Silent is a real choice someone makes -- two
  // events ship defaulting to it -- and confirming "sound is on" with a tune that may be
  // silence would read as the control having done nothing, which is the very failure this
  // whole issue is about. kTuneTick is the shortest entry in the table and test_tunes
  // pins that every listed tune but Silent has a melody.
  if (quiet == 0) {
    _task->previewTune(offband::kTuneTick);
  }
}

// The picker. ZonePickerScreen's shape -- the owner's "fixed option list" archetype --
// with a preview as the selection moves.
// #1525: conversation mode, which is the same question as "is the Default row shown".
bool TonePickerScreen::withDefault() const { return _task->tonePickerChannel() >= 0; }

uint8_t TonePickerScreen::selectedId() const {
  return offband::tonePickerIdAt(withDefault(), _row);
}

// What the Default row stands for: the tune a conversation that has chosen nothing plays.
// That is the global tune for the event the picker was opened against, which is exactly
// what notifyChannel() falls back to (#1524) -- the same chain, read from the other end.
uint8_t TonePickerScreen::inheritedId() const {
  return offband::effectiveTone(the_mesh.getNodePrefs(), _task->tonePickerEvent());
}

int TonePickerScreen::currentSlot() const {
  if (!withDefault()) return -1;
  mesh::GroupChannel g;
  memcpy(g.secret, _subject, sizeof(g.secret));
  return the_mesh.findChannelIdx(g);
}

// What "now" marks: the tune this subject actually plays today.
uint8_t TonePickerScreen::effectiveId() const {
  const int slot = currentSlot();
  if (slot < 0) return inheritedId();
  ChannelDetails ch;
  if (!the_mesh.getChannel((uint8_t)slot, ch)) return inheritedId();
  return offband::resolveChannelTune(ch.tune, inheritedId());
}

void TonePickerScreen::begin() {
  const bool with_default = withDefault();

  // #1525: remember WHICH conversation by its secret, which is what identifies a
  // channel. Everything after this re-resolves the slot from it.
  memset(_subject, 0, sizeof(_subject));
  ChannelDetails ch;
  if (with_default && the_mesh.getChannel((uint8_t)_task->tonePickerChannel(), ch)) {
    memcpy(_subject, ch.channel.secret, sizeof(_subject));
  }

  // Which tune to open ON. For an event, the tune in use. For a conversation, the
  // conversation's OWN choice -- kTuneUnset when it has made none, which is the Default
  // row, rather than the tune it happens to inherit. Both would audition the same thing;
  // only Default says "nothing is set here", which is what someone has to see before
  // Enter means anything to them.
  const uint8_t open_on = with_default ? offband::decodeChannelTune(ch.tune) : effectiveId();

  if (with_default && open_on == offband::kTuneUnset) {
    _row = offband::kTonePickerDefaultRow;
  } else {
    // An id the picker does not list -- past the table, an empty slot, or a deliberately
    // un-named builtin -- opens on Silent instead. Opening decides what gets AUDITIONED,
    // which is why the rule is a function and not an expression here (#1467), and why it
    // takes the store now that a slot can be the tune in use (#1475).
    //
    // pickerRowFor only ever returns a LISTED id, so tonePickerRowFor always has a row
    // for it; the guard is for a future caller, not for a reachable case today.
    const int row = offband::tonePickerRowFor(
        with_default, offband::pickerRowFor(the_mesh.dataStore(), open_on));
    _row = row < 0 ? 0 : row;
  }
  normalizeSel();
  _note = "";
  _note_until = 0;
  // #1467: audition on arrival. This is also the only place the picker can tell you the
  // buzzer is globally off, since the refusal comes back from the audition -- without
  // it, a muted badge shows a normal-looking picker and stays silent whatever you pick.
  audition();
}

void TonePickerScreen::normalizeSel() {
  const bool with_default = withDefault();
  const int count = offband::tonePickerRowCount(with_default);
  if (_row < 0 || _row >= count) _row = 0;
  for (int tries = 0; tries < count; tries++) {
    // Default is always drawn, so it never needs stepping over.
    if (with_default && _row == offband::kTonePickerDefaultRow) return;
    if (offband::tuneIsListed(the_mesh.dataStore(), selectedId())) return;
    _row = (_row + 1) % count;
  }
  // Unreachable: Silent is always listed, and in conversation mode so is Default.
  _row = offband::tonePickerRowFor(with_default, offband::kTuneSilent);
  if (_row < 0) _row = 0;
}

int TonePickerScreen::render(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  // Before laying anything out: the selection must be on a row this render will draw.
  normalizeSel();
  // #1475: builtins first, then the eight slots. Unfilled slots and un-named builtins
  // are skipped when drawing and stepped over when navigating, so the list is as long as
  // what actually exists rather than always showing eight empty rows.
  const bool with_default = withDefault();
  const int count = offband::tonePickerRowCount(with_default);
  int top = listTop(_row, count, kListRows);
  const bool more_below = count - top > kListRows;
  if (more_below) top = listTop(_row, count, kListRows - 1);

  // The title names the event being edited, so three levels deep still says where it is.
  // 24 rather than the 19 the longest current label needs: test_tone_slots caps a label
  // at 12 characters, so " <label> tone" cannot exceed 19 without that test failing
  // first. The headroom is so a reader does not have to know that to trust the buffer.
  //
  // #1525: in conversation mode it names the CONVERSATION instead. "Channel tone" three
  // levels down would not say which channel, which is the whole reason the owner put
  // this on the conversation rather than in Settings. The name is cut to 14 so
  // "#<name> tone" still fits the 21 columns of the title face.
  char title[40];
  if (with_default) {
    ChannelDetails ch;
    char shown[32] = "";
    const int slot = currentSlot();
    if (slot >= 0 && the_mesh.getChannel((uint8_t)slot, ch)) {
      d.translateUTF8ToBlocks(shown, ch.name, sizeof(shown));
    }
    // %.14s is a byte count, and that is safe here: translateUTF8ToBlocks emits exactly
    // one byte per character -- ASCII, or a single CP437 block for anything above it --
    // which BadgeLayout.h states as the invariant for all display-ready text. So this
    // cannot split a character.
    snprintf(title, sizeof(title), " #%.14s tone", shown);
  } else {
    snprintf(title, sizeof(title), " %s tone",
             offband::kToneEventRows[(size_t)_task->tonePickerEvent()].label);
  }
  const bool noting = _note[0] != 0 && millis() < _note_until;
  bar(d, kBody, 0, title, noting ? _note : "");
  if (!noting) {
    int right_edge = kScreenPx - kEdgePx;
    if (more_below) {
      markDown(d, right_edge - 6, 0, true);
      right_edge -= 7;
    }
    if (top > 0) markUp(d, right_edge - 6, 0, true);
  }

  const uint8_t current = effectiveId();
  for (int r = 0; r < kListRows && top + r < count; r++) {
    const int row = top + r;
    char name[offband::kMaxSlotName + 1];
    // #1525: Default shows what it resolves to rather than "now". "now" belongs on the
    // row of the tune actually playing -- which, for a conversation that has chosen
    // nothing, IS the inherited one, so the two together read as "Default -> Kerplop"
    // with Kerplop marked. Marking Default as well would say the same thing twice and
    // cost the only slot that can name the inherited tune.
    if (with_default && row == offband::kTonePickerDefaultRow) {
      char inherited[offband::kMaxSlotName + 1];
      if (offband::tuneLabel(the_mesh.dataStore(), inheritedId(), inherited,
                             sizeof(inherited)) == 0) {
        inherited[0] = '\0';
      }
      listRow(d, 1 + r, "Default", inherited, row == _row);
      continue;
    }
    const uint8_t id = offband::tonePickerIdAt(with_default, row);
    // Empty: an un-listed builtin (#1422), or a slot with nothing in it. Both stay out.
    if (offband::tuneLabel(the_mesh.dataStore(), id, name, sizeof(name)) == 0) continue;
    listRow(d, 1 + r, name, id == current ? "now" : "", row == _row);
  }
  return noting ? 250 : 1000;
}

// Preview priority, so a message arriving mid-audition wins -- and BOTH refusals get
// words, because a silent picker with no explanation reads as broken. Distinguishing
// them is the entire reason play() returns a reason rather than a bool (#1417).
void TonePickerScreen::audition() {
  // #1525: Default auditions what it RESOLVES to. Hearing nothing on the Default row
  // would read as "Default means silence", which is the one thing it does not mean.
  const uint8_t id = selectedId();
  switch (_task->previewTune(id == offband::kTuneUnset ? inheritedId() : id)) {
    case offband::TonePlay::RefusedQuiet:
      _note = "Buzzer: OFF";
      _note_until = millis() + 1200;
      break;
    case offband::TonePlay::RefusedBusy:
      // A real notification is sounding. The selection still moves; only the audition
      // is skipped, which is the trade the priority rule exists to make.
      _note = "busy";
      _note_until = millis() + 1200;
      break;
    case offband::TonePlay::Played:
    case offband::TonePlay::NotFound:   // previewTune folds this into Played
      break;
  }
}

// #1525: write the highlighted choice. A flash write only for a change, as the zone
// picker does.
void TonePickerScreen::commit() {
  const int slot = currentSlot();
  if (!withDefault()) {
    NodePrefs* prefs = the_mesh.getNodePrefs();
    // Note this compares the STORED value, not the effective one: choosing the tune that
    // is already playing by default is a real change, because it pins it against a later
    // firmware's default.
    const uint8_t id = selectedId();
    if (offband::storedTone(prefs, _task->tonePickerEvent()) != id) {
      if (offband::setStoredTone(prefs, _task->tonePickerEvent(), id)) the_mesh.savePrefs();
    }
    return;
  }
  // The channel was deleted or replaced while the picker was open. Write nothing: the
  // slot may now hold a different conversation, and setting a tune on one nobody was
  // looking at is worse than losing the keypress.
  if (slot < 0) return;
  // Default is kTuneUnset, which encodeChannelTune turns into the stored "no choice" --
  // so choosing Default clears the conversation's tune through the same call that sets
  // one, rather than through a separate un-set path.
  the_mesh.setChannelTune((uint8_t)slot, offband::encodeChannelTune(selectedId()));
}

bool TonePickerScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  const bool with_default = withDefault();
  const int count = offband::tonePickerRowCount(with_default);
  const bool from_button = _task->buttonModel();   // #2845: SW1's one-button model

  const bool down = (from_button && key == KEY_NEXT) || key == KEY_DOWN;
  const bool up = (from_button && key == KEY_PREV) || key == KEY_UP;
  if (down || up) {
    // Step over anything the menu does not list, so an un-listed tune cannot be
    // selected by walking onto it. Default is always listed.
    const int dir = down ? 1 : -1;
    for (int tries = 0; tries < count; tries++) {
      _row = (_row + dir + count) % count;
      if (with_default && _row == offband::kTonePickerDefaultRow) break;
      if (offband::tuneIsListed(the_mesh.dataStore(), selectedId())) break;
    }
    audition();
    return true;
  }
  if (key == KEY_ENTER) {
    commit();
    // #1525: back where it was opened from -- the conversation, or Tones. Esc goes
    // through the same function, so the two cannot disagree about where "back" is.
    _task->leaveTonePicker();
    return true;
  }
  return false;   // Esc: back where it came from, unchanged
}

void CustomTunesScreen::summary(UITask* task, char* out, size_t n) {
  (void)task;
  snprintf(out, n, "%u of %u", (unsigned)offband::filledSlotCount(the_mesh.dataStore()),
           (unsigned)offband::kSlotCount);
}

void CustomTunesScreen::begin() {
  _sel = 0;
  _note = "";
  _note_until = 0;
  // #1476 review: the name cache is invalidated by this firmware's own writers, which is
  // every writer that exists today -- the app push in #1478 goes through the same save.
  // But a cache whose correctness rests on "nobody else ever touches those files" is a
  // promise about the future, so re-read on entry. It costs eight reads per visit to this
  // screen rather than per render, and bounds any staleness to one screen visit.
  offband::invalidateSlotNames();
  audition();   // #1467's lesson: arriving silently means never hearing what is here
}

// Same shape as the tune picker's audition, and the same reason: both refusals get words,
// because a silent list with no explanation reads as broken.
void CustomTunesScreen::audition() {
  if (!offband::slotIsFilled(the_mesh.dataStore(), (uint8_t)_sel)) return;   // nothing to hear
  switch (_task->previewTune(offband::slotIdAt((uint8_t)_sel))) {
    case offband::TonePlay::RefusedQuiet:
      _note = "Buzzer: OFF";
      _note_until = millis() + 1200;
      break;
    case offband::TonePlay::RefusedBusy:
      _note = "busy";
      _note_until = millis() + 1200;
      break;
    case offband::TonePlay::Played:
    case offband::TonePlay::NotFound:
      break;
  }
}

int CustomTunesScreen::render(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  const int count = (int)offband::kSlotCount;
  int top = listTop(_sel, count, kListRows);
  const bool more_below = count - top > kListRows;
  if (more_below) top = listTop(_sel, count, kListRows - 1);

  const bool noting = _note[0] != 0 && millis() < _note_until;
  bar(d, kBody, 0, " Custom tunes", noting ? _note : "");
  if (!noting) {
    int right_edge = kScreenPx - kEdgePx;
    if (more_below) {
      markDown(d, right_edge - 6, 0, true);
      right_edge -= 7;
    }
    if (top > 0) markUp(d, right_edge - 6, 0, true);
  }

  for (int r = 0; r < kListRows && top + r < count; r++) {
    const int i = top + r;
    // "1 Nokia" / "4 (empty)". The number is part of the LABEL rather than a separate
    // column so a long tune name has the whole row to use, and an empty slot still reads
    // as a slot rather than as a blank line.
    // "<n> <name>" or "<n> (empty)". Sized from its parts rather than a magic number,
    // and the assertion is what makes the size honest: a two-digit slot count still
    // fits, a three-digit one would not, and review was right that the original 4 was
    // a number nobody could check.
    static_assert(offband::kSlotCount < 100, "a slot number wider than two digits needs a wider row buffer");
    constexpr size_t kNumWidth = 2;        // digits in the largest slot number
    constexpr size_t kEmptyWidth = 7;      // " (empty)" minus the space, plus slack
    char label[kNumWidth + 1 + offband::kMaxSlotName + kEmptyWidth + 1];
    char name[offband::kMaxSlotName + 1];
    if (offband::slotNameCached(the_mesh.dataStore(), (uint8_t)i, name, sizeof(name)) > 0) {
      snprintf(label, sizeof(label), "%d %s", i + 1, name);
    } else {
      snprintf(label, sizeof(label), "%d (empty)", i + 1);
    }
    listRow(d, 1 + r, label, "", i == _sel);
  }
  return noting ? 250 : 1000;
}

bool CustomTunesScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  const int count = (int)offband::kSlotCount;
  const bool from_button = _task->buttonModel();   // #2845: SW1's one-button model

  const bool down = (from_button && key == KEY_NEXT) || key == KEY_DOWN;
  const bool up = (from_button && key == KEY_PREV) || key == KEY_UP;
  if (down || up) {
    // Every slot is a row here, filled or not -- unlike the tune picker, which hides what
    // cannot be chosen. An empty slot is exactly what you navigate to in order to fill it.
    _sel = (_sel + (down ? 1 : count - 1)) % count;
    audition();
    return true;
  }
#if UI_HAS_CARDKB
  if (key == KEY_ENTER) {
    _task->gotoRtttlEdit((uint8_t)_sel);   // #1477: filled or empty, Enter edits it
    return true;
  }
#endif
  // Review read the bare `return false` as abdicating keys to a parent that might do
  // something surprising with them. It cannot: the only fallback in UITask::loop() is
  // guarded by `keynav::backsOut((uint8_t)c)`, so an unhandled key does nothing at all,
  // and returning false is exactly what Esc NEEDS in order to reach the back-out routing.
  return false;   // Esc: back to Tones
}

#if UI_HAS_CARDKB   // #1788: the editor is typed entry, so it is the keyboard's
// The editor pins the FIXED face, and that is a correctness requirement rather than a
// preference. Wrapping at a column count is only right when every character is the same
// width; bodyFaceFor() returns a PROPORTIONAL face at the medium and small text sizes
// (Org_01, TomThumb), so laying the string out as row * cols would drift against what is
// actually drawn. The display's own 6 x 8 font gives 128 / 6 = 21 exact columns.
static constexpr int kEditCols = kScreenPx / 6;
static_assert(kEditCols == 21, "the editor's wrap assumes the fixed 6 px face");

void RtttlEditScreen::note(const char* text) {
  _note = text;
  _note_until = millis() + 1500;
}

// Keep the end of the text in view: that is where every edit happens, since there is no
// cursor to move. Up and Down scroll back to read what was typed earlier, and the next
// keystroke snaps back here.
void RtttlEditScreen::follow() {
  const int rows = rowsFor(fixedFace()) - 2;   // the title row and the key-hint row
  // Not _line.rows(): the cursor needs a row of its own when the last line is exactly
  // full, and rows() answers how many rows the TEXT occupies. length/cols + 1 counts the
  // row the cursor is on, which is 1 for an empty line and 2 at exactly 21 characters.
  const int last = (int)(_line.length() / kEditCols);
  _top_row = last - (rows - 1);
  if (_top_row < 0) _top_row = 0;
}

void RtttlEditScreen::begin(uint8_t slot_index) {
  _slot = slot_index;
  _line.clear();
  _note = "";
  _note_until = 0;
  _confirm_delete = false;
  // Load what is there. Through readSlotRtttl and NOT the playback stage, so opening the
  // editor cannot disturb a tune that is sounding.
  char existing[offband::kMaxRtttl + 1];
  if (offband::readSlotRtttl(the_mesh.dataStore(), slot_index, existing, sizeof(existing)) > 0) {
    // LineEdit has no setter, and it does not need one: apply() takes exactly the
    // printable range RTTTL occupies, so feeding the string through it reuses the one
    // tested path rather than adding a second way to fill the buffer.
    for (size_t i = 0; existing[i] != 0; i++) _line.apply((uint8_t)existing[i]);
  }
  follow();
}

int RtttlEditScreen::render(DisplayDriver& d) {
  const Face& kBody = fixedFace();
  const int rows = rowsFor(kBody) - 2;   // the title row and the key-hint row

  char title[24];
  snprintf(title, sizeof(title), " Slot %u", (unsigned)(_slot + 1));
  const bool noting = _note[0] != 0 && millis() < _note_until;
  char right[12];
  snprintf(right, sizeof(right), "%u/%u", (unsigned)_line.length(), (unsigned)offband::kMaxRtttl);
  bar(d, kBody, 0, title, noting ? _note : right);

  // Rows including the cursor's own -- see follow(). Review caught the cursor vanishing
  // at exactly 21 characters, where the text filled the row and nothing was left to draw
  // it on: for an editor with no other cursor movement that is the one indicator that
  // must never blink out.
  const int total = (int)(_line.length() / kEditCols) + 1;
  // Clamp to [0, total - rows], not [0, total - 1]: the old clamp let Down scroll the
  // text off the top one row at a time until the screen was blank, which reads as the
  // text having vanished.
  const int max_top = total > rows ? total - rows : 0;
  if (_top_row > max_top) _top_row = max_top;
  if (_top_row < 0) _top_row = 0;

  for (int r = 0; r < rows; r++) {
    const int row = _top_row + r;
    if (row >= total) break;
    char text[kEditCols + 2];
    const size_t n = _line.window((size_t)row * kEditCols, kEditCols, text, sizeof(text) - 1);
    // The cursor sits at the end of the text -- the only place an edit can land -- and
    // the row count above guarantees that row exists even when the text filled the last.
    if (row == total - 1) {
      text[n] = '_';
      text[n + 1] = 0;
    }
    line(d, kBody, 1 + r, text);
  }

  // The keys, because three of them are arrows doing things no arrow obviously does.
  line(d, kBody, 1 + rows, "Ret save <clr >play");
  return noting ? 250 : 500;
}

bool RtttlEditScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;

  // A pending delete confirmation survives nothing but a second Enter.
  if (key != KEY_ENTER) _confirm_delete = false;

  if (key == KEY_UP) {
    if (_top_row > 0) _top_row--;
    return true;
  }
  if (key == KEY_DOWN) {
    _top_row++;   // render clamps, so there is one place that knows the row count
    return true;
  }
  if (key == KEY_LEFT) {
    // Clear, not a cursor move. A typo in character twelve of a 218-character string
    // would otherwise cost two hundred backspaces, which is the cost the owner accepted
    // on the understanding that restarting is one key.
    _line.clear();
    follow();
    note("cleared");
    return true;
  }
  if (key == KEY_RIGHT) {
    // Hear it before committing it. Staged as a copy: the player keeps the pointer and
    // the next keystroke would otherwise mutate the tune underneath it.
    const offband::RtttlProblem p = offband::rtttlProblem(_line.text());
    if (_line.length() == 0) {
      note("empty");
    } else if (p != offband::RtttlProblem::Ok) {
      note(offband::rtttlProblemText(p));
    } else {
      const char* staged = offband::stageTextForPlayback(_line.text());
      if (staged != nullptr) _task->playStagedTune(staged);
    }
    return true;
  }
  if (key == KEY_ENTER) {
    // An empty line deletes the slot -- but not on one keystroke. Review was right that
    // Clear is instant and Enter is next to it, so a slipped thumb could destroy a
    // carefully typed 218-character tune with no confirmation and no undo. A second
    // Enter is the confirmation; anything else, Esc included, abandons it.
    if (_line.length() == 0) {
      if (!_confirm_delete) {
        _confirm_delete = true;
        note("Enter again: delete");
        return true;
      }
      _confirm_delete = false;
      if (offband::clearSlot(the_mesh.dataStore(), _slot)) {
        _task->cancelTuneSlotPush();   // #1478: a push in flight must not undo this
        _task->gotoCustomTunes();
      } else {
        note("not saved");
      }
      return true;
    }
    const offband::RtttlProblem p = offband::rtttlProblem(_line.text());
    if (p != offband::RtttlProblem::Ok) {
      // Refused, with the reason named. A saved-but-broken slot would resolve to silence
      // at notification time, which is the hardest kind of fault to trace -- and exactly
      // the confusion #1467 and #1468 came out of.
      note(offband::rtttlProblemText(p));
      return true;
    }
    if (!offband::saveSlotRtttl(the_mesh.dataStore(), _slot, _line.text())) {
      note("not saved");
      return true;
    }
    _task->cancelTuneSlotPush();   // #1478: a push in flight must not undo this
    // Saved. Play it once, from the slot now that it is on disk, so what is heard is what
    // was stored rather than what is in the editor.
    _task->playTuneById(offband::slotIdAt(_slot), offband::TonePriority::Preview);
    _task->gotoCustomTunes();
    return true;
  }
  // Text: printables, Backspace, and Tab as a space. Everything else, Esc included, goes
  // back to the dispatcher.
  if (_line.apply(key)) {
    follow();
    return true;
  }
  return false;
}
#endif  // UI_HAS_CARDKB

#endif  // PIN_BUZZER

// ---- GPS (#1235) -----------------------------------------------------------------------

void GpsScreen::summary(UITask* task, char* out, size_t n) {
  // #1557: a sleeping badge is not an off badge, and formatGpsState() cannot tell them
  // apart -- it would call both "off". Under Power save the receiver is dark most of the
  // time, so "off" there would be wrong far more often than right. Say "save <when>"
  // instead, which also feeds the Settings GPS row.
  const offband::GpsActivity act = the_mesh.gpsActivity();
  if (act == offband::GpsActivity::Sleeping || act == offband::GpsActivity::BackedOff) {
    char when[8];
    badgeui::formatShortDuration(the_mesh.gpsWaitRemainingS(), when, sizeof(when));
    snprintf(out, n, "save %s", when);
    return;
  }
  LocationProvider* gps = liveGps(task);
  if (gps == nullptr) {
    // #2430: an unpowered receiver reads from the setting: "off" only when it is set Off.
    offband::formatGpsDark(the_mesh.gpsMode(), act, the_mesh.gpsWaitRemainingS(), out, n);
    return;
  }
  const bool fix = gps->isValid();
  formatGpsState(true, gpsModuleFound(), fix, fix ? gps->satellitesCount() : 0, out, n);
}

int GpsScreen::suggestedZone(UITask* task) {
  LocationProvider* gps = liveGps(task);
  if (gps == nullptr || !gps->isValid()) return offband::tz::kNotSet;
  return offband::tz::suggest(gps->getLatitude() / 1000000.0, gps->getLongitude() / 1000000.0);
}

int GpsScreen::pending() const {
  const int zone = suggestedZone(_task);
  return (offband::tz::isSet(zone) && zone != the_mesh.getNodePrefs()->ui_tz) ? zone : offband::tz::kNotSet;
}

void GpsScreen::begin() {
  _use_shown = offband::tz::isSet(pending());   // as the first render will draw it
  _sel = _use_shown ? UseZone : Power;
}

void GpsScreen::act() {
  if (_sel == Power) {
    // #1557: cycle the mode, and ALWAYS write it -- even when the cycle lands back on the
    // mode already in effect, and even when nothing about it has changed.
    //
    // This is the one place the "only save on a change" pattern from #1525's tone picker
    // must NOT be copied. setGpsMode() bumps the generation counter, which re-arms the
    // power machine: clearing its failure count and attempting at once. That is the only
    // way out of a four-hour backoff for someone standing outside wondering why their
    // badge has given up, and it is why the counter exists at all.
    the_mesh.setGpsMode(offband::nextGpsMode(the_mesh.gpsMode(),
                                             MyMesh::gpsPowerSaveAvailable()),
                        "badge GPS screen");
    _task->notify(UIEventType::ack);
    return;
  }
  // Checked again: the fix can go between a render and the key.
  const int zone = pending();
  if (offband::tz::isSet(zone)) {
    the_mesh.getNodePrefs()->ui_tz = (uint8_t)zone;
    the_mesh.savePrefs();
    _task->notify(UIEventType::ack);
  }
  _sel = Power;
}

int GpsScreen::render(DisplayDriver& d) {
  const Face& kBody = uiNavBody();
  const int kListRows = uiListRows(kBody);
  char buf[24], part[24];
  summary(_task, part, sizeof(part));
  bar(d, kBody, 0, " GPS", part);

  LocationProvider* gps = liveGps(_task);
  if (gps == nullptr) {
    // #2430: from the setting. An unpowered receiver is "off" only when it is set Off.
    const char* dark = badgeui::gpsDarkLine(the_mesh.gpsMode());
    if (dark[0] != 0) line(d, kBody, 1, dark);
  } else if (!gps->isValid()) {
    // With no module the title says "No GPS Module"; otherwise one is still looking.
    if (gpsModuleFound()) line(d, kBody, 1, " waiting for a fix");
  } else {
    formatPosition(gps->getLatitude(), gps->getLongitude(), part, sizeof(part));
    snprintf(buf, sizeof(buf), " %s", part);
    line(d, kBody, 1, buf);
    // The provider reports 0 for an altitude it hasn't got (no GGA yet). A real reading
    // of exactly 0.0 m hides too, which only sea level makes possible.
    const long alt_mm = gps->getAltitude();
    if (alt_mm != 0) {
      formatAltitude(alt_mm, part, sizeof(part));
      snprintf(buf, sizeof(buf), " alt %s", part);
      line(d, kBody, 2, buf);
    }
  }
  // The GPS's own clock, which can arrive before a position does.
  const long t = (gps != nullptr) ? gps->getTimestamp() : 0;
  if (t > 0) {
    formatUtcTime((uint32_t)t, part, sizeof(part));
    snprintf(buf, sizeof(buf), " %s UTC", part);
    line(d, kBody, 3, buf);
  }

  // #1557: in Power save, say in words why the receiver is dark. The row's value has four
  // columns beside "GPS: Power save", which is enough for "4h" and not enough to explain
  // it -- and a badge indoors sits in the backed-off state for hours (#1553 measured that
  // it cannot fix inside), where an unexplained dark receiver reads as a fault.
  char ps_line[24];
  badgeui::formatGpsPowerSaveLine(the_mesh.gpsActivity(), the_mesh.gpsWaitRemainingS(),
                                  ps_line, sizeof(ps_line));
  if (ps_line[0] != 0) line(d, kBody, 2, ps_line);

  // The rows sit at the foot.
  const int zone = pending();
  _use_shown = offband::tz::isSet(zone);
  if (_use_shown) {
    snprintf(buf, sizeof(buf), "Use zone %s", offband::tz::zone(zone).name);
    listRow(d, kListRows - 1, buf, "", _sel == UseZone);
  } else {
    _sel = Power;   // the fix went, or the zone is in use now
  }
  // #1557: the row names the MODE and its value says what that mode is doing. The old row
  // read "GPS | on/off", which could not distinguish Off from asleep between fixes -- and
  // under Power save a badge is asleep most of the time.
  char mode_label[24], mode_value[12];
  badgeui::formatGpsModeLabel(the_mesh.gpsMode(), mode_label, sizeof(mode_label));
  badgeui::formatGpsModeValue(the_mesh.gpsActivity(), the_mesh.gpsWaitRemainingS(),
                              mode_value, sizeof(mode_value));
  listRow(d, kListRows, mode_label, mode_value, _sel == Power);
  return 1000;
}

bool GpsScreen::handleInput(char c) {
  const uint8_t key = (uint8_t)c;
  const bool from_button = _task->buttonModel();   // #2845: SW1's one-button model
  if (key == KEY_UP || key == KEY_DOWN || (from_button && (key == KEY_NEXT || key == KEY_PREV))) {
    // Two rows at most: a move goes to the other one, when it's on the screen.
    _sel = (_sel == Power && _use_shown) ? UseZone : Power;
    return true;
  }
  if (key == KEY_ENTER) {
    act();
    return true;
  }
  // Esc: back to Settings. #1590: `return from_button` swallowed a back-out that arrived
  // FROM the button -- which on a unit with no keyboard fitted is the only kind there is,
  // so this screen had no exit at all there. Let a back-out through whatever sent it.
  if (keynav::backsOut(key)) return false;
  return from_button;
}

#endif  // OFFBAND_SCREEN_UI
