#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// The battery voltage as every Offband screen draws it (#2673): volts with two decimals, a
// space, then "V". For example "4.02 V". Screens only: logs, CLI replies and telemetry stay
// in millivolts. Header-only and Arduino-free, so the native tests compile it as it ships.
namespace offband {

// Holds the widest reading, "4294967.30 V", and its terminator, with room to spare.
constexpr size_t kVoltsTextLen = 16;

// The largest float formatVoltsF() reads as a voltage. A float holds every whole number up
// to 2^24 exactly, so up to 167,772.16 V it still resolves hundredths of a volt; past that it
// cannot, and the value is drawn as not-a-voltage. LPP voltages top out at 655.35 V.
constexpr float kMaxFloatVolts = 167772.0f;

namespace detail {
inline size_t voltsWritten(int k, char* out, size_t n) {
  if (k < 0) {
    out[0] = '\0';
    return 0;
  }
  return (size_t)k < n ? (size_t)k : n - 1;
}

// `cv` hundredths of a volt as "N.NN V". The caller has checked `out` and `n`.
inline size_t formatCentivolts(uint32_t cv, char* out, size_t n) {
  return voltsWritten(
      snprintf(out, n, "%lu.%02lu V", (unsigned long)(cv / 100), (unsigned long)(cv % 100)), out, n);
}
}  // namespace detail

// `mv` as volts, rounded half up to the nearest 10 mV: 4024 is "4.02 V", 4025 is "4.03 V".
// It rounds in integers, so 3935 mV is "3.94 V" on every screen. A float `%.2f` of 3.935f
// gives "3.93". There is no overflow, even at UINT32_MAX.
// Fits the text to `n` and always terminates it. A null or empty buffer is left alone.
// Returns the length written.
inline size_t formatVolts(uint32_t mv, char* out, size_t n) {
  if (out == nullptr || n == 0) return 0;
  return detail::formatCentivolts(mv / 10 + (mv % 10 >= 5 ? 1 : 0), out, n);
}

// For LPP sensor rows, which arrive as float volts. It rounds once, straight to hundredths:
// rounding to millivolts first would round twice, and 0.0049 V would come out "0.01 V".
// Single-precision only, so an FPU that has no double (the nRF52's) pulls in no software
// double. A value that cannot be a voltage (NaN, negative, infinite, or past kMaxFloatVolts)
// draws "-.-- V", never a made-up number. Buffers are handled as in formatVolts().
inline size_t formatVoltsF(float volts, char* out, size_t n) {
  if (out == nullptr || n == 0) return 0;
  if (!(volts >= 0.0f) || volts > kMaxFloatVolts) {   // !(>=) also catches NaN
    return detail::voltsWritten(snprintf(out, n, "-.-- V"), out, n);
  }
  return detail::formatCentivolts((uint32_t)(volts * 100.0f + 0.5f), out, n);
}

}  // namespace offband
