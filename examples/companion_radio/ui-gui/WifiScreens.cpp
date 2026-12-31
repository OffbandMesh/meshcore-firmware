// Choosing a Wi-Fi network on the radio (#2117, Epic W #1891): Settings › Connectivity ›
// Network, the password sheet and a network's typed name. Design of record:
// epic-w-network-entry-mockups.html, owner-approved 2026-12-31.
//
// The page is a Settings page like the others (setRow, openSetSheet), the password sheet is
// Admin login's (passwordSheet) and the name page is Node › Name's (buildSetText). What a
// scan found and how a join went come from the model (UITask, WifiLink.h).

#include <string.h>

#include <helpers/gui/Fnv1a.h>
#include <helpers/gui/LvRestyle.h>
#include <helpers/gui/ScrollBody.h>

#include "Screens.h"
#include "ShellWidgets.h"

using namespace offband::gui;
using namespace shell;
using offband::WifiJoinFail;
using offband::WifiLock;
using offband::WifiLook;
using offband::WifiNetwork;
using offband::WifiNetworkList;
using offband::WifiPick;

namespace {

constexpr int kItemShow = 0, kItemSave = 1;
constexpr lv_coord_t kShowW = 40;
constexpr uint32_t kNetCheckMs = 500;

const char* joinFailText(WifiJoinFail f, bool open) {
  switch (f) {
    case WifiJoinFail::Password: return open ? "Couldn't join" : "Couldn't join. Check the password.";
    case WifiJoinFail::NotFound: return "Network not found";
    case WifiJoinFail::NoMemory: return "Not enough memory";
    case WifiJoinFail::StartFailed: return "Couldn't start Wi-Fi";
    default: return "Couldn't join";
  }
}

// The fonts carry no padlock, so it's drawn: a shackle over a body.
void lockMark(lv_obj_t* row, uint32_t rgb) {
  lv_obj_t* m = box(row, 7, 9);
  lv_obj_t* shackle = box(m, 5, 5);
  lv_obj_set_pos(shackle, 1, 0);
  lv_obj_set_style_border_width(shackle, 1, 0);
  lv_obj_set_style_border_color(shackle, c(rgb), 0);
  lv_obj_t* body = box(m, 7, 5);
  lv_obj_set_pos(body, 0, 4);
  lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(body, c(rgb), 0);
}

}  // namespace

// ---------------------------------------------------------------- the list

bool GuiShell::netConnected(char* ssid, size_t n) {
  DeviceInfo d{};
  _model->deviceInfo(&d);
  textf(ssid, n, "%s", d.wifi_ssid);
  return ssid[0] && (d.wifi_on || d.wifi_job) && d.wifi_state == offband::WifiState::Up;
}

lv_obj_t* GuiShell::netRow(lv_obj_t* body, uint8_t id, const char* ssid, const WifiNetwork* n, const char* hint,
                           const char* short_hint, uint32_t hint_ink) {
  const bool can = id == kNetSaved || (n && offband::wifiJoinable(n->lock));
  // Class B has no hint line, so there it stands in the value's place.
  lv_obj_t* row =
      setRow(body, id, ssid, hint, _lay.hints ? nullptr : short_hint, can ? kVal : kRo, false, false, false);
  lv_obj_t* said = _lay.hints ? lv_obj_get_child(lv_obj_get_child(row, 0), 1) : lv_obj_get_child(row, 1);
  if (said) lv_obj_set_style_text_color(said, c(hint_ink), 0);
  // Greyed, except where half-opacity prints as full ink (#2259); its hint says it there.
  if (!can && !kEinkPanel) lv_obj_set_style_opa(row, LV_OPA_50, 0);
  if (!n) return row;
  if (n->lock != WifiLock::Open) lockMark(row, _t.dim);
  lv_obj_t* bars[4];
  rowBars(row, bars);
  const uint8_t lit = offband::wifiBars(n->rssi);
  for (uint8_t i = 0; i < 4; i++) {
    lv_obj_set_style_bg_color(bars[i], c(i < lit ? _t.ink2 : _t.line), 0);
    if (i >= lit && _t.flat) lv_obj_set_style_bg_opa(bars[i], LV_OPA_TRANSP, 0);   // black and white: line reads as lit
  }
  return row;
}

void GuiShell::netActionRows(lv_obj_t* body, bool again_first, bool again) {
  for (int i = 0; i < 2; i++) {
    const bool is_again = (i == 0) == again_first;
    if (is_again && !again) continue;
    lv_obj_t* row = is_again ? setRow(body, kNetAgain, "Look again", nullptr, nullptr, kVal, false, false, false)
                             : setRow(body, kNetOther, "Other network…", nullptr, nullptr, kNav, false, false, false);
    lv_obj_set_style_text_color(lv_obj_get_child(lv_obj_get_child(row, 0), 0), c(_t.sig), 0);
  }
}

void GuiShell::buildNetPage(lv_obj_t* content) {
  setHeader(content, "Network");
  lv_obj_t* body = scrollBody(content);
  _set_body = body;

  const WifiLook look = _model->wifiLook();
  const WifiNetworkList* found = look == WifiLook::Done ? _model->wifiNetworks() : nullptr;
  const uint8_t count = found ? found->count : 0;
  char saved[offband::kWifiSsidMax + 1];
  const bool connected = netConnected(saved, sizeof saved);
  const bool looking = look == WifiLook::Looking || look == WifiLook::Closed;

  uint8_t nearby = 0, first_nearby = kNetOther;
  for (uint8_t i = 0; i < count; i++) {
    if (saved[0] && strcmp(found->net[i].ssid, saved) == 0) continue;
    if (first_nearby == kNetOther && offband::wifiJoinable(found->net[i].lock)) first_nearby = i;
    nearby++;
  }
  // Nothing in range at all, or the search didn't work: Look again leads (mockup 9).
  const bool none = !looking && count == 0;
  if (_set_focus_row == kNetFirst) {
    _set_focus_row = _net_landed = saved[0] ? kNetSaved : none ? kNetAgain : first_nearby;
  }

  // How a network picked here is doing. One with a password says so on its sheet.
  const char* tried = nullptr;
  bool tried_bad = false;
  if (_net_tried) {
    const WifiPick p = _model->wifiPicked();
    tried_bad = p != WifiPick::Joining;
    tried = p == WifiPick::Joining  ? "Joining…"
            : p == WifiPick::Failed ? joinFailText(_model->wifiPickFail(), true)
            : p == WifiPick::Joined ? "Connected, not saved"
                                    : nullptr;
  }

  if (saved[0]) {
    setSection(body, "Saved");
    const WifiNetwork* n = found ? found->find(saved) : nullptr;
    const char* hint = connected                                 ? "Connected"
                       : look == WifiLook::Done && found && !n ? "Not in range"
                                                                 : nullptr;
    netRow(body, kNetSaved, saved, n, hint, hint, connected ? _t.sig : _t.dim);
  }
  if (looking || none) {
    const char* says = looking                          ? "Looking for networks…"
                       : look == WifiLook::NoMemory    ? "Not enough memory to look"
                       : look == WifiLook::StartFailed ? "Couldn't start Wi-Fi"
                       : look == WifiLook::Failed      ? "Couldn't look for networks"
                                                        : "No networks found";
    lv_obj_t* a = label(body, FontRole::Body, _t.ink2, says);
    lv_obj_set_width(a, LV_PCT(100));
    lv_obj_set_style_text_align(a, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(a, landscape() ? 14 : 28, 0);
    lv_obj_set_style_pad_bottom(a, 4, 0);
    lv_obj_t* b = label(body, FontRole::Label, _t.dim,
                        look == WifiLook::Done ? "This radio sees 2.4 GHz networks only." : "");
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_bottom(b, landscape() ? 10 : 20, 0);
  } else if (nearby) {
    setSection(body, "Nearby · 2.4 GHz only");
    for (uint8_t i = 0; i < count; i++) {
      const WifiNetwork& n = found->net[i];
      if (saved[0] && strcmp(n.ssid, saved) == 0) continue;
      const bool mine = tried && strcmp(n.ssid, _net_ssid) == 0;
      const char* hint = mine                              ? tried
                         : n.lock == WifiLock::Username    ? "Needs a username, not supported"
                         : n.lock == WifiLock::Unsupported ? "Not supported"
                                                           : nullptr;
      netRow(body, i, n.ssid, &n, hint, n.lock == WifiLock::Username ? "Not supported" : hint,
             mine && tried_bad ? _t.bad : offband::wifiJoinable(n.lock) ? _t.dim : _t.ink2);   // half-opacity over dim can't be read
    }
  }
  netActionRows(body, none, !looking);
  _net_sig = netSignature();
  lv_obj_update_layout(body);
  lv_obj_scroll_to_y(body, _stats_scroll, LV_ANIM_OFF);
}

uint32_t GuiShell::netSignature() {
  Fnv1a f;
  const WifiLook look = _model->wifiLook();
  f.mix(uint32_t(look));
  if (const WifiNetworkList* found = look == WifiLook::Done ? _model->wifiNetworks() : nullptr) {
    for (uint8_t i = 0; i < found->count; i++) {
      for (const char* p = found->net[i].ssid; *p; p++) f.mix(uint8_t(*p));
      f.mix(offband::wifiBars(found->net[i].rssi));
    }
  }
  char saved[offband::kWifiSsidMax + 1];
  f.mix(netConnected(saved, sizeof saved));
  for (const char* p = saved; *p; p++) f.mix(uint8_t(*p));
  f.mix(_net_tried ? 1 + uint32_t(_model->wifiPicked()) : 0);
  return f.h;
}

void GuiShell::netRowPressed(uint8_t id) {
  if (id == kNetSaved) {
    openSetSheet(SetSheet::Confirm, kNetSaved);
  } else if (id == kNetOther) {
    openNetName(false);
  } else if (id == kNetAgain) {
    _net_tried = false;
    _set_focus_row = kNetFirst;
    _stats_scroll = 0;
    _model->wifiLookAgain();
    rebuild();
  } else {
    // A touch made while e-paper drew the list was aimed at the screen before it (#2430),
    // and on an open network it would join.
    if (_model->pressCaughtInRefresh()) return;
    const WifiNetworkList* found = _model->wifiNetworks();
    if (!found || id >= found->count) return;
    netPick(found->net[id].ssid, found->net[id].lock);
  }
}

void GuiShell::netPick(const char* ssid, WifiLock lock) {
  if (!offband::wifiJoinable(lock)) return;
  textf(_net_ssid, sizeof _net_ssid, "%s", ssid);
  _net_typed = false;
  if (lock == WifiLock::Password) {
    openNetPassword(false);
    return;
  }
  netTry("");
  rebuild();
}

void GuiShell::netTry(const char* password) {
  _model->wifiPick(_net_ssid, password);
  _net_tried = true;
  _net_save_failed = false;
  _login_at = lv_tick_get();
  refreshNetStatus();
}

// The saved network's sheet, and the one that asks before forgetting it (mockups 6 and 7).
void GuiShell::netSheetText(bool forget, char* title, size_t tn, char* sub, size_t sn) {
  char saved[offband::kWifiSsidMax + 1];
  const bool connected = netConnected(saved, sizeof saved);
  if (forget) {
    textf(title, tn, "Forget %s?", saved);
    textf(sub, sn, "%s",
          _net_save_failed ? "Couldn't erase it. It's still saved."
                           : "Removes the password from this radio and turns Wi-Fi off.");
    return;
  }
  textf(title, tn, "%s", saved);
  const WifiNetworkList* found = _model->wifiLook() == WifiLook::Done ? _model->wifiNetworks() : nullptr;
  textf(sub, sn, "%s", connected ? "Connected" : found && !found->find(saved) ? "Not in range" : "");
}

void GuiShell::netSheetPress(int i) {
  if (_ss_row == kNetForget) {
    if (i == 0) {
      closeSetSheet();
      return;
    }
    if (!_model->wifiForget()) {
      _net_save_failed = true;   // the sheet stays, and says so
      openSetSheet(SetSheet::Confirm, kNetForget);
      return;
    }
    closeSetSheet();
    _set_focus_row = kNetFirst;
    rebuild();
    return;
  }
  if (i == 1) {
    _net_save_failed = false;
    openSetSheet(SetSheet::Confirm, kNetForget);
    return;
  }
  closeSetSheet();
  char saved[offband::kWifiSsidMax + 1];
  netConnected(saved, sizeof saved);
  if (!saved[0]) return;
  textf(_net_ssid, sizeof _net_ssid, "%s", saved);
  _net_typed = false;
  const WifiNetworkList* found = _model->wifiNetworks();
  const WifiNetwork* n = found ? found->find(saved) : nullptr;
  openNetPassword(n && n->lock == WifiLock::Open);
}

void GuiShell::updateNet(uint32_t now_ms) {
  if (_locked || _tab != Tab::Setup || _set_page != SetPage::Network) return;
  if (_net_tried && _model->wifiPicked() == WifiPick::Joined && _model->wifiPickSaved()) {
    backToConn();   // mockup 5
    return;
  }
  if (_wifi_pw) {
    refreshNetStatus();
    return;
  }
  if (_set_text || _ss != SetSheet::None || _sheet != Sheet::None || int32_t(now_ms - _net_at) < 0) return;
  _net_at = now_ms + kNetCheckMs;
  if (netSignature() == _net_sig) return;
  // Keep the row the buttons are on, unless they never left the one the page chose.
  if (lv_obj_t* f = lv_group_get_focused(_group)) {
    const uintptr_t ud = uintptr_t(lv_obj_get_user_data(f));
    if (ud) _set_focus_row = uint8_t(ud - 1);
  }
  if (_set_focus_row == _net_landed) _set_focus_row = kNetFirst;
  _stats_scroll = _set_body ? lv_obj_get_scroll_y(_set_body) : 0;
  rebuild();
}

// ------------------------------------------------------------ a typed name

void GuiShell::openNetName(bool keep) {
  _set_text = _net_name = true;
  _set_buf.start(offband::kWifiSsidMax);
  if (keep) _set_buf.insertText(_net_ssid);
  _page.select(KeyPage::Letters);
  _shift = ShiftState();
  _hot = -1;
  rebuild();
}

void GuiShell::closeNetName(bool next) {
  if (next && !netReady()) return;
  if (next) textf(_net_ssid, sizeof _net_ssid, "%s", _set_buf.text());
  _set_text = _net_name = false;
  _hot = -1;
  if (!next) {
    _set_focus_row = kNetOther;
    rebuild();
    return;
  }
  _net_typed = true;
  // Its lock is known only if the search heard it.
  const WifiNetworkList* found = _model->wifiNetworks();
  const WifiNetwork* n = found ? found->find(_net_ssid) : nullptr;
  openNetPassword(!n || n->lock == WifiLock::Open);
}

// ------------------------------------------------------------ the password

void GuiShell::openNetPassword(bool may_be_open) {
  _login = _wifi_pw = true;
  _login_sent = false;
  _login_ok_at = 0;
  _login_pw = ComposeBuffer();   // a saved password is never shown again
  _login_pw.start(offband::kWifiPasswordMax);
  _net_edits = _login_pw.edits();
  _net_may_be_open = may_be_open;
  _net_show = _net_tried = _net_save_failed = false;
  _page.select(KeyPage::Letters);
  _shift = ShiftState();
  _hot = -1;
  rebuild();
}

void GuiShell::closeNetPassword() {
  _model->wifiPickCancel();
  _login = _wifi_pw = _net_tried = _net_save_failed = false;
  _login_pw = ComposeBuffer();   // the text itself goes, not only its length
  _kb_typed_buf = nullptr;
  _hot = -1;
  if (_net_typed) openNetName(true);
  else rebuild();
}

void GuiShell::buildNetPassword(lv_obj_t* scr) {
  lv_obj_t* content = box(scr, _lay.content_w, _lay.content_h);
  lv_obj_set_pos(content, 0, kStatusH);
  buildSetup(content);
  lv_group_remove_all_objs(_group);   // the sheet takes the buttons

  char title[64];
  textf(title, sizeof title, "Join %s", _net_ssid);
  lv_obj_t* sheet = passwordSheet(scr, title, [](GuiShell* g) { g->closeNetPassword(); });

  // Show, over the field's right end, and Save anyway beside the status line.
  lv_obj_set_style_pad_right(_login_field, kShowW, 0);
  lv_obj_t* show = box(sheet, kShowW, 32);
  lv_obj_set_pos(show, _lay.content_w - 12 - kShowW, 30);
  lv_obj_center(label(show, FontRole::BodySmall, _t.sig, _net_show ? "Hide" : "Show"));
  lv_obj_t* save = box(sheet, LV_SIZE_CONTENT, 18);
  lv_obj_set_style_pad_hor(save, 4, 0);
  lv_obj_align(save, LV_ALIGN_TOP_RIGHT, -8, 64);
  lv_obj_set_ext_click_area(save, 4);
  lv_obj_center(label(save, FontRole::BodySmall, _t.sig, "Save anyway"));
  _net_item_obj[kItemShow] = show;
  _net_item_obj[kItemSave] = save;
  for (int i = 0; i < 2; i++) {
    lv_obj_t* o = _net_item_obj[i];
    lv_obj_set_style_radius(o, _look.radius, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        o,
        [](lv_event_t* e) {
          GuiShell* self = static_cast<GuiShell*>(lv_event_get_user_data(e));
          if (lv_event_get_current_target(e) == self->_net_item_obj[kItemShow]) {
            self->later([](GuiShell* g) { g->netItemPress(kItemShow); });
          } else {
            self->later([](GuiShell* g) { g->netItemPress(kItemSave); });
          }
        },
        LV_EVENT_CLICKED, this);
  }
  refreshLoginField();   // again, with the room Show leaves it
  refreshNetStatus();
}

// The line under the field: what's still needed, or how the join is going. On every loop
// pass while it's up, so it changes only what changed.
void GuiShell::refreshNetStatus() {
  if (!_wifi_pw || !_login_status) return;
  char s[48] = "";
  uint32_t ink = _t.dim;
  const WifiPick p = _net_tried ? _model->wifiPicked() : WifiPick::None;
  if (_net_save_failed) {
    textf(s, sizeof s, "Couldn't save it");
    ink = _t.bad;
  } else if (p == WifiPick::Joining) {
    const unsigned t = lv_tick_elaps(_login_at) / 100;
    // E-paper: no seconds, or each tenth would refresh the panel (mockup 12).
    if (kEinkPanel) textf(s, sizeof s, "Joining…");
    else textf(s, sizeof s, "Joining… %u.%u s", t / 10, t % 10);
  } else if (p == WifiPick::Failed) {
    textf(s, sizeof s, "%s", joinFailText(_model->wifiPickFail(), _login_pw.length() == 0));
    ink = _t.bad;
  } else if (p == WifiPick::Joined) {   // and not stored: a saved one closes the sheet
    textf(s, sizeof s, "Connected, not saved");
    ink = _t.bad;
  } else if (_net_may_be_open && _login_pw.length() == 0) {
    textf(s, sizeof s, "Leave empty if it has no password");
  } else if (!netReady()) {
    textf(s, sizeof s, "At least 8 characters");
  }
  setTextColorIfNew(_login_status, c(ink));
  char shown[2 * sizeof s];
  displayText(s, strlen(s), shown, sizeof shown);
  if (strcmp(lv_label_get_text(_login_status), shown) != 0) lv_label_set_text(_login_status, shown);
  setHiddenIfNew(_net_item_obj[kItemSave], !netItemOffered(kItemSave));
  if (_net_item >= 0 && !netItemOffered(_net_item)) netItemHot(-1);
}

// After any key: what was typed isn't what was tried, so the try and its result go.
void GuiShell::netEdited() {
  // 64 characters are the key itself, in hex; a password stops at 63.
  if (_login_pw.length() == offband::kWifiPasswordMax && !netReady()) _login_pw.backspace();
  if (_login_pw.edits() != _net_edits) {
    _net_edits = _login_pw.edits();
    if (_net_tried) _model->wifiPickCancel();
    _net_tried = _net_save_failed = false;
  }
  refreshNetStatus();
  refreshSendKey();
}

bool GuiShell::netReady() const {
  if (_net_name) return _set_buf.length() > 0;
  return offband::wifiPasswordOk(_login_pw.text(), _net_may_be_open);
}

void GuiShell::refreshSendKey() {
  if (!_wifi_pw && !_net_name) return;
  const bool ready = netReady();
  for (size_t i = 0; i < _nkeys; i++) {
    if (!_key_obj[i] || strcmp(_keys[i].label, "Send") != 0) continue;
    setBgColorIfNew(_key_obj[i], c(ready ? _t.sig : _t.bg3));
    setTextColorIfNew(lv_obj_get_child(_key_obj[i], 0), c(ready ? _t.sigInk : _t.dim));
  }
}

void GuiShell::netSaveAnyway() {
  if (!netItemOffered(kItemSave)) return;
  if (_model->wifiSave(_net_ssid, _login_pw.text())) {
    backToConn();
    return;
  }
  _net_save_failed = true;
  refreshNetStatus();
}

// --------------------------------------------- Show and Save anyway, by buttons

// Save anyway: for a network that isn't here to join, so it can be set up beforehand.
bool GuiShell::netItemOffered(int i) const {
  if (!_wifi_pw) return false;
  if (i == kItemShow) return true;
  if (!_net_tried || _model->wifiPicked() != WifiPick::Failed || _model->wifiPickFail() != WifiJoinFail::NotFound) {
    return false;
  }
  const WifiNetworkList* found = _model->wifiNetworks();
  return !found || !found->find(_net_ssid);
}

void GuiShell::netItemHot(int i) {
  if (i >= 0) setHotKey(-1, false);
  _net_item = i;
  for (int k = 0; k < 2; k++) {
    if (!_net_item_obj[k]) continue;
    lv_obj_set_style_outline_width(_net_item_obj[k], k == i ? 2 : 0, 0);
    lv_obj_set_style_outline_color(_net_item_obj[k], c(_t.sig), 0);
    lv_obj_set_style_outline_pad(_net_item_obj[k], -2, 0);
  }
}

void GuiShell::netItemPress(int i) {
  if (i == kItemSave) {
    netSaveAnyway();
    return;
  }
  _net_show = !_net_show;
  if (_net_item_obj[kItemShow]) {
    lv_label_set_text(lv_obj_get_child(_net_item_obj[kItemShow], 0), _net_show ? "Hide" : "Show");
  }
  refreshLoginField();
}

void GuiShell::netStep(int dir) {
  const int keys = int(_nkeys);
  const int n = keys + 1 + (netItemOffered(kItemSave) ? 1 : 0);
  const int at = _net_item >= 0 ? keys + _net_item : _hot;
  const int to = at < 0 ? (dir > 0 ? 0 : n - 1) : (at + dir + n) % n;
  if (to >= keys) {
    netItemHot(to - keys);
  } else {
    netItemHot(-1);
    setHotKey(to, false);
  }
}

// ---------------------------------------------------------------- leaving

void GuiShell::closeNet() {
  _model->wifiListClose();
  _login_pw = ComposeBuffer();
  _kb_typed_buf = nullptr;
  if (_wifi_pw) _login = false;
  if (_net_name) _set_text = false;
  _wifi_pw = _net_name = _net_typed = _net_tried = _net_save_failed = _net_show = false;
  _net_ssid[0] = '\0';
  _hot = -1;
}
