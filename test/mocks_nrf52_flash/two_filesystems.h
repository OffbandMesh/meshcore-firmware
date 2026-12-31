// #2946: the companion's two filesystems, on the flash driver under test, using the real
// LittleFS v1. The four callbacks match InternalFileSystem.cpp and CustomLFS.cpp.
//
// Include after flash_sim.h, from the same .cpp.
#pragma once

#include "flash_sim.h"
#include "lfs.h"

#include <string>

extern "C" {
void flash_nrf5x_flush(void);
bool flash_nrf5x_erase(uint32_t addr);
int flash_nrf5x_write(uint32_t dst, void const* src, uint32_t len);
int flash_nrf5x_read(void* dst, uint32_t src, uint32_t len);
}

namespace flashsim {

constexpr uint32_t kBlock = 128;

struct Fs {
  uint32_t base;
  lfs_config cfg;
  lfs_t lfs;

  Fs(uint32_t base_addr, uint32_t size) : base(base_addr) {
    memset(&cfg, 0, sizeof(cfg));
    cfg.context = this;
    cfg.read = [](const lfs_config* c, lfs_block_t b, lfs_off_t off, void* buf, lfs_size_t n) {
      return flash_nrf5x_read(buf, addr(c, b) + off, n) > 0 ? 0 : -1;
    };
    cfg.prog = [](const lfs_config* c, lfs_block_t b, lfs_off_t off, const void* buf, lfs_size_t n) {
      return flash_nrf5x_write(addr(c, b) + off, buf, n) ? 0 : -1;
    };
    cfg.erase = [](const lfs_config* c, lfs_block_t b) {
      uint8_t ff = 0xFF;
      for (uint32_t i = 0; i < kBlock; i++) flash_nrf5x_write(addr(c, b) + i, &ff, 1);
      return 0;
    };
    cfg.sync = [](const lfs_config*) {
      flash_nrf5x_flush();
      return 0;
    };
    cfg.read_size = cfg.prog_size = cfg.block_size = kBlock;
    cfg.block_count = size / kBlock;
    cfg.lookahead = 128;
    memset(&lfs, 0, sizeof(lfs));
  }

  static uint32_t addr(const lfs_config* c, lfs_block_t b) {
    return static_cast<Fs*>(c->context)->base + b * kBlock;
  }

  bool format() { return lfs_format(&lfs, &cfg) == 0; }
  bool mount() { return lfs_mount(&lfs, &cfg) == 0; }

  bool write(const char* path, const std::string& data) {
    lfs_file_t f;
    if (lfs_file_open(&lfs, &f, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC)) return false;
    bool ok = lfs_file_write(&lfs, &f, data.data(), data.size()) == (lfs_ssize_t)data.size();
    return lfs_file_close(&lfs, &f) == 0 && ok;
  }

  bool read(const char* path, std::string& out) {
    lfs_file_t f;
    if (lfs_file_open(&lfs, &f, path, LFS_O_RDONLY)) return false;
    out.assign(lfs_file_size(&lfs, &f), '\0');
    bool ok = lfs_file_read(&lfs, &f, &out[0], out.size()) == (lfs_ssize_t)out.size();
    lfs_file_close(&lfs, &f);
    return ok;
  }
};

inline std::string pattern(char seed, size_t n) {
  std::string s(n, '\0');
  for (size_t i = 0; i < n; i++) s[i] = (char)(seed + i * 7);
  return s;
}

struct Outcome {
  bool contacts_saved = false;   // what the firmware was told
  bool pairing_saved = false;
  bool internal_mounts = false;  // what a restart would find
  bool extra_mounts = false;
  bool identity_intact = false;
  bool contacts_intact = false;
  bool pairing_intact = false;
  bool stuck = false;
  bool internal_first_page_blank = false;  // as found on the GAT562 30S in #2063
  uint32_t bad_address_refusals = 0;
  int main_waits = 0;
  uint32_t page_erases = 0;

  bool healthy() const {
    return contacts_saved && pairing_saved && internal_mounts && extra_mounts &&
           identity_intact && contacts_intact && pairing_intact && !stuck;
  }
};

// Start from two healthy filesystems, save contacts from the main loop, and let a pairing
// key arrive once the main loop has waited `callback_after` times. Then restart: mount
// both again from flash and compare every file. A negative value saves the key from the
// main loop after the contacts, so only one task ever writes.
inline Outcome saveContactsWhilePairing(int callback_after) {
  const std::string identity = pattern('i', 96);
  const std::string old_contacts = pattern('o', 1500);
  const std::string new_contacts = pattern('n', 3000);
  const std::string key = pattern('k', 92);

  Outcome r;
  reset();
  Fs internal(0xED000, 7 * kPage);
  Fs extra(0xD4000, 25 * kPage);
  run([&] {
    internal.format();
    internal.mount();
    internal.write("/_main.id", identity);
    lfs_mkdir(&internal.lfs, "/adafruit");
    lfs_mkdir(&internal.lfs, "/adafruit/bond_prph");
    extra.format();
    extra.mount();
    extra.write("/contacts3", old_contacts);
    flash_nrf5x_flush();
  });

  const uint32_t erases_before = sim().page_erases;
  auto save_key = [&] { r.pairing_saved = internal.write("/adafruit/bond_prph/phone", key); };
  auto save_contacts = [&] { r.contacts_saved = extra.write("/contacts3", new_contacts); };
  if (callback_after < 0) {
    run([&] { save_contacts(); save_key(); });
  } else {
    run(save_contacts, save_key, callback_after);
  }
  r.main_waits = sim().waits[0];
  r.page_erases = sim().page_erases - erases_before;

  Fs internal2(0xED000, 7 * kPage);
  Fs extra2(0xD4000, 25 * kPage);
  run([&] {
    flash_nrf5x_flush();
    std::string got;
    r.internal_mounts = internal2.mount();
    if (r.internal_mounts) {
      r.identity_intact = internal2.read("/_main.id", got) && got == identity;
      r.pairing_intact = internal2.read("/adafruit/bond_prph/phone", got) && got == key;
    }
    r.extra_mounts = extra2.mount();
    if (r.extra_mounts) r.contacts_intact = extra2.read("/contacts3", got) && got == new_contacts;
  });
  r.stuck = sim().stuck;
  r.bad_address_refusals = sim().bad_address_refusals;
  r.internal_first_page_blank = true;
  for (uint32_t i = 0; i < kPage; i++) {
    if (sim().flash[0xED000 - kBase + i] != 0xFF) r.internal_first_page_blank = false;
  }
  return r;
}

}  // namespace flashsim
