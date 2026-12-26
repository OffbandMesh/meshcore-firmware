// Epic R #1743, R0 #1747: hashtag and Public channel keys, against the real
// sha256. A wrong key here means a radio that "joins" #name on a channel no
// phone or other radio is on, with nothing on screen to say so.
//
// Vectors from docs/companion_protocol.md, "Channel Types".

#include <gtest/gtest.h>

#include <string.h>

#include "helpers/ChannelKeys.h"
// Epic Y (#2632): the badge's conference table, by path. Only the badge env puts
// variants/qcc_badge on the include path, and that is deliberate.
#include "../../variants/qcc_badge/QccChannels.h"

TEST(HashtagKey, MatchesTheProtocolsExample) {
  const uint8_t want[16] = {0x9c, 0xd8, 0xfc, 0xf2, 0x2a, 0x47, 0x33, 0x3b,
                            0x59, 0x1d, 0x96, 0xa2, 0xb8, 0x48, 0xb7, 0x3f};
  uint8_t key[16] = {};
  offband::hashtagChannelKey("#test", key);
  EXPECT_EQ(0, memcmp(want, key, 16));
}

// The '#' is part of what's hashed, and case is not folded here: the name is
// normalized before it gets this far (ChannelAdd.h).
TEST(HashtagKey, TheHashAndTheCaseAreBothPartOfTheKey) {
  uint8_t with[16], without[16], upper[16];
  offband::hashtagChannelKey("#test", with);
  offband::hashtagChannelKey("test", without);
  offband::hashtagChannelKey("#Test", upper);
  EXPECT_NE(0, memcmp(with, without, 16));
  EXPECT_NE(0, memcmp(with, upper, 16));
}

TEST(PublicKey, MatchesTheProtocol) {
  const uint8_t want[16] = {0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a,
                            0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72};
  EXPECT_EQ(0, memcmp(want, offband::kPublicChannelKey, 16));
}

// Epic Y (#2632): the GUI joins the conference channels by deriving each key from
// the channel's name; the badge seeds the stored base64 key. If the two ever
// disagree, a GUI radio and a badge "join" the same name on different channels and
// neither screen can show it. The keys are not secret: a hashtag key is its name.
static int b64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

static size_t b64Decode(const char* in, uint8_t* out, size_t cap) {
  uint32_t acc = 0;
  int bits = 0;
  size_t n = 0;
  for (; *in && *in != '='; in++) {
    const int v = b64Value(*in);
    if (v < 0) return 0;
    acc = (acc << 6) | uint32_t(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (n == cap) return 0;
      out[n++] = uint8_t(acc >> bits);
    }
  }
  return n;
}

TEST(ConferenceTable, EveryStoredKeyIsTheKeyOfItsName) {
  ASSERT_GT(offband::kQccPreflashChannelCount, 0);
  for (int i = 0; i < offband::kQccPreflashChannelCount; i++) {
    const auto& c = offband::kQccPreflashChannels[i];
    uint8_t stored[16] = {}, derived[16] = {};
    ASSERT_EQ(b64Decode(c.psk_base64, stored, sizeof stored), 16u) << c.name;
    offband::hashtagChannelKey(c.name, derived);
    EXPECT_EQ(0, memcmp(stored, derived, 16)) << c.name;
  }
}

TEST(ConferenceTable, AWrongKeyWouldBeCaught) {
  // The check above is only worth something if it can fail.
  uint8_t stored[16] = {}, derived[16] = {};
  ASSERT_EQ(b64Decode(offband::kQccPreflashChannels[0].psk_base64, stored, sizeof stored), 16u);
  offband::hashtagChannelKey(offband::kQccPreflashChannels[1].name, derived);
  EXPECT_NE(0, memcmp(stored, derived, 16));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
