#pragma once

#include <stdint.h>
#include <stddef.h>

// #1653: the client-repeat policy rule, deliberately free of Arduino/MeshCore
// dependencies so it is unit-testable natively (test/test_client_repeat_policy).
//
// WHY THIS EXISTS AS A SEPARATE, TESTABLE UNIT
// -------------------------------------------
// A companion may be told to forward other nodes' traffic ("Off-Grid Repeat"), and
// enabling that is refused unless the radio sits on one of a small list of
// frequencies. The list and the predicate lived inside companion_radio/MyMesh.cpp,
// where nothing could test them and two separate consumers read the table directly.
//
// #1519 is what that cost: the shipped default frequency moved to 910.525 MHz
// (#1481) and nobody noticed it was not on the list, so a user who left the radio
// alone could not enable a shipped, user-visible feature. A one-line config change
// silently disabled a capability because the relationship between "the default we
// ship" and "the frequencies repeat permits" was asserted nowhere.
//
// Keeping the rule pure is what lets a test pin that relationship instead of a
// comment asking future authors to check it. #1519 is now resolved -- 910.525 is on
// the list below (#1762) -- but the mismatch it describes is the reason this file
// exists, and `scripts/check_repeat_freq_default.py` is what stops it recurring.
//
// NAMING: `FreqRange`, `lower_freq` and `upper_freq` are upstream MeshCore's names
// and are kept verbatim. Offband does not merge from upstream, but it does keep
// nomenclature aligned so cherry-picks and diffs stay clean (CLAUDE.md, #197).

namespace client_repeat {

/// An inclusive frequency range, in kHz. Upstream's shape and field names.
struct FreqRange {
  uint32_t lower_freq, upper_freq;
};

/// The frequencies on which a companion may ENABLE repeat.
///
/// Returns the table and, via `count`, its length. Exposed as a table rather than
/// only a predicate because two consumers need it: the enable-time check below, and
/// `CMD_GET_ALLOWED_REPEAT_FREQ`, which streams the ranges to the client so the app
/// can tell the user which frequencies qualify.
///
/// A build may replace the list with `-D ALLOWED_REPEAT_FREQ_RANGE=...`. No
/// environment in this tree defines it, so every image ships the default three.
///
/// The table is a function-local `static const` rather than a namespace-scope
/// `constexpr` array, which was the obvious alternative and was considered and
/// rejected (Gemini review, #1653). A bare `constexpr` at namespace scope has
/// INTERNAL linkage, so each translation unit including this header would get its
/// own copy and this `inline` function would refer to a different object in each --
/// a technical ODR violation. The clean fix for that is an `inline constexpr`
/// variable, which is C++17 only, and only the three native test envs pin
/// `-std=c++17`; the firmware envs inherit whatever their platform defaults to.
/// The function-local static is correct on C++11 through C++17 alike. Its cost is
/// that a compiler may emit a thread-safe-init guard, which is small and paid once.
inline const FreqRange* allowedRanges(size_t* count) {
  static const FreqRange kRanges[] = {
#ifdef ALLOWED_REPEAT_FREQ_RANGE
    ALLOWED_REPEAT_FREQ_RANGE
#else
    { 433000, 433000 },
    { 869495, 869495 },
    { 910525, 910525 },   // #1762: the shipped US default. Owner decision, resolving #1519
    { 918000, 918000 }
#endif
  };
  if (count) *count = sizeof(kRanges) / sizeof(kRanges[0]);
  return kRanges;
}

/// Whether `freq_khz` permits repeat to be enabled.
///
/// Behaviour is identical to the MyMesh method this replaces, including the
/// inclusive bounds. The loop index is `size_t` rather than the original `int`
/// purely to match the unsigned `sizeof` it is compared against.
inline bool isValidFreq(uint32_t freq_khz) {
  size_t count = 0;
  const FreqRange* ranges = allowedRanges(&count);
  for (size_t i = 0; i < count; i++) {
    if (freq_khz >= ranges[i].lower_freq && freq_khz <= ranges[i].upper_freq) return true;
  }
  return false;
}

/// Convert a stored frequency in MHz to integer kHz, rounding to nearest.
///
/// WHY ROUNDING AND NOT A CAST -- this is measured, not assumed.
///
/// Prefs store frequency as a `float` in MHz (`_prefs.freq`), assigned as
/// `freq_khz / 1000.0`, while this policy works in integer kHz. The round trip is
/// lossy in a value-dependent direction, so a truncating conversion back is wrong
/// for some frequencies and right for others -- the worst kind of bug.
///
/// Measured on this toolchain (float -> double, exact value of the stored float):
///
///   869.495 MHz  ->  869494.995117   truncates to 869494   WRONG, and 869495 IS
///                                                          on the allowed list
///   869.618 MHz  ->  869617.980957   truncates to 869617   WRONG
///   910.525 MHz  ->  910525.024414   truncates to 910525   happens to be right
///
/// So the obvious worked example is misleading: the shipped default survives a cast
/// by luck, because its float lands just above the integer, while an allowed EU
/// frequency lands just below and fails. Whether the multiply is done in float or
/// promoted to double changes which values break, too. Rounding removes the whole
/// class: every kHz value in range is exactly representable, and the round-trip
/// error is ~0.03 kHz, far inside the half-unit rounding window.
///
/// Non-positive input yields 0, which no allowed range contains -- unreadable input
/// must not license repeat.
///
/// The guard is written `!(mhz > 0.0f)` rather than `mhz <= 0.0f` deliberately: every
/// comparison with NaN is false, so `NaN <= 0.0f` would NOT trigger and the cast of a
/// NaN to an unsigned integer is undefined behaviour. Negating the positive test catches
/// NaN, negatives and zero in one expression. (Gemini review, #1653.)
inline uint32_t freqMhzToKhz(float mhz) {
  if (!(mhz > 0.0f)) return 0;
  return (uint32_t)((double)mhz * 1000.0 + 0.5);
}

/// How many hops an ADVERT may have travelled before a relaying companion stops
/// forwarding it. Mirrors the repeater role's `flood_max_advert` default
/// (`examples/simple_repeater/MyMesh.cpp:913`).
///
/// A constant rather than a setting, deliberately. The companion's `RepeatPrefs`
/// carries only `disable_fwd`; the three flood-cap fields upstream commented out are
/// absent, and re-adding one would mean editing a persisted layout that the pending
/// 1.18.0 base update is already changing (+10 fields, three of them behind a build
/// flag, so two on-flash layouts per version). A fixed cap avoids that entirely. If it
/// ever needs to be tunable, that is a deliberate prefs change, not a side effect of
/// this one. (#1654.)
static const uint8_t ADVERT_HOP_CAP = 8;

/// Whether a packet must NOT be forwarded because it is an advert that has already
/// travelled far enough.
///
/// WHY ADVERTS AND ONLY ADVERTS
/// ---------------------------
/// Compared against the repeater role, a relaying companion was missing exactly one
/// limiter that does anything. The repeater applies three flood caps, but two of them
/// are inert at their defaults: `getPathHashCount()` is `path_len & 63`, a six-bit
/// field that cannot exceed 63, so `>= flood_max` at its default of 64 is unreachable.
/// Loop detection is a fourth control and defaults to off on the repeater too. Only
/// `flood_max_advert = 8` ever fires.
///
/// Adverts are the periodic "I exist" broadcasts every node emits, so an uncapped
/// relay multiplies them across the mesh for as long as it is powered. That is the one
/// continuous airtime cost, and it is what this closes.
///
/// `is_advert` is passed in rather than read from a payload-type constant so this
/// header stays free of MeshCore and Arduino headers and remains host-testable. The
/// caller compares against `PAYLOAD_TYPE_ADVERT`, the same expression the repeater
/// writes inline.
///
/// Non-flood traffic is never capped here: a direct-routed packet follows a known path
/// and is not a broadcast. `is_route_flood` covers plain and transport flood alike,
/// matching the repeater's own guard.
inline bool advertHopCapReached(bool is_route_flood, bool is_advert, uint8_t path_hash_count) {
  if (!is_route_flood) return false;
  if (!is_advert) return false;
  return path_hash_count >= ADVERT_HOP_CAP;
}

/// Whether a persisted repeat flag must be cleared because the frequency it was granted
/// on is no longer allowed.
///
/// WHY AN ENABLED FLAG CAN OUTLIVE ITS PERMISSION
/// ----------------------------------------------
/// The frequency is validated when repeat is SET (`cmdSetRadio`) and never when a packet
/// is forwarded, and BOTH the flag and the frequency are persisted. So a node enabled on
/// an allowed frequency keeps relaying across a reboot, and across a firmware update that
/// narrowed the allowed list -- the permission is checked once, at the moment of granting,
/// and never again. Nothing re-asks the question.
///
/// Checking this at load, rather than per packet, is the cheap place: a firmware update
/// always reboots, which is exactly the event that can invalidate the grant. It costs
/// nothing per packet and is self-healing.
///
/// `stored_mhz` is the prefs value in MHz, so it goes through the rounding conversion
/// above rather than a cast -- see `freqMhzToKhz` for why that distinction has teeth
/// here. An unreadable frequency converts to 0, which is on no allowed range, so it
/// clears the flag: a frequency we cannot confirm must not keep repeat alive.
inline bool shouldClearStaleRepeat(bool repeat_enabled, float stored_mhz) {
  if (!repeat_enabled) return false;
  return !isValidFreq(freqMhzToKhz(stored_mhz));
}

}  // namespace client_repeat
