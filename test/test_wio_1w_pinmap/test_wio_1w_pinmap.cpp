// Native tests for the Wio Tracker L1 Pro 1W pin map (#2597, plan finding 7).
//
// Seeed's wiki pin table disagrees with upstream MeshCore and Meshtastic on LoRa
// CS, MOSI, MISO, VDET, BAT_ADC and charge STAT. Seeed's own block diagrams,
// captioned "Based on schematic V1.2", side with upstream and Meshtastic on every
// one, and the 1W boots, reads its battery and transmits on these pins (#2734).
// These tests pin each Arduino pin to its nRF52840 GPIO (port * 32 + pin) from
// that diagram, so a later edit that copies the wiki table fails here first.
//
// They also check initVariant(): the radio's power switch starts LOW (radio and
// 1 W amplifier off through SafeBoot), the battery divider is enabled, and D5,
// the amplifier's detector output, is never driven.
//
// NOT covered: the board's behavior on those pins. That is the tester sheet.

#include <gtest/gtest.h>
#include "variant.h"

namespace {

constexpr uint32_t gpio(uint32_t port, uint32_t pin) { return port * 32 + pin; }

TEST(Wio1WPinMap, TableLengthMatchesPinsCount) {
  // variant.cpp static_asserts this too; here it is pinned to the 1W's 34.
  EXPECT_EQ(PINS_COUNT, 34);
}

TEST(Wio1WPinMap, LoRaSpiAndControlFollowTheSchematic) {
  EXPECT_EQ(g_ADigitalPinMap[P_LORA_NSS], gpio(1, 14));    // CS: wiki disagrees
  EXPECT_EQ(g_ADigitalPinMap[P_LORA_MOSI], gpio(0, 28));   // MOSI: wiki disagrees
  EXPECT_EQ(g_ADigitalPinMap[P_LORA_MISO], gpio(0, 3));    // MISO: wiki disagrees
  EXPECT_EQ(g_ADigitalPinMap[P_LORA_SCLK], gpio(0, 30));
  EXPECT_EQ(g_ADigitalPinMap[P_LORA_DIO_1], gpio(0, 7));
  EXPECT_EQ(g_ADigitalPinMap[P_LORA_RESET], gpio(1, 7));
  EXPECT_EQ(g_ADigitalPinMap[P_LORA_BUSY], gpio(1, 10));
}

TEST(Wio1WPinMap, OneWattOnlyPins) {
  EXPECT_EQ(g_ADigitalPinMap[PIN_LORA_VDET], gpio(0, 29));    // amplifier detector: wiki disagrees
  EXPECT_EQ(g_ADigitalPinMap[LORA_PWR_EN], gpio(0, 14));      // radio + amplifier regulator
  EXPECT_EQ(g_ADigitalPinMap[EXT_CHRG_DETECT], gpio(1, 15));  // BQ25616 STAT: wiki disagrees
  EXPECT_EQ(g_ADigitalPinMap[PIN_BOOST_EN], gpio(0, 13));
  EXPECT_EQ(SX126X_POWER_EN, LORA_PWR_EN);
}

TEST(Wio1WPinMap, BatteryPins) {
  EXPECT_EQ(g_ADigitalPinMap[PIN_VBAT_READ], gpio(0, 31));    // BAT_ADC: wiki disagrees
  EXPECT_EQ(g_ADigitalPinMap[VBAT_ENABLE], gpio(0, 4));
}

TEST(Wio1WPinMap, RfSwitchIsDio2NotAPin) {
  // D5 is the detector, so there must be no GPIO-driven RF switch.
  EXPECT_TRUE(SX126X_DIO2_AS_RF_SWITCH);
#if defined(SX126X_RXEN) || defined(SX126X_TXEN)
  ADD_FAILURE() << "the 1W's RF switch is DIO2; SX126X_RXEN/TXEN would drive a GPIO as a switch";
#endif
}

TEST(Wio1WPinMap, InitVariantLeavesRadioOffAndD5Alone) {
  for (int i = 0; i < 64; ++i) { g_mock_pin_mode[i] = -1; g_mock_pin_out[i] = -1; }
  initVariant();
  EXPECT_EQ(g_mock_pin_mode[LORA_PWR_EN], OUTPUT);
  EXPECT_EQ(g_mock_pin_out[LORA_PWR_EN], LOW);    // radio and amplifier unpowered
  EXPECT_EQ(g_mock_pin_mode[VBAT_ENABLE], OUTPUT);
  EXPECT_EQ(g_mock_pin_out[VBAT_ENABLE], HIGH);   // divider on before SafeBoot reads it
  EXPECT_EQ(g_mock_pin_mode[PIN_LORA_VDET], -1);  // never configured
  EXPECT_EQ(g_mock_pin_out[PIN_LORA_VDET], -1);   // never driven
}

}  // namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
