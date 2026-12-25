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

#include <stdint.h>
#include <helpers/ui/Tunes.h>
#include <helpers/ui/TuneSlots.h>

namespace offband {
namespace gui {

// #2616: Settings › Sounds, the tune rows in the order drawn (owner-approved mockup 2).
// Room and Sent are left out: the GUI never fires them (MyMesh never raises roomMessage,
// and sent needs a build flag no GUI env sets), so a tune set for them would never play.
// "Buzzer on" is Ack: toggleBuzzer() plays it when the buzzer comes on.
constexpr ToneEvent kSoundEvents[] = {ToneEvent::ContactMessage, ToneEvent::ChannelMessage,
                                      ToneEvent::NewContact, ToneEvent::Ack};
constexpr int kSoundRowCount = int(sizeof(kSoundEvents) / sizeof(kSoundEvents[0]));

// The tunes a picker offers, in id order: the named builtins, then the filled slots.
// `listed(id)` is the engine's own rule (ToneEngine::listed, tuneIsListed), so the sheet
// can never offer an id setEventTone would refuse, and the hidden entry stays hidden.
template <class Listed>
int listTuneIds(Listed listed, uint8_t* out, int max) {
  int n = 0;
  for (int id = 0; id < int(kPickerIdEnd) && n < max; id++) {
    if (listed(uint8_t(id))) out[n++] = uint8_t(id);
  }
  return n;
}

// The row holding `id`, or -1 when the list does not hold it (an emptied slot): the
// sheet then opens with nothing marked chosen rather than marking the wrong tune.
inline int tuneRow(const uint8_t* ids, int n, uint8_t id) {
  for (int i = 0; i < n; i++) {
    if (ids[i] == id) return i;
  }
  return -1;
}

// A channel's sheet (mockup 6): row 0 is Default, which un-sets the channel's own
// choice, then the tunes. These map a row to the byte /channels2 stores and back.
inline uint8_t channelRowStored(const uint8_t* ids, int n, int row) {
  if (row <= 0 || row > n) return kChannelTuneUnset;
  return encodeChannelTune(ids[row - 1]);
}

inline int channelStoredRow(const uint8_t* ids, int n, uint8_t stored) {
  if (stored == kChannelTuneUnset) return 0;
  const int r = tuneRow(ids, n, decodeChannelTune(stored));
  return r < 0 ? -1 : r + 1;
}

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
