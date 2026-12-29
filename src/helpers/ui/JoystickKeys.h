#pragma once

#include <stdint.h>
#include "UIScreen.h"

// #2838: what each control on a 5-way joystick board sends to the UI. Used by the
// UI_HAS_JOYSTICK input loop in ui-new (the Wio Tracker L1 family). Header-only, so it
// is unit-tested natively.
//
// Up and down are new (the loop never read them before #2845). The Menu button's single
// click is new too: it is Back, the key backsOut() and the screens already take. Its
// triple click keeps its old job.
namespace joystick {

enum class Input : uint8_t { Up, Down, Left, Right, Press, MenuClick, MenuTriple };

// #2844 stub: A2 (#2845) fills this in. Until then nothing maps.
inline uint8_t keyFor(Input) { return 0; }

}  // namespace joystick
