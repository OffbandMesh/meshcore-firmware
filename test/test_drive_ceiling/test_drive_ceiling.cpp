// Native unit tests for the radio-class drive ceiling (#2734).
//
// FakeSx1262 mirrors the two RadioLib facts the ceiling relies on:
// SX1262::begin() applies its power argument by calling the VIRTUAL
// setOutputPower(int8_t), and runtime changes arrive through a base-class
// pointer (RadioLibWrapper holds a PhysicalLayer*). If either call skipped the
// override, the "chip" below would record the unclamped value.
//
// NOT covered here: the real RadioLib dispatch. That is verified on hardware by
// the first-boot capture on #2734 (applied drive 0 at boot, and `set tx 22`
// applying 13).

#include <gtest/gtest.h>
#include <vector>
#include "helpers/radiolib/DriveCeiling.h"

using offband::clampDrive;
using offband::DriveCeilingRadio;

namespace {

struct FakePhysicalLayer {
  virtual ~FakePhysicalLayer() = default;
  virtual int16_t setOutputPower(int8_t power) = 0;
};

struct FakeSx1262 : FakePhysicalLayer {
  std::vector<int> chip;  // every drive value that reached the "chip"
  explicit FakeSx1262(int /*module*/) {}
  int16_t begin(int8_t power) { return setOutputPower(power); }  // virtual call, as RadioLib's
  int16_t setOutputPower(int8_t power) override { chip.push_back(power); return 0; }
};

using Radio13 = DriveCeilingRadio<FakeSx1262, 13>;

TEST(ClampDrive, PassesValuesInsideTheRange) {
  EXPECT_EQ(clampDrive(-9, 13), -9);
  EXPECT_EQ(clampDrive(0, 13), 0);
  EXPECT_EQ(clampDrive(12, 13), 12);
  EXPECT_EQ(clampDrive(13, 13), 13);
}

TEST(ClampDrive, LimitsValuesAboveTheCeiling) {
  EXPECT_EQ(clampDrive(14, 13), 13);
  EXPECT_EQ(clampDrive(20, 13), 13);
  EXPECT_EQ(clampDrive(22, 13), 13);
  EXPECT_EQ(clampDrive(30, 13), 13);
  EXPECT_EQ(clampDrive(127, 13), 13);
}

TEST(ClampDrive, RaisesValuesBelowTheChipMinimum) {
  EXPECT_EQ(clampDrive(-10, 13), -9);
  EXPECT_EQ(clampDrive(-128, 13), -9);
}

TEST(DriveCeilingRadio, BootPathIsClamped) {
  Radio13 radio(0);
  radio.begin(22);  // the L1's LORA_TX_POWER, if it ever reached this board
  ASSERT_EQ(radio.chip.size(), 1u);
  EXPECT_EQ(radio.chip[0], 13);
  EXPECT_EQ(radio.lastRequestedDrive(), 22);
  EXPECT_EQ(radio.lastAppliedDrive(), 13);
}

TEST(DriveCeilingRadio, BootAtZeroIsUnchanged) {
  Radio13 radio(0);
  radio.begin(0);
  ASSERT_EQ(radio.chip.size(), 1u);
  EXPECT_EQ(radio.chip[0], 0);
}

TEST(DriveCeilingRadio, RuntimePathThroughBasePointerIsClamped) {
  Radio13 radio(0);
  FakePhysicalLayer* phy = &radio;  // how RadioLibWrapper::setTxPower() reaches it
  for (int req : {-9, 0, 13, 14, 20, 22, 30}) phy->setOutputPower((int8_t)req);
  std::vector<int> expected = {-9, 0, 13, 13, 13, 13, 13};
  EXPECT_EQ(radio.chip, expected);
}

TEST(DriveCeilingRadio, NothingAboveTheCeilingEverReachesTheChip) {
  Radio13 radio(0);
  FakePhysicalLayer* phy = &radio;
  for (int req = -128; req <= 127; ++req) phy->setOutputPower((int8_t)req);
  for (int v : radio.chip) {
    EXPECT_LE(v, 13);
    EXPECT_GE(v, -9);
  }
}

TEST(DriveCeilingRadio, CeilingIsReported) {
  EXPECT_EQ(Radio13::ceiling(), 13);
}

}  // namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
