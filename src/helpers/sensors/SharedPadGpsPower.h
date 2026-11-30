#pragma once

// Offband #2359: the order of steps for cutting and restoring a GPS module's power
// when one of its pins shares a pad with the log line.
//
// On the T-Deck Pro the module's RX is GPIO43, which is also U0TXD: the boot ROM and
// the log mirror transmit on it. The module's TX reaches GPIO44, UART1's RX. In
// hardware backup the module's pins must not be driven, so neither pad may be high,
// floating or pulled up while the module is unpowered. Driving a pin into a part that
// has no supply feeds it through its input protection (#2324 saw it clamp the line).
//
// The board runs exactly the step list below, so the order a test pins is the order
// the hardware sees. Pure: no Arduino, no IDF, host-tested in test_shared_pad_gps_power.

#include <stddef.h>
#include <stdint.h>

namespace offband {

enum class PadStep : uint8_t {
  LogDarkLine,   // a log line saying the log line is about to go dark
  DrainLog,      // wait for the log's FIFO to empty, so that line is on the wire
  DetachLogTx,   // U0TXD off its pad
  DetachGpsRx,   // UART1 RX off its pad (fed a constant idle instead)
  HoldPadsLow,   // both pads plain outputs, driven low, pulls off
  PowerOff,      // the module's enable low
  PowerOn,       // the module's enable high
  Settle,        // let the supply come up before anything drives the module
  AttachGpsRx,   // UART1 RX back on its pad
  AttachLogTx,   // U0TXD back on its pad
  LogBackLine,   // a log line saying how long the log was dark
};

inline const PadStep* sharedPadOffSteps(size_t& n) {
  static const PadStep s[] = {
    PadStep::LogDarkLine, PadStep::DrainLog,  PadStep::DetachLogTx,
    PadStep::DetachGpsRx, PadStep::HoldPadsLow, PadStep::PowerOff,
  };
  n = sizeof(s) / sizeof(s[0]);
  return s;
}

inline const PadStep* sharedPadOnSteps(size_t& n) {
  static const PadStep s[] = {
    PadStep::PowerOn, PadStep::Settle, PadStep::AttachGpsRx,
    PadStep::AttachLogTx, PadStep::LogBackLine,
  };
  n = sizeof(s) / sizeof(s[0]);
  return s;
}

// Checks a step list against the rules, by walking the pad and power states through
// it. Returns nullptr when the list is safe and complete, otherwise the first rule it
// breaks. `start_powered` is the state the list begins in: powered means both pads
// attached, unpowered means both held low. `end_powered` is the state it must leave.
inline const char* sharedPadSequenceFault(const PadStep* s, size_t n, bool start_powered,
                                          bool end_powered) {
  enum Pad : uint8_t { Attached, Floating, Low };
  bool powered = start_powered;
  Pad tx = start_powered ? Attached : Low;
  Pad rx = start_powered ? Attached : Low;
  bool dark_logged = false, drained = false, settled = false, back_logged = false;
  bool cut = false, restored = false;

  for (size_t i = 0; i < n; i++) {
    switch (s[i]) {
      case PadStep::LogDarkLine:
        if (tx != Attached) return "the dark line is written with the log detached";
        dark_logged = true;
        break;
      case PadStep::DrainLog:
        if (!dark_logged) return "the drain runs before the dark line is written";
        drained = true;
        break;
      case PadStep::DetachLogTx:
        if (!drained) return "the log is detached before it has drained";
        tx = Floating;
        break;
      case PadStep::DetachGpsRx:
        rx = Floating;
        break;
      case PadStep::HoldPadsLow:
        if (tx == Attached || rx == Attached) return "a pad is held low while still attached";
        tx = rx = Low;
        break;
      case PadStep::PowerOff:
        if (tx != Low || rx != Low) return "power is cut with a pad not held low";
        powered = false;
        cut = true;
        break;
      case PadStep::PowerOn:
        powered = true;
        settled = false;
        restored = true;
        break;
      case PadStep::Settle:
        if (!powered) return "the settle runs with the module unpowered";
        settled = true;
        break;
      case PadStep::AttachGpsRx:
        if (!powered || !settled) return "UART1 RX is attached before the module is powered and settled";
        rx = Attached;
        break;
      case PadStep::AttachLogTx:
        if (!powered || !settled) return "the log is attached before the module is powered and settled";
        tx = Attached;
        break;
      case PadStep::LogBackLine:
        if (tx != Attached) return "the back line is written with the log detached";
        back_logged = true;
        break;
    }
  }

  if (powered != end_powered) {
    return end_powered ? "the list leaves the module unpowered" : "the list leaves the module powered";
  }
  if (cut && !dark_logged) return "power is cut with no dark line";
  if (powered) {
    if (tx != Attached || rx != Attached) return "the list leaves a pad detached";
    if (restored && !back_logged) return "power comes back with no back line";
  }
  return nullptr;
}

}  // namespace offband
