// Native tests for the save-at-the-maximum TX rule (#2761, A9; owner rulings 5
// and 6 on #2592). Every path that saves a TX setting uses limitTxPower(): the
// CLI's `set tx`, CommonCLI's two prefs loads and the companion's app command.
//
// Maximums tested: 22 (Wio Tracker L1 Pro 1W, user scale), 19 (Station G2),
// 4 (Meshnology W12) and 30 (the CLI's range where a board sets none).
//
// NOT covered here: that each caller uses it. That is a code read in the PR and
// the tester sheet's `set tx 30` step on the 1W.

#include <gtest/gtest.h>
#include <string>
#include "helpers/TxPowerLimit.h"

using offband::formatTxReply;
using offband::limitTxPower;
using offband::TxPowerLimited;

namespace {

struct Case { int max; long requested; int saved; bool capped; };

class Limit : public ::testing::TestWithParam<Case> {};

TEST_P(Limit, SavesAtOrUnderTheMaximum) {
  const Case c = GetParam();
  const TxPowerLimited r = limitTxPower(c.requested, c.max);
  EXPECT_EQ(r.value, c.saved) << "max " << c.max << " requested " << c.requested;
  EXPECT_EQ(r.capped, c.capped) << "max " << c.max << " requested " << c.requested;
}

INSTANTIATE_TEST_SUITE_P(Boards, Limit, ::testing::Values(
  // at or under the maximum: saved unchanged
  Case{22, 22, 22, false}, Case{22, 0, 0, false}, Case{22, -9, -9, false},
  Case{19, 19, 19, false}, Case{19, 7, 7, false},
  Case{4, 4, 4, false},    Case{4, -4, -4, false},
  Case{30, 30, 30, false}, Case{30, 22, 22, false},
  // over the maximum: saved at it
  Case{22, 23, 22, true},  Case{22, 30, 22, true},
  Case{19, 22, 19, true},  Case{19, 20, 19, true},
  Case{4, 22, 4, true},    Case{4, 5, 4, true},
  Case{30, 31, 30, true},  Case{30, 99, 30, true},
  // below -9: saved as -9
  Case{22, -10, -9, true}, Case{4, -100, -9, true},
  // a CLI number too wide for int8 is limited, never truncated first
  Case{22, 300, 22, true}, Case{22, -300, -9, true}, Case{22, 256 + 10, 22, true}
));

TEST(TxReply, UncappedSaysOk) {
  char reply[32];
  formatTxReply(reply, limitTxPower(10, 22));
  EXPECT_EQ(std::string(reply), "OK");
}

TEST(TxReply, CappedHighSaysTheValue) {
  char reply[32];
  formatTxReply(reply, limitTxPower(30, 22));
  EXPECT_EQ(std::string(reply), "OK - capped at 22");
  formatTxReply(reply, limitTxPower(22, 19));
  EXPECT_EQ(std::string(reply), "OK - capped at 19");
}

TEST(TxReply, CappedLowSaysMinusNine) {
  char reply[32];
  formatTxReply(reply, limitTxPower(-20, 22));
  EXPECT_EQ(std::string(reply), "OK - capped at -9");
}

TEST(TxReply, AlwaysStartsWithOk) {
  // Clients treat a reply starting with "OK" as success.
  char reply[32];
  for (long req = -40; req <= 60; ++req) {
    formatTxReply(reply, limitTxPower(req, 19));
    EXPECT_EQ(std::string(reply).rfind("OK", 0), 0u) << req;
  }
}

}  // namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
