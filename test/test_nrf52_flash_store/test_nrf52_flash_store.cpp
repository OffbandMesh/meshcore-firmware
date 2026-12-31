// #2947: our nRF52 flash driver, through the same scenario that damages storage on the
// framework's driver in test_nrf52_flash_framework.
#include <gtest/gtest.h>

#include "two_filesystems.h"

#define NRF52_PLATFORM
#define NRF52_FLASH_PTR(addr) \
  ((const uint8_t*)&flashsim::sim().flash[(addr) - flashsim::kBase])
#define __flash_arduino_start (*sim_flash_arduino_start())
extern "C" uint32_t (*sim_flash_arduino_start(void))[];

#include "helpers/nrf52/Nrf52FlashDriver.cpp"

// On a board the linker's --wrap option makes these connections.
extern "C" {
void flash_nrf5x_event_cb(uint32_t event) { __wrap_flash_nrf5x_event_cb(event); }
void flash_nrf5x_flush(void) { __wrap_flash_nrf5x_flush(); }
bool flash_nrf5x_erase(uint32_t addr) { return __wrap_flash_nrf5x_erase(addr); }
int flash_nrf5x_write(uint32_t dst, void const* src, uint32_t len) {
  return __wrap_flash_nrf5x_write(dst, src, len);
}
int flash_nrf5x_read(void* dst, uint32_t src, uint32_t len) {
  return __wrap_flash_nrf5x_read(dst, src, len);
}
}

using namespace flashsim;

constexpr uint32_t kPageA = 0xED000;
constexpr uint32_t kPageB = 0xD4000;

TEST(Nrf52FlashDriver, OneWriterKeepsEverything) {
  EXPECT_TRUE(saveContactsWhilePairing(-1).healthy());
}

TEST(Nrf52FlashDriver, PairingDuringContactsSaveKeepsEverything) {
  const Outcome alone = saveContactsWhilePairing(-1);
  ASSERT_GT(alone.main_waits, 0);

  uint32_t most_erases = 0;
  for (int at = 1; at <= alone.main_waits; at++) {
    Outcome r = saveContactsWhilePairing(at);
    EXPECT_TRUE(r.healthy()) << "pairing arrived at wait " << at;
    EXPECT_EQ(0u, r.bad_address_refusals);
    EXPECT_EQ(0u, sim().busy_refusals) << "two flash operations overlapped at wait " << at;
    if (r.page_erases > most_erases) most_erases = r.page_erases;
  }
  printf("arrival times tried %d; page erases: one writer %u, two writers at most %u\n",
         alone.main_waits, alone.page_erases, most_erases);
  // Two writers can make the driver swap pages more often, but not without bound.
  EXPECT_LE(most_erases, alone.page_erases * 2);
}

TEST(Nrf52FlashDriver, ReadSeesBufferedBytesAcrossPageEdges) {
  reset();
  run([&] {
    const std::string data = pattern('x', 64);
    uint8_t got[128];
    ASSERT_EQ(64, flash_nrf5x_write(kPageA, data.data(), 64));

    // Starts before the buffered page and ends inside it.
    ASSERT_EQ(128, flash_nrf5x_read(got, kPageA - 64, 128));
    for (int i = 0; i < 64; i++) EXPECT_EQ(0xFF, got[i]);
    EXPECT_EQ(0, memcmp(got + 64, data.data(), 64));

    // Ends exactly where the buffered page begins.
    ASSERT_EQ(64, flash_nrf5x_read(got, kPageA - 64, 64));
    for (int i = 0; i < 64; i++) EXPECT_EQ(0xFF, got[i]);
    flash_nrf5x_flush();
  });
  EXPECT_EQ(1u, sim().page_erases);
}

TEST(Nrf52FlashDriver, UnchangedPageIsNotErased) {
  reset();
  run([&] {
    const std::string data = pattern('x', 64);
    flash_nrf5x_write(kPageA, data.data(), 64);
    flash_nrf5x_flush();
    flash_nrf5x_write(kPageA, data.data(), 64);
    flash_nrf5x_flush();
  });
  EXPECT_EQ(1u, sim().page_erases);
}

TEST(Nrf52FlashDriver, EraseDropsTheBufferedCopy) {
  reset();
  run([&] {
    const std::string data = pattern('x', 64);
    flash_nrf5x_write(kPageA, data.data(), 64);
    ASSERT_TRUE(flash_nrf5x_erase(kPageA));
    flash_nrf5x_flush();
    uint8_t got[64];
    flash_nrf5x_read(got, kPageA, 64);
    for (uint8_t b : got) EXPECT_EQ(0xFF, b);
  });
}

TEST(Nrf52FlashDriver, RefusesTheSoftDeviceAndTheBootloader) {
  reset();
  run([&] {
    uint8_t b[8] = {0};
    EXPECT_EQ(-1, flash_nrf5x_write(0x1000, b, 8));
    EXPECT_EQ(-1, flash_nrf5x_write(0xF4000, b, 8));
    EXPECT_EQ(-1, flash_nrf5x_write(0xF4000 - 4, b, 8));  // runs over the edge
    EXPECT_EQ(8, flash_nrf5x_write(0xF4000 - 8, b, 8));
    flash_nrf5x_flush();
  });
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
