#pragma once
// #2435: replies for the `ota end` and `ota status` CLI verbs. Pure and
// Arduino-free so native tests cover them (test_ota_cli).
//
// These verbs exist on every CommonCLI build, not only Wi-Fi telemetry ones:
// `start ota` opens an open Wi-Fi network with an upload page, and the one way to
// shut it short of a reboot is `ota end`. scripts/check_ota_cli_placement.py keeps
// them out of any #if on ENABLE_WIFI_TELEMETRY.

#include <stddef.h>
#include <stdio.h>

namespace offband {

// `ota end`. was_running is what getOTAStatus() said before stopOTAUpdate(), so
// the reply says whether anything was actually stopped.
inline void otaEndReply(char* out, size_t cap, bool was_running) {
  if (out == nullptr || cap == 0) return;
  snprintf(out, cap, "%s", was_running ? "ok - OTA stopped" : "ok - OTA was not running");
}

// `ota status`. board_text is what getOTAStatus() wrote. The base MainBoard
// writes nothing: a board with no OTA must say so, not send an empty reply.
inline void otaStatusReply(char* out, size_t cap, const char* board_text) {
  if (out == nullptr || cap == 0) return;
  if (board_text == nullptr || board_text[0] == 0) {
    snprintf(out, cap, "%s", "OTA not available on this build");
  } else if (board_text != out) {
    snprintf(out, cap, "%s", board_text);
  }
}

}  // namespace offband
