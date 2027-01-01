#include "WifiStationLog.h"

#if defined(ESP32) && (defined(ENABLE_WIFI_TELEMETRY) || defined(OFFBAND_WIFI_LINK))

#include <Arduino.h>
#include <WiFi.h>

#include "MeshLog.h"
#include "WifiEventLog.h"

// #2232: one line per station Wi-Fi event, with its reason and timing, always on.
// #2377: the Arduino WiFi event task only records the event; wifiStationLogDrain()
// formats it on loopTask and sends it through MeshLog, so it reaches the capture ring
// and caplog forward, not only the console. The track's counters are written only on
// the event task; begin_ms/end_ms are written on loopTask and copied into the record on
// the event task, at worst one call stale, which is harmless for a diagnostic.

namespace offband {

namespace {

WifiEventTrack s_wtrack;
uint8_t s_refusal = 0;   // loopTask only
bool s_down = false;     // loopTask only

void wifiEventLine(WifiEv ev, uint8_t reason, int rssi) {
    wifiEventQueue().push(wifiEventCapture(s_wtrack, ev, millis(), reason, rssi));
}

void onWifiEvent(arduino_event_id_t id, arduino_event_info_t info) {
    switch (id) {
        case ARDUINO_EVENT_WIFI_STA_START:     wifiEventLine(WifiEv::StaStart, 0, 0); break;
        case ARDUINO_EVENT_WIFI_STA_CONNECTED: wifiEventLine(WifiEv::StaConnected, 0, WiFi.RSSI()); break;
        case ARDUINO_EVENT_WIFI_STA_GOT_IP:    wifiEventLine(WifiEv::GotIp, 0, 0); break;
        case ARDUINO_EVENT_WIFI_STA_LOST_IP:   wifiEventLine(WifiEv::LostIp, 0, 0); break;
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
            wifiEventLine(WifiEv::Disconnected, (uint8_t)info.wifi_sta_disconnected.reason, 0);
            break;
        case ARDUINO_EVENT_WIFI_STA_STOP:      wifiEventLine(WifiEv::StaStop, 0, 0); break;
        default: break;
    }
}

}  // namespace

void wifiStationLogJoining() {
    static bool events_registered = false;
    if (!events_registered) {
        WiFi.onEvent(onWifiEvent);
        events_registered = true;
    }
    s_wtrack.begin_ms = millis();
    s_refusal = 0;
    s_down = false;
}

uint8_t wifiStationLastRefusal() { return s_refusal; }

bool wifiStationDown() { return s_down; }

void wifiStationLogLeaving() {
    s_wtrack.end_ms = millis();
}

// Bounded to one queue's worth per pass, so a burst of events can never hold loopTask.
void wifiStationLogDrain() {
    auto& q = wifiEventQueue();
    WifiEventRecord r;
    char line[200];
    const uint32_t now = millis();
    for (size_t i = 0; i < kWifiEventQueueDepth && q.pop(r); ++i) {
        if (const uint8_t why = wifiRefusalOf(r, s_wtrack.begin_ms)) s_refusal = why;
        s_down = wifiStationDownAfter(s_down, r, s_wtrack.begin_ms);
        if (formatWifiEventRecord(line, sizeof(line), r) <= 0) continue;
        const uint8_t level = (r.ev == WifiEv::Disconnected || r.ev == WifiEv::LostIp)
                                  ? MLOG_ERROR : MLOG_DEBUG;
        // mesh_log_line() adds the [millis] stamp; no second one here.
        const uint32_t queued = wifiEventQueuedMs(now, r.at_ms);
        if (queued != 0) {
            mesh_log_print(level, "%s (queued %lums)\n", line, (unsigned long)queued);
        } else {
            mesh_log_print(level, "%s\n", line);
        }
    }
    const uint32_t dropped = q.takeDropped();
    if (dropped != 0) {
        mesh_log_print(MLOG_ERROR, "[WIFI] event queue full -- %lu events dropped\n",
                       (unsigned long)dropped);
    }
}

}  // namespace offband

#endif
