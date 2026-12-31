#include "Tca8418Keyboard.h"

#include <Arduino.h>
#include <MeshLog.h>

#include "InputLog.h"

using namespace offband::gui;

bool Tca8418Keyboard::readReg(uint8_t reg, uint8_t* v) {
  _wire.beginTransmission(kTca8418Addr);
  _wire.write(reg);
  if (_wire.endTransmission(false) != 0) return false;
  if (_wire.requestFrom(kTca8418Addr, uint8_t(1)) != 1) return false;
  const int b = _wire.read();
  if (b < 0) return false;
  *v = uint8_t(b);
  return true;
}

bool Tca8418Keyboard::writeReg(uint8_t reg, uint8_t v) {
  _wire.beginTransmission(kTca8418Addr);
  _wire.write(reg);
  _wire.write(v);
  return _wire.endTransmission() == 0;
}

bool Tca8418Keyboard::begin() {
  if (!_presence.probe(_wire)) return false;
  if (setUp()) return true;
  _presence.lost(millis());   // it answered but isn't usable: looked for again
  return false;
}

bool Tca8418Keyboard::setUp() {
  const MatrixSelect m = tca8418MatrixSelect(kProKeyRows, kProKeyCols);
  if (!writeReg(tca8418::kRegKpGpio1, m.rows) || !writeReg(tca8418::kRegKpGpio2, m.cols_lo) ||
      !writeReg(tca8418::kRegKpGpio3, m.cols_hi)) {
    return false;
  }
  // Read one back: something else answering at 0x34 is not taken for the
  // keyboard.
  uint8_t rows = 0;
  if (!readReg(tca8418::kRegKpGpio1, &rows) || rows != m.rows) return false;
  if (!writeReg(tca8418::kRegCfg, tca8418::kCfgValue)) return false;

  // Whatever the chip collected before we were listening is dropped.
  for (uint8_t i = 0; i < 2 * kTca8418FifoDepth; i++) {
    uint8_t e = 0;
    if (!readReg(tca8418::kRegKeyEventA, &e) || e == 0) break;
  }
  writeReg(tca8418::kRegIntStat, tca8418::kIntAll);

  if (_int_pin >= 0) pinMode(_int_pin, INPUT_PULLUP);   // open drain, active low
  if (_led_pin >= 0) pinMode(_led_pin, OUTPUT);
  _state.reset();
  _overflow_pending = false;
  _bus_fail_run = 0;
  _quiet_at = millis();
  return true;
}

void Tca8418Keyboard::busError() {
  _stats.bus_errors++;
  // A bus that stays down may have eaten a release: let go of anything held,
  // so Backspace can't repeat on forever.
  if (++_bus_fail_run >= 5) {
    _bus_fail_run = 0;
    _state.reset();
  }
}

void Tca8418Keyboard::service() {
  if (!present()) return;
  const uint32_t now = millis();
  const bool int_low = _int_pin >= 0 && digitalRead(_int_pin) == LOW;
  if (_int_pin >= 0 && !int_low) _quiet_at = now;   // nothing waiting
  if (!int_low && now - _last_poll < kSafetyPollMs) return;
  _last_poll = now;

  uint8_t stat = 0, count = 0;
  if (!readReg(tca8418::kRegIntStat, &stat) || !readReg(tca8418::kRegKeyLckEc, &count)) {
    busError();
    return;
  }
  count &= tca8418::kEventCountMask;
  if (count > kTca8418FifoDepth) count = kTca8418FifoDepth;
  uint8_t taken = 0;
  for (uint8_t i = 0; i < count; i++) {
    uint8_t e = 0;
    if (!readReg(tca8418::kRegKeyEventA, &e)) {
      busError();
      return;
    }
    if (e == 0) break;
    // A full queue lost this byte, perhaps a release: start clean, as for
    // the chip's own overflow.
    if (!_queue.push(e, now, _quiet_at)) _overflow_pending = true;
    taken++;
  }
  _quiet_at = now;   // all taken: a key that moves from here on is later than this
  _bus_fail_run = 0;
  _stats.events += taken;
  if (taken && !int_low && _int_pin >= 0) _stats.int_missed++;
  if (stat & tca8418::kIntOvrFlow) {
    _stats.overflows++;
    _overflow_pending = true;
  }
  if (stat & tca8418::kIntAll) writeReg(tca8418::kRegIntStat, stat & tca8418::kIntAll);
}

#ifdef OFFBAND_GUI_PERF
// Diag builds: which matrix position each press came from, for the bench
// press of every key (C2 #2150). The first 100 presses after boot, and none
// while a password or a key is being typed: a position says which letter it was.
static void logKey(uint8_t row, uint8_t col) {
  static uint8_t s_logged = 0;
  if (s_logged >= 100 || inputLogQuiet()) return;
  s_logged++;
  mesh_log_line(MLOG_BOOT, "[gui] key %u: row=%u col=%u (from left %u) kind=%u%s\n", unsigned(s_logged),
                unsigned(row), unsigned(col), unsigned(proKeyPhysicalCol(col)), unsigned(proKeyAt(row, col).kind),
                s_logged == 100 ? " (key log ends)" : "");
}
#else
constexpr void (*logKey)(uint8_t, uint8_t) = nullptr;
#endif

uint8_t Tca8418Keyboard::read(bool* repeat, bool* tapped_shift) {
  if (repeat) *repeat = false;
  if (tapped_shift) *tapped_shift = false;
  _replaces = 0;
  if (!present()) return 0;
  // Every time, not only with the queue empty: a key let go of just now must
  // end its Backspace repeat or its hold before either can fire.
  service();
  if (_overflow_pending) {
    // Events were lost, perhaps a release: start clean, and again after the
    // queue, which may hold the press that release was for.
    _overflow_pending = false;
    _state.reset();
    _queue.noteLost();
  }
  ProKeyOut out;
  if (!proNextKey(_queue, _state, millis(), &out, logKey)) return 0;
  if (repeat) *repeat = out.repeat;
  if (tapped_shift) *tapped_shift = out.tapped_shift;
  _replaces = out.replaces;
  return out.byte;
}

bool Tca8418Keyboard::setBacklight(uint8_t duty) {
  if (_led_pin < 0) return false;
  digitalWrite(_led_pin, duty ? HIGH : LOW);
  return true;
}

Tca8418Keyboard::Stats Tca8418Keyboard::takeStats() {
  _stats.dropped = _queue.dropped() - _dropped_seen;
  _dropped_seen = _queue.dropped();
  const Stats s = _stats;
  _stats = Stats{};
  return s;
}
