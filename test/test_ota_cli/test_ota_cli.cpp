// Native tests for the `ota end` / `ota status` replies (#2435). These verbs are on
// every CommonCLI build: `start ota` opens an open Wi-Fi network, and `ota end` is
// the way to shut it short of a reboot. The strings are user-facing copy.
#include <gtest/gtest.h>
#include <string>
#include "helpers/OtaCli.h"

namespace {
std::string endReply(bool was_running) {
  char out[160];
  offband::otaEndReply(out, sizeof(out), was_running);
  return out;
}
std::string statusReply(const char* board_text) {
  char out[160];
  offband::otaStatusReply(out, sizeof(out), board_text);
  return out;
}
}  // namespace

TEST(OtaEnd, StoppingARunningServerSaysSo) {
  EXPECT_EQ("ok - OTA stopped", endReply(true));
}

// Before #2435 the reply was "ok - OTA stopped" even when nothing was running,
// which on a board with no OTA at all is false.
TEST(OtaEnd, NothingRunningIsNotReportedAsStopped) {
  EXPECT_EQ("ok - OTA was not running", endReply(false));
}

TEST(OtaStatus, TheBoardsOwnTextIsPassedThrough) {
  EXPECT_EQ("OTA running (AP) at http://192.168.4.1/update",
            statusReply("OTA running (AP) at http://192.168.4.1/update"));
  EXPECT_EQ("OTA not running", statusReply("OTA not running"));
}

// The base MainBoard writes nothing: the reply must not be empty.
TEST(OtaStatus, ABoardWithNoOtaSaysSoInsteadOfAnEmptyReply) {
  EXPECT_EQ("OTA not available on this build", statusReply(""));
  EXPECT_EQ("OTA not available on this build", statusReply(nullptr));
}

// CommonCLI passes the reply buffer as both the output and the board text.
TEST(OtaStatus, TheReplyBufferCanBeItsOwnSource) {
  char buf[160] = "OTA running (STA) at http://10.0.0.5/update";
  offband::otaStatusReply(buf, sizeof(buf), buf);
  EXPECT_STREQ("OTA running (STA) at http://10.0.0.5/update", buf);
  buf[0] = 0;
  offband::otaStatusReply(buf, sizeof(buf), buf);
  EXPECT_STREQ("OTA not available on this build", buf);
}

TEST(OtaCliReplies, ANullOrZeroBufferIsLeftAlone) {
  offband::otaEndReply(nullptr, 10, true);
  char one[1] = {'z'};
  offband::otaEndReply(one, 0, true);
  EXPECT_EQ('z', one[0]);
  offband::otaStatusReply(one, 0, "x");
  EXPECT_EQ('z', one[0]);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
