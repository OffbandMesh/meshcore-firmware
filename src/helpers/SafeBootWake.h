#pragma once

// #1687: how SafeBoot leaves a low-battery sleep, as rules with no Arduino in them.
//
// SafeBoot used to arm its nRF52 button wake on `PIN_USER_BTN` as if it were a chip pin,
// with a pull-up and SENSE_LOW, on every board. Both assumptions were wrong somewhere:
//
//   - On the QCC badge `PIN_USER_BTN` is an ARDUINO pin (6 -> P1.00); the HAL took it as
//     raw P0.06, the buzzer MOSFET gate, which is held low. Measured on QCC2 2026-10-27
//     (#1689): P0.06 reads 0 even under the pull-up, P1.00 reads 1. SENSE_LOW was true the
//     instant SYSTEM_OFF was entered: an immediate wake, a reset, a loop every 128 ms.
//   - On the T1000-E the button is ACTIVE-HIGH, so pull-up + SENSE_LOW is satisfied at
//     idle and the same loop follows.
//
// The rules below are the fix's decisions, kept pure so the host tests can walk every
// case: which pull and which sense level follow from the button's polarity, whether the
// button can be armed at all, and what the device will actually do -- which is what the
// log line has to say (#1690).

#include <stdint.h>

namespace offband {

// What ends a SafeBoot sleep. Each is a real behavior of the platform, not a wish.
enum class SafeBootWake : uint8_t {
  TimedDeepSleep,  // ESP32: deep sleep on a timer, then a reboot and a recheck
  BatteryRise,     // nRF52 SYSTEM_OFF; LPCOMP wakes it when the cell voltage rises
  ButtonOnly,      // nRF52 SYSTEM_OFF; only a button press wakes it
  TimedRestart,    // nRF52 stays on, waits, then restarts to recheck
};

// How to arm a button as a SYSTEM_OFF wake source.
struct ButtonSense {
  bool usable;      // false: the button already reads "pressed", so SENSE would fire at once
  bool sense_high;  // wake on HIGH (an active-high button) or on LOW
  bool pull_down;   // the idle pull: down for an active-high button, up for active-low
};

// `pressed_high` is the button's pressed level (USER_BTN_PRESSED == HIGH).
// `idle_level` is the pin as read AFTER the idle pull has been applied.
//
// Arming a SENSE whose condition is already true wakes the chip the moment it sleeps, so
// a button that reads pressed -- held down, a stuck switch, or the wrong pin -- is not
// usable, and the caller must fall back rather than sleep into a loop.
inline ButtonSense chooseButtonSense(bool pressed_high, int idle_level) {
  ButtonSense b;
  b.sense_high = pressed_high;
  b.pull_down = pressed_high;
  const int pressed = pressed_high ? 1 : 0;
  b.usable = (idle_level == 0 || idle_level == 1) && idle_level != pressed;
  return b;
}

// #2647: what woke an ESP32 out of SafeBoot's deep sleep, as the log line names it.
// SafeBoot arms two sources there: the timer, and ext1 on the button. Anything else is
// reported as "other" with its raw code, never folded into one of the two.
enum class Esp32SleepWake : uint8_t {
  NotFromSleep,  // the reset was not a deep-sleep wake (power-on, RST, watchdog...)
  Timer,
  Button,        // ext1 on PIN_USER_BTN
  Other,
};

inline const char* esp32SleepWakeText(Esp32SleepWake w) {
  switch (w) {
    case Esp32SleepWake::NotFromSleep: return "not from sleep";
    case Esp32SleepWake::Timer: return "timer";
    case Esp32SleepWake::Button: return "button";
    case Esp32SleepWake::Other: return "other";
  }
  return "?";
}

// #2647: may an ESP32 SafeBoot sleep arm the button (ext1) as a wake source?
//
// On the T-Deck Pro (D1, #2568) the button wake fired at once: SafeBoot slept for 240 s and
// woke in 0.29 s, then in 2.3 s and 13 ms on its longer backoffs, with no timer wake among
// them. A wake that fires at once is a boot loop, so the button is armed only when
//   - the board has a button and the pin can wake the chip (`can_wake`);
//   - it reads idle now (`sense.usable`): a line already at its pressed level would wake the
//     chip the moment it slept, the same rule as the nRF52 path (#1687);
//   - this boot was not itself a button wake. If it was, and the line has since gone idle,
//     either a person tapped it or the line dips in sleep. SafeBoot cannot tell which, so
//     the next sleep runs on the timer alone. That costs a deliberate press one backoff
//     period, and it means a line that dips in sleep can never hold the board in a loop.
inline bool safeBootEsp32ArmButton(bool can_wake, const ButtonSense& sense,
                                   Esp32SleepWake this_boot) {
  return can_wake && sense.usable && this_boot != Esp32SleepWake::Button;
}

// How long SafeBoot waits for a held button to be let go before calling it stuck. The press
// that wakes a ButtonOnly sleep is still down when the restarted firmware reaches this check,
// a few milliseconds in -- a person's tap lasts 100-300 ms and a deliberate press a second or
// more. Read once, that press looked stuck and disarmed the next sleep, so only the first
// press after a reset ever worked (QCC1/QCC2, 2026-10-29). Five seconds covers any human
// press; a line still pressed after that is a real fault.
constexpr uint32_t kButtonReleaseWaitMs = 5000;
constexpr uint32_t kButtonReleasePollMs = 10;

// Poll the button until it reads idle or `max_wait_ms` runs out, and return the last level
// read. `read()` returns the pin level; `wait(ms)` sleeps and keeps any watchdog fed.
template <typename ReadFn, typename WaitFn>
inline int waitForButtonIdle(bool pressed_high, uint32_t max_wait_ms, ReadFn read, WaitFn wait) {
  const int idle = pressed_high ? 0 : 1;
  int level = read();
  for (uint32_t waited = 0; level != idle && waited < max_wait_ms;) {
    const uint32_t left = max_wait_ms - waited;
    const uint32_t step = left < kButtonReleasePollMs ? left : kButtonReleasePollMs;
    wait(step);
    waited += step;
    level = read();
  }
  return level;
}

// Which nRF52 sleep to take. LPCOMP first: it is the one that recovers on its own when a
// charger or the sun brings the cell back. A usable button next: a true SYSTEM_OFF at a
// few microamps, woken by a press. Otherwise the board stays on and restarts on a timer --
// costing milliamps, but never a loop.
//
// `battery_above_line` is the comparator's own reading at sleep time. LPCOMP wakes on an
// upward CROSSING, so a cell already above its line can never fire it: a forced cooldown on
// a healthy cell, or a board whose supply sits low enough to move the line under the cell.
// That board must restart on the timer. A button sleep would strand it until someone
// pressed, on a battery with nothing wrong with it.
inline SafeBootWake chooseNrf52Wake(bool has_battery_comparator, bool battery_above_line,
                                    bool button_usable) {
  if (has_battery_comparator) {
    return battery_above_line ? SafeBootWake::TimedRestart : SafeBootWake::BatteryRise;
  }
  if (button_usable) return SafeBootWake::ButtonOnly;
  return SafeBootWake::TimedRestart;
}

// The words the refusal line uses for what happens next (#1690). The old line said
// "Sleep 600s" on every platform -- an ESP32 concept printed on hardware that cannot time
// a sleep. `secs` is only meaningful for the two timed kinds. `button_armed` says whether a
// press will also wake it, so a battery-rise sleep never promises a button that is not set.
inline const char* safeBootWakeText(SafeBootWake w, bool button_armed) {
  switch (w) {
    case SafeBootWake::TimedDeepSleep:
      return "deep sleep, then restart and recheck after";
    case SafeBootWake::BatteryRise:
      return button_armed ? "powering off; wakes when the battery recovers or the button is pressed"
                          : "powering off; wakes when the battery recovers";
    case SafeBootWake::ButtonOnly:
      return "powering off; press the button to retry";
    case SafeBootWake::TimedRestart:
      return "staying on, then restart and recheck after";
  }
  return "?";
}

inline bool safeBootWakeIsTimed(SafeBootWake w) {
  return w == SafeBootWake::TimedDeepSleep || w == SafeBootWake::TimedRestart;
}

// #1966: a chip that is running SafeBoot has at least 1.7 V on its supply, so a battery
// reading far below that is a broken read (an unpowered divider, a floating pin), never a
// cell. The T1000-E read 1 and 7 mV with its divider off and powered itself off on a
// charged battery. Such a reading means "no reading", as 0 always did: continue the boot.
constexpr uint16_t kSafeBootMinPlausibleMv = 1000;

inline bool safeBootReadingIsPlausible(uint16_t mv) {
  return mv >= kSafeBootMinPlausibleMv;
}

// #2564: SafeBoot's decision, given a plausible reading. Boot when `stable` consecutive
// samples (of `needed`) cleared the wake line and no cooldown is forced. Sleep below the
// sleep line. Between the lines, a fresh boot after a clean reset gets its chance; a board
// already held by SafeBoot, or one that just reset uncleanly, waits for the wake line.
inline bool safeBootShouldProceed(uint16_t mv, int stable, int needed, uint16_t wake_mv,
                                  uint16_t sleep_mv, bool force_cooldown,
                                  bool woke_from_safeboot, bool last_reset_unclean) {
  if (mv >= wake_mv && stable >= needed && !force_cooldown) return true;
  if (mv < sleep_mv) return false;
  return !woke_from_safeboot && !last_reset_unclean;
}

// What SafeBoot's battery samples add up to, for safeBootShouldProceed().
struct SafeBootSamples {
  bool plausible;  // false: a sample was no reading, so the boot goes ahead
  uint16_t mv;     // the last sample
  int stable;      // how many at the end, in a row, cleared the wake line
};

// `needed` samples, `interval_ms` apart, to ride out coupling noise. The first implausible
// one ends it at once. `read()` returns millivolts and `wait(ms)` sleeps, so the host tests
// run the loop the boards run.
template <typename ReadFn, typename WaitFn>
inline SafeBootSamples safeBootSample(int needed, uint16_t wake_mv, uint32_t interval_ms, ReadFn read,
                                      WaitFn wait) {
  SafeBootSamples s = {true, 0, 0};
  for (int i = 0; i < needed; i++) {
    s.mv = read();
    if (!safeBootReadingIsPlausible(s.mv)) {
      s.plausible = false;
      return s;
    }
    s.stable = s.mv >= wake_mv ? s.stable + 1 : 0;
    wait(interval_ms);
  }
  return s;
}

// #2730: a boot refused for a low cell goes ahead when the board's charger reports
// external power. On external power the charger runs the system rail from the input,
// so a low cell is no brownout risk, and a radio held asleep on USB stays dark until
// the charger alone lifts the cell to the wake line, or for good when the cell isn't
// charging at all. A forced cooldown (an unclean reset after a hold) still sleeps,
// and a charger that didn't answer is not external power.
inline bool safeBootBootsToCharge(bool refused, bool force_cooldown, bool charger_read_ok,
                                  bool power_good) {
  return refused && !force_cooldown && charger_read_ok && power_good;
}

}  // namespace offband
