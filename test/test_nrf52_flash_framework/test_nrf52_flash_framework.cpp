// #2946: the framework's own nRF52 flash driver, unedited, with one writer and with two.
//
// flash_cache.* and flash_nrf5x.* beside this file are copies from the framework commit
// pinned in platformio.ini (meshcore-dev/Adafruit_nRF52_Arduino d541301), identical apart
// from trailing spaces. They are here to show the fault from #2063 and are never built into
// firmware. test_nrf52_flash_store runs the same scenario on the driver that replaces them.
#include <gtest/gtest.h>

#include "two_filesystems.h"

using namespace flashsim;

// One writer is fine, so a failure below comes from the second writer and not the test.
TEST(FrameworkFlashDriver, OneWriterKeepsEverything) {
  Outcome r = saveContactsWhilePairing(-1);
  EXPECT_TRUE(r.healthy());
  EXPECT_FALSE(r.stuck);
}

// A pairing that arrives while contacts are being saved must damage storage for at least
// one arrival time. If this ever stops failing, the scenario no longer shows the fault.
TEST(FrameworkFlashDriver, PairingDuringContactsSaveDamagesStorage) {
  const int waits = saveContactsWhilePairing(-1).main_waits;
  ASSERT_GT(waits, 0);

  int damaged = 0, lost_identity = 0, unmountable = 0, false_ok = 0, stuck = 0;
  int bad_address = 0, blank_first_page = 0;
  for (int at = 1; at <= waits; at++) {
    Outcome r = saveContactsWhilePairing(at);
    if (r.healthy()) continue;
    damaged++;
    if (!r.identity_intact) lost_identity++;
    if (!r.internal_mounts || !r.extra_mounts) unmountable++;
    if ((r.pairing_saved && !r.pairing_intact) || (r.contacts_saved && !r.contacts_intact)) false_ok++;
    if (r.stuck) stuck++;
    if (r.bad_address_refusals) bad_address++;
    if (r.internal_first_page_blank) blank_first_page++;
  }
  printf("arrival times tried %d: damaged %d, identity lost %d, unmountable %d, "
         "reported saved but lost %d, stuck %d, wrote to a bad address %d, "
         "first settings page blank %d\n",
         waits, damaged, lost_identity, unmountable, false_ok, stuck, bad_address,
         blank_first_page);
  EXPECT_GT(damaged, 0);
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
