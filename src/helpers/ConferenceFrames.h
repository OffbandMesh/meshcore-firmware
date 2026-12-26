#pragma once

// #2642 (Epic Y #2632): the Queen City Con switch over 0xC5, as frames. Pure and
// Arduino-free so the host suite reaches every reply; MyMesh calls it with the UI's
// switch. The wire contract is in examples/companion_radio/OffbandConfigProtocol.h at
// OFFBAND_UI_CONF_GET; the byte values below are mirrored from it, and MyMesh.cpp
// static_asserts each against that registry, as OffbandInfoPlan.h does for its tags.
//
//   CONF_GET  [0xC5][0x24]        -> [0xC5][0x24][on]
//   CONF_SET  [0xC5][0x25][on]    -> [0xC5][0x25][on][joined][already][skipped]
//   no switch                     -> [0xC5][0x7F][1]  (unsupported)
//   SET with on > 1, or no byte   -> [0xC5][0x7F][5]  (malformed)

#include <stddef.h>
#include <stdint.h>

namespace offband {

constexpr uint8_t kConfResp        = 0xC5;   // RESP_CODE_OFFBAND_DEVICE_UI
constexpr uint8_t kConfGet         = 0x24;   // OFFBAND_UI_CONF_GET
constexpr uint8_t kConfSet         = 0x25;   // OFFBAND_UI_CONF_SET
constexpr uint8_t kConfErr         = 0x7F;   // OFFBAND_UI_ERR
constexpr uint8_t kConfErrUnsupp   = 1;      // OFFBAND_UI_ERR_UNSUPPORTED_ACTION
constexpr uint8_t kConfErrMalformed = 5;     // OFFBAND_UI_ERR_MALFORMED
constexpr size_t kConfReplyMax     = 6;

// Whether this sub-code is one of the two this file answers.
constexpr bool isConferenceSub(uint8_t sub) { return sub == kConfGet || sub == kConfSet; }

// Builds the reply to `cmd` (the whole command frame, cmd[1] a conference sub-code) into
// `out`, which holds kConfReplyMax. `stored()` reads the switch; `set(on, &j, &a, &s)`
// writes it, fills the counts and returns the switch as stored. Neither is called when the
// board has no switch, and `set` is never called for a GET or a malformed SET. Returns the
// reply's length.
template <typename Stored, typename Set>
size_t conferenceReply(const uint8_t* cmd, size_t len, bool has_switch, Stored stored, Set set, uint8_t* out) {
  out[0] = kConfResp;
  if (!has_switch) {
    out[1] = kConfErr;
    out[2] = kConfErrUnsupp;
    return 3;
  }
  const uint8_t sub = cmd[1];
  if (sub == kConfGet) {
    out[1] = sub;
    out[2] = stored() ? 1 : 0;
    return 3;
  }
  if (len < 3 || cmd[2] > 1) {
    out[1] = kConfErr;
    out[2] = kConfErrMalformed;
    return 3;
  }
  uint8_t joined = 0, already = 0, skipped = 0;
  const bool now = set(cmd[2] == 1, &joined, &already, &skipped);
  out[1] = sub;
  out[2] = now ? 1 : 0;
  out[3] = joined;
  out[4] = already;
  out[5] = skipped;
  return 6;
}

}  // namespace offband
