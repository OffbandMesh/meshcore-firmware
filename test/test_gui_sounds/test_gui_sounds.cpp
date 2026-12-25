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

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
