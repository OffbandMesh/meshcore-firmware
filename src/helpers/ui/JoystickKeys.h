#pragma once

#include <stdint.h>
#include "UIScreen.h"

// #2838: what each control on a 5-way joystick board sends to the UI. Used by the
// UI_HAS_JOYSTICK input loop in ui-new (the Wio Tracker L1 family). Header-only, so it
// is unit-tested natively.
//
// Up and down are new (the loop never read them before #2845), and so is the Menu
// button's single click: it is Back, the key backsOut() and the screens already take.
// Both are read only where the board sets UI_JOYSTICK_5WAY. The triple click keeps its
// old job.
namespace joystick {

enum class Input : uint8_t { Up, Down, Left, Right, Press, MenuClick, MenuTriple };

inline uint8_t keyFor(Input in) {
  switch (in) {
    case Input::Up:         return KEY_UP;
    case Input::Down:       return KEY_DOWN;
    case Input::Left:       return KEY_LEFT;
    case Input::Right:      return KEY_RIGHT;
    case Input::Press:      return KEY_ENTER;
    case Input::MenuClick:  return KEY_CANCEL;
    case Input::MenuTriple: return KEY_SELECT;
  }
  return 0;
}

}  // namespace joystick
