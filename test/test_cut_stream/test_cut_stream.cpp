// #1891: whether a client that connects is owed the end of a stream that stopped when it
// left (MyMesh::endStreamsOfClientsThatLeft, CMD_APP_START).

#include <gtest/gtest.h>

#include "helpers/CutStream.h"

using offband::CutStream;

namespace {
constexpr uint32_t kWindow = 15000;
}

TEST(CutStream, AClientSoonBackIsOwedTheEndOnce) {
  CutStream c;
  c.mark(1000);
  EXPECT_TRUE(c.take(1000 + kWindow, kWindow));
  EXPECT_FALSE(c.take(1000 + kWindow, kWindow));
}

TEST(CutStream, NothingIsOwedWhenNoStreamWasCut) {
  CutStream c;
  EXPECT_FALSE(c.take(0, kWindow));
  EXPECT_FALSE(c.take(5000, kWindow));
}

TEST(CutStream, AClientBackTooLateIsOwedNothing) {
  CutStream c;
  c.mark(1000);
  EXPECT_FALSE(c.take(1001 + kWindow, kWindow));
  EXPECT_FALSE(c.take(2000, kWindow)) << "asking settles it";
}

TEST(CutStream, ANewStreamClearsTheOldOnesEnd) {
  CutStream c;
  c.mark(1000);
  c.clear();
  EXPECT_FALSE(c.take(1001, kWindow));
}

TEST(CutStream, TheWindowHoldsAcrossTheClocksWrap) {
  CutStream c;
  c.mark(0xFFFFFF00u);
  EXPECT_TRUE(c.take(0x100, kWindow));
  c.mark(0xFFFFFF00u);
  EXPECT_FALSE(c.take(kWindow, kWindow));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
