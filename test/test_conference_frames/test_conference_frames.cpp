// #2642 (Epic Y #2632): the Queen City Con switch over 0xC5 0x24/0x25, every reply.
// The frames are the contract at OFFBAND_UI_CONF_GET in OffbandConfigProtocol.h.

#include <gtest/gtest.h>

#include <stdint.h>

#include <vector>

#include "helpers/ConferenceFrames.h"

using namespace offband;

namespace {

constexpr uint8_t G = 0x24;   // CONF_GET
constexpr uint8_t S = 0x25;   // CONF_SET

// A switch the frames drive: what it holds, and each set it was given.
struct FakeSwitch {
  bool on = false;
  std::vector<bool> sets;
  uint8_t joined = 4, already = 3, skipped = 0;
};

std::vector<uint8_t> reply(const std::vector<uint8_t>& cmd, bool has, FakeSwitch& sw) {
  uint8_t out[kConfReplyMax] = {};
  const size_t n = conferenceReply(
      cmd.data(), cmd.size(), has, [&]() { return sw.on; },
      [&](bool on, uint8_t* j, uint8_t* a, uint8_t* s) {
        sw.sets.push_back(on);
        sw.on = on;
        *j = on ? sw.joined : 0;
        *a = on ? sw.already : 0;
        *s = on ? sw.skipped : 0;
        return sw.on;
      },
      out);
  return std::vector<uint8_t>(out, out + n);
}

using Bytes = std::vector<uint8_t>;

}  // namespace

TEST(ConferenceFrames, GetReadsTheSwitch) {
  FakeSwitch sw;
  EXPECT_EQ(reply({0xC5, G}, true, sw), (Bytes{0xC5, G, 0}));
  sw.on = true;
  EXPECT_EQ(reply({0xC5, G}, true, sw), (Bytes{0xC5, G, 1}));
  EXPECT_TRUE(sw.sets.empty()) << "a GET wrote the switch";
}

TEST(ConferenceFrames, SetOnJoinsAndReportsTheCounts) {
  FakeSwitch sw;
  EXPECT_EQ(reply({0xC5, S, 1}, true, sw), (Bytes{0xC5, S, 1, 4, 3, 0}));
  ASSERT_EQ(sw.sets.size(), 1u);
  EXPECT_TRUE(sw.sets[0]);
}

TEST(ConferenceFrames, SetOffReportsZeros) {
  FakeSwitch sw;
  sw.on = true;
  EXPECT_EQ(reply({0xC5, S, 0}, true, sw), (Bytes{0xC5, S, 0, 0, 0, 0}));
  ASSERT_EQ(sw.sets.size(), 1u);
  EXPECT_FALSE(sw.sets[0]);
}

// The SET reply carries the switch as stored after the write, never the request.
TEST(ConferenceFrames, SetRepliesWhatWasStoredNotWhatWasAsked) {
  uint8_t out[kConfReplyMax] = {};
  const uint8_t cmd[] = {0xC5, S, 1};
  const size_t n = conferenceReply(
      cmd, sizeof cmd, true, []() { return false; },
      [](bool, uint8_t* j, uint8_t* a, uint8_t* s) {
        *j = *a = 0;
        *s = 7;
        return false;   // the write didn't take
      },
      out);
  EXPECT_EQ(Bytes(out, out + n), (Bytes{0xC5, S, 0, 0, 0, 7}));
}

TEST(ConferenceFrames, ABoardWithoutTheSwitchSaysUnsupported) {
  FakeSwitch sw;
  EXPECT_EQ(reply({0xC5, G}, false, sw), (Bytes{0xC5, 0x7F, 1}));
  EXPECT_EQ(reply({0xC5, S, 1}, false, sw), (Bytes{0xC5, 0x7F, 1}));
  EXPECT_TRUE(sw.sets.empty()) << "a board without the switch was asked to set it";
}

TEST(ConferenceFrames, AMalformedSetIsRefusedAndWritesNothing) {
  FakeSwitch sw;
  EXPECT_EQ(reply({0xC5, S}, true, sw), (Bytes{0xC5, 0x7F, 5})) << "no value byte";
  EXPECT_EQ(reply({0xC5, S, 2}, true, sw), (Bytes{0xC5, 0x7F, 5})) << "value above 1";
  EXPECT_EQ(reply({0xC5, S, 0xFF}, true, sw), (Bytes{0xC5, 0x7F, 5}));
  EXPECT_TRUE(sw.sets.empty());
}

// 0x23 belongs to Epic F's INTRO_INBOUND (#2490/#2494); this file must never answer it.
TEST(ConferenceFrames, OnlyTheTwoSubCodesAreClaimed) {
  EXPECT_TRUE(isConferenceSub(G));
  EXPECT_TRUE(isConferenceSub(S));
  EXPECT_FALSE(isConferenceSub(0x23)) << "0x23 is INTRO_INBOUND's";
  EXPECT_FALSE(isConferenceSub(0x26));
  EXPECT_FALSE(isConferenceSub(0x7F));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
