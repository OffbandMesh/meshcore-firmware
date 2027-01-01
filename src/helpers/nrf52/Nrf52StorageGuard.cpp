// #2949: storage that holds data but won't mount is never erased on its own.
//
// InternalFS.begin(), ExtraFS.begin() and QSPIFlash.begin() all erase and reformat when a
// mount fails, which turned one damaged block into a lost identity (#2063). Every one of
// them mounts and formats through LittleFS, so the rule sits there: platformio.ini
// redirects these LittleFS calls here with the linker's --wrap option, which covers every
// nRF52 role and the Bluetooth library's own InternalFS.begin().
//
// A filesystem that didn't mount has freed its buffers, and LittleFS doesn't check, so
// the calls that would touch them are refused here too.
#if defined(NRF52_PLATFORM)

#include "Nrf52StorageGuard.h"
#include "Nrf52FlashDriver.h"
#include "../StorageState.h"
#include "../../MeshLog.h"

#ifndef OFFBAND_IDENTITY_LFS  // the PC-side test names its own
#include <InternalFileSystem.h>
#define OFFBAND_IDENTITY_LFS (InternalFS._getFS())
#endif

namespace {

struct Slot {
  const lfs_t* fs;
  bool mounted;
  bool unreadable;
  bool erased;  // unreadable, then erased on purpose; stays unusable until a restart
};

Slot _slots[4];  // a board has at most InternalFS and one more
int _next_slot = 0;
bool _erase_allowed = false;

Slot* find(const lfs_t* fs) {
  for (Slot& s : _slots) {
    if (s.fs == fs) return &s;
  }
  return nullptr;
}

Slot& slotFor(const lfs_t* fs) {
  if (Slot* s = find(fs)) return *s;
  Slot& s = _slots[_next_slot];
  _next_slot = (_next_slot + 1) % 4;
  s = {fs, false, false, false};
  return s;
}

bool usable(const lfs_t* fs) {
  const Slot* s = find(fs);
  return s != nullptr && s->mounted;
}

// With a temporary identity nothing is saved anywhere, so contacts and channels that are
// still good stay as the real identity left them.
bool writable(const lfs_t* fs) { return usable(fs) && !offband::identityStorageUnreadable(); }

// True once everything that was unreadable has been erased.
bool waitingForRestart() {
  bool any = false;
  for (const Slot& s : _slots) {
    if (s.unreadable && !s.erased) return false;
    any |= s.unreadable;
  }
  return any;
}

bool isBlank(const lfs_config* cfg) {
  uint8_t buf[256];
  if (cfg->read_size > sizeof(buf)) return false;
  for (lfs_block_t block = 0; block < cfg->block_count; block++) {
    for (lfs_off_t off = 0; off < cfg->block_size; off += cfg->read_size) {
      if (cfg->read(cfg, block, off, buf, cfg->read_size) != 0) return false;
      for (lfs_size_t i = 0; i < cfg->read_size; i++) {
        if (buf[i] != 0xFF) return false;
      }
    }
  }
  return true;
}

}  // namespace

namespace offband {

bool storageUnreadable() {
  for (const Slot& s : _slots) {
    if (s.unreadable) return true;
  }
  return false;
}

bool identityStorageUnreadable() {
  const Slot* s = find(OFFBAND_IDENTITY_LFS);
  return s != nullptr && s->unreadable;
}

void allowStorageErase() { _erase_allowed = true; }
bool storageEraseAllowed() { return _erase_allowed; }

// From every role's main loop. The Bluetooth library's saves have nobody to answer to, so
// this is the only place a failed one shows.
void storageLogTick(uint32_t now_ms) {
  static uint32_t logged_failures = 0;
  static uint32_t failure_logged_at = 0;
  static uint32_t unreadable_logged_at = 0;
  static bool unreadable_logged = false;

  const Nrf52FlashFaults faults = nrf52FlashFaults();
  const uint32_t failures = faults.failed_flushes + faults.refused_writes;
  if (failures != logged_failures &&
      (logged_failures == 0 || now_ms - failure_logged_at >= 10000)) {
    mesh_console_line(MLOG_ERROR,
                      "[storage] ERROR: flash write failed: %lu failed, %lu refused since boot%s\n",
                      (unsigned long)faults.failed_flushes, (unsigned long)faults.refused_writes,
                      faults.page_waiting ? "; data is waiting for a retry" : "");
    logged_failures = failures;
    failure_logged_at = now_ms;
  }

  // Repeated, because a console opened after boot would miss a single line.
  if (storageUnreadable() && (!unreadable_logged || now_ms - unreadable_logged_at >= 60000)) {
    if (waitingForRestart()) {
      mesh_console_line(MLOG_ERROR,
                        "[storage] unreadable storage was erased; restart to start over, changes are not saved until then\n");
    } else {
      const Slot* id = find(OFFBAND_IDENTITY_LFS);
      const bool identity = id != nullptr && id->unreadable && !id->erased;
      mesh_console_line(MLOG_ERROR, "[storage] ERROR: %s unreadable and left as found; %s not saved\n",
                        identity ? "identity and settings are" : "contacts and channels are",
                        identity ? "running on a temporary identity, changes are" : "changes to them are");
    }
    unreadable_logged = true;
    unreadable_logged_at = now_ms;
  }
}

}  // namespace offband

extern "C" {

int __wrap_lfs_mount(lfs_t* lfs, const struct lfs_config* cfg) {
  const int err = __real_lfs_mount(lfs, cfg);
  Slot& s = slotFor(lfs);
  s.mounted = (err == 0);
  s.unreadable = (err != 0) && !isBlank(cfg);
  s.erased = false;
  return err;
}

int __wrap_lfs_unmount(lfs_t* lfs) {
  slotFor(lfs).mounted = false;
  return __real_lfs_unmount(lfs);
}

// After erasing unreadable storage the board keeps refusing to save until it restarts, or
// the temporary identity and name would be written as if they were the user's.
int __wrap_lfs_format(lfs_t* lfs, const struct lfs_config* cfg) {
  Slot& s = slotFor(lfs);
  if (s.unreadable && !_erase_allowed) return LFS_ERR_CORRUPT;
  s.mounted = false;
  const int err = __real_lfs_format(lfs, cfg);
  s.erased = s.unreadable && err == 0;
  return err;
}

int __wrap_lfs_stat(lfs_t* lfs, const char* path, struct lfs_info* info) {
  return usable(lfs) ? __real_lfs_stat(lfs, path, info) : LFS_ERR_IO;
}

int __wrap_lfs_dir_open(lfs_t* lfs, lfs_dir_t* dir, const char* path) {
  return usable(lfs) ? __real_lfs_dir_open(lfs, dir, path) : LFS_ERR_IO;
}

int __wrap_lfs_traverse(lfs_t* lfs, int (*cb)(void*, lfs_block_t), void* data) {
  return usable(lfs) ? __real_lfs_traverse(lfs, cb, data) : LFS_ERR_IO;
}

int __wrap_lfs_file_open(lfs_t* lfs, lfs_file_t* file, const char* path, int flags) {
  const bool ok = (flags & LFS_O_WRONLY) ? writable(lfs) : usable(lfs);  // set in RDWR too
  return ok ? __real_lfs_file_open(lfs, file, path, flags) : LFS_ERR_IO;
}

int __wrap_lfs_mkdir(lfs_t* lfs, const char* path) {
  return writable(lfs) ? __real_lfs_mkdir(lfs, path) : LFS_ERR_IO;
}

int __wrap_lfs_remove(lfs_t* lfs, const char* path) {
  return writable(lfs) ? __real_lfs_remove(lfs, path) : LFS_ERR_IO;
}

int __wrap_lfs_rename(lfs_t* lfs, const char* from, const char* to) {
  return writable(lfs) ? __real_lfs_rename(lfs, from, to) : LFS_ERR_IO;
}

}  // extern "C"

#endif
