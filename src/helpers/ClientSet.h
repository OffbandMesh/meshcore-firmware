#pragma once

#include <stdint.h>

namespace offband {

// #2924 (Epic W #1891): which connected companion clients asked for something, such
// as message-request notices. A client is its source number, as
// BaseSerialInterface::lastSource() gives it; a build with one transport has one
// client, whose source is kAllSources (negative).
//
// Each client changes only its own entry, so one connecting or leaving never turns
// something off for another.
class ClientSet {
  static constexpr int kSlots = 7;
  static constexpr uint8_t kOnlyClient = 0x80;   // the negative source
  uint8_t _bits = 0;

  static uint8_t maskOf(int source) {   // not `bit`: Arduino.h has a macro by that name
    if (source < 0) return kOnlyClient;
    return source < kSlots ? uint8_t(1u << source) : uint8_t(0);
  }

  // fn(source) for each client in the set.
  template <typename Fn>
  void each(Fn&& fn) const {
    if (_bits & kOnlyClient) fn(-1);
    for (int i = 0; i < kSlots; i++)
      if (_bits & (1u << i)) fn(i);
  }

public:
  bool any() const { return _bits != 0; }
  bool has(int source) const { return (_bits & maskOf(source)) != 0; }

  void set(int source, bool on) {
    if (on) _bits |= maskOf(source);
    else _bits &= uint8_t(~maskOf(source));
  }

  // Drops every client `connected(source)` says is gone.
  template <typename Connected>
  void prune(Connected&& connected) {
    uint8_t kept = 0;
    each([&](int source) { if (connected(source)) kept |= maskOf(source); });
    _bits = kept;
  }

  // True if `test(source)` is true for at least one client.
  template <typename Test>
  bool anyOf(Test&& test) const {
    bool hit = false;
    each([&](int source) { if (test(source)) hit = true; });
    return hit;
  }

  // Offers to every client, even after one refuses. True if none refused.
  template <typename Write>
  bool writeAll(Write&& write) const {
    bool ok = true;
    each([&](int source) { if (!write(source)) ok = false; });
    return ok;
  }
};

}  // namespace offband
