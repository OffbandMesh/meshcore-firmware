#pragma once

// #2674 E1: the T-Deck Pro's panel, card and radio busy at once, with nobody at
// the board. Built only with OFFBAND_BENCH_SOAK, which is set on the command line
// for one bench flash; check_forced_crash_absent.py fails a build config that sets it.
//
// After a boot the test runs by uptime:
//   Settle    the first minute, left alone
//   Screen    the whole screen redrawn every 2 s (D3's busy screen, #2922)
//   AllThree  the same, plus card writes on every loop pass, plus a one-packet
//             reply to every timed advert (the owner's soak, plan §9 choice 3)
//   Done      back to normal, and remembered, so later boots don't run it again
//
// Pure: no Arduino, no card, no radio. The firmware does the work and asks here
// what is due.

#include <stddef.h>
#include <stdint.h>

namespace offband {
namespace soak {

constexpr uint32_t kSettleMs = 60u * 1000;
constexpr uint32_t kScreenMs = 40u * 60 * 1000;
constexpr uint32_t kAllThreeMs = 125u * 60 * 1000;
constexpr uint32_t kRedrawMs = 2000;
constexpr uint32_t kReportMs = 60u * 1000;

enum class Phase : uint8_t { Settle, Screen, AllThree, Done };

inline Phase phaseAt(uint32_t uptime_ms) {
  if (uptime_ms < kSettleMs) return Phase::Settle;
  if (uptime_ms < kSettleMs + kScreenMs) return Phase::Screen;
  if (uptime_ms < kSettleMs + kScreenMs + kAllThreeMs) return Phase::AllThree;
  return Phase::Done;
}

inline const char* phaseName(Phase p) {
  switch (p) {
    case Phase::Settle: return "settle";
    case Phase::Screen: return "screen";
    case Phase::AllThree: return "all three";
    case Phase::Done: return "done";
  }
  return "?";
}

// The phase now, set by the GUI loop and read by the card and the mesh, which run
// in the same task. Done until the GUI starts the test, so nothing runs without it.
inline Phase g_phase = Phase::Done;

// True once per period. Late calls don't pile up: the next one is a full period on.
class Every {
public:
  explicit Every(uint32_t period_ms) : _period(period_ms) {}
  bool due(uint32_t now_ms) {
    if (_started && now_ms - _last < _period) return false;
    _started = true;
    _last = now_ms;
    return true;
  }

private:
  uint32_t _period;
  uint32_t _last = 0;
  bool _started = false;
};

// The card's test file: kBlocks blocks written round and round. Each block carries
// its own write number, so a block read back shows whether that write landed whole,
// in the right place. It's read back half a file later, long after any buffer in
// memory has moved on to other blocks.
constexpr size_t kBlockBytes = 4096;
constexpr uint32_t kBlocks = 256;
constexpr uint32_t kReadBack = kBlocks / 2;

inline uint32_t blockOffset(uint32_t write_no) { return (write_no % kBlocks) * uint32_t(kBlockBytes); }

inline uint32_t blockWord(uint32_t write_no, uint32_t i) { return (write_no * 2654435761u) ^ (i * 40503u); }

inline void fillBlock(uint32_t* words, size_t bytes, uint32_t write_no) {
  for (uint32_t i = 0; i < bytes / 4; i++) words[i] = blockWord(write_no, i);
}

inline bool blockMatches(const uint32_t* words, size_t bytes, uint32_t write_no) {
  for (uint32_t i = 0; i < bytes / 4; i++) {
    if (words[i] != blockWord(write_no, i)) return false;
  }
  return true;
}

}  // namespace soak
}  // namespace offband
