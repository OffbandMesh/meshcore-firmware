// #2614 (Epic #1765): the GUI's notification switches, applied before the tune engine.
// Negative cases first: a gate only ever shown passing proves nothing.

#include <gtest/gtest.h>
#include "helpers/gui/GuiSounds.h"

using offband::ToneEvent;
using offband::gui::eventSounds;

TEST(GuiSounds, NotificationsOffSilencesEveryMessageEvent) {
  EXPECT_FALSE(eventSounds(ToneEvent::ContactMessage, false, true));
  EXPECT_FALSE(eventSounds(ToneEvent::RoomMessage, false, true));
  EXPECT_FALSE(eventSounds(ToneEvent::NewContact, false, true));
}

TEST(GuiSounds, DirectMessagesOffSilencesADmOnly) {
  EXPECT_FALSE(eventSounds(ToneEvent::ContactMessage, true, false));
  EXPECT_TRUE(eventSounds(ToneEvent::RoomMessage, true, false));
  EXPECT_TRUE(eventSounds(ToneEvent::NewContact, true, false));
}

TEST(GuiSounds, AnEventTheTableDoesNotKnowIsSilent) {
  EXPECT_FALSE(eventSounds(ToneEvent::Count, true, true));
  EXPECT_FALSE(eventSounds((ToneEvent)200, true, true));
}

TEST(GuiSounds, MessageEventsSoundWithBothSwitchesOn) {
  EXPECT_TRUE(eventSounds(ToneEvent::ContactMessage, true, true));
  EXPECT_TRUE(eventSounds(ToneEvent::RoomMessage, true, true));
  EXPECT_TRUE(eventSounds(ToneEvent::NewContact, true, true));
}

// The mesh layer already applied notifications, Channel messages and the channel's mode
// before notifyChannel(), so the GUI does not decide it a second time.
TEST(GuiSounds, AChannelMessageIsDecidedInTheMeshLayer) {
  EXPECT_TRUE(eventSounds(ToneEvent::ChannelMessage, false, false));
}

// Ack and sent confirm the user's own action. The ack chirp sounded with notifications
// off before the engine, and still does.
TEST(GuiSounds, FeedbackIsNotANotification) {
  EXPECT_TRUE(eventSounds(ToneEvent::Ack, false, false));
  EXPECT_TRUE(eventSounds(ToneEvent::Sent, false, false));
}

// ---- #2616: the Sounds page and the tune sheets ---------------------------------------

using offband::gui::channelRowStored;
using offband::gui::channelStoredRow;
using offband::gui::kSoundEvents;
using offband::gui::kSoundRowCount;
using offband::gui::listTuneIds;
using offband::gui::tuneRow;

namespace {
// The builtins as named, and slot 2 filled: what a radio with one pushed tune lists.
bool listedWithSlot2(uint8_t id) {
  if (offband::isSlotId(id)) return offband::slotIndex(id) == 2;
  return offband::tuneName(id) != nullptr;
}
}  // namespace

TEST(GuiSounds, TheHiddenTuneIsNeverOffered) {
  uint8_t ids[32];
  const int n = listTuneIds(listedWithSlot2, ids, 32);
  EXPECT_EQ(tuneRow(ids, n, offband::kTuneTrigger), -1);
}

TEST(GuiSounds, AnEmptySlotIsNeverOffered) {
  uint8_t ids[32];
  const int n = listTuneIds(listedWithSlot2, ids, 32);
  EXPECT_EQ(tuneRow(ids, n, uint8_t(offband::kFirstSlotId + 0)), -1);
  EXPECT_EQ(tuneRow(ids, n, uint8_t(offband::kFirstSlotId + 7)), -1);
}

TEST(GuiSounds, TheListStopsAtItsCapacity) {
  uint8_t ids[3] = {0xEE, 0xEE, 0xEE};
  EXPECT_EQ(listTuneIds(listedWithSlot2, ids, 2), 2);
  EXPECT_EQ(ids[2], 0xEE);   // nothing written past the end
}

TEST(GuiSounds, BuiltinsComeFirstThenFilledSlots) {
  uint8_t ids[32];
  const int n = listTuneIds(listedWithSlot2, ids, 32);
  ASSERT_EQ(n, int(offband::visibleTuneCount()) + 1);
  for (int i = 0; i + 1 < n; i++) EXPECT_TRUE(offband::isBuiltinTune(ids[i]));
  EXPECT_EQ(ids[n - 1], uint8_t(offband::kFirstSlotId + 2));
  EXPECT_EQ(ids[0], offband::kTuneSilent);   // the mockup's first row
}

// A channel whose stored tune is no longer listed must not be shown as Default: it has
// made a choice, and Default means nothing is set.
TEST(GuiSounds, AnUnlistedChannelChoiceIsNotShownAsDefault) {
  uint8_t ids[32];
  const int n = listTuneIds(listedWithSlot2, ids, 32);
  const uint8_t gone = offband::encodeChannelTune(uint8_t(offband::kFirstSlotId + 5));
  EXPECT_EQ(channelStoredRow(ids, n, gone), -1);
}

TEST(GuiSounds, ChannelRowZeroIsDefaultAndUnsets) {
  uint8_t ids[32];
  const int n = listTuneIds(listedWithSlot2, ids, 32);
  EXPECT_EQ(channelRowStored(ids, n, 0), offband::kChannelTuneUnset);
  EXPECT_EQ(channelStoredRow(ids, n, offband::kChannelTuneUnset), 0);
  EXPECT_EQ(channelRowStored(ids, n, n + 1), offband::kChannelTuneUnset);   // out of range
}

// Silent is a choice, distinct from Default: on the radio they sound the same while the
// channel tune is Silent, but they store differently and the client tells them apart.
TEST(GuiSounds, ChannelRowsRoundTripThroughTheStoredByte) {
  uint8_t ids[32];
  const int n = listTuneIds(listedWithSlot2, ids, 32);
  for (int row = 0; row <= n; row++) {
    EXPECT_EQ(channelStoredRow(ids, n, channelRowStored(ids, n, row)), row) << "row " << row;
  }
  EXPECT_NE(channelRowStored(ids, n, 1), offband::kChannelTuneUnset);   // Silent is row 1
}

TEST(GuiSounds, TheSoundsPageListsTheEventsTheGuiFires) {
  ASSERT_EQ(kSoundRowCount, 4);
  EXPECT_EQ(kSoundEvents[0], ToneEvent::ContactMessage);
  EXPECT_EQ(kSoundEvents[1], ToneEvent::ChannelMessage);
  EXPECT_EQ(kSoundEvents[2], ToneEvent::NewContact);
  EXPECT_EQ(kSoundEvents[3], ToneEvent::Ack);
  for (int i = 0; i < kSoundRowCount; i++) {
    EXPECT_NE(kSoundEvents[i], ToneEvent::RoomMessage);
    EXPECT_NE(kSoundEvents[i], ToneEvent::Sent);
  }
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
