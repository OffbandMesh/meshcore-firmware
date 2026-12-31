#pragma once

// #2855: the device-level alert output over 0xC5, as frames. Pure and Arduino-free so the
// host suite reaches every reply; MyMesh calls it with its setter. Same shape as
// ConferenceFrames.h. The wire contract is in examples/companion_radio/
// OffbandConfigProtocol.h at OFFBAND_UI_ALERT_GET; the byte values below are mirrored from
// it, and MyMesh.cpp static_asserts each against that registry.
//
//   ALERT_GET  [0xC5][0x26]          -> [0xC5][0x26][value]
//   ALERT_SET  [0xC5][0x27][value]   -> [0xC5][0x27][stored value]  (re-read, not an echo)
//   no setting on this board         -> [0xC5][0x7F][1]  (unsupported)
//   SET with value > 3, or no byte   -> [0xC5][0x7F][5]  (malformed)
//
// value: 0 tune + vibe (default), 1 tune only, 2 vibe only, 3 off (helpers/ui/AlertOutput.h).

#include <stddef.h>
#include <stdint.h>

#include "ui/AlertOutput.h"

namespace offband {

constexpr uint8_t kAlertResp         = 0xC5;   // RESP_CODE_OFFBAND_DEVICE_UI
constexpr uint8_t kAlertGet          = 0x26;   // OFFBAND_UI_ALERT_GET
constexpr uint8_t kAlertSet          = 0x27;   // OFFBAND_UI_ALERT_SET
constexpr uint8_t kAlertErr          = 0x7F;   // OFFBAND_UI_ERR
constexpr uint8_t kAlertErrUnsupp    = 1;      // OFFBAND_UI_ERR_UNSUPPORTED_ACTION
constexpr uint8_t kAlertErrMalformed = 5;      // OFFBAND_UI_ERR_MALFORMED
constexpr size_t kAlertReplyMax      = 3;

constexpr bool isAlertOutputSub(uint8_t sub) { return sub == kAlertGet || sub == kAlertSet; }

// Builds the reply to `cmd` (the whole command frame, cmd[1] an alert sub-code) into `out`,
// which holds kAlertReplyMax. `stored()` reads the setting; `set(value)` validates, persists
// on change, applies, and returns the value as stored. Neither is called when the board has
// no setting, and `set` is never called for a GET or a malformed SET. Returns the length.
template <typename Stored, typename Set>
size_t alertOutputReply(const uint8_t* cmd, size_t len, bool has_setting, Stored stored, Set set,
                        uint8_t* out) {
  out[0] = kAlertResp;
  if (!has_setting) {
    out[1] = kAlertErr;
    out[2] = kAlertErrUnsupp;
    return 3;
  }
  const uint8_t sub = cmd[1];
  if (sub == kAlertGet) {
    out[1] = sub;
    out[2] = stored();
    return 3;
  }
  if (len < 3 || !alertOutputValid(cmd[2])) {
    out[1] = kAlertErr;
    out[2] = kAlertErrMalformed;
    return 3;
  }
  out[1] = sub;
  out[2] = set(cmd[2]);
  return 3;
}

}  // namespace offband
