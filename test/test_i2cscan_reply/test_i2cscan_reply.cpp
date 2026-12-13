// Native tests for the `i2cscan` console reply (#1055).
//
// The reply is what an operator reads at the console to learn what is on a board's I2C
// bus. The two ways it can mislead are the ones tested hardest: a list that was cut short
// but reads as complete, and a write past the end of the caller's buffer.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <string>

#include <helpers/diagnostics/I2cScanReply.h>

using offband::formatI2cScanReply;

namespace {

// The buffer size CommonCLI passes for every reply.
constexpr size_t kReplyCap = 160;

std::string reply(const uint8_t* found, uint8_t stored, uint8_t total,
                  size_t cap = kReplyCap) {
  char buf[kReplyCap + 32];
  memset(buf, 'Z', sizeof(buf));
  formatI2cScanReply(buf, cap, found, stored, total);
  return std::string(buf);
}

// Sixteen distinct addresses, the size of CommonCLI's array.
const uint8_t kSixteen[16] = {0x08, 0x10, 0x18, 0x20, 0x28, 0x30, 0x36, 0x38,
                              0x40, 0x48, 0x50, 0x58, 0x60, 0x68, 0x70, 0x77};

int count(const std::string& s, const std::string& needle) {
  int n = 0;
  for (size_t at = s.find(needle); at != std::string::npos; at = s.find(needle, at + 1)) n++;
  return n;
}

}  // namespace

// ---- what the operator should read ------------------------------------------------------

TEST(I2cScanReply, AnEmptyBusSaysNothingAnsweredAndTheRangeWalked) {
  EXPECT_EQ("i2cscan: no device responded (0x08-0x77)", reply(nullptr, 0, 0));
}

TEST(I2cScanReply, OneDeviceIsListed) {
  const uint8_t gauge[] = {0x36};
  EXPECT_EQ("i2cscan: 1 found: 0x36", reply(gauge, 1, 1));
}

TEST(I2cScanReply, SeveralDevicesKeepScanOrder) {
  const uint8_t two[] = {0x36, 0x68};
  EXPECT_EQ("i2cscan: 2 found: 0x36 0x68", reply(two, 2, 2));
}

TEST(I2cScanReply, AFullArrayListsAllSixteenInTheRealBuffer) {
  const std::string r = reply(kSixteen, 16, 16);
  EXPECT_EQ(0u, r.find("i2cscan: 16 found:"));
  EXPECT_EQ(16, count(r, " 0x"));
  EXPECT_NE(std::string::npos, r.find(" 0x77"));
  EXPECT_LT(r.size(), kReplyCap);
}

TEST(I2cScanReply, MoreDevicesThanTheArraySaysHowManyWereLeftOut) {
  const std::string r = reply(kSixteen, 16, 20);
  EXPECT_EQ(0u, r.find("i2cscan: 20 found:"));
  EXPECT_EQ(16, count(r, " 0x"));
  EXPECT_EQ(r.size() - strlen(" +4 more (caplog)"), r.rfind(" +4 more (caplog)"));
}

// ---- what it must never do --------------------------------------------------------------

TEST(I2cScanReply, ACompleteListNeverClaimsMore) {
  const uint8_t two[] = {0x36, 0x68};
  EXPECT_EQ(std::string::npos, reply(two, 2, 2).find("more"));
  EXPECT_EQ(std::string::npos, reply(kSixteen, 16, 16).find("more"));
}

TEST(I2cScanReply, ATotalOfZeroIgnoresWhateverIsInTheArray) {
  EXPECT_EQ("i2cscan: no device responded (0x08-0x77)", reply(kSixteen, 5, 0));
}

TEST(I2cScanReply, StoredLargerThanTotalListsOnlyTotal) {
  const std::string r = reply(kSixteen, 16, 2);
  EXPECT_EQ("i2cscan: 2 found: 0x08 0x10", r);
}

TEST(I2cScanReply, ANullArrayListsNothingButStillSaysHowManyAnswered) {
  EXPECT_EQ("i2cscan: 3 found: +3 more (caplog)", reply(nullptr, 3, 3));
}

TEST(I2cScanReply, ANarrowBufferIsNeverOverrunAndStillSaysItWasCut) {
  for (size_t cap = 1; cap <= kReplyCap; cap++) {
    char buf[kReplyCap + 32];
    memset(buf, 'Z', sizeof(buf));
    formatI2cScanReply(buf, cap, kSixteen, 16, 16);
    for (size_t i = cap; i < sizeof(buf); i++) {
      ASSERT_EQ('Z', buf[i]) << "byte " << i << " written past cap " << cap;
    }
    const size_t len = strnlen(buf, cap);
    ASSERT_LT(len, cap) << "not terminated within cap " << cap;
    const std::string r(buf, len);
    // Once the header and the longest tail both fit, a reply that left addresses out
    // must say so. Below that there is no room to say anything, and the guarantee
    // does not apply.
    // The tail must carry the exact number left out, not just the word "more":
    // a "+0 more" on a cut list reads as complete.
    const size_t header = strlen("i2cscan: 16 found:");
    const int listed = count(r, " 0x");
    if (cap >= header + offband::kI2cScanReplyTailMax + 1 && listed < 16) {
      const std::string tail = " +" + std::to_string(16 - listed) + " more (caplog)";
      EXPECT_EQ(r.size() - tail.size(), r.rfind(tail)) << "cap " << cap << ": " << r;
    }
  }
}

// The longest tail the header reserves for, " +255 more (caplog)", is 19
// characters. Drive the 3-digit tails at every capacity, with the threshold
// taken from the literal text rather than from the constant under test, so a
// constant that is too small shows up as an overrun or a missing tail.
TEST(I2cScanReply, ThreeDigitTailsAreNeverOverrunOrDropped) {
  const size_t longest = strlen(" +255 more (caplog)");
  EXPECT_EQ(longest, offband::kI2cScanReplyTailMax);
  for (uint8_t total : {100, 112, 255}) {
    for (size_t cap = 1; cap <= kReplyCap; cap++) {
      char buf[kReplyCap + 32];
      memset(buf, 'Z', sizeof(buf));
      formatI2cScanReply(buf, cap, kSixteen, 16, total);
      for (size_t i = cap; i < sizeof(buf); i++) {
        ASSERT_EQ('Z', buf[i]) << "total " << (int)total << " byte " << i << " past cap " << cap;
      }
      const std::string r(buf, strnlen(buf, cap));
      const std::string head = "i2cscan: " + std::to_string(total) + " found:";
      if (cap >= head.size() + longest + 1) {
        const int listed = count(r, " 0x");
        const std::string tail = " +" + std::to_string(total - listed) + " more (caplog)";
        EXPECT_EQ(r.size() - tail.size(), r.rfind(tail)) << "cap " << cap << ": " << r;
      }
    }
  }
}

TEST(I2cScanReply, AZeroCapWritesNothing) {
  char buf[8];
  memset(buf, 'Z', sizeof(buf));
  formatI2cScanReply(buf, 0, kSixteen, 16, 16);
  for (char c : buf) EXPECT_EQ('Z', c);
  formatI2cScanReply(nullptr, kReplyCap, kSixteen, 16, 16);  // must not crash
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
