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

#include <stdint.h>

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
  if (count < 0) count = 0;
  if (count > 64) count = 64;   // MAX_GROUP_CHANNELS is 40 on every GUI env

  // A working copy, so slots planned earlier in this call count as taken.
  ChannelSlot work[64];
  for (int i = 0; i < count; i++) work[i] = slots[i];

  for (int i = 0; i < n; i++) {
    plan.slot[i] = -1;
    if (findChannelByKey(work, count, keys[i]) >= 0) {
      plan.held[i] = true;
      plan.already++;
      continue;
    }
    const int free_slot = firstFreeChannelSlot(work, count);
    if (free_slot < 0) {
      plan.skipped++;
      continue;
    }
    plan.slot[i] = int8_t(free_slot);
    work[free_slot].used = true;
    for (unsigned b = 0; b < kChannelKeyLen; b++) work[free_slot].key[b] = keys[i][b];
    plan.joined++;
  }
  return plan;
}

// Whether the conference behavior may run. A build with no switch (the badge,
// the T1000-E, the Wio Tracker) keeps running it as it always has; a build
// with the switch runs it only while the switch is On.
constexpr bool conferenceBehaviorOn(bool has_switch, bool switch_on) {
  return !has_switch || switch_on;
}

}  // namespace gui
}  // namespace offband
