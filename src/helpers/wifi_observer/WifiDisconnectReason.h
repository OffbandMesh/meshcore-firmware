#pragma once

// The one table of station Wi-Fi disconnect reasons (#696, #2377).
//
// 802.11 reason codes (1-23) and the ESP-IDF station codes (200-205). A name
// only for codes we can state exactly; anything else returns nullptr and the
// caller prints the raw number alone, never a wrong label.
//
// Used by WifiBootstrap::disconnectReasonName() on the observer and by the
// telemetry transport's [WIFI] event line. Keep it the only copy: two tables
// had already drifted to different code lists before they were merged here.
//
// Pure: no Arduino. Host-tested in test/test_wifi_event_log and
// test/test_wifi_clear.

#include <stdint.h>

namespace offband {

inline const char* wifiDisconnectReasonName(uint8_t reason) {
    switch (reason) {
        case 1:   return "UNSPECIFIED";
        case 2:   return "AUTH_EXPIRE";
        case 3:   return "AUTH_LEAVE";
        case 4:   return "ASSOC_EXPIRE";
        case 5:   return "ASSOC_TOOMANY";
        case 6:   return "NOT_AUTHED";
        case 7:   return "NOT_ASSOCED";
        case 8:   return "ASSOC_LEAVE";               // the station left on its own
        case 15:  return "4WAY_HANDSHAKE_TIMEOUT";    // PSK rejected by the AP
        case 16:  return "GROUP_KEY_UPDATE_TIMEOUT";
        case 23:  return "802_1X_AUTH_FAILED";
        case 200: return "BEACON_TIMEOUT";
        case 201: return "NO_AP_FOUND";               // SSID never matched a scan
                                                      // result meeting the auth
                                                      // threshold
        case 202: return "AUTH_FAIL";
        case 203: return "ASSOC_FAIL";
        case 204: return "HANDSHAKE_TIMEOUT";
        case 205: return "CONNECTION_FAIL";
        default:  return nullptr;
    }
}

}  // namespace offband
