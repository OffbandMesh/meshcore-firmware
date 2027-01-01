// #2947: our nRF52 flash driver, through the same scenario that damages storage on the
// framework's driver in test_nrf52_flash_framework.
#include <gtest/gtest.h>

#include "flash_sim.h"
#include "lfs.h"

#include <cstdarg>
#include <string>

// Which simulated filesystem holds the identity, and what the firmware logged.
static const lfs_t* identity_lfs = nullptr;
static std::string logged;

#define NRF52_PLATFORM
#define OFFBAND_IDENTITY_LFS identity_lfs
#define NRF52_FLASH_PTR(addr) \
  ((const uint8_t*)&flashsim::sim().flash[(addr) - flashsim::kBase])
#define __flash_arduino_start (*sim_flash_arduino_start())
extern "C" uint32_t (*sim_flash_arduino_start(void))[];

#include "helpers/nrf52/Nrf52FlashDriver.cpp"
#include "helpers/nrf52/Nrf52StorageGuard.cpp"
#include "helpers/SaveCheck.h"

void mesh_console_line(uint8_t, const char* fmt, ...) {
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  logged += line;
}

// On a board the linker's --wrap option makes these connections.
extern "C" {
int __real_lfs_mount(lfs_t* l, const struct lfs_config* c) { return lfs_mount(l, c); }
int __real_lfs_unmount(lfs_t* l) { return lfs_unmount(l); }
int __real_lfs_format(lfs_t* l, const struct lfs_config* c) { return lfs_format(l, c); }
int __real_lfs_stat(lfs_t* l, const char* p, struct lfs_info* i) { return lfs_stat(l, p, i); }
int __real_lfs_dir_open(lfs_t* l, lfs_dir_t* d, const char* p) { return lfs_dir_open(l, d, p); }
int __real_lfs_traverse(lfs_t* l, int (*cb)(void*, lfs_block_t), void* data) {
  return lfs_traverse(l, cb, data);
}
int __real_lfs_file_open(lfs_t* l, lfs_file_t* f, const char* p, int flags) {
  return lfs_file_open(l, f, p, flags);
}
int __real_lfs_mkdir(lfs_t* l, const char* p) { return lfs_mkdir(l, p); }
int __real_lfs_remove(lfs_t* l, const char* p) { return lfs_remove(l, p); }
int __real_lfs_rename(lfs_t* l, const char* a, const char* b) { return lfs_rename(l, a, b); }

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

#define lfs_mount __wrap_lfs_mount
#define lfs_unmount __wrap_lfs_unmount
#define lfs_format __wrap_lfs_format
#define lfs_stat __wrap_lfs_stat
#define lfs_dir_open __wrap_lfs_dir_open
#define lfs_traverse __wrap_lfs_traverse
#define lfs_file_open __wrap_lfs_file_open
#define lfs_mkdir __wrap_lfs_mkdir
#define lfs_remove __wrap_lfs_remove
#define lfs_rename __wrap_lfs_rename
#include "two_filesystems.h"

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
    // Zero, because the filesystems take any other result as a successful write.
    EXPECT_EQ(0, flash_nrf5x_write(0x1000, b, 8));
    EXPECT_EQ(0, flash_nrf5x_write(0xF4000, b, 8));
    EXPECT_EQ(0, flash_nrf5x_write(0xF4000 - 4, b, 8));  // runs over the edge
    EXPECT_EQ(8, flash_nrf5x_write(0xF4000 - 8, b, 8));
    flash_nrf5x_flush();
  });
}

// #2948: what a save is told when the flash fails.

constexpr uint32_t kForever = 0xFFFFFFFF;
constexpr uint32_t kRetryPause = 5000;

// Every operation from the `skip`-th on fails until recover().
void breakFlash(uint32_t skip = 0) {
  sim().fail_from = sim().ops_started + skip;
  sim().fail_to = kForever;
}
void recover() { sim().fail_from = sim().fail_to = sim().refuse_as_busy = 0; }

bool onFlash(uint32_t addr, const std::string& data) {
  return memcmp(&sim().flash[addr - kBase], data.data(), data.size()) == 0;
}

// Write one page's worth, flush, and say what the save would have reported.
bool save(uint32_t addr, const std::string& data) {
  offband::SaveCheck check;
  const bool taken = flash_nrf5x_write(addr, data.data(), data.size()) == (int)data.size();
  flash_nrf5x_flush();
  return taken && check.reachedFlash();
}

TEST(Nrf52FlashFaults, GoodSaveIsReportedGood) {
  reset();
  run([&] { EXPECT_TRUE(save(kPageA, pattern('g', 64))); });
}

TEST(Nrf52FlashFaults, FailedEraseIsReportedThenRecovers) {
  reset();
  const std::string data = pattern('e', 64);
  run([&] {
    const uint32_t failures = offband::nrf52FlashFaults().failed_flushes;
    breakFlash();
    EXPECT_FALSE(save(kPageA, data));
    EXPECT_EQ(failures + 1, offband::nrf52FlashFaults().failed_flushes);
    EXPECT_TRUE(offband::nrf52FlashFaults().page_waiting);

    recover();
    delay(kRetryPause);
    flash_nrf5x_flush();
    EXPECT_FALSE(offband::nrf52FlashFaults().page_waiting);
    EXPECT_TRUE(onFlash(kPageA, data));
  });
}

TEST(Nrf52FlashFaults, FailedWriteAfterTheEraseKeepsTheOnlyCopy) {
  // Fail the first half-page write, then the second.
  for (uint32_t skip : {1u, 2u}) {
    reset();
    const std::string old_data = pattern('o', 64);
    const std::string data = pattern('w', 64);
    run([&] {
      ASSERT_TRUE(save(kPageA + 1024, old_data));
      breakFlash(skip);
      EXPECT_FALSE(save(kPageA, data));

      recover();
      delay(kRetryPause);
      flash_nrf5x_flush();
      EXPECT_TRUE(onFlash(kPageA, data));
      EXPECT_TRUE(onFlash(kPageA + 1024, old_data)) << "lost what shared the page";
    });
  }
}

TEST(Nrf52FlashFaults, BrieflyBusyFlashStillSaves) {
  reset();
  const std::string data = pattern('b', 64);
  run([&] {
    sim().refuse_as_busy = 5;
    EXPECT_TRUE(save(kPageA, data));
  });
  EXPECT_TRUE(onFlash(kPageA, data));
}

TEST(Nrf52FlashFaults, FlashThatStaysBusyIsReportedThenRecovers) {
  reset();
  const std::string data = pattern('b', 64);
  run([&] {
    sim().refuse_as_busy = kForever;
    EXPECT_FALSE(save(kPageA, data));
    recover();
    delay(kRetryPause);
    EXPECT_TRUE(save(kPageB, data));
  });
  EXPECT_TRUE(onFlash(kPageA, data)) << "the waiting page goes out before the next one";
  EXPECT_TRUE(onFlash(kPageB, data));
}

TEST(Nrf52FlashFaults, FilesystemSaveOnDeadFlashFailsWithoutHoldingTheLoop) {
  reset();
  Fs fs(kPageA, 7 * kPage);
  run([&] {
    ASSERT_TRUE(fs.format());
    ASSERT_TRUE(fs.mount());
    ASSERT_TRUE(fs.write("/prefs.json", pattern('p', 3000)));

    breakFlash();
    const uint32_t started = millis();
    offband::SaveCheck check;
    const bool ok = fs.write("/prefs.json", pattern('q', 3000));
    EXPECT_FALSE(ok && check.reachedFlash());
    printf("a settings save on dead flash took %u ms\n", (unsigned)(millis() - started));
    EXPECT_LT(millis() - started, 10000u);

    recover();
    delay(kRetryPause);
    flash_nrf5x_flush();
  });
  EXPECT_FALSE(offband::nrf52FlashFaults().page_waiting);
}

TEST(Nrf52FlashFaults, FailureIsLoggedOnceAndRepeatsAreSpacedOut) {
  reset();
  offband::storageLogTick(100000);  // catch up with the failures of earlier tests
  offband::storageLogTick(200000);
  logged.clear();
  offband::storageLogTick(300000);
  EXPECT_EQ("", logged) << "nothing failed, so nothing to say";

  run([&] {
    breakFlash();
    save(kPageA, pattern('l', 64));
    offband::storageLogTick(400000);
    EXPECT_NE(std::string::npos, logged.find("flash write failed"));
    EXPECT_NE(std::string::npos, logged.find("waiting for a retry"));
    logged.clear();
    offband::storageLogTick(400001);
    EXPECT_EQ("", logged);
    recover();
    delay(kRetryPause);
    flash_nrf5x_flush();
  });
}

// #2949: what a restart does with the storage it finds.

constexpr uint32_t kInternalPages = 7;
constexpr uint32_t kExtraPages = 25;

// InternalFS.begin() and CustomLFS::begin(), which are the same steps.
bool begin(Fs& fs, uint32_t pages) {
  if (fs.mount()) return true;
  for (uint32_t i = 0; i < pages; i++) {
    if (!flash_nrf5x_erase(fs.base + i * kPage)) return false;
  }
  fs.format();
  return fs.mount();
}

// CustomLFS_QSPIFlash::begin() goes straight to the format.
bool beginQspi(Fs& fs) { return fs.mount() || (fs.format() && fs.mount()); }

struct Board {
  Fs internal{kPageA, kInternalPages * kPage};
  Fs extra{kPageB, kExtraPages * kPage};
  Board() {
    identity_lfs = &internal.lfs;
    _erase_allowed = false;  // as after a restart
    memset(_slots, 0, sizeof(_slots));
  }
  void start() {
    begin(internal, kInternalPages);
    begin(extra, kExtraPages);
  }
};

const std::string kIdentity = pattern('i', 96);
const std::string kContacts = pattern('c', 6000);  // more than a page, so blanking one leaves data

void fillStorage() {
  reset();
  Board b;
  run([&] {
    b.start();
    ASSERT_TRUE(b.internal.write("/_main.id", kIdentity));
    ASSERT_TRUE(b.internal.write("/prefs.json", pattern('p', 6000)));
    ASSERT_TRUE(b.extra.write("/contacts3", kContacts));
    flash_nrf5x_flush();
  });
}

void blankPage(uint32_t addr) { memset(&sim().flash[addr - kBase], 0xFF, kPage); }

TEST(Nrf52Storage, BlankBoardIsFormattedAndSaves) {
  reset();
  Board b;
  run([&] {
    b.start();
    EXPECT_FALSE(offband::storageUnreadable());
    EXPECT_TRUE(b.internal.write("/_main.id", kIdentity));
    EXPECT_TRUE(b.extra.write("/contacts3", kContacts));
  });
}

TEST(Nrf52Storage, HealthyStorageIsReadBack) {
  fillStorage();
  Board b;
  run([&] {
    b.start();
    std::string got;
    EXPECT_FALSE(offband::storageUnreadable());
    EXPECT_TRUE(b.internal.read("/_main.id", got) && got == kIdentity);
    EXPECT_TRUE(b.extra.read("/contacts3", got) && got == kContacts);
  });
}

// The GAT562 30S as found: first page blank, the rest full.
TEST(Nrf52Storage, DamagedIdentityStorageIsLeftAsFoundAndNothingIsSaved) {
  fillStorage();
  blankPage(kPageA);
  const std::vector<uint8_t> before = sim().flash;

  Board b;
  run([&] {
    b.start();
    EXPECT_TRUE(offband::identityStorageUnreadable());

    std::string got;
    lfs_info info;
    EXPECT_FALSE(b.internal.write("/_main.id", pattern('t', 96)));
    EXPECT_FALSE(b.internal.read("/_main.id", got));
    EXPECT_EQ(LFS_ERR_IO, lfs_stat(&b.internal.lfs, "/_main.id", &info));
    EXPECT_EQ(LFS_ERR_IO, lfs_mkdir(&b.internal.lfs, "/adafruit"));
    EXPECT_EQ(LFS_ERR_IO, lfs_remove(&b.internal.lfs, "/_main.id"));

    // Contacts still read, but a temporary identity must not change them.
    EXPECT_TRUE(b.extra.read("/contacts3", got) && got == kContacts);
    EXPECT_FALSE(b.extra.write("/contacts3", pattern('t', 900)));
    EXPECT_EQ(LFS_ERR_IO, lfs_remove(&b.extra.lfs, "/contacts3"));

    b.start();  // the Bluetooth library calls InternalFS.begin() again
    flash_nrf5x_flush();
  });
  EXPECT_TRUE(before == sim().flash);

  logged.clear();
  offband::storageLogTick(1000000);
  EXPECT_NE(std::string::npos, logged.find("temporary identity"));
  EXPECT_NE(std::string::npos, logged.find("left as found"));

  const uint8_t key[2] = {0xA1, 0xB2};
  char name[32] = "previous";
  offband::nameForUnreadableStorage(name, sizeof(name), key);
  EXPECT_STREQ("Storage error A1B2", name);
}

TEST(Nrf52Storage, DamagedContactsStorageKeepsTheIdentity) {
  fillStorage();
  blankPage(kPageB);
  const std::vector<uint8_t> before = sim().flash;

  Board b;
  run([&] {
    b.start();
    EXPECT_TRUE(offband::storageUnreadable());
    EXPECT_FALSE(offband::identityStorageUnreadable());
    std::string got;
    EXPECT_TRUE(b.internal.read("/_main.id", got) && got == kIdentity);
    EXPECT_FALSE(b.extra.write("/contacts3", kContacts));
    flash_nrf5x_flush();
    EXPECT_TRUE(before == sim().flash);
    EXPECT_TRUE(b.internal.write("/prefs.json", pattern('n', 500)));  // settings still save
  });

  char name[32] = "previous";
  const uint8_t key[2] = {0xA1, 0xB2};
  offband::nameForUnreadableStorage(name, sizeof(name), key);
  EXPECT_STREQ("previous", name);
}

TEST(Nrf52Storage, ExternalChipFollowsTheSameRule) {
  fillStorage();
  blankPage(kPageB);
  const std::vector<uint8_t> before = sim().flash;
  Board b;
  run([&] {
    begin(b.internal, kInternalPages);
    EXPECT_FALSE(beginQspi(b.extra));
    flash_nrf5x_flush();
  });
  EXPECT_TRUE(before == sim().flash);
}

TEST(Nrf52Storage, DeliberateEraseThenRestartStartsClean) {
  fillStorage();
  blankPage(kPageA);
  {
    Board b;
    run([&] {
      b.start();
      offband::allowStorageErase();
      EXPECT_TRUE(b.internal.format());
      EXPECT_FALSE(b.internal.write("/_main.id", pattern('t', 96))) << "not before the restart";
      flash_nrf5x_flush();
    });
    // #2950: the repeated log line must stop saying the data was left alone.
    logged.clear();
    offband::storageLogTick(2000000);
    EXPECT_NE(std::string::npos, logged.find("restart")) << logged;
    EXPECT_EQ(std::string::npos, logged.find("left as found")) << logged;
  }
  Board b;
  run([&] {
    b.start();
    EXPECT_FALSE(offband::storageUnreadable());
    EXPECT_TRUE(b.internal.write("/_main.id", kIdentity));
  });
}

TEST(Nrf52Storage, ErasingOnlyTheIdentityLeavesTheLogRightAboutBoth) {
  fillStorage();
  blankPage(kPageA);
  blankPage(kPageB);
  Board b;
  run([&] {
    b.start();
    offband::allowStorageErase();
    EXPECT_TRUE(b.internal.format());
    EXPECT_FALSE(b.internal.write("/_main.id", pattern('t', 96)));
    flash_nrf5x_flush();
  });
  logged.clear();
  offband::storageLogTick(3000000);
  EXPECT_NE(std::string::npos, logged.find("contacts and channels are unreadable and left as found")) << logged;
  EXPECT_EQ(std::string::npos, logged.find("identity and settings are")) << logged;
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
