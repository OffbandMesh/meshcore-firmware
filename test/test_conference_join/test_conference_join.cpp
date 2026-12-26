// Epic Y (#2632, Y0 #2639): joining the conference channels in one step.
// What a screen can't show: that a channel the user already has is left
// alone, that nothing lands twice or on top of another channel, and that a
// full table says how many didn't fit instead of quietly joining fewer.

#include <gtest/gtest.h>

#include <stdio.h>
#include <string.h>

#include <string>

#include "helpers/gui/ConferenceJoin.h"

using namespace offband::gui;

namespace {

constexpr int kSlots = 40;   // MAX_GROUP_CHANNELS on the GUI envs
constexpr int kConf = 7;     // the badge's table

// Distinct, recognizable keys: conference entry i is all bytes 0xC0 + i, and a
// user's own channel j is all bytes 0x10 + j.
void fill(uint8_t key[kChannelKeyLen], uint8_t b) { memset(key, b, kChannelKeyLen); }

struct Radio {
  ChannelSlot slots[kSlots]{};
  Radio() {
    slots[0].used = true;   // Public
    fill(slots[0].key, 0x01);
  }
  void put(int slot, uint8_t b) {
    slots[slot].used = true;
    fill(slots[slot].key, b);
  }
};

struct Conf {
  uint8_t keys[kConf][kChannelKeyLen];
  Conf() {
    for (int i = 0; i < kConf; i++) fill(keys[i], uint8_t(0xC0 + i));
  }
};

}  // namespace

// ------------------------------------------------------------ positive

TEST(ConferenceJoin, AFreshRadioJoinsAllSevenInTableOrder) {
  Radio r;
  Conf c;
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  EXPECT_EQ(p.joined, 7);
  EXPECT_EQ(p.already, 0);
  EXPECT_EQ(p.skipped, 0);
  for (int i = 0; i < kConf; i++) {
    EXPECT_EQ(p.slot[i], 1 + i) << "entry " << i;
    EXPECT_FALSE(p.held[i]);
  }
}

TEST(ConferenceJoin, OnlyTheMissingOnesAreJoined) {
  Radio r;
  r.put(1, 0x11);   // a user's channel
  r.put(2, 0xC1);   // conference entry 1, already held
  r.put(3, 0xC4);   // conference entry 4, already held
  Conf c;
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  EXPECT_EQ(p.joined, 5);
  EXPECT_EQ(p.already, 2);
  EXPECT_EQ(p.skipped, 0);
  EXPECT_TRUE(p.held[1]);
  EXPECT_TRUE(p.held[4]);
  EXPECT_EQ(p.slot[1], -1);
  EXPECT_EQ(p.slot[4], -1);
  // The rest fill the free slots from 4 up, in table order.
  EXPECT_EQ(p.slot[0], 4);
  EXPECT_EQ(p.slot[2], 5);
  EXPECT_EQ(p.slot[3], 6);
  EXPECT_EQ(p.slot[5], 7);
  EXPECT_EQ(p.slot[6], 8);
}

TEST(ConferenceJoin, GapsLeftByALeftChannelAreFilledFirst) {
  Radio r;
  r.put(1, 0x11);
  r.put(3, 0x13);   // slot 2 is a gap a Leave left behind
  Conf c;
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  EXPECT_EQ(p.slot[0], 2);
  EXPECT_EQ(p.slot[1], 4);
}

TEST(ConferenceJoin, ANearlyFullTableJoinsTheFirstEntries) {
  Radio r;
  for (int s = 1; s < kSlots - 2; s++) r.put(s, uint8_t(0x10 + s));   // two free: 38 and 39
  Conf c;
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  EXPECT_EQ(p.joined, 2);
  EXPECT_EQ(p.skipped, 5);
  EXPECT_EQ(p.slot[0], 38);   // the conference channel itself goes first
  EXPECT_EQ(p.slot[1], 39);
  for (int i = 2; i < kConf; i++) {
    EXPECT_EQ(p.slot[i], -1);
    EXPECT_FALSE(p.held[i]) << "didn't fit is not held";
  }
}

TEST(ConferenceJoin, SwitchingOnASecondTimeJoinsNothing) {
  Radio r;
  Conf c;
  const ConferencePlan first = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  for (int i = 0; i < kConf; i++) r.put(first.slot[i], uint8_t(0xC0 + i));
  const ConferencePlan again = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  EXPECT_EQ(again.joined, 0);
  EXPECT_EQ(again.already, 7);
  EXPECT_EQ(again.skipped, 0);
}

// ------------------------------------------------------------ negative

TEST(ConferenceJoin, NeverPlansAnOccupiedSlotOrPublic) {
  Radio r;
  for (int s = 1; s < kSlots; s += 2) r.put(s, uint8_t(0x10 + s));   // every odd slot taken
  Conf c;
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  for (int i = 0; i < kConf; i++) {
    ASSERT_GE(p.slot[i], 0);
    EXPECT_NE(p.slot[i], 0) << "slot 0 is Public's";
    EXPECT_FALSE(r.slots[p.slot[i]].used) << "entry " << i << " planned onto slot " << int(p.slot[i]);
  }
}

TEST(ConferenceJoin, NeverPlansTwoEntriesIntoOneSlot) {
  Radio r;
  Conf c;
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  for (int i = 0; i < kConf; i++) {
    for (int j = i + 1; j < kConf; j++) EXPECT_NE(p.slot[i], p.slot[j]);
  }
}

TEST(ConferenceJoin, AFullTableJoinsNothingAndSaysSo) {
  Radio r;
  for (int s = 1; s < kSlots; s++) r.put(s, uint8_t(0x10 + s % 0x30));
  Conf c;
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  EXPECT_EQ(p.joined, 0);
  EXPECT_EQ(p.skipped, 7);
  EXPECT_EQ(p.already, 0);
}

TEST(ConferenceJoin, ARenamedHeldChannelIsNotJoinedAgain) {
  // The key is the channel; the planner never sees names. A user who renamed
  // #queencitycon to "QCC" still holds it.
  Radio r;
  r.put(9, 0xC0);
  Conf c;
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  EXPECT_TRUE(p.held[0]);
  EXPECT_EQ(p.slot[0], -1);
  EXPECT_EQ(p.joined, 6);
}

TEST(ConferenceJoin, ADuplicateTableEntryIsPlannedOnce) {
  Radio r;
  uint8_t keys[2][kChannelKeyLen];
  fill(keys[0], 0xC0);
  fill(keys[1], 0xC0);
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, keys, 2);
  EXPECT_EQ(p.joined, 1);
  EXPECT_EQ(p.already, 1);
  EXPECT_EQ(p.slot[1], -1);
}

TEST(ConferenceJoin, TheRadiosTableIsNotWritten) {
  Radio r;
  Radio before = r;
  Conf c;
  planConferenceJoin(r.slots, kSlots, c.keys, kConf);
  EXPECT_EQ(memcmp(&before.slots, &r.slots, sizeof(r.slots)), 0);
}

TEST(ConferenceJoin, AnOversizedTableIsCappedNotOverrun) {
  Radio r;
  uint8_t keys[kConferenceMax + 3][kChannelKeyLen];
  for (int i = 0; i < kConferenceMax + 3; i++) fill(keys[i], uint8_t(0x80 + i));
  const ConferencePlan p = planConferenceJoin(r.slots, kSlots, keys, kConferenceMax + 3);
  EXPECT_EQ(p.joined, kConferenceMax);
}

// ------------------------------------------------------------ the row's note
// The words are the owner-approved mockups' (3–6), so a change here is a copy
// change he hasn't seen.

namespace {
std::string note(bool on, int joined, int already, int skipped, bool* warn) {
  char out[48];
  conferenceNote(on, ConferenceResult{joined, already, skipped}, out, sizeof out, warn);
  return out;
}
}  // namespace

TEST(ConferenceNote, MatchesTheMockups) {
  bool warn = true;
  EXPECT_EQ(note(true, 7, 0, 0, &warn), "Joined 7 channels");
  EXPECT_FALSE(warn);
  EXPECT_EQ(note(true, 4, 3, 0, &warn), "Joined 4 \xC2\xB7 3 already here");
  EXPECT_FALSE(warn);
  EXPECT_EQ(note(true, 2, 0, 5, &warn), "Joined 2 \xC2\xB7 5 didn't fit");
  EXPECT_TRUE(warn);
  EXPECT_EQ(note(false, 0, 0, 0, &warn), "Channels kept \xC2\xB7 leave them from Chat");
  EXPECT_FALSE(warn);
}

TEST(ConferenceNote, EdgeCasesReadRight) {
  bool warn = false;
  EXPECT_EQ(note(true, 1, 0, 0, &warn), "Joined 1 channel");
  EXPECT_EQ(note(true, 0, 7, 0, &warn), "Already joined");
  EXPECT_FALSE(warn);
  EXPECT_EQ(note(true, 0, 0, 7, &warn), "Joined 0 \xC2\xB7 7 didn't fit");
  EXPECT_TRUE(warn) << "nothing fit is a shortfall, not a success";
}

TEST(ConferenceNote, EveryNoteFitsTheShellsBuffer) {
  // GuiShell::_set_note is 48 bytes. snprintf would truncate silently.
  char out[48];
  for (int on = 0; on < 2; on++) {
    for (int j = 0; j <= 12; j++) {
      for (int k = 0; k <= 12; k++) {
        const int needed = snprintf(nullptr, 0, "Joined %d \xC2\xB7 %d already here", j, k);
        ASSERT_LT(needed, int(sizeof out));
        conferenceNote(on != 0, ConferenceResult{j, k, 0}, out, sizeof out, nullptr);
        EXPECT_LT(strlen(out), sizeof out - 1) << "truncated";
      }
    }
  }
}

// ------------------------------------------------------------ the gate

TEST(ConferenceGate, ABuildWithTheSwitchRunsOnlyWhileItIsOn) {
  EXPECT_FALSE(conferenceBehaviorOn(true, false));
  EXPECT_TRUE(conferenceBehaviorOn(true, true));
}

TEST(ConferenceGate, ABuildWithoutTheSwitchKeepsRunningIt) {
  // The badge, the T1000-E and the Wio Tracker: no switch, unchanged.
  EXPECT_TRUE(conferenceBehaviorOn(false, false));
  EXPECT_TRUE(conferenceBehaviorOn(false, true));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
