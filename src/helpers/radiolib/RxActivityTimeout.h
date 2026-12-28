#pragma once

#include <stdint.h>

// #2776: is a packet still arriving? The rule behind CustomLR2021::isReceiving(), as a pure
// function so a native test can drive it through time.
//
// The mesh asks "is the channel busy" before it transmits. The LR2021 answers from its IRQ
// flags: a preamble seen, then a valid header, then the packet completes and receive-done
// clears them. If the packet never completes -- a collision, a sender gone mid-packet -- the
// flags stay set, the radio reports busy forever, and the node stops transmitting. So each
// stage gets a deadline from the packet-time calculation (calcMaxPacketMillis): a preamble
// with no header after `preamble_ms` is noise, a header with no completion after `payload_ms`
// is a lost packet, and either is cleared. A header CRC error ends it at once. This is the
// rule our SX1262 wrapper already applies (upstream ce62c8b5 for the LR2021).
//
// Unlike that copy, it keeps "a preamble was seen" as its own flag rather than reusing
// activity_at == 0 as the sentinel, so a preamble landing at millis() == 0 isn't forgotten.
namespace offband {

struct RxActivity {
  uint32_t since_ms = 0;
  bool preamble_seen = false;
  bool header_seen = false;
};

enum class RxClear : uint8_t {
  None,       // leave the flags alone
  Preamble,   // clear the preamble flag
  All,        // clear preamble, header and header-CRC flags
};

struct RxVerdict {
  bool receiving;
  RxClear clear;
};

inline RxVerdict rxActivityStep(RxActivity& s, bool preamble, bool header, bool header_crc_error,
                                uint32_t now_ms, uint32_t preamble_ms, uint32_t payload_ms) {
  if (header_crc_error) {
    s = RxActivity{};
    return {false, RxClear::All};
  }
  if (!header && s.header_seen) {
    // Something cleared the header flag (receive-done, or a restart): the packet is over.
    s = RxActivity{};
    return {false, RxClear::None};
  }
  if (header) {
    if (!s.header_seen) {
      s.header_seen = true;
      s.since_ms = now_ms;
    }
    if ((uint32_t)(now_ms - s.since_ms) > payload_ms) {
      s = RxActivity{};
      return {false, RxClear::All};
    }
    return {true, RxClear::None};
  }
  if (preamble) {
    if (!s.preamble_seen) {
      s.preamble_seen = true;
      s.since_ms = now_ms;
    }
    if ((uint32_t)(now_ms - s.since_ms) > preamble_ms) {
      s = RxActivity{};
      return {false, RxClear::Preamble};
    }
    return {true, RxClear::None};
  }
  s = RxActivity{};
  return {false, RxClear::None};
}

}  // namespace offband
