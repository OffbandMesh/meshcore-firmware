#pragma once

// How long a held introduction waits for its recipient (#2327, plan choice 7), on its own
// so a pure module can read it without IntroHold.h's mesh headers. The recipient's queue
// expires an entry after it, and the sender's GUI shows its own DM as waiting for the same
// span (GuiViews.h kIntroWaitSecs, Epic Z #2870): one literal, so the two cannot drift.

#include <stdint.h>

namespace offband {
namespace intro_dm {

constexpr uint32_t kDefaultHoldSecs = 24UL * 60UL * 60UL;

}  // namespace intro_dm
}  // namespace offband
