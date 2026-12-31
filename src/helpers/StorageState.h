// #2949: what a role needs to know when its storage holds data that won't mount.
//
// The data is left alone, and nothing is saved until someone erases it on purpose and
// restarts the board. Only the nRF52 build has this rule so far; see
// nrf52/Nrf52StorageGuard.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace offband {

#if defined(NRF52_PLATFORM)
bool storageUnreadable();          // any filesystem, contacts included
bool identityStorageUnreadable();  // the one holding the identity and settings
void allowStorageErase();          // call right before an erase the user asked for
void storageLogTick(uint32_t now_ms);
#else
inline bool storageUnreadable() { return false; }
inline bool identityStorageUnreadable() { return false; }
inline void allowStorageErase() {}
inline void storageLogTick(uint32_t) {}
#endif

// The name is on every role's home screen, in the Bluetooth name and in adverts, so a
// node running on a temporary identity shows the problem in all of them.
inline void nameForUnreadableStorage(char* name, size_t size, const uint8_t* pub_key) {
  if (!identityStorageUnreadable()) return;
  snprintf(name, size, "Storage error %02X%02X", pub_key[0], pub_key[1]);
}

}  // namespace offband
