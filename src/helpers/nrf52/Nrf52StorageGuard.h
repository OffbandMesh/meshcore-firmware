// #2949: the LittleFS calls that Nrf52StorageGuard.cpp stands in front of.
#pragma once

#ifndef OFFBAND_IDENTITY_LFS
#include <Adafruit_LittleFS.h>  // brings in LittleFS's own lfs.h
#endif

namespace offband {
bool storageEraseAllowed();
}

extern "C" {
int __real_lfs_mount(lfs_t* lfs, const struct lfs_config* cfg);
int __real_lfs_unmount(lfs_t* lfs);
int __real_lfs_format(lfs_t* lfs, const struct lfs_config* cfg);
int __real_lfs_stat(lfs_t* lfs, const char* path, struct lfs_info* info);
int __real_lfs_dir_open(lfs_t* lfs, lfs_dir_t* dir, const char* path);
int __real_lfs_traverse(lfs_t* lfs, int (*cb)(void*, lfs_block_t), void* data);
int __real_lfs_file_open(lfs_t* lfs, lfs_file_t* file, const char* path, int flags);
int __real_lfs_mkdir(lfs_t* lfs, const char* path);
int __real_lfs_remove(lfs_t* lfs, const char* path);
int __real_lfs_rename(lfs_t* lfs, const char* from, const char* to);

int __wrap_lfs_mount(lfs_t* lfs, const struct lfs_config* cfg);
int __wrap_lfs_unmount(lfs_t* lfs);
int __wrap_lfs_format(lfs_t* lfs, const struct lfs_config* cfg);
int __wrap_lfs_stat(lfs_t* lfs, const char* path, struct lfs_info* info);
int __wrap_lfs_dir_open(lfs_t* lfs, lfs_dir_t* dir, const char* path);
int __wrap_lfs_traverse(lfs_t* lfs, int (*cb)(void*, lfs_block_t), void* data);
int __wrap_lfs_file_open(lfs_t* lfs, lfs_file_t* file, const char* path, int flags);
int __wrap_lfs_mkdir(lfs_t* lfs, const char* path);
int __wrap_lfs_remove(lfs_t* lfs, const char* path);
int __wrap_lfs_rename(lfs_t* lfs, const char* from, const char* to);
}
