#pragma once

#include <stdint.h>

namespace offband {

// A reply stream (the contact list, say) stopped because the client it was for left
// before the end (Epic W #1891). Stopping it lets another client start its own at once.
// The one that left may be back in a moment, still waiting for the end of it (#178), so
// its next connect within the window is owed that end, once.
class CutStream {
  bool _cut = false;
  uint32_t _at = 0;

public:
  void mark(uint32_t now_ms) {
    _cut = true;
    _at = now_ms;
  }

  // Another stream of the same kind started.
  void clear() { _cut = false; }

  // Whether the client connecting now is owed the end. Asking settles it either way.
  bool take(uint32_t now_ms, uint32_t window_ms) {
    const bool owed = _cut && now_ms - _at <= window_ms;
    _cut = false;
    return owed;
  }
};

}  // namespace offband
