// WifiEventLog -- one log line per station Wi-Fi event, so every join, leave and
// address change is on the record with its reason and timing (#2232).
//
// Why it exists: R2-SAW crashed twice inside a station session that lasted under
// a second. The router logged the leave as reason 8 ("sending station is
// leaving"), so the station itself left, but nothing on the device said so, or
// what had just called into Wi-Fi. This line closes that gap. It is on in every
// build that carries the Wi-Fi telemetry transport or a GUI board's Wi-Fi
// (#1981), not an opt-in. WifiStationLog.cpp is the ESP32 side both use.
//
// The events arrive on the Arduino WiFi event task, which has little stack. So
// that task formats nothing (#2377): it applies the event to the track and
// queues a fixed record holding a snapshot of it. loopTask drains the queue in
// wifiStationLogDrain(), formats each record and sends it through MeshLog,
// so the line reaches the capture ring and caplog forward as well as the
// console. The snapshot is taken at the event, so a begin() or end() that runs
// on loopTask before the drain cannot change the line's timings.
//
// Pure: no Arduino, host-tested in test/test_wifi_event_log.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

#include "../FixedEventQueue.h"                 // #2377: shared with BrokerEventLog
#include "../wifi_observer/WifiDisconnectReason.h"  // #2377: the one reason table

namespace offband {

enum class WifiEv : uint8_t { StaStart, StaConnected, GotIp, LostIp, Disconnected, StaStop };

inline const char* wifiEvName(WifiEv e) {
    switch (e) {
        case WifiEv::StaStart:     return "sta_start";
        case WifiEv::StaConnected: return "assoc";
        case WifiEv::GotIp:        return "got_ip";
        case WifiEv::LostIp:       return "lost_ip";
        case WifiEv::Disconnected: return "disconnected";
        case WifiEv::StaStop:      return "sta_stop";
    }
    return "?";
}

// A session shorter than this from association to disconnect is counted as
// short. The router showed two populations, 0-1 s and 5-7 s.
constexpr uint32_t kShortSessionMs = 2000;

// Timestamps (ms since boot) of the last of each step. 0 = not yet.
struct WifiEventTrack {
    uint32_t begin_ms = 0;  // last WiFi.begin() call by the transport
    uint32_t end_ms   = 0;  // last end() call by the transport
    uint32_t assoc_ms = 0;  // last association
    uint32_t ip_ms    = 0;  // last address
    uint32_t joins    = 0;  // associations since boot
    uint32_t short_sessions = 0;  // disconnects within kShortSessionMs of association
};

// Update the track for an event. Call before formatting.
inline void wifiEventApply(WifiEventTrack& t, WifiEv ev, uint32_t now) {
    switch (ev) {
        case WifiEv::StaConnected: t.assoc_ms = now; t.joins++; break;
        case WifiEv::GotIp:        t.ip_ms = now; break;
        case WifiEv::Disconnected:
            if (t.assoc_ms != 0 && now - t.assoc_ms < kShortSessionMs) t.short_sessions++;
            break;
        default: break;
    }
}

// Appends " <key>=<ms>ms", or " <key>=none" when the step never happened.
inline int wifiAppendSince(char* buf, size_t n, const char* key, uint32_t now, uint32_t at) {
    if (at == 0) return snprintf(buf, n, " %s=none", key);
    return snprintf(buf, n, " %s=%lums", key, (unsigned long)(now - at));
}

// Formats the line, without a trailing newline. reason is used only for
// Disconnected. Returns the length snprintf would have written.
inline int formatWifiEvent(char* buf, size_t n, WifiEv ev, uint32_t now,
                           const WifiEventTrack& t, uint8_t reason, int rssi) {
    if (buf == nullptr || n == 0) return 0;
    int len = snprintf(buf, n, "[WIFI] %s", wifiEvName(ev));
    // Once the buffer is full, keep counting the wanted length but write
    // nothing, and never form a pointer past the buffer.
    auto room = [&]() -> size_t { return (len >= 0 && (size_t)len < n) ? n - (size_t)len : 0; };
    auto at   = [&]() -> char*  { return room() ? buf + len : buf + n - 1; };
    auto add  = [&](int w) { if (w > 0) len += w; };
    if (ev == WifiEv::Disconnected) {
        const char* nm = wifiDisconnectReasonName(reason);
        if (nm != nullptr) add(snprintf(at(), room(), " reason=%u(%s)", (unsigned)reason, nm));
        else               add(snprintf(at(), room(), " reason=%u", (unsigned)reason));
    }
    if (ev == WifiEv::StaConnected) add(snprintf(at(), room(), " rssi=%d", rssi));
    add(wifiAppendSince(at(), room(), "since_begin", now, t.begin_ms));
    add(wifiAppendSince(at(), room(), "since_end", now, t.end_ms));
    if (ev == WifiEv::Disconnected || ev == WifiEv::GotIp || ev == WifiEv::LostIp) {
        add(wifiAppendSince(at(), room(), "since_assoc", now, t.assoc_ms));
    }
    if (ev == WifiEv::Disconnected) {
        add(wifiAppendSince(at(), room(), "since_ip", now, t.ip_ms));
    }
    add(snprintf(at(), room(), " joins=%lu short=%lu",
                 (unsigned long)t.joins, (unsigned long)t.short_sessions));
    return len;
}

// One queued station event: everything the line needs, captured on the event
// task. No pointers, no strings.
struct WifiEventRecord {
    uint32_t       at_ms  = 0;
    WifiEventTrack track;          // after this event was applied
    WifiEv         ev     = WifiEv::StaStart;
    uint8_t        reason = 0;     // Disconnected only
    int8_t         rssi   = 0;     // StaConnected only, dBm
};

// Applies the event to the live track and returns the record to queue.
inline WifiEventRecord wifiEventCapture(WifiEventTrack& t, WifiEv ev, uint32_t now,
                                        uint8_t reason, int rssi) {
    wifiEventApply(t, ev, now);
    WifiEventRecord r;
    r.at_ms  = now;
    r.track  = t;
    r.ev     = ev;
    r.reason = reason;
    r.rssi   = static_cast<int8_t>(rssi < -128 ? -128 : (rssi > 127 ? 127 : rssi));
    return r;
}

inline int formatWifiEventRecord(char* buf, size_t n, const WifiEventRecord& r) {
    return formatWifiEvent(buf, n, r.ev, r.at_ms, r.track, r.reason, r.rssi);
}

// mesh_log_line() stamps each line with the drain time, so the line carries no
// timestamp of its own. A record drained later than this after its event gets
// "(queued <ms>ms)" appended instead, so the event's own time can be recovered:
// the broker log's rule (MqttBrokerPool.cpp, kBrokerEventLagReportMs).
constexpr uint32_t kWifiEventLagReportMs = 50;

// The queueing delay to report for a record, or 0 to report none. Signed: the
// event task on the other core can stamp a record after the drain sampled now,
// which reads as a small negative lag, not a ~49-day unsigned wrap.
inline uint32_t wifiEventQueuedMs(uint32_t now, uint32_t at_ms) {
    const int32_t lag = static_cast<int32_t>(now - at_ms);
    return lag > static_cast<int32_t>(kWifiEventLagReportMs) ? static_cast<uint32_t>(lag) : 0;
}

// The refusal a record reports for a join begun at `begin_ms`, or 0 (#2117). Not one: a
// leave the station itself asked for (reason 8), or an event from before that join, still
// queued when the join began.
constexpr uint8_t kWifiReasonAssocLeave = 8;
inline uint8_t wifiRefusalOf(const WifiEventRecord& r, uint32_t begin_ms) {
    if (r.ev != WifiEv::Disconnected || r.reason == kWifiReasonAssocLeave) return 0;
    if (static_cast<int32_t>(r.at_ms - begin_ms) < 0) return 0;
    return r.reason != 0 ? r.reason : 1;   // 1: unspecified, as the framework maps it
}

// Whether the access point has let go of the station, after this record (#1891). WiFi.status()
// alone isn't enough: for reason 2 (AUTH_EXPIRE) the framework leaves it at connected until
// the address expires, two minutes later. An event from before this join changes nothing.
inline bool wifiStationDownAfter(bool down, const WifiEventRecord& r, uint32_t begin_ms) {
    if (wifiRefusalOf(r, begin_ms) != 0) return true;
    if (r.ev == WifiEv::StaConnected && static_cast<int32_t>(r.at_ms - begin_ms) >= 0) return false;
    return down;
}

// A join, an address, a leave and a stop per burst, plus the start: five a
// session. 16 holds three back-to-back sessions between two loop passes.
constexpr size_t kWifiEventQueueDepth = 16;

using WifiEventQueue = FixedEventQueue<WifiEventRecord, kWifiEventQueueDepth>;

// The single process-wide queue. The WiFi event task pushes; wifiStationLogDrain()
// empties it on loopTask.
inline WifiEventQueue& wifiEventQueue() {
    static WifiEventQueue q;
    return q;
}

}  // namespace offband
