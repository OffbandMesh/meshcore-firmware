#pragma once

// LVGL on the GUI panel (#1441): two partial draw buffers in internal DMA
// RAM, so LVGL renders into one while the other is on the wire.

#include <stddef.h>
#include <stdint.h>

#include "../TouchFrame.h"

class GuiPanel;

namespace offband {
namespace gui {

// Registers the touch controller (CHSC6x or GT911) as LVGL's pointer input.
// Call after lvglBegin(). The last touched point is kept so a release lands
// where the finger left.
void lvglAttachTouch(TouchSource& touch, const TouchMapping& mapping);

// The last mapped touch point, for the test screen's calibration readout.
bool lvglLastTouch(uint16_t* x, uint16_t* y);

// #2430: whether the current (or last) press was made while the e-paper panel refreshed,
// and replayed to LVGL after it. Such a press lands on whatever the refresh drew,
// not on what the finger was aimed at, so a control that must only act on a deliberate
// choice ignores it. Always false on a TFT panel.
bool lvglPressCaughtInRefresh();

// Whether the e-paper panel is refreshing (#2674). The main loop runs through
// it, and LVGL goes on drawing for the next one, but input waits: a key or
// button acts once the glass shows the screen it was pressed against. Touch is
// kept and replayed by the port itself. Always false on a TFT panel.
bool lvglRefreshing();

// Something else on the board bus to read during an e-paper refresh, so what
// it holds isn't lost (the T-Deck Pro keyboard, #2149). Called on every pass,
// in the UI loop's task like every other bus read, so it never contends with
// touch. It must return quickly. Nothing on a TFT panel.
void lvglSetBusyClient(void (*client)());

// Keys and touches from a refresh go to the GUI in the order they were made
// (EinkInput.h). The port asks `waiting` for the oldest key not yet taken, and
// when it was read; lvglTouchWaiting() says the same of touch. Nothing, and
// false, on a TFT panel.
void lvglSetKeyWaiting(bool (*waiting)(uint32_t* at));
bool lvglTouchWaiting(uint32_t* at);

// A key was pressed, so the e-paper refresh that shows it waits the short key
// gap rather than the full one (#2164). Nothing on a TFT panel.
void lvglNoteKey();

// 1/10 of the 320-row portrait screen per buffer (PLAN.md A3).
constexpr uint16_t kDrawBufLines = 32;

// Allocates the buffers, brings up the panel and registers it with LVGL.
// Returns false (and leaves LVGL uninitialized) if either step fails.
bool lvglBegin(GuiPanel& panel);

// Runs LVGL's timers and rendering. Call from the main loop.
void lvglLoop();

// E-paper keeps its image with no power (#2218): before the panel sleeps,
// draws what changed and sends it to the glass at once, as a full refresh,
// ignoring the gap between refreshes. Blocks for the refresh. Returns the ms
// it took, 0 when nothing was waiting or the panel isn't e-paper.
uint32_t lvglPaintBeforeSleep();

// Epic H: turns the panel (MADCTL from the board's portrait value), sets
// LVGL's resolution, and maps touches to match. 90 and 270 are landscape;
// anything else is portrait.
void lvglSetRotation(uint16_t rotation, uint8_t portrait_madctl);

// Bytes held by the two draw buffers, for the memory telemetry.
size_t lvglDrawBufBytes();

// Screen refreshes since the last call, with their average and longest
// duration in ms (render plus transfer), then resets. For the frame-rate
// check on the bench (#1441).
void lvglTakeFrameStats(uint32_t* frames, uint32_t* avg_ms, uint32_t* max_ms);

}  // namespace gui
}  // namespace offband
