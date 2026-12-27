#include "TabStrip.h"

namespace offband {
namespace gui {

// Epic Z (#2633) Z0 stubs: test_gui_tabs pins what these return. Z2
// implements them.
uint8_t nextTab(uint8_t cur, uint8_t count) {
  (void)count;
  return cur;
}

uint8_t prevTab(uint8_t cur, uint8_t count) {
  (void)count;
  return cur;
}

int16_t stripOffset(int16_t cur, uint8_t sel, uint8_t count, int16_t tab_px, int16_t window_px) {
  (void)sel;
  (void)count;
  (void)tab_px;
  (void)window_px;
  return cur;
}

bool hiddenBefore(int16_t offset) {
  (void)offset;
  return false;
}

bool hiddenAfter(int16_t offset, uint8_t count, int16_t tab_px, int16_t window_px) {
  (void)offset;
  (void)count;
  (void)tab_px;
  (void)window_px;
  return false;
}

}  // namespace gui
}  // namespace offband
