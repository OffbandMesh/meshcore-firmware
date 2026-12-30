// #1917 (Epic W #1891): with several companion clients connected at once, each
// client gets its own replies and every push. MultiSerialInterface records which
// transport delivered a command and sends reply-coded frames only there; push
// codes (0x80-0xBF) still go to every transport, as before.

#include <gtest/gtest.h>

#include <deque>
#include <vector>

#include "helpers/MultiSerialInterface.h"

namespace {

/// A transport that records what it was sent and hands out queued frames.
class FakeTransport : public BaseSerialInterface {
public:
  void enable() override { enabled = true; }
  void disable() override { enabled = false; }
  bool isEnabled() const override { return enabled; }
  bool isConnected() const override { return enabled && connected; }
  bool isWriteBusy() const override { return busy; }

  size_t writeFrame(const uint8_t src[], size_t len) override {
    sent.emplace_back(src, src + len);
    return refuse ? 0 : len;
  }

  size_t checkRecvFrame(uint8_t dest[]) override {
    if (inbox.empty()) return 0;
    const std::vector<uint8_t> f = inbox.front();
    inbox.pop_front();
    std::copy(f.begin(), f.end(), dest);
    return f.size();
  }

  bool enabled = true;
  bool connected = true;
  bool refuse = false;
  bool busy = false;
  std::vector<std::vector<uint8_t>> sent;
  std::deque<std::vector<uint8_t>> inbox;
};

constexpr uint8_t kRespOk = 0x00;          // RESP_CODE_OK
constexpr uint8_t kRespContact = 0x03;     // RESP_CODE_CONTACT
constexpr uint8_t kOffbandConfig = 0xC0;   // RESP_CODE_OFFBAND_CONFIG
constexpr uint8_t kPushAdvert = 0x80;      // PUSH_CODE_ADVERT
constexpr uint8_t kPushContactsFull = 0x90;

struct Rig {
  FakeTransport ble, tcp;
  MultiSerialInterface multi;
  Rig() {
    multi.addInterface(InterfaceType::Bluetooth, &ble);
    multi.addInterface(InterfaceType::WiFi, &tcp);
    multi.enable();
  }
  // Receive one command from `from`, and aim replies at it, as MyMesh does.
  int receiveFrom(FakeTransport& from) {
    from.inbox.push_back({0x16});
    uint8_t buf[MAX_FRAME_SIZE];
    EXPECT_GT(multi.checkRecvFrame(buf), 0u);
    multi.setReplyTarget(multi.lastSource());
    return multi.lastSource();
  }
  size_t write(uint8_t code) {
    const uint8_t f[2] = {code, 0x42};
    return multi.writeFrame(f, 2);
  }
};

}  // namespace

TEST(MultiSerialRouting, PushCodesAreTheNotificationRange) {
  EXPECT_TRUE(MultiSerialInterface::isPushCode(0x80));
  EXPECT_TRUE(MultiSerialInterface::isPushCode(kPushContactsFull));
  EXPECT_TRUE(MultiSerialInterface::isPushCode(0xBF));
  EXPECT_FALSE(MultiSerialInterface::isPushCode(0x7F));
  EXPECT_FALSE(MultiSerialInterface::isPushCode(kRespOk));
  EXPECT_FALSE(MultiSerialInterface::isPushCode(kOffbandConfig));   // Offband replies
  EXPECT_FALSE(MultiSerialInterface::isPushCode(0xFF));
}

TEST(MultiSerialRouting, TheSourceIsTheTransportTheFrameCameFrom) {
  Rig r;
  EXPECT_EQ(BaseSerialInterface::kAllSources, r.multi.lastSource());   // nothing read yet
  EXPECT_EQ(1, r.receiveFrom(r.tcp));
  EXPECT_EQ(0, r.receiveFrom(r.ble));
}

TEST(MultiSerialRouting, AReplyGoesOnlyToTheClientThatAsked) {
  Rig r;
  r.receiveFrom(r.tcp);
  EXPECT_EQ(2u, r.write(kRespOk));
  EXPECT_EQ(1u, r.tcp.sent.size());
  EXPECT_TRUE(r.ble.sent.empty());   // the phone never sees the PC's reply
}

TEST(MultiSerialRouting, OffbandRepliesAreRoutedLikeAnyReply) {
  Rig r;
  r.receiveFrom(r.ble);
  r.write(kOffbandConfig);
  EXPECT_EQ(1u, r.ble.sent.size());
  EXPECT_TRUE(r.tcp.sent.empty());
}

TEST(MultiSerialRouting, APushGoesToEveryClient) {
  Rig r;
  r.receiveFrom(r.tcp);
  EXPECT_EQ(2u, r.write(kPushAdvert));
  EXPECT_EQ(1u, r.ble.sent.size());
  EXPECT_EQ(1u, r.tcp.sent.size());
}

// Negative: without a target (a build with one transport, or before any command)
// a reply still reaches everyone, exactly as before #1917.
TEST(MultiSerialRouting, NoTargetMeansEveryone) {
  Rig r;
  r.write(kRespContact);
  EXPECT_EQ(1u, r.ble.sent.size());
  EXPECT_EQ(1u, r.tcp.sent.size());
}

TEST(MultiSerialRouting, AReplyToADisabledTransportIsNotRedirected) {
  Rig r;
  r.receiveFrom(r.tcp);
  r.tcp.disable();
  EXPECT_EQ(0u, r.write(kRespOk));   // not sent anywhere
  EXPECT_TRUE(r.ble.sent.empty());   // and above all not to the other client
  EXPECT_TRUE(r.tcp.sent.empty());
}

TEST(MultiSerialRouting, ARefusedReplyReportsFailure) {
  Rig r;
  r.receiveFrom(r.tcp);
  r.tcp.refuse = true;
  EXPECT_EQ(0u, r.write(kRespContact));   // the contact drain must hold and retry it
}

TEST(MultiSerialRouting, AnInvalidTargetMeansEveryone) {
  Rig r;
  r.multi.setReplyTarget(7);    // beyond the table
  EXPECT_EQ(BaseSerialInterface::kAllSources, r.multi.replyTarget());
  r.multi.setReplyTarget(3);    // inside the table, but an empty slot
  EXPECT_EQ(BaseSerialInterface::kAllSources, r.multi.replyTarget());
}

TEST(MultiSerialRouting, RemovingTheTargetClearsIt) {
  Rig r;
  r.receiveFrom(r.tcp);
  r.multi.removeInterface(&r.tcp);
  EXPECT_EQ(BaseSerialInterface::kAllSources, r.multi.replyTarget());
  EXPECT_EQ(BaseSerialInterface::kAllSources, r.multi.lastSource());
  r.write(kRespOk);
  EXPECT_EQ(1u, r.ble.sent.size());
}

// A client sending without pause must not starve the other one.
TEST(MultiSerialRouting, ReceivePollingTakesTurns) {
  Rig r;
  for (int i = 0; i < 3; i++) {
    r.ble.inbox.push_back({0x01});
    r.tcp.inbox.push_back({0x02});
  }
  uint8_t buf[MAX_FRAME_SIZE];
  std::vector<int> order;
  while (r.multi.checkRecvFrame(buf) > 0) order.push_back(r.multi.lastSource());
  EXPECT_EQ((std::vector<int>{0, 1, 0, 1, 0, 1}), order);
}

// Negative: with only one client sending, turn-taking never delays it.
TEST(MultiSerialRouting, ALoneSenderIsReadEveryTime) {
  Rig r;
  for (int i = 0; i < 3; i++) r.tcp.inbox.push_back({0x02});
  uint8_t buf[MAX_FRAME_SIZE];
  for (int i = 0; i < 3; i++) {
    EXPECT_GT(r.multi.checkRecvFrame(buf), 0u);
    EXPECT_EQ(1, r.multi.lastSource());
  }
  EXPECT_EQ(0u, r.multi.checkRecvFrame(buf));
}

TEST(MultiSerialRouting, SourceConnectedAsksThatOneTransport) {
  Rig r;
  r.tcp.connected = false;
  EXPECT_TRUE(r.multi.isSourceConnected(0));
  EXPECT_FALSE(r.multi.isSourceConnected(1));
  EXPECT_FALSE(r.multi.isSourceConnected(3));    // an empty slot
  EXPECT_TRUE(r.multi.isSourceConnected(BaseSerialInterface::kAllSources));   // anyone
}

// A slow client's full send queue must not stall another client's stream.
TEST(MultiSerialRouting, BusyIsAskedOfTheOneSource) {
  Rig r;
  r.tcp.busy = true;
  EXPECT_FALSE(r.multi.isSourceWriteBusy(0));   // the phone's stream keeps going
  EXPECT_TRUE(r.multi.isSourceWriteBusy(1));
}

// Negative: with no particular source, any busy transport still counts.
TEST(MultiSerialRouting, BusyWithoutASourceAsksEveryTransport) {
  Rig r;
  r.tcp.busy = true;
  EXPECT_TRUE(r.multi.isSourceWriteBusy(BaseSerialInterface::kAllSources));
  EXPECT_TRUE(r.multi.isSourceWriteBusy(3));    // an empty slot
  EXPECT_TRUE(r.multi.isWriteBusy());
}

// #2924: the radio's own message-request notices carry a reply code (0xC5). They go to
// the client named, not to whichever one sent the last command.
constexpr uint8_t kOffbandUi = 0xC5;   // RESP_CODE_OFFBAND_DEVICE_UI

TEST(MultiSerialRouting, AFrameForOneClientIgnoresTheReplyTarget) {
  Rig r;
  r.receiveFrom(r.tcp);   // the PC spoke last
  const uint8_t f[2] = {kOffbandUi, 0x20};
  EXPECT_EQ(2u, r.multi.writeFrameTo(0, f, 2));
  EXPECT_EQ(1u, r.ble.sent.size());
  EXPECT_TRUE(r.tcp.sent.empty());
  EXPECT_EQ(1, r.multi.replyTarget());   // and the next reply still goes to the PC
}

// Negative: the defect. Written as an ordinary frame, the phone's notice goes to the PC.
TEST(MultiSerialRouting, NegativeANoticeWrittenAsAReplyMissesThePhone) {
  Rig r;
  r.receiveFrom(r.tcp);
  r.write(kOffbandUi);
  EXPECT_TRUE(r.ble.sent.empty());
  EXPECT_EQ(1u, r.tcp.sent.size());
}

TEST(MultiSerialRouting, NegativeAFrameForAMissingClientGoesNowhere) {
  Rig r;
  const uint8_t f[2] = {kOffbandUi, 0x20};
  r.tcp.disable();
  EXPECT_EQ(0u, r.multi.writeFrameTo(1, f, 2));    // off
  EXPECT_EQ(0u, r.multi.writeFrameTo(3, f, 2));    // an empty slot
  EXPECT_EQ(0u, r.multi.writeFrameTo(99, f, 2));   // beyond the table
  EXPECT_EQ(0u, r.multi.writeFrameTo(BaseSerialInterface::kAllSources, f, 2));   // nobody in particular
  EXPECT_TRUE(r.ble.sent.empty());
  EXPECT_TRUE(r.tcp.sent.empty());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
