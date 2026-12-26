#pragma once

// Epic Y (#2632, Y0 #2639): joining the conference channels in one step, and
// whether the conference behavior may run. The rules only, with no Arduino, no
// LVGL and no crypto, so the native suite walks them.
//
// The join writes into a radio's channel table that may already hold channels
// the user chose. Every way to get that wrong is silent on screen: an
// overwritten channel, a second copy of one, a list that reorders. So the
// planner never writes anything. It says where each missing channel would go,
// and the caller does the writes through the app's own channel path.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ChannelAdd.h"

namespace offband {
namespace gui {

// The most conference channels a plan can carry. The table has seven; the
// headroom costs a few bytes on the stack and lets it grow without an edit here.
constexpr int kConferenceMax = 12;

struct ConferencePlan {
  // For each table entry, in table order: the slot it goes into, or -1 when it
  // is already held or did not fit. held[i] tells those two apart.
  int8_t slot[kConferenceMax];
  bool held[kConferenceMax];
  int joined;    // entries given a slot
  int already;   // entries the radio holds already, matched by key
  int skipped;   // entries with no free slot left
};

// Where each of the `n` conference channels (`keys`, in table order) goes in a
// radio whose table is `slots[0..count)`.
//
// - Held means a slot already has the key. Names are local, so a renamed
//   conference channel is held, and it keeps its slot and its settings.
// - A missing channel takes the first free slot, in table order, so when the
//   table is nearly full the first entries are the ones that fit.
// - A key that appears twice in `keys` is planned once; the second copy counts
//   as held, never as a second slot.
// - Slot 0 is never planned: it is Public's (firstFreeChannelSlot).
//
// `slots` is read only. Entries past kConferenceMax are ignored.
inline ConferencePlan planConferenceJoin(const ChannelSlot* slots, int count,
                                         const uint8_t (*keys)[kChannelKeyLen], int n) {
  ConferencePlan plan{};
  if (n > kConferenceMax) n = kConferenceMax;
  if (!slots || count < 0) count = 0;
  // The planned-slot mask is 64 bits. MAX_GROUP_CHANNELS is 40 on every GUI env,
  // so nothing real is cut; a larger table would plan into its first 64 only.
  if (count > 64) count = 64;

  // No copy of the table: this runs on the GUI task's stack, inside an LVGL
  // callback. Slots planned earlier in this call are a bit each.
  uint64_t planned = 0;

  for (int i = 0; i < n; i++) {
    plan.slot[i] = -1;
    bool held = findChannelByKey(slots, count, keys[i]) >= 0;
    for (int j = 0; j < i && !held; j++) {   // or planned already, under an earlier entry
      held = plan.slot[j] >= 0 && memcmp(keys[j], keys[i], kChannelKeyLen) == 0;
    }
    if (held) {
      plan.held[i] = true;
      plan.already++;
      continue;
    }
    int free_slot = -1;
    for (int s = 1; s < count; s++) {   // never 0: it is Public's (firstFreeChannelSlot)
      if (!slots[s].used && !(planned & (uint64_t(1) << s))) {
        free_slot = s;
        break;
      }
    }
    if (free_slot < 0) {
      plan.skipped++;
      continue;
    }
    plan.slot[i] = int8_t(free_slot);
    planned |= uint64_t(1) << free_slot;
    plan.joined++;
  }
  return plan;
}

// What switching on did, after the writes: a planned channel whose write was
// refused counts as skipped, so the numbers are what the radio now holds.
struct ConferenceResult {
  int joined;
  int already;
  int skipped;
};

// The Experimental row's hint after a switch (owner-approved mockups 3–6):
//   on:  "Joined 7 channels", "Joined 4 · 3 already here", "Joined 2 · 5 didn't fit",
//        "Already joined" when every channel was held
//   off: "Channels kept · leave them from Chat"
// *warn is set when something didn't fit, so the screen draws it in amber.
inline void conferenceNote(bool on, const ConferenceResult& r, char* out, size_t n, bool* warn) {
  if (warn) *warn = false;
  if (!out || n == 0) return;
  if (!on) {
    snprintf(out, n, "Channels kept \xC2\xB7 leave them from Chat");
    return;
  }
  if (r.skipped > 0) {
    if (warn) *warn = true;
    snprintf(out, n, "Joined %d \xC2\xB7 %d didn't fit", r.joined, r.skipped);
  } else if (r.joined == 0) {
    snprintf(out, n, "Already joined");
  } else if (r.already > 0) {
    snprintf(out, n, "Joined %d \xC2\xB7 %d already here", r.joined, r.already);
  } else {
    snprintf(out, n, "Joined %d channel%s", r.joined, r.joined == 1 ? "" : "s");
  }
}

// Whether the conference behavior may run. A build with no switch (the badge,
// the T1000-E, the Wio Tracker) keeps running it as it always has; a build
// with the switch runs it only while the switch is On.
constexpr bool conferenceBehaviorOn(bool has_switch, bool switch_on) {
  return !has_switch || switch_on;
}

}  // namespace gui
}  // namespace offband
