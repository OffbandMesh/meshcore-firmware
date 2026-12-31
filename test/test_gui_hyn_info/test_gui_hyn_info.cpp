// #2108: the Hynitron cst66xx's info block, which is how the T-Deck Pro V1.1's
// touch driver knows its CST3530 is there. A short read, or a bus that returns
// junk, must not read as a chip.

#include <gtest/gtest.h>
#include <string.h>

#include "helpers/gui/HynInfo.h"

using namespace offband::gui;

static void put16(uint8_t* b, uint16_t v) {
  b[0] = uint8_t(v);
  b[1] = uint8_t(v >> 8);
}
static void put32(uint8_t* b, uint32_t v) {
  for (int i = 0; i < 4; i++) b[i] = uint8_t(v >> (8 * i));
}

// A block as the chip lays it out: type 0xCACA3530, 240x320.
static void makeBlock(uint8_t* b) {
  memset(b, 0, kCst66xxInfoLen);
  put32(b + 0, 0xCACA3530);
  put16(b + 28, 240);
  put16(b + 30, 320);
  put32(b + 32, 0x01020304);
  put32(b + 36, 0x0000ABCD);
}

TEST(HynInfo, BlockDecodes) {
  uint8_t b[kCst66xxInfoLen];
  makeBlock(b);
  HynInfo i;
  ASSERT_TRUE(parseCst66xxInfo(b, sizeof(b), &i));
  EXPECT_EQ(i.chip_type, 0xCACA3530u);
  EXPECT_EQ(i.res_x, 240);
  EXPECT_EQ(i.res_y, 320);
  EXPECT_EQ(i.fw_ver, 0x01020304u);
  EXPECT_EQ(i.project_id, 0x0000ABCDu);
}

TEST(HynInfo, NeedsItsMarker) {
  uint8_t b[kCst66xxInfoLen];
  makeBlock(b);
  b[2] = 0x35;   // a block without 0xCA 0xCA is not the chip's
  EXPECT_FALSE(parseCst66xxInfo(b, sizeof(b), nullptr));
  makeBlock(b);
  b[3] = 0x00;
  EXPECT_FALSE(parseCst66xxInfo(b, sizeof(b), nullptr));
}

TEST(HynInfo, RejectsShortOrMissing) {
  uint8_t b[kCst66xxInfoLen];
  makeBlock(b);
  EXPECT_FALSE(parseCst66xxInfo(b, sizeof(b) - 1, nullptr));
  EXPECT_FALSE(parseCst66xxInfo(nullptr, sizeof(b), nullptr));
}

TEST(HynInfo, BusJunkIsRejectedAndLeavesOutputAlone) {
  uint8_t b[kCst66xxInfoLen];
  for (uint8_t junk : {uint8_t(0xFF), uint8_t(0x00)}) {   // nothing driving the bus, or it is held low
    memset(b, junk, sizeof(b));
    HynInfo i;
    i.chip_type = 0x77;
    EXPECT_FALSE(parseCst66xxInfo(b, sizeof(b), &i));
    EXPECT_EQ(i.chip_type, 0x77u);
  }
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
