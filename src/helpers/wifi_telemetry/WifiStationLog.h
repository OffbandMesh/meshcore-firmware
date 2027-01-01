#pragma once

// The ESP32 side of WifiEventLog.h: it listens for the station Wi-Fi events and logs
// each one, with the driver's reason for a disconnect. Shared by the telemetry
// repeater's transport (#2232) and a GUI board's Wi-Fi (#1981), so there is one
// listener and one line format.
//
// All of these are called on loopTask.

#if defined(ESP32) && (defined(ENABLE_WIFI_TELEMETRY) || defined(OFFBAND_WIFI_LINK))

#include <stdint.h>

namespace offband {

// Call before WiFi.mode() for a join. The first call registers the listener, so no
// event of the first join is missed.
void wifiStationLogJoining();

// Call when taking Wi-Fi down, so a leave that we asked for can be told from one we didn't.
void wifiStationLogLeaving();

// Call on every loop pass, with Wi-Fi up or down, so a leave is logged promptly.
void wifiStationLogDrain();

// The driver's reason (WifiDisconnectReason.h) for the last time the network turned this
// station away or dropped it since wifiStationLogJoining(); 0 if it hasn't. A leave we
// asked for isn't one. Filled in by wifiStationLogDrain().
uint8_t wifiStationLastRefusal();

// The network turned this station away or dropped it and hasn't taken it back since (#1891).
// WiFi.status() can go on saying connected for two minutes after some drops.
bool wifiStationDown();

}  // namespace offband

#endif
