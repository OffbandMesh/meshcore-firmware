#pragma once

// The Hynitron cst66xx touch controller's info block (#2108): the T-Deck Pro
// V1.1's CST3530, at I2C 0x1A. The family (36xx, 35xx, 66xx, 68xx, 148E) has
// 4-byte big-endian register addresses. After the normal-mode writes, 50 bytes
// are read from 0xD0030000. Bytes 2 and 3 are 0xCA when the block is real; the
// chip type is bytes 0-3, little-endian.
//
// The V1.1 also shipped with a CST328, another family with no driver here. The
// probe that told the two apart is in the history at #2108.
//
// The layout is from the register use in LilyGo's V1.1 sources; nothing is taken
// from them (they carry no license). Arduino-free so the native tests cover it.

#include <stddef.h>
#include <stdint.h>

namespace offband {
namespace gui {

struct HynInfo {
  uint32_t chip_type = 0;
  uint32_t fw_ver = 0;
  uint32_t project_id = 0;
  uint16_t res_x = 0, res_y = 0;
};

constexpr uint8_t kHynAddr = 0x1A;
constexpr size_t kCst66xxInfoLen = 50;

namespace detail {
inline uint32_t le32(const uint8_t* b) {
  return uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
}
inline uint16_t le16(const uint8_t* b) { return uint16_t(b[0] | (b[1] << 8)); }
}  // namespace detail

// True when `b` is a real cst66xx info block; fills `out` then.
inline bool parseCst66xxInfo(const uint8_t* b, size_t len, HynInfo* out) {
  if (!b || len < kCst66xxInfoLen || b[2] != 0xCA || b[3] != 0xCA) return false;
  HynInfo i;
  i.chip_type = detail::le32(b + 0);
  i.res_x = detail::le16(b + 28);
  i.res_y = detail::le16(b + 30);
  i.fw_ver = detail::le32(b + 32);
  i.project_id = detail::le32(b + 36);
  if (out) *out = i;
  return true;
}

}  // namespace gui
}  // namespace offband
