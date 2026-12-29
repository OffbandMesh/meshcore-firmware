// Epic Z (#2633), Z0 (#2722): the tab bar that scrolls, Chat and DMs, your own
// DM's request status, and the banner, pinned before they are built.
// Plan of record: docs/initiatives/1312-frontend-gui/1313-companion-gui/
// 2633-dms-tab/PLAN.md; owner-approved mockups epic-z-dms-mockups.html.

#include <gtest/gtest.h>

#include <string.h>

#include "helpers/gui/GuiViews.h"
#include "helpers/gui/TabStrip.h"

using namespace offband::gui;

namespace {

constexpr uint8_t kSix = uint8_t(ShellTab::Count);
// Portrait (class A): 240 px across, tabs a fifth of it. The landscape rail
// (class B): 220 px below the 20 px status strip, tabs a fifth of that.
constexpr int16_t kPortraitTab = 48, kPortraitWin = 240;
constexpr int16_t kRailTab = 44, kRailWin = 220;

bool whole(int16_t off, uint8_t sel, int16_t tab, int16_t win) {
  return int32_t(sel) * tab >= off && int32_t(sel + 1) * tab <= off + win;
}

// 2026-12-27 18:00:00 UTC.
constexpr uint32_t kSent = 1798394400u;

MsgRecord ownDm(Delivery d, uint8_t reason = 0) {
  MsgRecord m;
  memset(&m, 0, sizeof m);
  m.seq = 1;
  m.time = kSent;
  m.own = 1;
  m.delivery = uint8_t(d);
  m.echoes = reason;
  return m;
}

const char* kWaiting = "Waiting for them to accept your message request.";
const char* kNoReason = "Not accepted. They may not have seen the request.";

}  // namespace

// ---------------------------------------------------------------- tab bar

TEST(TabStrip, OrderIsTheOwnersRuling) {
  EXPECT_EQ(uint8_t(ShellTab::Home), 0);
  EXPECT_EQ(uint8_t(ShellTab::Chat), 1);
  EXPECT_EQ(uint8_t(ShellTab::Dms), 2);
  EXPECT_EQ(uint8_t(ShellTab::Nodes), 3);
  EXPECT_EQ(uint8_t(ShellTab::Map), 4);
  EXPECT_EQ(uint8_t(ShellTab::Setup), 5);
  EXPECT_EQ(kSix, 6);
}

TEST(TabStrip, NextAndPreviousWrapBothWays) {
  EXPECT_EQ(nextTab(0, kSix), 1);
  EXPECT_EQ(nextTab(2, kSix), 3);
  EXPECT_EQ(nextTab(5, kSix), 0);
  EXPECT_EQ(prevTab(0, kSix), 5);
  EXPECT_EQ(prevTab(3, kSix), 2);
}

TEST(TabStrip, NextVisitsEveryTabOnceAndComesBack) {
  bool seen[kSix] = {};
  uint8_t t = 0;
  for (int i = 0; i < kSix; i++) {
    EXPECT_FALSE(seen[t]) << "tab " << int(t) << " visited twice";
    seen[t] = true;
    t = nextTab(t, kSix);
  }
  EXPECT_EQ(t, 0);
  for (bool s : seen) EXPECT_TRUE(s);
}

TEST(TabStrip, DegenerateCountsStayInRange) {
  EXPECT_EQ(nextTab(0, 0), 0);
  EXPECT_EQ(prevTab(0, 0), 0);
  EXPECT_EQ(nextTab(0, 1), 0);
  EXPECT_EQ(prevTab(0, 1), 0);
  EXPECT_EQ(nextTab(9, kSix), 0);   // out of range in: back to the first
}

TEST(TabStrip, PortraitScrollsOneTabForSetupAndBack) {
  // Six 48 px tabs are 288 px in a 240 px window: one tab's worth to scroll.
  EXPECT_EQ(stripOffset(0, uint8_t(ShellTab::Setup), kSix, kPortraitTab, kPortraitWin), 48);
  EXPECT_EQ(stripOffset(48, uint8_t(ShellTab::Home), kSix, kPortraitTab, kPortraitWin), 0);
}

TEST(TabStrip, ATabAlreadyWholeDoesNotMoveTheStrip) {
  EXPECT_EQ(stripOffset(0, uint8_t(ShellTab::Map), kSix, kPortraitTab, kPortraitWin), 0);
  EXPECT_EQ(stripOffset(48, uint8_t(ShellTab::Chat), kSix, kPortraitTab, kPortraitWin), 48);
  EXPECT_EQ(stripOffset(48, uint8_t(ShellTab::Dms), kSix, kPortraitTab, kPortraitWin), 48);
}

TEST(TabStrip, RailScrollsTheSameWayDownward) {
  EXPECT_EQ(stripOffset(0, uint8_t(ShellTab::Setup), kSix, kRailTab, kRailWin), 44);
  EXPECT_EQ(stripOffset(44, uint8_t(ShellTab::Home), kSix, kRailTab, kRailWin), 0);
  EXPECT_EQ(stripOffset(0, uint8_t(ShellTab::Dms), kSix, kRailTab, kRailWin), 0);
}

TEST(TabStrip, AWindowThatIsNotAWholeNumberOfTabsStillShowsTheTabWhole) {
  // 288 px of tabs in 230 px: the most the strip scrolls is 58.
  EXPECT_EQ(stripOffset(0, uint8_t(ShellTab::Setup), kSix, kPortraitTab, 230), 58);
  EXPECT_EQ(stripOffset(58, uint8_t(ShellTab::Home), kSix, kPortraitTab, 230), 0);
  EXPECT_EQ(stripOffset(58, uint8_t(ShellTab::Chat), kSix, kPortraitTab, 230), 48);
}

TEST(TabStrip, AStripThatFitsNeverScrolls) {
  EXPECT_EQ(stripOffset(0, 4, 5, kPortraitTab, kPortraitWin), 0);
  EXPECT_EQ(stripOffset(30, 2, 5, kPortraitTab, kPortraitWin), 0);
}

TEST(TabStrip, AnOffsetOutOfRangeIsPulledBack) {
  EXPECT_EQ(stripOffset(-10, 0, kSix, kPortraitTab, kPortraitWin), 0);
  EXPECT_EQ(stripOffset(500, uint8_t(ShellTab::Setup), kSix, kPortraitTab, kPortraitWin), 48);
}

TEST(TabStrip, ASeventhTabNeedsNoLayoutChange) {
  // Nothing names the count: seven tabs scroll two tabs' worth in portrait.
  EXPECT_EQ(nextTab(5, 7), 6);
  EXPECT_EQ(nextTab(6, 7), 0);
  EXPECT_EQ(stripOffset(0, 6, 7, kPortraitTab, kPortraitWin), 96);
  EXPECT_TRUE(hiddenAfter(48, 7, kPortraitTab, kPortraitWin));
  EXPECT_FALSE(hiddenAfter(96, 7, kPortraitTab, kPortraitWin));
}

TEST(TabStrip, EverySelectedTabIsWholeAtEveryWidthAndCount) {
  for (uint8_t count = 1; count <= 9; count++) {
    for (int16_t win = 150; win <= 400; win += 7) {
      int16_t off = 0;
      uint8_t t = 0;
      uint32_t visited = 1;   // tab 0, where it starts
      // Forward through every tab twice, then back, from where each left off.
      for (int step = 0; step < 4 * count; step++) {
        t = step < 2 * count ? nextTab(t, count) : prevTab(t, count);
        visited |= 1u << t;
        off = stripOffset(off, t, count, kPortraitTab, win);
        const int32_t strip = int32_t(count) * kPortraitTab;
        ASSERT_GE(off, 0);
        ASSERT_LE(off, strip > win ? strip - win : 0);
        if (kPortraitTab <= win) ASSERT_TRUE(whole(off, t, kPortraitTab, win))
            << "count " << int(count) << " win " << win << " tab " << int(t) << " off " << off;
      }
      ASSERT_EQ(visited, (1u << count) - 1u) << "count " << int(count) << ": not every tab reached";
    }
  }
}

TEST(TabStrip, EdgeCuesShowOnlyWhereTabsAreHidden) {
  EXPECT_FALSE(hiddenBefore(0));
  EXPECT_TRUE(hiddenBefore(48));
  EXPECT_TRUE(hiddenAfter(0, kSix, kPortraitTab, kPortraitWin));
  EXPECT_FALSE(hiddenAfter(48, kSix, kPortraitTab, kPortraitWin));
  // Five tabs fit: no cue either side.
  EXPECT_FALSE(hiddenAfter(0, 5, kPortraitTab, kPortraitWin));
  EXPECT_TRUE(hiddenAfter(0, kSix, kRailTab, kRailWin));
  EXPECT_FALSE(hiddenAfter(44, kSix, kRailTab, kRailWin));
}

// ------------------------------------------------------------ Chat and DMs

TEST(ThreadLists, ChatIsChannelsOnlyAndDmsHoldsPeopleAndRooms) {
  EXPECT_TRUE(threadListed(ThreadKind::Channel, ThreadList::Chat));
  EXPECT_FALSE(threadListed(ThreadKind::Direct, ThreadList::Chat));
  EXPECT_FALSE(threadListed(ThreadKind::Room, ThreadList::Chat));
  EXPECT_TRUE(threadListed(ThreadKind::Direct, ThreadList::Dms));
  EXPECT_TRUE(threadListed(ThreadKind::Room, ThreadList::Dms));
  EXPECT_FALSE(threadListed(ThreadKind::Channel, ThreadList::Dms));
  EXPECT_FALSE(threadListed(ThreadKind::Empty, ThreadList::Chat));
  EXPECT_FALSE(threadListed(ThreadKind::Empty, ThreadList::Dms));
}

class ListsTest : public ::testing::Test {
protected:
  MsgStore s;
  int pub = -1, hike = -1, wren = -1, room = -1, oak = -1;
  void SetUp() override {
    ASSERT_TRUE(s.begin(64, 16));
    const uint8_t k1[16] = {1}, k2[16] = {2};
    const uint8_t kw[32] = {7}, kr[32] = {8}, ko[32] = {9};
    pub = s.thread(ThreadKind::Channel, k1, 16, "Public");
    wren = s.thread(ThreadKind::Direct, kw, 32, "Wren");
    hike = s.thread(ThreadKind::Channel, k2, 16, "#hiking");
    room = s.thread(ThreadKind::Room, kr, 32, "Ridge Room");
    oak = s.thread(ThreadKind::Direct, ko, 32, "Oak");
    s.addIncoming(pub, kSent + 1, "Hilltop-2", "anyone?", 7, 2, 24);
    s.addIncoming(pub, kSent + 2, "Moss", "here", 4, 2, 24);
    s.addIncoming(wren, kSent + 3, "", "on my way", 9, 0xFF, 24);
    s.addIncoming(hike, kSent + 4, "Moss", "dry", 3, 1, 24);
    s.addIncoming(room, kSent + 5, "Moss", "tap's out", 9, 1, 24);
    s.addOwn(oak, kSent + 6, "trailhead?", 10, Delivery::Waiting);
  }
};

TEST_F(ListsTest, ChatListsOnlyChannelsInChatOrder) {
  uint16_t all[16], got[16];
  const size_t n_all = chatOrder(s, all, 16);
  const size_t n = listOrder(s, ThreadList::Chat, got, 16);
  ASSERT_EQ(n, 2u);
  size_t j = 0;
  for (size_t i = 0; i < n_all; i++)
    if (ThreadKind(s.threadAt(all[i])->kind) == ThreadKind::Channel) EXPECT_EQ(got[j++], all[i]);
  EXPECT_EQ(j, n);
}

TEST_F(ListsTest, DmsListsPeopleAndRoomsAndNoChannel) {
  uint16_t got[16];
  const size_t n = listOrder(s, ThreadList::Dms, got, 16);
  ASSERT_EQ(n, 3u);
  for (size_t i = 0; i < n; i++) EXPECT_NE(ThreadKind(s.threadAt(got[i])->kind), ThreadKind::Channel);
}

TEST_F(ListsTest, ListOrderStopsAtMax) {
  uint16_t got[1];
  EXPECT_EQ(listOrder(s, ThreadList::Dms, got, 1), 1u);
}

TEST_F(ListsTest, EachBadgeCountsOnlyItsOwnThreads) {
  EXPECT_EQ(listUnread(s, ThreadList::Chat), 3u);   // Public 2, #hiking 1
  EXPECT_EQ(listUnread(s, ThreadList::Dms), 2u);    // Wren 1, Ridge Room 1; an own message isn't unread
  EXPECT_EQ(listUnread(s, ThreadList::Chat) + listUnread(s, ThreadList::Dms), s.totalUnread());
  s.markRead(wren);
  EXPECT_EQ(listUnread(s, ThreadList::Dms), 1u);
  EXPECT_EQ(listUnread(s, ThreadList::Chat), 3u);
}

TEST(ThreadLists, AStoreThatIsNotReadyIsEmpty) {
  MsgStore s;
  uint16_t got[4];
  EXPECT_EQ(listOrder(s, ThreadList::Chat, got, 4), 0u);
  EXPECT_EQ(listUnread(s, ThreadList::Dms), 0u);
}

// ------------------------------------------- your own DM's request status

TEST(IntroStatus, WaitingShowsTheClientsText) {
  bool refused = true;
  const char* t = introStatus(ownDm(Delivery::Waiting), kSent + 10, &refused);
  ASSERT_NE(t, nullptr);
  EXPECT_STREQ(t, kWaiting);
  EXPECT_FALSE(refused);
}

TEST(IntroStatus, WaitingEndsAfter24HoursAsNotAcceptedWithNoReason) {
  bool refused = false;
  EXPECT_STREQ(introStatus(ownDm(Delivery::Waiting), kSent + kIntroWaitSecs - 1, &refused), kWaiting);
  EXPECT_FALSE(refused);
  EXPECT_STREQ(introStatus(ownDm(Delivery::Waiting), kSent + kIntroWaitSecs, &refused), kNoReason);
  EXPECT_TRUE(refused);
}

TEST(IntroStatus, AClockBehindTheMessageStillReadsWaiting) {
  bool refused = true;
  EXPECT_STREQ(introStatus(ownDm(Delivery::Waiting), kSent - 3600, &refused), kWaiting);
  EXPECT_FALSE(refused);
}

TEST(IntroStatus, EachReasonHasTheClientsWords) {
  struct { uint8_t reason; const char* text; } cases[] = {
      {1, "Their radio could not take the request right now."},
      {2, "The request expired before anyone answered."},
      {3, "They declined your message request."},
      {4, "You are blocked on their radio."},
      {5, "They do not accept message requests."},
  };
  for (const auto& c : cases) {
    bool refused = false;
    const char* t = introStatus(ownDm(Delivery::NotAccepted, c.reason), kSent + 10, &refused);
    ASSERT_NE(t, nullptr) << "reason " << int(c.reason);
    EXPECT_STREQ(t, c.text);
    EXPECT_TRUE(refused);
  }
}

TEST(IntroStatus, NoReasonOrAnUnknownOneReadsAsNone) {
  for (uint8_t r : {uint8_t(0), uint8_t(6), uint8_t(255)}) {
    bool refused = false;
    EXPECT_STREQ(introStatus(ownDm(Delivery::NotAccepted, r), kSent + 10, &refused), kNoReason) << int(r);
    EXPECT_TRUE(refused);
  }
}

TEST(IntroStatus, OtherMessagesHaveNoRequestLine) {
  for (Delivery d : {Delivery::None, Delivery::Sending, Delivery::Delivered, Delivery::Failed})
    EXPECT_EQ(introStatus(ownDm(d), kSent + 10, nullptr), nullptr) << int(d);
  MsgRecord in = ownDm(Delivery::Waiting);
  in.own = 0;   // not ours: never a request line
  EXPECT_EQ(introStatus(in, kSent + 10, nullptr), nullptr);
}

TEST(IntroStatus, TheDeliveryMetaStaysBlankForBothStates) {
  // The request line replaces the delivery status; it is never "sending…".
  char out[64];
  deliveryMeta(ownDm(Delivery::Waiting), false, 1, 3, out, sizeof out);
  EXPECT_STREQ(out, "");
  deliveryMeta(ownDm(Delivery::NotAccepted, 3), false, 1, 3, out, sizeof out);
  EXPECT_STREQ(out, "");
}

TEST(IntroRequestText, TheClientsThreeLines) {
  char out[64];
  introRequestTitle("Wren", out, sizeof out);
  EXPECT_STREQ(out, "Wren wants to message you");
  const uint8_t key[32] = {0x3F, 0xA9, 0x1C, 0x07, 0xBE, 0x42, 0xFF};
  introKeyLine(key, out, sizeof out);
  EXPECT_STREQ(out, "Key 3fa91c07be42") << "the first 12 hex digits, lower case";
  introWaitingLine(1, out, sizeof out);
  EXPECT_STREQ(out, "1 message waiting");
  introWaitingLine(2, out, sizeof out);
  EXPECT_STREQ(out, "2 messages waiting");
  introWaitingLine(255, out, sizeof out);
  EXPECT_STREQ(out, "255 messages waiting");
}

TEST(IntroRequestText, NegativeANullNameAndAShortBufferAreSafe) {
  char out[64];
  introRequestTitle(nullptr, out, sizeof out);
  EXPECT_STREQ(out, " wants to message you");
  char small[8];
  const uint8_t key[32] = {0x3F};
  introKeyLine(key, small, sizeof small);
  EXPECT_EQ(strlen(small), sizeof small - 1) << "cut to the buffer, terminated";
}

TEST(IntroStatus, AHeldOrRefusedDmStopsItsRetries) {
  EXPECT_TRUE(dmSettled(Delivery::Delivered));
  EXPECT_TRUE(dmSettled(Delivery::Waiting));       // the far radio holds it: no resend
  EXPECT_TRUE(dmSettled(Delivery::NotAccepted));   // refused: a resend can't change that
  EXPECT_FALSE(dmSettled(Delivery::Sending));      // still trying
  EXPECT_FALSE(dmSettled(Delivery::None));
  EXPECT_FALSE(dmSettled(Delivery::Failed));
}

// ------------------------------------------------------------------ banner

TEST(BannerFor, DirectAndRoomMessagesAlwaysRaiseIt) {
  for (NotifyMode m : {NotifyMode::All, NotifyMode::Mentions, NotifyMode::Off}) {
    EXPECT_EQ(bannerFor(ThreadKind::Direct, m, false), Banner::Direct);
    EXPECT_EQ(bannerFor(ThreadKind::Room, m, false), Banner::Room);
  }
}

TEST(BannerFor, AChannelRaisesItWhenItNotifies) {
  EXPECT_EQ(bannerFor(ThreadKind::Channel, NotifyMode::All, false), Banner::Channel);
  EXPECT_EQ(bannerFor(ThreadKind::Channel, NotifyMode::Mentions, true), Banner::Channel);
}

TEST(BannerFor, AQuietChannelRaisesNothing) {
  EXPECT_EQ(bannerFor(ThreadKind::Channel, NotifyMode::Mentions, false), Banner::None);
  EXPECT_EQ(bannerFor(ThreadKind::Channel, NotifyMode::Off, true), Banner::None);
  EXPECT_EQ(bannerFor(ThreadKind::Channel, NotifyMode::Off, false), Banner::None);
  EXPECT_EQ(bannerFor(ThreadKind::Empty, NotifyMode::All, true), Banner::None);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
