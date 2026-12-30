// #2924 (Epic W #1891): which connected clients asked for message-request notices.
// One client connecting or leaving must never change it for another.

#include <gtest/gtest.h>

#include <vector>

#include "helpers/ClientSet.h"

using offband::ClientSet;

namespace {
constexpr int kPhone = 0;
constexpr int kPc = 2;
constexpr int kOnly = -1;   // BaseSerialInterface::kAllSources: a build with one transport

std::vector<int> reached(const ClientSet& s) {
  std::vector<int> out;
  s.writeAll([&](int source) { out.push_back(source); return true; });
  return out;
}
}  // namespace

TEST(ClientSet, StartsEmptyAndWritesToNobody) {
  ClientSet s;
  EXPECT_FALSE(s.any());
  EXPECT_FALSE(s.has(kPhone));
  EXPECT_TRUE(reached(s).empty());
}

TEST(ClientSet, OnlyTheClientThatAskedIsReached) {
  ClientSet s;
  s.set(kPhone, true);
  EXPECT_TRUE(s.has(kPhone));
  EXPECT_FALSE(s.has(kPc));
  EXPECT_EQ((std::vector<int>{kPhone}), reached(s));
}

TEST(ClientSet, EveryClientThatAskedIsReached) {
  ClientSet s;
  s.set(kPc, true);
  s.set(kPhone, true);
  EXPECT_EQ((std::vector<int>{kPhone, kPc}), reached(s));
}

// Negative: the defect. A PC connecting (its CMD_APP_START) used to end the phone's.
TEST(ClientSet, NegativeOneClientsResetLeavesTheOtherIn) {
  ClientSet s;
  s.set(kPhone, true);
  s.set(kPc, false);
  EXPECT_TRUE(s.has(kPhone));
  EXPECT_TRUE(s.any());
}

TEST(ClientSet, PruneDropsOnlyTheClientThatLeft) {
  ClientSet s;
  s.set(kPhone, true);
  s.set(kPc, true);
  s.prune([](int source) { return source != kPhone; });
  EXPECT_FALSE(s.has(kPhone));
  EXPECT_TRUE(s.has(kPc));
}

TEST(ClientSet, ABuildWithOneTransportHasOneClient) {
  ClientSet s;
  s.set(kOnly, true);
  EXPECT_TRUE(s.has(kOnly));
  EXPECT_FALSE(s.has(kPhone));
  EXPECT_EQ((std::vector<int>{kOnly}), reached(s));
  s.set(kOnly, false);
  EXPECT_FALSE(s.any());
}

// Negative: one client refusing a write must not keep it from the others.
TEST(ClientSet, NegativeARefusalIsReportedAndTheRestStillGetIt) {
  ClientSet s;
  s.set(kPhone, true);
  s.set(kPc, true);
  std::vector<int> tried;
  EXPECT_FALSE(s.writeAll([&](int source) { tried.push_back(source); return source != kPhone; }));
  EXPECT_EQ((std::vector<int>{kPhone, kPc}), tried);
}

TEST(ClientSet, AnyOfAsksOnlyTheClientsInIt) {
  ClientSet s;
  s.set(kPhone, true);
  EXPECT_FALSE(s.anyOf([](int source) { return source == kPc; }));   // the PC's queue is full: not ours to wait on
  EXPECT_TRUE(s.anyOf([](int source) { return source == kPhone; }));
}

// Negative: a source beyond the table is nobody, not somebody else.
TEST(ClientSet, NegativeAnOutOfRangeSourceIsIgnored) {
  ClientSet s;
  s.set(7, true);
  s.set(99, true);
  EXPECT_FALSE(s.any());
  EXPECT_FALSE(s.has(99));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
