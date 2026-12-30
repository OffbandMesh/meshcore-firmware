#pragma once

// #2674 A1 (#2713): the T-Deck Pro's "before" numbers for the shared-bus Feature.
//
// Three questions, measured on the bench and logged through MeshLog under
// OFFBAND_BUS_BASELINE (set only in the T-Deck Pro GUI diag env):
//
// - How much of a refresh is data on the bus, and how much is the panel's own
//   waveform with the bus idle? RefreshMeter adds up the time spent inside the
//   panel driver, which is data; the rest of the refresh is the panel's.
// - How long does a received packet wait for the loop to read it, and was a
//   refresh running meanwhile? RxWaitStats.
// - Does the radio take packets the firmware never reads? RxWindow compares the
//   SX1262's own GetStats count with the firmware's reads over the same window.
//
// Pure: no Arduino, no RadioLib. The firmware hands in times and counts.

#include <stdint.h>

namespace offband {
namespace busbase {

// A packet that waits longer than this for the loop gets its own log line.
constexpr uint32_t kRxWaitLogMs = 100;
// How often the chip's counters are read and the window's line is logged.
constexpr uint32_t kStatsPeriodMs = 60000;
// More packets than this in one window can't be received (the SX1262 at the
// fastest LoRa setting takes well under 100 a second), so a 16-bit counter
// that grew by more was reset rather than wrapped.
constexpr uint32_t kMaxChipGrowth = 6000;

// A refresh is running (set by the panel driver, read by the radio wrapper),
// and how many have started. Read in the radio's interrupt, so volatile.
inline volatile bool g_refreshing = false;
inline volatile uint32_t g_refresh_seq = 0;

// One refresh, split into data and the panel's own time. Each call into the
// panel driver is a pass: what it takes is data (and the driver's short fixed
// waits), and the caller can do nothing else meanwhile. Everything between
// passes is the panel changing by itself. The longest gap between two passes
// is the longest the caller was away: with the refresh off the main loop
// (Epic D) that is the slowest loop pass while the panel was busy.
class RefreshMeter {
public:
  void start(uint32_t now_us) {
    *this = RefreshMeter();
    _t0 = now_us;
    _last_exit = now_us;
  }
  void pass(uint32_t enter_us, uint32_t exit_us) {
    const uint32_t gap = enter_us - _last_exit;
    if (gap > _longest_gap_us) _longest_gap_us = gap;
    _data_us += exit_us - enter_us;
    _last_exit = exit_us;
    _passes++;
  }
  uint32_t totalUs(uint32_t end_us) const { return end_us - _t0; }
  uint32_t dataUs() const { return _data_us; }
  uint32_t busyUs(uint32_t end_us) const {
    const uint32_t t = totalUs(end_us);
    return t > _data_us ? t - _data_us : 0;
  }
  uint32_t longestGapUs() const { return _longest_gap_us; }
  uint32_t passes() const { return _passes; }

private:
  uint32_t _t0 = 0;
  uint32_t _last_exit = 0;
  uint32_t _data_us = 0;
  uint32_t _longest_gap_us = 0;
  uint32_t _passes = 0;
};

// The packets read in one stats window: how many, how many waited over
// kRxWaitLogMs, how many of those had a refresh start or run while they
// waited, and the longest wait.
class RxWaitStats {
public:
  void note(uint32_t wait_ms, bool during_refresh) {
    _count++;
    if (wait_ms > _max_ms) _max_ms = wait_ms;
    if (wait_ms > kRxWaitLogMs) {
      _over++;
      if (during_refresh) _over_in_refresh++;
    }
  }
  void reset() { *this = RxWaitStats(); }
  uint32_t count() const { return _count; }
  uint32_t over() const { return _over; }
  uint32_t overInRefresh() const { return _over_in_refresh; }
  uint32_t maxMs() const { return _max_ms; }

private:
  uint32_t _count = 0;
  uint32_t _over = 0;
  uint32_t _over_in_refresh = 0;
  uint32_t _max_ms = 0;
};

// A packet waited through a refresh if one was running when its interrupt
// came, or one started before the loop read it.
inline bool waitedThroughRefresh(bool refreshing_at_irq, uint32_t seq_at_irq, uint32_t seq_now) {
  return refreshing_at_irq || seq_now != seq_at_irq;
}

// One reading of the counters: the SX1262's GetStats (16-bit, since its last
// reset) and the firmware's reads (good and failed).
struct RxCounts {
  uint16_t chip_rx = 0;
  uint16_t chip_crc = 0;
  uint16_t chip_hdr = 0;
  uint32_t fw_ok = 0;
  uint32_t fw_err = 0;
};

// The window between two readings. `unread` is what the chip counted as
// received less what the firmware read, good or failed: a positive count is
// packets the chip took and the firmware never saw.
struct RxWindow {
  uint32_t chip_rx = 0;
  uint32_t chip_crc = 0;
  uint32_t chip_hdr = 0;
  uint32_t fw_ok = 0;
  uint32_t fw_err = 0;
  int32_t unread = 0;
  bool chip_reset = false;   // a chip counter went backwards: it was reset
};

// A 16-bit counter's growth. It wraps after 65,535 packets, which a long run
// on a busy mesh reaches, so the growth is taken modulo 2^16. A growth larger
// than one window can hold means the counter was reset (a radio reset or a
// cold sleep), and then its growth is its new value.
inline uint32_t chipGrowth(uint16_t prev, uint16_t now, bool* reset) {
  const uint32_t grew = uint16_t(now - prev);
  if (grew <= kMaxChipGrowth) return grew;
  *reset = true;
  return now;
}

inline RxWindow rxWindow(const RxCounts& prev, const RxCounts& now) {
  RxWindow w;
  w.chip_rx = chipGrowth(prev.chip_rx, now.chip_rx, &w.chip_reset);
  w.chip_crc = chipGrowth(prev.chip_crc, now.chip_crc, &w.chip_reset);
  w.chip_hdr = chipGrowth(prev.chip_hdr, now.chip_hdr, &w.chip_reset);
  w.fw_ok = now.fw_ok - prev.fw_ok;
  w.fw_err = now.fw_err - prev.fw_err;
  w.unread = int32_t(w.chip_rx) - int32_t(w.fw_ok + w.fw_err);
  return w;
}

}  // namespace busbase
}  // namespace offband
