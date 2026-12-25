#pragma once

// #2614 (Epic #1765): whether an event may sound on the companion GUI, decided BEFORE the
// shared tune engine (examples/companion_radio/ToneEngine.h) picks what it sounds like.
//
// The GUI's own switches stay in force when it moves onto the engine:
//   - "Notifications" (gui.notify_on) is the master switch over every message event.
//   - "Direct messages" (gui.notify_dm) also gates a DM.
// A channel message is not gated here: MyMesh already required notifications on, Channel
// messages on and the channel's own mode before it called notifyChannel(), and only the
// sound is chosen in the UI. Ack and sent are feedback on the user's own action, not
// notifications, and are not gated, as the ack chirp was not before the engine.
//
// Room, new contact and sent default to silent (Tunes.h). Through the engine a client can
// give them a tune, as on the badge; this is what keeps them quiet with notifications off.
//
// Pure and Arduino-free, so the native suite tests it (test/test_gui_sounds).

#include <helpers/ui/Tunes.h>

namespace offband {
namespace gui {

inline bool eventSounds(ToneEvent ev, bool notify_on, bool notify_dm) {
  switch (ev) {
    case ToneEvent::ContactMessage: return notify_on && notify_dm;
    case ToneEvent::RoomMessage:
    case ToneEvent::NewContact:     return notify_on;
    case ToneEvent::ChannelMessage: return true;   // decided in MyMesh, see above
    case ToneEvent::Ack:
    case ToneEvent::Sent:           return true;   // feedback, not a notification
    default:                        return false;  // an event this table does not know
  }
}

}  // namespace gui
}  // namespace offband
