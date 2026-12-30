#pragma once

// 32-bit FNV-1a, for the GUI's redraw signatures (#2871): a screen hashes what it
// shows and redraws only when the hash moves. Not for anything security-related.
//
// mix() takes a whole value per step. Mixing bytes one at a time is standard
// FNV-1a; mixing wider values is the same recurrence over words, which is what
// the detail and radar signatures always did.

#include <stdint.h>

namespace offband {
namespace gui {

struct Fnv1a {
  static constexpr uint32_t kBasis = 2166136261u;
  static constexpr uint32_t kPrime = 16777619u;
  uint32_t h = kBasis;
  void mix(uint32_t v) { h = (h ^ v) * kPrime; }
};

}  // namespace gui
}  // namespace offband
