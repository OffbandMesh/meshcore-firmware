// #2855: the alert output over 0xC5 0x26/0x27, every reply.
// The frames are the contract at OFFBAND_UI_ALERT_GET in OffbandConfigProtocol.h.

#include <gtest/gtest.h>

#include <stdint.h>

#include <vector>

#include "helpers/AlertOutputFrames.h"

using namespace offband;

namespace {

constexpr uint8_t G = 0x26;   // ALERT_GET
constexpr uint8_t S = 0x27;   // ALERT_SET

// A setting the frames drive. `clamp_to` makes set() store something other than what it
// was asked, to prove the reply re-reads rather than echoes.
struct FakeSetting {
  uint8_t value = ALERT_OUTPUT_TUNE_VIBE;
  std::vector<uint8_t> sets;
  int clamp_to = -1;
};

using Bytes = std::vector<uint8_t>;

Bytes reply(const Bytes& cmd, bool has, FakeSetting& s) {
  uint8_t out[kAlertReplyMax] = {};
  const size_t n = alertOutputReply(
      cmd.data(), cmd.size(), has, [&]() { return s.value; },
      [&](uint8_t v) {
        s.sets.push_back(v);
        s.value = s.clamp_to >= 0 ? (uint8_t)s.clamp_to : v;
        return s.value;
      },
      out);
  return Bytes(out, out + n);
}

}  // namespace

TEST(AlertOutputFrames, GetReadsTheSetting) {
  FakeSetting s;
  EXPECT_EQ(reply({0xC5, G}, true, s), (Bytes{0xC5, G, 0}));
  s.value = ALERT_OUTPUT_VIBE;
  EXPECT_EQ(reply({0xC5, G}, true, s), (Bytes{0xC5, G, 2}));
  EXPECT_TRUE(s.sets.empty()) << "a GET wrote the setting";
}

// Positive: every valid value round-trips through SET then GET.
TEST(AlertOutputFrames, EveryValueRoundTrips) {
  FakeSetting s;
  for (uint8_t v = 0; v < ALERT_OUTPUT_COUNT; v++) {
    EXPECT_EQ(reply({0xC5, S, v}, true, s), (Bytes{0xC5, S, v}));
    EXPECT_EQ(reply({0xC5, G}, true, s), (Bytes{0xC5, G, v}));
  }
  EXPECT_EQ(s.sets.size(), (size_t)ALERT_OUTPUT_COUNT);
}

TEST(AlertOutputFrames, SetRepliesWithTheStoredValueNotTheRequest) {
  FakeSetting s;
  s.clamp_to = ALERT_OUTPUT_TUNE;
  EXPECT_EQ(reply({0xC5, S, ALERT_OUTPUT_OFF}, true, s), (Bytes{0xC5, S, ALERT_OUTPUT_TUNE}));
}

// Negative: an out-of-range value or a missing byte is malformed, and nothing is written.
TEST(AlertOutputFrames, MalformedSetsWriteNothing) {
  FakeSetting s;
  s.value = ALERT_OUTPUT_TUNE;
  EXPECT_EQ(reply({0xC5, S, 4}, true, s), (Bytes{0xC5, 0x7F, 5}));
  EXPECT_EQ(reply({0xC5, S, 0xFF}, true, s), (Bytes{0xC5, 0x7F, 5}));
  EXPECT_EQ(reply({0xC5, S}, true, s), (Bytes{0xC5, 0x7F, 5}));
  EXPECT_TRUE(s.sets.empty());
  EXPECT_EQ(s.value, ALERT_OUTPUT_TUNE);
}

// Negative: a board without the setting (sound only, motor only, or neither) refuses both,
// and neither callback runs.
TEST(AlertOutputFrames, ABoardWithoutTheSettingRefusesBoth) {
  FakeSetting s;
  EXPECT_EQ(reply({0xC5, G}, false, s), (Bytes{0xC5, 0x7F, 1}));
  EXPECT_EQ(reply({0xC5, S, 1}, false, s), (Bytes{0xC5, 0x7F, 1}));
  EXPECT_TRUE(s.sets.empty());
}

TEST(AlertOutputFrames, OnlyItsTwoSubCodesAreClaimed) {
  EXPECT_TRUE(isAlertOutputSub(G));
  EXPECT_TRUE(isAlertOutputSub(S));
  EXPECT_FALSE(isAlertOutputSub(0x25));
  EXPECT_FALSE(isAlertOutputSub(0x28));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
