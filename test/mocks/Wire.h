#pragma once

// An I2C bus with one simulated device on it, for host tests of keyboard
// drivers (#2861). `answering` false is a device that has gone away: writes
// are not acknowledged and reads return nothing.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

class TwoWire {
public:
  // --- the simulated device ---
  uint8_t address = 0;
  bool answering = true;
  std::deque<std::vector<uint8_t>> replies;   // one per read, in order; then idle (all 0)
  // A register chip: a one-byte write names the register the next read returns.
  bool registers = false;
  uint8_t reg[256] = {};

  // --- what the driver did ---
  int probes = 0;   // writes of no bytes
  int reads = 0;
  std::vector<std::vector<uint8_t>> writes;   // acknowledged, probes left out

  // --- the Arduino calls ---
  void beginTransmission(uint8_t addr) {
    _to = addr;
    _tx.clear();
  }
  size_t write(uint8_t b) {
    _tx.push_back(b);
    return 1;
  }
  size_t write(const uint8_t* buf, size_t n) {
    _tx.insert(_tx.end(), buf, buf + n);
    return n;
  }
  uint8_t endTransmission(bool = true) {
    if (_tx.empty()) probes++;
    if (!answering || _to != address) return 2;   // address not acknowledged
    if (registers && !_tx.empty()) {
      _reg = _tx[0];
      if (_tx.size() > 1) reg[_reg] = _tx[1];
    }
    if (!_tx.empty()) writes.push_back(_tx);
    return 0;
  }
  uint8_t requestFrom(uint8_t addr, uint8_t n) {
    reads++;
    _rx.clear();
    if (!answering || addr != address) return 0;
    std::vector<uint8_t> r;
    if (registers) {
      r.push_back(reg[_reg]);
    } else if (!replies.empty()) {
      r = replies.front();
      replies.pop_front();
    }
    r.resize(n, 0);
    _rx.assign(r.begin(), r.end());
    return n;
  }
  int read() {
    if (_rx.empty()) return -1;
    const int b = _rx.front();
    _rx.pop_front();
    return b;
  }

private:
  uint8_t _to = 0, _reg = 0;
  std::vector<uint8_t> _tx;
  std::deque<uint8_t> _rx;
};

inline TwoWire Wire;
