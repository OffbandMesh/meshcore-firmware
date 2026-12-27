#pragma once

// #2674 A1 (#2713): the T-Deck Pro's "before" numbers for the shared-bus Feature.
//
// Three questions, measured on the bench and logged through MeshLog under
// OFFBAND_BUS_BASELINE (set only in the T-Deck Pro GUI diag env):
//
// - How much of a refresh is data on the bus, and how much is the panel's own
//   waveform with the bus idle? RefreshSplit adds up the time the panel held
//   BUSY from GxEPD2's busy-hook calls; the rest of the refresh is data.
// - How long does a received packet wait for the loop to read it, and was a
//   refresh running meanwhile? RxWaitStats.
// - Does the radio take packets the firmware never reads? RxWindow compares the
//   SX1262's own GetStats count with the firmware's reads over the same window.
//
// Pure: no Arduino, no RadioLib. The firmware hands in times and counts.

#include <stdint.h>

namespace offband {
namespace busbase {

// The gap from the end of one busy-hook call to the start of the next, at or
// under which both belong to one BUSY wait. Each call is timed from its entry
// to its exit, so the hook's own work (the GUI's touch and keyboard reads, or
// the 1 ms delay) is inside a call, however long it takes. Between two calls of
// one wait GxEPD2 1.6.2 reads the BUSY pin twice and yield()s: microseconds,
// unless yield() hands the core to another task, which this allows for. A data
// phase shorter than this merges into BUSY, so the split errs by at most this
// much per wait. GxEPD2's 1 ms delay before each wait counts as data.
constexpr uint32_t kBusyGapUs = 500;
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

// One refresh, split into BUSY time and the rest. Each hook call counts as
// BUSY from entry to exit, and so does a gap of up to kBusyGapUs between two
// calls. The time before the first call and after the last one, and each
// longer gap, count as data. A wait that ends before the first hook call shows
// as no BUSY at all.
class RefreshSplit {
public:
  void start(uint32_t now_us) {
    _t0 = now_us;
    _last_exit = 0;
    _busy_us = 0;
    _waits = 0;
    _calls = 0;
  }
  void busyEnter(uint32_t now_us) {
    if (_calls && now_us - _last_exit <= kBusyGapUs) {
      _busy_us += now_us - _last_exit;
    } else {
      _waits++;
    }
    _enter = now_us;
    _calls++;
  }
  void busyExit(uint32_t now_us) {
    _busy_us += now_us - _enter;
    _last_exit = now_us;
  }
  uint32_t totalUs(uint32_t end_us) const { return end_us - _t0; }
  uint32_t busyUs() const { return _busy_us; }
  uint32_t dataUs(uint32_t end_us) const {
    const uint32_t t = totalUs(end_us);
    return t > _busy_us ? t - _busy_us : 0;
  }
  uint32_t waits() const { return _waits; }
  uint32_t calls() const { return _calls; }

private:
  uint32_t _t0 = 0;
  uint32_t _enter = 0;
  uint32_t _last_exit = 0;
  uint32_t _busy_us = 0;
  uint32_t _waits = 0;
  uint32_t _calls = 0;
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
