// #2944 (Epic W #1891): Bluetooth shut down on a running radio is not started again
// without the memory it needs, and the switch says why when it wasn't.

#include <gtest/gtest.h>
#include <string.h>

#include "helpers/BleStartGuard.h"
#include "helpers/MultiSerialInterface.h"
#include "helpers/gui/BleView.h"

using namespace offband;
using namespace offband::gui;

namespace {

// A Bluetooth interface that starts only when it has the memory, as the ESP32 one does.
class FakeBle : public BaseSerialInterface {
public:
  void enable() override {
    reason = bleStartHasMemory(free_b, largest_b) ? BleOffReason::None : BleOffReason::NoMemory;
    on = reason == BleOffReason::None;
  }
  void disable() override {
    on = false;
    reason = BleOffReason::None;
  }
  bool isEnabled() const override { return on; }
  bool isConnected() const override { return on; }
  bool isWriteBusy() const override { return false; }
  size_t writeFrame(const uint8_t[], size_t len) override { return len; }
  size_t checkRecvFrame(uint8_t[]) override { return 0; }
  BleOffReason bleOffReason() const override { return reason; }

  uint32_t free_b = 0, largest_b = 0;
  bool on = false;
  BleOffReason reason = BleOffReason::None;
};

// A transport with no Bluetooth: it never has a reason to give.
class FakeTcp : public BaseSerialInterface {
public:
  void enable() override { on = true; }
  void disable() override { on = false; }
  bool isEnabled() const override { return on; }
  bool isConnected() const override { return on; }
  bool isWriteBusy() const override { return false; }
  size_t writeFrame(const uint8_t[], size_t len) override { return len; }
  size_t checkRecvFrame(uint8_t[]) override { return 0; }
  bool on = false;
};

}  // namespace

// ---------------------------------------------------------------- memory rule

TEST(BleStartGuard, AllowsExactlyTheMinimum) {
  EXPECT_TRUE(bleStartHasMemory(kBleStartMinFreeB, kBleStartMinLargestB));
}

TEST(BleStartGuard, RefusesOneByteUnderEitherLimit) {
  EXPECT_FALSE(bleStartHasMemory(kBleStartMinFreeB - 1, kBleStartMinLargestB));
  EXPECT_FALSE(bleStartHasMemory(kBleStartMinFreeB, kBleStartMinLargestB - 1));
}

TEST(BleStartGuard, RefusesPlentyOfFreeRamInSmallPieces) {
  EXPECT_FALSE(bleStartHasMemory(185416, 7668));
}

TEST(BleStartGuard, RefusesNoMemoryAtAll) { EXPECT_FALSE(bleStartHasMemory(0, 0)); }

// What Bluetooth and the companion interface took at boot on the Heltec V4 R8.
TEST(BleStartGuard, TheLimitCoversWhatItTookAtBoot) { EXPECT_GE(kBleStartMinFreeB, 64460u); }

// What the first bench run on that board was left with after Bluetooth went off with
// Wi-Fi up. Bluetooth had just come out of that space, and was refused it.
TEST(BleStartGuard, AllowsTheSpaceBluetoothJustCameOutOf) { EXPECT_TRUE(bleStartHasMemory(103912, 26612)); }

// The largest single request in 40 starts there was 8,836 B.
TEST(BleStartGuard, RefusesABlockTooSmallForTheLargestRequest) {
  EXPECT_GT(kBleStartMinLargestB, 8836u);
  EXPECT_FALSE(bleStartHasMemory(148772, 8836));
}

// A start there took up to 63,704 B at its lowest point. One that leaves nothing for a
// phone and a contact save is no use.
TEST(BleStartGuard, LeavesRoomForAPhoneAfterTheStart) { EXPECT_GE(kBleStartMinFreeB, 63704u + 4652u + 2048u + 8192u); }

// Wi-Fi up and Bluetooth still loaded left 39,692 B on that board: never enough for
// another copy of it.
TEST(BleStartGuard, RefusesTheRamLeftBesideWifi) { EXPECT_FALSE(bleStartHasMemory(39692, 26612)); }

TEST(BleStartGuard, EveryReasonHasItsOwnName) {
  EXPECT_STREQ("none", bleOffReasonName(BleOffReason::None));
  EXPECT_STREQ("no-memory", bleOffReasonName(BleOffReason::NoMemory));
  EXPECT_STREQ("start-failed", bleOffReasonName(BleOffReason::StartFailed));
}

// ---------------------------------------------------------------- the switch's words

TEST(BleHint, OnAndOffArePlain) {
  bool warn = true;
  EXPECT_STREQ("For the phone app", bleHint(true, BleOffReason::None, &warn));
  EXPECT_FALSE(warn);
  warn = true;
  EXPECT_STREQ("On again after a reboot", bleHint(false, BleOffReason::None, &warn));
  EXPECT_FALSE(warn);
}

TEST(BleHint, SaysWhyItDidNotComeOnInAmber) {
  bool warn = false;
  EXPECT_STREQ("Not enough memory", bleHint(false, BleOffReason::NoMemory, &warn));
  EXPECT_TRUE(warn);
  warn = false;
  EXPECT_STREQ("Couldn't start", bleHint(false, BleOffReason::StartFailed, &warn));
  EXPECT_TRUE(warn);
}

TEST(BleHint, OnNeverShowsAnOldReason) {
  bool warn = true;
  EXPECT_STREQ("For the phone app", bleHint(true, BleOffReason::NoMemory, &warn));
  EXPECT_FALSE(warn);
}

TEST(BleHint, NullWarnIsAllowed) {
  EXPECT_STREQ("Not enough memory", bleHint(false, BleOffReason::NoMemory, nullptr));
}

// ---------------------------------------------------------------- through the switch

TEST(BleSwitch, ARefusedStartLeavesItOffWithTheReason) {
  FakeBle ble;
  FakeTcp tcp;
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::WiFi, &tcp);   // first, so its answer would be seen if it were asked
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  ble.free_b = 39692;
  ble.largest_b = 26612;
  multi.enable();
  EXPECT_FALSE(multi.isBluetoothEnabled());
  EXPECT_EQ(BleOffReason::NoMemory, multi.bleOffReason());
  EXPECT_TRUE(tcp.isEnabled());   // Wi-Fi is untouched by it
}

TEST(BleSwitch, ItStartsOnceThereIsMemoryAndTheReasonGoes) {
  FakeBle ble;
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.enableBluetooth();
  EXPECT_EQ(BleOffReason::NoMemory, multi.bleOffReason());
  ble.free_b = kBleStartMinFreeB;
  ble.largest_b = kBleStartMinLargestB;
  multi.enableBluetooth();
  EXPECT_TRUE(multi.isBluetoothEnabled());
  EXPECT_EQ(BleOffReason::None, multi.bleOffReason());
}

TEST(BleSwitch, SwitchedOffIsNotAFault) {
  FakeBle ble;
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::Bluetooth, &ble);
  multi.enableBluetooth();
  multi.disableBluetooth();
  EXPECT_FALSE(multi.isBluetoothEnabled());
  EXPECT_EQ(BleOffReason::None, multi.bleOffReason());
}

TEST(BleSwitch, ABuildWithoutBluetoothHasNoReason) {
  FakeTcp tcp;
  MultiSerialInterface multi;
  multi.addInterface(InterfaceType::WiFi, &tcp);
  EXPECT_FALSE(multi.isBluetoothEnabled());
  EXPECT_EQ(BleOffReason::None, multi.bleOffReason());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
