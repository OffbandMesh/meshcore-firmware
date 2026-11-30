// src/helpers/wifi_observer/MqttBrokerPool.cpp
//
// Plan 2 v2 Task 8.

#include "MqttBrokerPool.h"
#include "BrokerRotationSelect.h"   // #708: fair TLS promotion

// #727: the ring must be able to hold what publishParsedPacket() writes.
// #726 was this invariant broken silently -- the writer produced a body the
// ring refused, append() returned 0, and nothing counted or logged it. Make it
// a compile error instead of a field report.
static_assert(sizeof(offband::PacketRecord) <= MQTT_RING_MSG_MAX,
              "MQTT_RING_MSG_MAX must be >= sizeof(PacketRecord)");
#include "MqttPayload.h"
#include "BrokerEventLog.h"
#include "PoolLinkGate.h"   // #2232: the worker's link gate
#include <helpers/diagnostics/CrashLog.h>   // #181: crashLogf() -- worker has no user ACK channel
#include <cstring>
#include <cstdio>
#include <cstdlib>

#ifdef ARDUINO
  #include <Arduino.h>
#endif
#if defined(OFFBAND_NEIGHBORS_REPORT) && defined(BOARD_HAS_PSRAM)
  #include <esp_heap_caps.h>   // #1399: the /neighbors build buffer goes in PSRAM
#endif

namespace offband {

#ifndef MQTT_ROTATE_DWELL_MS
  #define MQTT_ROTATE_DWELL_MS 60000U   // #175: how long a TLS slot holds the budget
#endif

// A record drained more than this long after it was captured gets its queueing
// delay appended, so the time the transition actually happened can be recovered
// from the drain-time stamp mesh_log_line() puts on the line.
static constexpr uint32_t kBrokerEventLagReportMs = 50;

static const char* brokerTransportName(BrokerTransport t) {
    switch (t) {
        case BrokerTransport::Tcp: return "tcp";
        case BrokerTransport::Tls: return "tls";
        case BrokerTransport::Wss: return "wss";
    }
    return "?";
}

// How often the worker records the pool's standing and every configured slot's.
static constexpr uint32_t kSlotStatusIntervalMs = 60000;

// brokerEventStateName() names BrokerState values by number.
static_assert(static_cast<uint8_t>(BrokerState::Down) == 0 &&
              static_cast<uint8_t>(BrokerState::Connecting) == 1 &&
              static_cast<uint8_t>(BrokerState::Up) == 2 &&
              static_cast<uint8_t>(BrokerState::Backoff) == 3 &&
              static_cast<uint8_t>(BrokerState::HeldNoClock) == 4 &&
              static_cast<uint8_t>(BrokerState::HeldNoHeap) == 5 &&
              static_cast<uint8_t>(BrokerState::HeldBudget) == 6 &&
              static_cast<uint8_t>(BrokerState::Failed) == 7,
              "brokerEventStateName() must be updated with BrokerState");

static uint32_t freeHeapBytes() {
#if defined(ARDUINO)
    return ESP.getFreeHeap();
#else
    return 0;
#endif
}

// ---------------------------------------------------------------------------
// begin
// ---------------------------------------------------------------------------
#ifdef ARDUINO
void MqttBrokerPool::begin(const mesh::LocalIdentity& identity,
                           const char* device_id,
                           const char* node_name,
                           const char* client_version,
                           const char* firmware_version,
                           const char* model) {
    identity_         = &identity;
    device_id_        = device_id        != nullptr ? device_id        : "";
    // Append the Offband tell (radar emoji U+1F4E1 = UTF-8 F0 9F 93 A1) to the
    // observer's display name in every MQTT payload's `origin`, so feeds/maps show
    // "<name> [radar]" for Offband observers. Falls back to device_id when there is
    // no node_name, so it is never a bare emoji. node_name_ is the only OWNED cached
    // string (the rest borrow the caller's lifetime). The TOPIC uses device_id, not
    // this, so the emoji never reaches a topic.
    {
        const char* nm_base = (node_name != nullptr && node_name[0] != '\0') ? node_name
                            : (device_id != nullptr ? device_id : "");
        // Bound the base name with %.*s so the trailing " " + 4-byte emoji + NUL
        // (6 bytes) always fit whole -- the emoji is never split mid-UTF-8 even on a
        // pathologically long name (>58 chars). escapeJsonString passes the bytes >=0x20.
        snprintf(node_name_, sizeof(node_name_), "%.*s \xF0\x9F\x93\xA1",
                 (int)(sizeof(node_name_) - 6), nm_base);
    }
    client_version_   = client_version   != nullptr ? client_version   : "";
    firmware_version_ = firmware_version != nullptr ? firmware_version : "";
    model_            = model            != nullptr ? model            : "";

    // Seed defaults (idempotent -- no-op if slots already populated).
    populateDefaultBrokers();
    // #182: one-time reclaim of an upgraded observer's NVS to the per-key/no-blank
    // format, BEFORE any slot is read or a worker runs -- so the space is freed at
    // boot and the user never sees the interactive first-write error. Gated to run
    // once; idempotent on already-migrated/fresh devices.
    migrateBrokerStorage();

    // Read global iata + status interval from NVS.
    if (!readGlobalIata(global_iata_, sizeof(global_iata_))) {
        global_iata_[0] = '\0';
    }
    status_interval_sec_ = readStatusIntervalSec();
    status_interval_check_ms_ = 30000;  // re-read NVS every 30s in case CLI changed it

    // Create per-broker client locks + clear reconcile flags BEFORE the
    // worker task starts -- runs single-threaded on loopTask here (#53).
    for (uint8_t slot = 0; slot < OFFBAND_MAX_BROKERS; ++slot) {
        brokers_[slot].initLock();
        reconciling_[slot] = false;
    }

    // Initialize each configured slot. begin() stores config always and
    // creates a live client ONLY if the slot is enabled (#53); disabled or
    // url-empty slots stay client-less.
    //
    // #534: TLS/wss slots additionally pass the pool's ALLOCATION admission.
    // The metric is clients already ALLOCATED (tlsClientsAllocated()), not
    // connections live -- at boot nothing is Up/Connecting yet, so a live-based
    // check would admit every slot and allocate a client for each, which is the
    // deadlock this fixes. Surplus TLS slots stay configured-but-client-less and
    // are promoted later by the re-drive's reconcileSlot() path.
    for (uint8_t slot = 0; slot < OFFBAND_MAX_BROKERS; ++slot) {
        BrokerConfig cfg;
        if (!readBrokerConfig(slot, cfg)) continue;
        if (cfg.url[0] == '\0') continue;  // skip unused slots
        brokers_[slot].begin(slot, cfg, identity,
                             tlsClientsAllocated() < OFFBAND_MAX_LIVE_TLS);
    }

#if defined(ARDUINO) && defined(ESP_PLATFORM)
    // Start the lifecycle worker. It owns ALL blocking esp_mqtt ops --
    // create/destroy AND the connect/retry loop -- so loopTask never stalls
    // on MQTT for any reason (#53). Created once; lives for
    // the device's life (pool.begin() is one-shot, guarded upstream).
    worker_run_  = true;
    reconcile_q_ = xQueueCreate(OFFBAND_MAX_BROKERS * 2, sizeof(uint8_t));
    if (reconcile_q_ != nullptr) {
        // #848 Facet B: 10240 (was 6144). esp_mqtt_client_stop+destroy on a client
        // that is MID-CONNECT-FAILURE takes a deeper esp-tls/transport teardown than
        // a clean rotated-out client -- measured worker stack high-water fell to 340
        // bytes free of 6144 during a terminal-Failed reap and intermittently
        // overflowed (canary fired on the adjacent IDLE0 -> panic). +4 KB gives
        // ~4.4 KB worst-case headroom for that teardown.
        xTaskCreatePinnedToCore(&MqttBrokerPool::workerTrampoline, "mqtt_worker",
                                10240, this, 5, &worker_task_, tskNO_AFFINITY);
    }
#endif
}
#endif

// ---------------------------------------------------------------------------
// shutdown
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// pauseAll (#2232)
// ---------------------------------------------------------------------------
void MqttBrokerPool::pauseAll(void (*between)()) {
    for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
        if (!reconciling_[s] && brokers_[s].isConfigured()) {
            brokers_[s].pauseClient();
            // Each stop can block up to OFFBAND_MQTT_NETWORK_TIMEOUT_MS on a
            // client caught mid-connect. Let the caller feed its watchdog
            // between stops, so the bound is per slot, not the sum of slots.
            if (between != nullptr) between();
        }
    }
}

void MqttBrokerPool::shutdown() {
#if defined(ARDUINO) && defined(ESP_PLATFORM)
    // Stop the worker first so it is not mid-reconcile during teardown.
    // (Defensive: pool.begin() is one-shot and nothing calls pool.shutdown()
    // at runtime, but keep it correct.)
    worker_run_ = false;
    if (reconcile_q_ != nullptr) {
        uint8_t sentinel = 0xFF;
        xQueueSend(reconcile_q_, &sentinel, 0);  // wake worker so it can exit
    }
#endif
    for (uint8_t slot = 0; slot < OFFBAND_MAX_BROKERS; ++slot) {
        brokers_[slot].shutdown();
    }
#ifdef OFFBAND_NEIGHBORS_REPORT
    free(nbr_buf_);   // a /neighbors report still being handed out
    nbr_buf_ = nullptr;
    nbr_len_ = 0;
    nbr_fanout_ = NeighborsFanOut();
#endif
}

// ---------------------------------------------------------------------------
// loop
// ---------------------------------------------------------------------------
void MqttBrokerPool::loop(uint32_t now_ms) {
    // #53: the per-slot connect/backoff drive + auth refresh moved to the
    // lifecycle worker task (workerLoop) so a blocking esp_mqtt stop/start can
    // never stall loopTask / the BLE command channel. loopTask keeps only the
    // status publish here -- non-blocking: it publishes only to Up brokers
    // (never a slot the worker is connect-blocking on) and skips slots that are
    // mid-reconcile, with the per-broker lock as the in-flight backstop.
    //
    // On host builds (no worker) nothing drives connects; the host stubs never
    // connect anyway, so this is correct for tests.

    // Broker lifecycle events are recorded by whichever task saw the transition
    // and formatted here, so the line buffer and vsnprintf frame land on
    // loopTask rather than on mqtt_worker or the esp-mqtt event task.
    {
        auto& q = brokerEventQueue();
        BrokerEvent e;
        char line[200];
        char host[64];
        // Bounded to one queue's worth per pass, so a burst of producers can never
        // hold loopTask, which also serves the BLE command channel.
        for (size_t i = 0; i < kBrokerEventQueueDepth && q.pop(e); ++i) {
            host[0] = '\0';
            const char* transport = nullptr;
            if (e.slot < OFFBAND_MAX_BROKERS && brokers_[e.slot].isConfigured()) {
                brokerEventExtractHost(brokers_[e.slot].config().url, host, sizeof(host));
                transport = brokerTransportName(brokers_[e.slot].config().transport);
            }
            if (formatBrokerEvent(e, host, transport, line, sizeof(line)) == 0) continue;
            // Signed: a producer on the other core can stamp a record after this
            // pass sampled now_ms. That reads as a small negative lag -- not the
            // ~49-day value an unsigned subtraction would wrap to.
            const int32_t lag = static_cast<int32_t>(now_ms - e.at_ms);
            if (lag > static_cast<int32_t>(kBrokerEventLagReportMs)) {
                mesh_log_line(brokerEventLevel(e), "%s (queued %lums)\n", line, (unsigned long)lag);
            } else {
                mesh_log_line(brokerEventLevel(e), "%s\n", line);
            }
        }
        const uint32_t dropped = q.takeDropped();
        if (dropped != 0) {
            BrokerEvent d = makeBrokerEvent(BrokerEventKind::Dropped, 0, now_ms);
            d.n0 = static_cast<int32_t>(dropped);
            if (formatBrokerEvent(d, nullptr, nullptr, line, sizeof(line)) > 0) {
                mesh_log_line(brokerEventLevel(d), "%s\n", line);
            }
        }
    }

    publishStatusIfDue(now_ms);
#ifdef OFFBAND_NEIGHBORS_REPORT
    neighborsFanOutTick(now_ms);   // #1399: one broker's /neighbors copy per pass
#endif
    // #175: drain each Up broker's ring backlog here, on loopTask. This keeps ALL
    // ring_ access single-threaded -- append (publishPacket), drain (here +
    // publishPacket), and lag/lapped (broker dump) all run on loopTask and never
    // preempt each other, so the ring needs no lock. Draining here (every main-loop
    // pass) also flushes a rotated-back-in broker even when no new packet arrives
    // to trigger publishPacket. The worker task does NOT touch the ring.
    for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
        // #710: a freshly-attached broker starts at the ring head instead of
        // replaying an arbitrarily old backlog. Done HERE on loopTask, not in
        // reconcileSlot() where the client is created, because that runs on the
        // worker and the worker must never touch ring_.
        if (pending_resync_[s].exchange(false)) ring_.resync(s);
        if (brokers_[s].runtime().state == BrokerState::Up) (void)drainBroker(s);
    }
#if defined(ARDUINO)
    // #710: publish-ring overrun report (one line / 60s -- rule-10 safe).
    //
    // Emitted HERE on loopTask and deliberately NOT beside the [rot] line in
    // workerLoop(): "The worker task does NOT touch the ring" (above) is the
    // invariant that lets the ring run lock-free, and reading dropped_ from the
    // worker would break exactly what the #175 concurrency review established.
    //
    // Covers EVERY configured slot, not just TLS ones -- [rot] filters to
    // isTlsTransport() because it is the rotation diagnostic, which makes it
    // structurally blind to the plaintext always-on primary (#707). That broker is
    // the one that must never drop, so it is the one this line most needs to show.
    //
    // Unconditional: prints zeros when healthy. An edge-triggered line would make
    // silence ambiguous ("no drops" vs "reporting broken"), which is the same class
    // of silent failure this counter exists to remove.
    {
        static uint32_t s_ring_log_ms = 0;
        if (now_ms - s_ring_log_ms >= 60000U) {
            s_ring_log_ms = now_ms;
            char L[160];
            // #726: rej= counts payloads REFUSED by append (too large for the ring),
            // which is a different failure from drops= (reader fell behind). Confusing
            // the two is what let an ~98-byte publish ceiling hide for months.
            int o = snprintf(L, sizeof(L), "[ring] head=%u rej=%u drops",
                             (unsigned)ring_.head(), (unsigned)ring_.rejectedCount());
            for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS && o < (int)sizeof(L) - 16; ++s) {
                if (!brokers_[s].isConfigured()) continue;
                o += snprintf(L + o, (size_t)(sizeof(L) - o), " s%u=%u",
                              (unsigned)s, (unsigned)ring_.droppedCount(s));
            }
            // On loopTask already, like the queue drain above, so it goes straight
            // to the capture ring.
            mesh_log_line(MLOG_DEBUG, "%s\n", L);
        }
    }
#endif
}

// ---------------------------------------------------------------------------
// setStatusSnapshot
// ---------------------------------------------------------------------------
void MqttBrokerPool::setStatusSnapshot(const MqttStatusSnapshot& snap) {
    last_status_snap_ = snap;
    have_snapshot_    = true;
}

// ---------------------------------------------------------------------------
// publishPacket -- fan-out to every enabled+Up broker
// ---------------------------------------------------------------------------
uint8_t MqttBrokerPool::publishPacket(const uint8_t* payload, size_t payload_len) {
    if (payload == nullptr || payload_len == 0) return 0;
    // #175: append ONCE. Brokers pull from their own cursor in drainBroker(),
    // so a broker that is down (rotated out, backoff, HeldNoHeap) resumes where
    // it left off instead of losing the traffic.
    if (ring_.append(payload, payload_len) == 0) return 0;  // oversize/rejected
    uint8_t drained = 0;
    for (uint8_t slot = 0; slot < OFFBAND_MAX_BROKERS; ++slot) {
        drained += drainBroker(slot) ? 1 : 0;
    }
    return drained;
}

// #175: publish this broker's unread backlog. Bounded per call so one lagging
// broker cannot monopolise a loop pass. Only commits the cursor on a SUCCESSFUL
// publish, so a refused enqueue is retried next pass rather than dropped.
uint8_t MqttBrokerPool::drainBroker(uint8_t slot) {
    if (slot >= OFFBAND_MAX_BROKERS) return 0;
    if (reconciling_[slot]) return 0;              // #53: mid-reconcile
    MqttBroker& b = brokers_[slot];
    if (!b.isConfigured() || b.runtime().state != BrokerState::Up) return 0;

    MqttPayloadCtx ctx;
    b.fillPayloadCtx(ctx, global_iata_, device_id_, node_name_,
                     client_version_, firmware_version_, model_);
    // Per HARD RULE: silent skip on missing IATA (no garbage topics).
    if (ctx.iata == nullptr || ctx.iata[0] == '\0') return 0;
    char topic[160];
    formatTopic(topic, sizeof(topic), "packets", ctx);
    if (topic[0] == '\0') return 0;

    uint8_t sent = 0;
    uint8_t buf[MQTT_RING_MSG_MAX];
    size_t  len = 0;
    uint32_t seq = 0;
    // Bound the burst: at most MQTT_RING_SLOTS messages per pass.
    for (uint8_t i = 0; i < MQTT_RING_SLOTS; ++i) {
        if (!ring_.peek(slot, buf, sizeof(buf), len, seq)) break;
        // #727: the ring holds a PacketRecord; render the body here, per broker.
        // A short read means a record written by a different build -- skip it
        // rather than publish garbage.
        if (len != sizeof(PacketRecord)) { ring_.commit(slot); continue; }
        PacketRecord rec;
        memcpy(&rec, buf, sizeof(rec));
#if defined(ARDUINO)
        // #727 sec4: rx_time observability. If this record was queued while the
        // broker was rotated out, it is being published LATER than it arrived --
        // and it must still carry its RECEIVE time, not "now". Emit the lag so a
        // backlogged delivery is a VISIBLE event and the receive-time guarantee
        // is provable in the capture ring instead of silent. Rate-limited to one line per
        // drain pass (the oldest record in the burst).
        {
            uint32_t nowsec = (uint32_t)time(nullptr);
            uint32_t age = (nowsec > rec.rx_time) ? (nowsec - rec.rx_time) : 0;
            static uint32_t s_last_backlog_ms = 0;
            if (age >= (MQTT_ROTATE_DWELL_MS / 1000U) &&
                (uint32_t)millis() - s_last_backlog_ms >= 10000U) {
                s_last_backlog_ms = (uint32_t)millis();
                mesh_log_line(MLOG_DEBUG,
                              "[ring] backlog s%u age=%us rx=%u (publishing receive-time)\n",
                              (unsigned)slot, (unsigned)age, (unsigned)rec.rx_time);
            }
        }
#endif
        char json[1024];
        int n = buildPacketJsonFromRecord(json, sizeof(json), rec,
                                          /*is_tx=*/false, ctx);
        if (n <= 0 || static_cast<size_t>(n) >= sizeof(json)) {
            ring_.commit(slot);   // unrenderable: drop it, do not wedge the queue
            continue;
        }
        if (!b.publish(topic, reinterpret_cast<const uint8_t*>(json),
                       static_cast<size_t>(n), /*retain=*/false)) {
            break;  // retry next pass
        }
        ring_.commit(slot);
        sent++;
    }
    return sent;
}

// ---------------------------------------------------------------------------
// publishRawFromBytes -- /raw topic publish (Plan 2 v2 path)
// ---------------------------------------------------------------------------
// Builds the minimal /raw JSON (matches buildRawJson format, inlined here
// because we receive raw bytes not a mesh::Packet). Hex-encodes the raw
// bytes, fills origin + origin_id + timestamp + type=RAW + data, then
// fans out to every enabled+Up broker with per-broker topic.
uint8_t MqttBrokerPool::publishRawFromBytes(const uint8_t* raw, size_t raw_len,
                                            float rssi, float snr) {
    (void)rssi; (void)snr;  // not in /raw JSON envelope (consumed by ring only)
    if (raw == nullptr || raw_len == 0) return 0;
    if (configuredCount() == 0) return 0;
    if (raw_len > 256) raw_len = 256;  // truncate at MeshCore packet ceiling

    // Hex-encode bytes (520 bytes accommodates 256 input * 2 + NUL).
    char raw_hex[520];
    bytesToHexUpper(raw, raw_len, raw_hex, sizeof(raw_hex));

    // Build body once -- uses shared ctx strings; iata unused for body.
    char ts[32];
    formatIsoTimestamp(time(nullptr), ts, sizeof(ts));

    char origin[80];
    const char* node_name = (node_name_ != nullptr && node_name_[0] != 0)
                            ? node_name_
                            : (device_id_ != nullptr ? device_id_ : "");
    escapeJsonString(node_name, origin, sizeof(origin));

    const char* dev_id = device_id_ != nullptr ? device_id_ : "";

    char json[1024];
    int n = snprintf(json, sizeof(json),
        "{\"origin\":\"%s\",\"origin_id\":\"%s\",\"timestamp\":\"%s\",\"type\":\"RAW\",\"data\":\"%s\"}",
        origin, dev_id, ts, raw_hex);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(json)) return 0;

    // Fan-out per broker with their own iata + topic_prefix.
    uint8_t accepted = 0;
    for (uint8_t slot = 0; slot < OFFBAND_MAX_BROKERS; ++slot) {
        if (reconciling_[slot]) continue;  // #53: skip slots mid-reconcile
        MqttBroker& b = brokers_[slot];
        if (!b.isConfigured() || b.runtime().state != BrokerState::Up) continue;

        MqttPayloadCtx topic_ctx;
        b.fillPayloadCtx(topic_ctx, global_iata_, device_id_, node_name_,
                         client_version_, firmware_version_, model_);
        if (topic_ctx.iata == nullptr || topic_ctx.iata[0] == '\0') {
            continue;  // silent skip per HARD RULE
        }
        char topic[160];
        formatTopic(topic, sizeof(topic), "raw", topic_ctx);
        if (topic[0] == '\0') continue;
        if (b.publish(topic, reinterpret_cast<const uint8_t*>(json),
                      static_cast<size_t>(n), /*retain=*/false)) {
            accepted++;
        }
    }
    return accepted;
}

// ---------------------------------------------------------------------------
// publishParsedPacket -- /packets topic publish (Strycher/LoRa#335)
// ---------------------------------------------------------------------------
// Builds the parsed-field /packets JSON via buildPacketJson (which computes
// the SHA256 dedupe hash + route/path/payload_type from the parsed packet),
// then fans out to every enabled+Up broker via publishPacket. The body is
// broker-independent (origin/origin_id come from the cached identity;
// iata/topic_prefix only affect the per-broker TOPIC, set inside
// publishPacket), so it is built once.
uint8_t MqttBrokerPool::publishParsedPacket(const mesh::Packet& packet,
                                            int rssi, float snr,
                                            int score, int duration) {
    if (configuredCount() == 0) return 0;

    MqttPayloadCtx ctx;
    ctx.iata             = global_iata_;
    ctx.device_id        = device_id_;
    ctx.node_name        = node_name_;
    ctx.topic_prefix     = "meshcore";   // body ignores this; topic set per-broker
    ctx.client_version   = client_version_;
    ctx.firmware_version = firmware_version_;
    ctx.model            = model_;

    // #727: store the PACKET RECORD, not the rendered body. The JSON embeds
    // "raw":"<packet in hex>", and hex doubles the packet before ~316 B of
    // fields are added -- a 255 B packet rendered to ~826 B, so every ring slot
    // had to be sized for that. The record is ~296 B. Rendering moves to
    // drainBroker(). Published bytes are unchanged.
    //
    // rx_time is captured HERE, at receive. Rendering at drain with
    // time(nullptr) would stamp a backlogged broker's messages with the drain
    // time -- wrong in exactly the rotated-out case the ring exists for.
    PacketRecord rec;
    fillPacketRecord(rec, packet, rssi, snr, score, duration,
                     static_cast<uint32_t>(time(nullptr)));
    if (rec.raw_len == 0) return 0;   // unserialisable packet

    return publishPacket(reinterpret_cast<const uint8_t*>(&rec), sizeof(rec));
}

#ifdef OFFBAND_NEIGHBORS_REPORT
// ---------------------------------------------------------------------------
// publishNeighbors -- #1399, the CoreScope /neighbors report
// ---------------------------------------------------------------------------
// A broker that can take a /neighbors report now: Up, not mid-reconcile, with a topic.
bool MqttBrokerPool::neighborsTopicFor(uint8_t slot, char* topic, size_t topic_size) {
    topic[0] = '\0';
    if (reconciling_[slot]) return false;
    MqttBroker& b = brokers_[slot];
    if (!b.isConfigured() || b.runtime().state != BrokerState::Up) return false;
    MqttPayloadCtx ctx;
    b.fillPayloadCtx(ctx, global_iata_, device_id_, node_name_,
                     client_version_, firmware_version_, model_);
    formatTopic(topic, topic_size, "neighbors", ctx);
    return topic[0] != '\0';
}

static_assert(OFFBAND_MAX_BROKERS <= 16, "NeighborsFanOut keeps one bit per broker in a uint16_t");

uint16_t MqttBrokerPool::neighborsBrokerMask() {
    uint16_t mask = 0;
    char topic[160];
    for (uint8_t slot = 0; slot < OFFBAND_MAX_BROKERS; ++slot) {
        if (neighborsTopicFor(slot, topic, sizeof(topic))) mask |= (uint16_t)(1u << slot);
    }
    return mask;
}

bool MqttBrokerPool::neighborsReady(bool (*plausible)(uint32_t)) {
#if defined(ARDUINO) && defined(ESP_PLATFORM)
    return !nbr_fanout_.active() && plausible != nullptr &&
           plausible(static_cast<uint32_t>(time(nullptr))) && neighborsBrokerMask() != 0;
#else
    (void)plausible;
    return false;   // host build: no brokers
#endif
}

uint8_t MqttBrokerPool::publishNeighbors(NeighborsReportInput in) {
#if defined(ARDUINO) && defined(ESP_PLATFORM)
    if (nbr_fanout_.active()) {
        mesh_log_line(MLOG_ERROR, "neighbors: the previous report is still going out; not published\n");
        return 0;
    }
    // A report stamped before the clock is set reads as 1970 and can never beat a later
    // one in CoreScope; an empty stamp would skip its ordering check altogether.
    const uint32_t now_epoch = static_cast<uint32_t>(time(nullptr));
    char ts[32];
    if (in.plausible == nullptr || !in.plausible(now_epoch) ||
        formatReportTimestamp(now_epoch, ts, sizeof(ts)) < 0) {
        mesh_log_line(MLOG_ERROR, "neighbors: clock not set; report not published\n");
        return 0;
    }
    const uint16_t mask = neighborsBrokerMask();
    if (mask == 0) {
        mesh_log_line(MLOG_ERROR, "neighbors: no broker connected; report not published\n");
        return 0;
    }

#ifdef BOARD_HAS_PSRAM
    const size_t cap = neighborsReportCap(true);
    char* buf = static_cast<char*>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM));
#else
    const size_t cap = neighborsReportCap(false);
    char* buf = neighborsHeapFits(ESP.getFreeHeap(), cap) ? static_cast<char*>(malloc(cap)) : nullptr;
#endif
    if (buf == nullptr) {
        mesh_log_line(MLOG_ERROR, "neighbors: no memory for a %u-byte report (free heap %u); not published\n",
                      (unsigned)cap, (unsigned)ESP.getFreeHeap());
        return 0;
    }

    in.timestamp = ts;
    in.origin = (node_name_[0] != '\0') ? node_name_ : device_id_;
    in.origin_id = device_id_;
    const int n = buildNeighborsJson(buf, cap, in);
    if (n <= 0) {
        mesh_log_line(MLOG_ERROR, "neighbors: report did not fit %u bytes; not published\n", (unsigned)cap);
        free(buf);
        return 0;
    }
#ifndef BOARD_HAS_PSRAM
    // The buffer is internal heap here and is held until every broker has its copy;
    // give back what the report did not use.
    if (char* fitted = static_cast<char*>(realloc(buf, static_cast<size_t>(n) + 1))) buf = fitted;
#endif
    mesh_log_line(MLOG_DEBUG, "neighbors: %d-byte report built (free heap %u)\n",
                  n, (unsigned)ESP.getFreeHeap());
    nbr_buf_ = buf;
    nbr_len_ = static_cast<size_t>(n);
    nbr_fanout_.begin(mask, millis());
    uint8_t brokers = 0;
    for (uint16_t m = mask; m != 0; m &= (uint16_t)(m - 1)) brokers++;
    return brokers;
#else
    (void)in;
    return 0;   // host build: no brokers
#endif
}

// One broker's copy at a time: the next only once the previous has left its outbox and
// the heap allows (see NeighborsFanOut).
void MqttBrokerPool::neighborsFanOutTick(uint32_t now_ms) {
#if defined(ARDUINO) && defined(ESP_PLATFORM)
    if (nbr_buf_ == nullptr) return;
    const uint32_t heap_before = ESP.getFreeHeap();
    // Only a connected broker's outbox is read: esp-mqtt holds the lock that read takes
    // through a whole reconnect, handshake included, and this is the loop task. A broker
    // that dropped keeps its copy until it reconnects, so the fan-out waits on it.
    const int prev = nbr_fanout_.lastSlot();
    const bool prev_sent = prev < 0 ||
        (brokers_[prev].runtime().state == BrokerState::Up &&
         brokers_[prev].outboxBytes() < static_cast<int>(nbr_len_));
    const int slot = nbr_fanout_.next(now_ms, neighborsHeapFits(heap_before, nbr_len_), prev_sent);
    if (slot >= 0) {
        char topic[160];
        bool ok = false;
        if (neighborsTopicFor(static_cast<uint8_t>(slot), topic, sizeof(topic))) {
            ok = brokers_[slot].publish(topic, reinterpret_cast<const uint8_t*>(nbr_buf_), nbr_len_,
                                        /*retain=*/true, /*qos=*/0);
        }
        if (ok) {
            mesh_log_line(MLOG_DEBUG, "neighbors: broker %d took the report (free heap %u before, outbox %d bytes after)\n",
                          slot, (unsigned)heap_before, brokers_[slot].outboxBytes());
        } else {
            mesh_log_line(MLOG_ERROR, "neighbors: broker %d did not take the report\n", slot);
        }
        nbr_fanout_.result(ok);
    }
    if (!nbr_fanout_.active()) {
        // A skip means a broker never got its copy (refused, no heap, or the deadline ran
        // out waiting on the heap or the previous copy); it must show in the log.
        mesh_log_line(nbr_fanout_.skipped() > 0 ? MLOG_ERROR : MLOG_DEBUG,
                      "neighbors: %u-byte report queued to %d broker(s), %d skipped\n",
                      (unsigned)nbr_len_, nbr_fanout_.accepted(), nbr_fanout_.skipped());
        free(nbr_buf_);
        nbr_buf_ = nullptr;
        nbr_len_ = 0;
    }
#else
    (void)now_ms;
#endif
}
#endif

// ---------------------------------------------------------------------------
// publishStatusIfDue -- scheduled in loop()
// ---------------------------------------------------------------------------
void MqttBrokerPool::publishStatusIfDue(uint32_t now_ms) {
    if (!have_snapshot_) return;

    // Periodically re-read status interval from NVS (CLI may have changed it).
    static uint32_t s_last_interval_recheck_ms = 0;
    if (now_ms - s_last_interval_recheck_ms > status_interval_check_ms_) {
        s_last_interval_recheck_ms = now_ms;
#ifdef ARDUINO
        uint16_t fresh = readStatusIntervalSec();
        if (fresh != status_interval_sec_) {
            status_interval_sec_ = fresh;
        }
#endif
    }

    uint32_t interval_ms = static_cast<uint32_t>(status_interval_sec_) * 1000U;
    if (last_status_ms_ != 0 && (now_ms - last_status_ms_) < interval_ms) {
        return;  // not yet due
    }

    char status_buf[1024];
    for (uint8_t slot = 0; slot < OFFBAND_MAX_BROKERS; ++slot) {
        if (reconciling_[slot]) continue;  // #53: skip slots mid-reconcile
        MqttBroker& b = brokers_[slot];
        if (!b.isConfigured() || b.runtime().state != BrokerState::Up) continue;

        MqttPayloadCtx ctx;
        b.fillPayloadCtx(ctx, global_iata_, device_id_, node_name_,
                         client_version_, firmware_version_, model_);
        if (ctx.iata == nullptr || ctx.iata[0] == '\0') continue;

        int n = buildStatusJson(status_buf, sizeof(status_buf),
                                last_status_snap_, ctx, /*online=*/true);
        if (n <= 0 || static_cast<size_t>(n) >= sizeof(status_buf)) continue;

        char topic[160];
        formatTopic(topic, sizeof(topic), "status", ctx);
        if (topic[0] == '\0') continue;

        (void)b.publish(topic, reinterpret_cast<const uint8_t*>(status_buf),
                        static_cast<size_t>(n), /*retain=*/true);
    }
    last_status_ms_ = now_ms;
}

// ---------------------------------------------------------------------------
// reloadSlot -- uses cached identity_ from begin()
// ---------------------------------------------------------------------------
bool MqttBrokerPool::reloadSlot(uint8_t slot) {
    if (slot >= OFFBAND_MAX_BROKERS) return false;
#if defined(ARDUINO) && defined(ESP_PLATFORM)
    // #53: NON-BLOCKING. Mark the slot reconciling (loopTask skips it from
    // here on) and hand it to the worker, which does the actual begin/shutdown
    // (potentially multi-second esp_mqtt teardown) OFF loopTask.
    if (identity_ == nullptr || reconcile_q_ == nullptr) return false;
    // #823: an operator reconfigure (mqtt enable/set/clear) is the documented
    // escape from terminal Failed. Clear it here -- BEFORE the worker runs
    // reconcileSlot(), whose Failed-guard would otherwise refuse to bring the slot
    // back up. reloadSlot() is operator-CLI-only (ObserverCli), so nothing
    // automatic reaches this; a no-op for any slot that is not terminally Failed.
    brokers_[slot].clearTerminalFailure();
    reconciling_[slot] = true;
    uint8_t s = slot;
    if (xQueueSend(reconcile_q_, &s, 0) != pdTRUE) {
        reconciling_[slot] = false;  // couldn't queue; release the guard
        return false;
    }
    return true;
#else
    (void)slot;
    return false;  // host stub
#endif
}

// ---------------------------------------------------------------------------
// Lifecycle worker (#53): owns ALL blocking esp_mqtt ops off loopTask.
// ---------------------------------------------------------------------------
#if defined(ARDUINO) && defined(ESP_PLATFORM)
void MqttBrokerPool::workerTrampoline(void* arg) {
    static_cast<MqttBrokerPool*>(arg)->workerLoop();
}

// Reconcile one slot's live client to its NVS desired-state. Blocking
// (begin() may stop+destroy+recreate the esp_mqtt client); runs ONLY on the
// worker task. begin() creates a client only if the slot is enabled.
void MqttBrokerPool::reconcileSlot(uint8_t slot) {
    if (slot >= OFFBAND_MAX_BROKERS || identity_ == nullptr) return;
    // #823: Failed is TERMINAL. begin() (called below) is the ONLY thing that
    // resets rt_.state out of Failed, and reconcileSlot() is its only automatic
    // caller -- so this is the single choke point that enforces the invariant,
    // instead of relying on every candidate/promotion path to exclude Failed
    // (one of them leaked, reviving the broker -- #823). The reaper leaves a
    // Failed broker client-less; returning here keeps it that way. The ONLY escape
    // is an operator reconfigure: reloadSlot() calls clearTerminalFailure() (state
    // -> Down) BEFORE enqueueing, so an operator-cleared slot is no longer Failed
    // by the time this runs and proceeds normally.
    if (brokers_[slot].runtime().state == BrokerState::Failed) return;
    BrokerConfig cfg;
    if (!readBrokerConfig(slot, cfg) || cfg.url[0] == '\0') {
        brokers_[slot].shutdown();   // no/empty config -> ensure no client
        return;
    }
    // #181: the worker runs off any user channel, so a reconcile that fails to
    // bring up a configured + ENABLED slot must surface in the persistent crash
    // log -- otherwise the slot silently stays Down with only
    // rt_.state as evidence. begin() returns false on bad auth / client-init OOM;
    // a DISABLED slot returns true with no client (expected, not a failure).
    // URL is omitted from the log -- a broker URL may carry inline credentials.
    // #534: allocation admission. This slot's own client (if any) is destroyed by
    // begin()'s shutdown() before reallocation, so exclude it from the count --
    // otherwise a plain reload of an already-allocated slot would count itself
    // and refuse to re-allocate.
    const bool may_alloc =
        (tlsClientsAllocated() - (brokers_[slot].hasClient() ? 1u : 0u))
            < OFFBAND_MAX_LIVE_TLS;
    // #723: resync on FIRST attach ONLY -- never on a rotation re-entry.
    //
    // #710 asked loopTask to move a (re)attaching reader to the ring head so it
    // does not replay stale boot backlog. But reconcileSlot() runs on EVERY
    // rotation re-entry too: a rotated-out broker had releaseClient() called, so
    // hasClient() is false and it takes this path every single time it returns.
    // Resyncing there threw away exactly the backlog the ring exists to hold --
    // see publishPacket: "a broker that is down (rotated out, backoff,
    // HeldNoHeap) resumes where it left off instead of losing the traffic".
    //
    // Shipped in v1.5.0-beta1 and caught in the field: an observer published the
    // first message to CoreScope and silently discarded the next two, which had
    // arrived while its broker was rotated out. The drop counter read zero the
    // whole time, because resync() means "deliberately skipped", not "overrun".
    //
    // Flag only -- the worker must not touch ring_ (see loop()).
    if (!first_attach_done_[slot]) {
        first_attach_done_[slot] = true;
        pending_resync_[slot]    = true;
    }
    if (!brokers_[slot].begin(slot, cfg, *identity_, may_alloc) && cfg.enabled) {
        crashLogf("[pool] reconcileSlot %u begin FAILED state=%d err_class=%d",
                  (unsigned)slot,
                  (int)brokers_[slot].runtime().state,
                  (int)brokers_[slot].runtime().last_error_class);
    }
}

// #534: count TLS/wss brokers holding an allocated esp_mqtt client. See the
// header for why allocation admission counts CLIENTS, not live connections.
uint8_t MqttBrokerPool::tlsClientsAllocated() const {
    uint8_t n = 0;
    for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
        const MqttBroker& b = brokers_[s];
        if (!b.isConfigured()) continue;
        const BrokerConfig& c = b.config();
        if ((c.transport == BrokerTransport::Tls ||
             c.transport == BrokerTransport::Wss) && b.hasClient()) {
            n++;
        }
    }
    return n;
}

namespace {
// #171: a broker holds a ~60KB mbedTLS context only for TLS/wss transports.
inline bool isTlsTransport(const BrokerConfig& c) {
    return c.transport == BrokerTransport::Tls ||
           c.transport == BrokerTransport::Wss;
}
}  // namespace

// #175: rotate the live TLS set on a dwell timer. Demotes the OLDEST live TLS
// broker so a parked (HeldNoHeap) one can take the freed budget slot. WORKER-ONLY:
// called from workerLoop, the sole thread permitted to block on esp_mqtt teardown
// (#53). We shut the victim down DIRECTLY (a full shutdown() == client_destroy;
// skipping the destroy leaks ~68KB, #327) rather than via reloadSlot(): reloadSlot
// re-runs begin() and would bring the victim straight back UP, defeating the
// rotation. A per-slot cooldown then blocks the victim from reclaiming the budget
// before the parked broker can, otherwise slot order alone decides the winner and
// the victim usually wins instantly (reconnect storm, no rotation).
//
// The demoted broker keeps its RING CURSOR, so it resumes from where it left off
// on its next window rather than losing the traffic it missed.
void MqttBrokerPool::rotateTlsIfDue(uint32_t now_ms) {
    if (now_ms - last_rotate_ms_ < MQTT_ROTATE_DWELL_MS) return;

    // Count enabled TLS brokers + find whether one is parked waiting for budget.
    uint8_t tls_enabled = 0;
    bool    waiting     = false;
    for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
        const MqttBroker& b = brokers_[s];
        if (!b.isConfigured() || !isTlsTransport(b.config())) continue;
        tls_enabled++;
        // #715: HeldBudget and HeldNoHeap are both 'deferred, wants the budget'.
        if (b.runtime().state == BrokerState::HeldNoHeap ||
            b.runtime().state == BrokerState::HeldBudget) waiting = true;
    }
    // Nothing to share (budget covers all enabled TLS -- PSRAM/large-heap case),
    // or nobody is actually waiting for the budget: no rotation.
    if (tls_enabled <= OFFBAND_MAX_LIVE_TLS || !waiting) return;

    // Pick the oldest live TLS slot (largest elapsed since went_up; wrap-safe).
    uint8_t  victim   = 0xFF;
    uint32_t best_age = 0;
    for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
        if (reconciling_[s]) continue;          // #53: already mid-lifecycle
        const MqttBroker& b = brokers_[s];
        if (!b.isConfigured() || !isTlsTransport(b.config())) continue;
        if (b.runtime().state != BrokerState::Up) continue;
        // #720: age by the reconnect-proof budget-hold clock, NOT went_up_ms.
        // went_up_ms resets on every reconnect (incl. esp-mqtt auto-reconnect),
        // so a broker flapping faster than the dwell never aged past the
        // threshold below and rotation never fired -- starving every other TLS
        // broker. budgetHeldMs() measures continuous slot occupancy instead.
        uint32_t age = b.budgetHeldMs(now_ms);
        if (victim == 0xFF || age > best_age) { best_age = age; victim = s; }
    }
    if (victim == 0xFF) return;

    // Do not thrash: only rotate a slot that has actually held the budget for a
    // full dwell, so a freshly-promoted broker is not evicted almost immediately.
    if (best_age < MQTT_ROTATE_DWELL_MS) return;

    last_rotate_ms_ = now_ms;
    brokerEventQueue().push(makeRotateOutEvent(victim, now_ms, best_age, freeHeapBytes(),
                                               MQTT_ROTATE_DWELL_MS));
    // Guard the slot during teardown so loopTask's drainBroker skips it while the
    // (possibly multi-second) client_destroy runs. The per-broker client_lock_ is
    // the true publish-vs-shutdown backstop (publish() re-checks state + client_
    // under that lock); this just avoids loopTask spinning on a slot mid-destroy.
    reconciling_[victim] = true;
    // #175: releaseClient(), NOT shutdown(). Both destroy the client (the ~60KB
    // mbedTLS reclaim, #327), but shutdown() ALSO deconfigures the slot (#98:
    // slot_ = 0xFF, cfg_ cleared) -- and every pool loop, including the re-drive
    // that would promote this broker back, is gated on isConfigured(). Using
    // shutdown() here made rotation a ONE-WAY EVICTION: the victim vanished from
    // the scheduler permanently (verified on hardware: en 5->4, victim absent
    // from [rot] for the rest of the run). releaseClient() keeps slot_/cfg_ so
    // the cooldown -> budget -> reconcileSlot -> tryConnect path can bring it back.
    // #739: the victim held the budget a full dwell Up with no error (an errored
    // broker would be Backoff/Failed, not the Up broker we selected) -- credit a
    // clean dwell toward its rehabilitation before releasing it.
    brokers_[victim].noteCleanDwell();
    brokers_[victim].releaseClient();
    reconciling_[victim] = false;
    brokerEventQueue().push(makePostShutdownEvent(victim, now_ms, freeHeapBytes()));
    // Block the victim from reclaiming the freed budget for one dwell, giving the
    // parked broker first claim on the next re-drive pass.
    rotated_out_until_ms_[victim] = now_ms + MQTT_ROTATE_DWELL_MS;
    if (rotated_out_until_ms_[victim] == 0) rotated_out_until_ms_[victim] = 1;  // 0 means "not cooling"
}

// A queued reconcile comes only from reloadSlot(), which only the operator CLI
// calls, so the change it applies is the operator's. Comparing what the slot was
// running with what its stored config now holds says which change it was.
static void recordOperatorReload(const MqttBroker& b, uint8_t slot) {
    BrokerConfig next;
    const bool now_configured = readBrokerConfig(slot, next) && next.url[0] != '\0';
    const bool was_configured = b.isConfigured();
    BrokerEvent e;
    if (makeOperatorReloadEvent(slot, millis(), was_configured,
                                was_configured && b.config().enabled,
                                now_configured, now_configured && next.enabled, e)) {
        brokerEventQueue().push(e);
    }
}

void MqttBrokerPool::workerLoop() {
    for (;;) {
        // Block for a reconcile request, but wake every 500ms to drive the
        // connect/backoff state machine + JWT refresh (relocated from loopTask
        // -- #53). 500ms is fine: backoff windows are seconds.
        uint8_t slot = 0xFF;
        bool got = (xQueueReceive(reconcile_q_, &slot, pdMS_TO_TICKS(500)) == pdTRUE);
        if (!worker_run_) break;

        if (got && slot < OFFBAND_MAX_BROKERS) {
            recordOperatorReload(brokers_[slot], slot);
            reconcileSlot(slot);
            reconciling_[slot] = false;  // hand the slot back to loopTask
        }

        // #2232: no client starts or runs without a link (pauseAll() is the same
        // pause, called by an owner before it drops the link). The owner reports it
        // every loop; a repeater's pool exists before WiFi does and loses WiFi
        // between bursts. A connect with no tcpip thread yet asserts in lwIP
        // ("tcpip_send_msg_wait_sem ... Invalid mbox", a boot crash loop).
        {
            const bool up = link_up_.load();
            const PoolLinkAction act = poolLinkAction(up, link_was_up_);
            link_was_up_ = up;
            if (act == PoolLinkAction::PauseAll) {
                for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
                    if (!reconciling_[s] && brokers_[s].isConfigured()) brokers_[s].pauseClient();
                }
            }
            if (act != PoolLinkAction::Drive) continue;
        }

        // Periodic drive for all configured, non-reconciling slots. tryConnect
        // honors backoff internally; the slot*1000ms bias staggers reconnect
        // storms. These calls take the per-broker lock; a loopTask publish on
        // the same slot serializes safely (and loopTask only publishes to Up
        // slots, never one the worker is connect-blocking on).
        uint32_t now = millis();
        // #175: rotate the live TLS set BEFORE counting the budget, so a victim
        // shut down here frees its context for the parked broker this same pass.
        rotateTlsIfDue(now);
        // #171: count TLS contexts already live (Up/Connecting). Each holds a
        // ~60KB mbedTLS context; HV3's heap fits ~2 before a 3rd handshake OOM-
        // reboots. We refuse to START a TLS bring-up past OFFBAND_MAX_LIVE_TLS
        // (the broker self-defers to HeldNoHeap). Plaintext brokers are exempt.
        uint8_t tls_live = 0;
        for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
            const MqttBroker& b = brokers_[s];
            if (!b.isConfigured() || !isTlsTransport(b.config())) continue;
            BrokerState st = b.runtime().state;
            if (st == BrokerState::Up || st == BrokerState::Connecting) tls_live++;
        }
        // #175 diag: the scheduler's standing and every configured slot's, once a
        // minute, so rotation decisions and each slot's health are in the capture
        // ring. The [rot] line: free heap, TLS slots configured, TLS live against
        // the budget, dwell left. Then one [broker] status line per configured
        // slot, tcp ones included: state, penalty and rehab streak, uptime, and for
        // TLS the budget-hold age that eviction keys off (#720), not went_up_ms.
        {
            static uint32_t s_status_ms = 0;
            if (now - s_status_ms >= kSlotStatusIntervalMs) {
                s_status_ms = now;
                // #554: tls_cfg = configured TLS/WSS brokers the rotation
                // scheduler tracks (rotation-eligible). This is NOT the enabled
                // count -- it ignores cfg.enabled entirely. Do NOT confuse the
                // "tls=" field with `mqtt status`'s "enabled=" (enabledCount()):
                // a slot can be configured-TLS here yet disabled there. The field
                // was previously mislabeled "en=", which read as "enabled".
                uint8_t tls_cfg = 0;
                for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
                    const MqttBroker& b = brokers_[s];
                    if (b.isConfigured() && isTlsTransport(b.config())) tls_cfg++;
                }
                const uint32_t dwell_left = (now - last_rotate_ms_ < MQTT_ROTATE_DWELL_MS)
                                            ? MQTT_ROTATE_DWELL_MS - (now - last_rotate_ms_) : 0U;
                brokerEventQueue().push(makePoolStatusEvent(now, freeHeapBytes(), tls_cfg, tls_live,
                                                            OFFBAND_MAX_LIVE_TLS, dwell_left));
                for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
                    const MqttBroker& b = brokers_[s];
                    if (!b.isConfigured()) continue;
                    const BrokerRuntimeState& rt = b.runtime();
                    const bool up = (rt.state == BrokerState::Up);
                    // went_up_ms is stamped on the esp-mqtt task and can land just
                    // after this pass sampled now; read that as zero, not a wrap.
                    const uint32_t up_ms = (static_cast<int32_t>(now - rt.went_up_ms) > 0)
                                           ? now - rt.went_up_ms : 0U;
                    const uint32_t cooldown = (rotated_out_until_ms_[s] != 0 &&
                                               static_cast<int32_t>(rotated_out_until_ms_[s] - now) > 0)
                                              ? rotated_out_until_ms_[s] - now : 0U;
                    brokerEventQueue().push(makeSlotStatusEvent(
                        s, now, static_cast<uint8_t>(rt.state), b.config().enabled,
                        isTlsTransport(b.config()), b.health().fail_penalty, b.health().clean_streak,
                        OFFBAND_BROKER_SUCCESS_BAR, up, up_ms, b.budgetHeldMs(now), cooldown));
                }
            }
        }
        // #708: build the TLS candidate set while driving per-broker lifecycle.
        // Promotion order used to be "first eligible by slot index", whose only
        // fairness mechanism was #175's per-victim cooldown -- which uniquely
        // determines a winner at exactly TWO candidates and does nothing at three
        // or more. Measured on hv3-bench with three enabled TLS brokers: 36/35/0
        // promotions over 481 samples; slot 3 never ran. Selection now lives in
        // selectTlsPromotion() (BrokerRotationSelect.h) so it is unit-testable --
        // the defect was invisible at N=2, which is the arity it was validated at.
        // = {} is redundant -- TlsCandidate carries default member initializers,
        // so plain declaration already zeroes every element. Kept explicit so a
        // future edit that drops the NSDMIs cannot silently introduce garbage.
        // #708 (Gemini review): stamp service on the transition INTO Up -- the
        // definitive 'this broker actually got its turn' signal. Stamping at
        // Connecting counted a bring-up that may fail 1-8 s later in the async
        // handshake, letting a flaky broker consume turns while publishing
        // nothing. A broker that never reaches Up keeps its old epoch and is
        // retried; its own Backoff schedule prevents it monopolising selection.
        for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
            const BrokerState now_st = brokers_[s].runtime().state;
            if (now_st == BrokerState::Up && last_known_state_[s] != BrokerState::Up) {
                last_served_epoch_[s] = ++service_epoch_;
            }
            last_known_state_[s] = now_st;
        }

        TlsCandidate cand[OFFBAND_MAX_BROKERS] = {};
        for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
            if (reconciling_[s]) continue;
            MqttBroker& b = brokers_[s];
            if (!b.isConfigured()) continue;
            // #739/#746: a terminally-Failed broker must hold NO client -- otherwise
            // esp-mqtt auto-reconnect (which stays ON for normal brokers, its
            // reconnect being the pool's safety net) would fire onConnected and
            // resurrect it. Destroy its client HERE on the worker task (releaseClient
            // is a blocking esp_mqtt_client_destroy -- worker-only, #53). Idempotent:
            // once client-less, hasClient() is false and this no-ops. It is never
            // re-driven (Failed is absent from the condition below), so it stays down
            // until the operator re-enables/reconfigures. This is the SURGICAL fix --
            // the global disable_auto_reconnect broke normal reconnection (soak: 96%
            // no-TLS-up, a healthy broker terminally failed).
            if (b.runtime().state == BrokerState::Failed) {
                // #848 Facet A: keep_failed=true so releaseClient reaps the client
                // but PRESERVES the Failed state (a plain reap resets rt_ to Down,
                // which let the broker be re-promoted -> the #823 churn).
                if (b.hasClient()) b.releaseClient(/*keep_failed=*/true);
                continue;
            }
            b.loop(now);
            BrokerState st = b.runtime().state;
            // Re-drive idle/held slots. HeldNoClock releases when the clock is
            // sane (#87); HeldNoHeap releases when a TLS slot frees (#171).
            if (st == BrokerState::Down || st == BrokerState::Backoff ||
                st == BrokerState::HeldNoClock || st == BrokerState::HeldNoHeap ||
                st == BrokerState::HeldBudget) {   // #715
                // #175: skip a slot still in its rotation cooldown, so the parked
                // broker claims the freed budget instead of the just-evicted victim
                // reclaiming it. Wrap-safe; 0 means "not cooling".
                if (rotated_out_until_ms_[s] != 0 &&
                    (int32_t)(rotated_out_until_ms_[s] - now) > 0) {
                    continue;
                }
                // #708: TLS slots compete for the budget and are decided below by
                // waiting time. Non-TLS hold no mbedTLS context, never contend, and
                // are driven immediately exactly as before.
                if (isTlsTransport(b.config())) {
                    cand[s].eligible          = true;
                    cand[s].cooling           = false;   // cooldown handled above
                    cand[s].last_served_epoch = last_served_epoch_[s];
                    continue;
                }
                uint32_t biased = now + static_cast<uint32_t>(s) * 1000U;
                const bool budget_ok = true;   // non-TLS: never budget-limited
                // #175 fix: rotation demotes a TLS broker via shutdown(), which
                // DESTROYS its esp_mqtt client (client_ = nullptr) to free the
                // ~60KB context without leaking (#327). tryConnect can only START
                // an existing client -- it cannot recreate one -- so a rotated-out
                // broker would sit Down forever and the freed budget would never
                // refill (verified on HV3: rotation empties the budget and strands
                // it). When we're actually about to bring this TLS broker up
                // (budget available), recreate its client first via reconcileSlot
                // (-> begin) so tryConnect has a client to start. Only fires for a
                // genuinely client-less broker (the rotation victim): a failed
                // connect goes to Backoff and KEEPS its client, so this is not a
                // reconnect storm. We are on the worker task -- the only caller
                // allowed to run reconcileSlot's blocking begin().
                (void)b.tryConnect(biased, budget_ok);
            }
        }

        // #708: award the free TLS budget to whoever has waited longest, one slot
        // at a time until the budget is full. Loops rather than promoting once so
        // it stays correct if OFFBAND_MAX_LIVE_TLS is ever raised above 1.
        for (;;) {
            uint8_t pick = selectTlsPromotion(cand, OFFBAND_MAX_BROKERS,
                                              tls_live, OFFBAND_MAX_LIVE_TLS);
            if (pick == kNoSlot) break;
            uint8_t waiting = 0;                  // for the ROTATE-IN line, winner included
            for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
                if (cand[s].eligible) ++waiting;
            }
            cand[pick].eligible = false;          // decided this pass either way
            MqttBroker& b = brokers_[pick];
            // #175 fix: rotation demotes a TLS broker via releaseClient(), which
            // DESTROYS its esp_mqtt client to free the ~60KB context without
            // leaking (#327). tryConnect can only START an existing client -- it
            // cannot recreate one -- so a rotated-out broker would sit Down forever
            // and the freed budget would never refill (verified on HV3). Recreate
            // the client first via reconcileSlot (-> begin). Only fires for a
            // genuinely client-less broker: a failed connect goes to Backoff and
            // KEEPS its client, so this is not a reconnect storm. We are on the
            // worker task -- the only caller allowed to run the blocking begin().
            if (!b.hasClient()) reconcileSlot(pick);
            uint32_t biased = now + static_cast<uint32_t>(pick) * 1000U;
            (void)b.tryConnect(biased, /*budget_ok=*/true);
            // Budget is consumed the moment a bring-up STARTS -- the mbedTLS
            // context is allocated at Connecting, not at Up.
            //
            // The service epoch is NOT stamped here (#708, Gemini review):
            // esp_mqtt_client_start() is async and the handshake takes 1-8 s
            // (measured). A broker that reaches Connecting and then fails TLS
            // would have consumed its turn without publishing anything. Service
            // is stamped on the actual transition to Up, at the top of the pass.
            if (b.runtime().state == BrokerState::Connecting) {
                tls_live++;
                // Recorded only once the slot has taken the budget: a winner that
                // could not start (no client, a failed credential) stays eligible
                // and would repeat this line every pass. Its own lines say why.
                brokerEventQueue().push(makeRotateInEvent(pick, now, waiting));
            }
        }

        // #708: every candidate that did NOT win must STILL be driven with
        // budget_ok=false so it self-defers into HeldBudget.
        //
        // This is not cosmetic. rotateTlsIfDue() only runs when some broker reads
        // as "waiting" (HeldBudget/HeldNoHeap), and a broker reaches that state
        // ONLY through tryConnect's deferral path. Leaving non-winners untouched
        // leaves them Down, nothing ever reads as waiting, rotation never fires,
        // and the first broker to take the budget holds it forever.
        //
        // Caught on hardware, not in tests: slot 3 held the budget for 8.2 h while
        // slots 1/2/4 sat Down with all five brokers enabled. The unit tests take
        // `eligible` as an INPUT and only exercise the choice -- they cannot see
        // that the caller also owns the state transition which makes a broker
        // eligible in the first place. Extracting the decision without the
        // transition is what broke it.
        for (uint8_t s = 0; s < OFFBAND_MAX_BROKERS; ++s) {
            if (!cand[s].eligible) continue;   // winners already cleared above
            uint32_t biased = now + static_cast<uint32_t>(s) * 1000U;
            (void)brokers_[s].tryConnect(biased, /*budget_ok=*/false);
        }
    }
    worker_task_ = nullptr;
    vTaskDelete(nullptr);
}
#endif  // ARDUINO && ESP_PLATFORM

// ---------------------------------------------------------------------------
// Counters
// ---------------------------------------------------------------------------
uint8_t MqttBrokerPool::configuredCount() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < OFFBAND_MAX_BROKERS; ++i) {
        if (brokers_[i].isConfigured()) n++;
    }
    return n;
}

uint8_t MqttBrokerPool::enabledCount() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < OFFBAND_MAX_BROKERS; ++i) {
        if (brokers_[i].isConfigured() && brokers_[i].config().enabled) n++;
    }
    return n;
}

uint8_t MqttBrokerPool::upCount() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < OFFBAND_MAX_BROKERS; ++i) {
        if (brokers_[i].runtime().state == BrokerState::Up) n++;
    }
    return n;
}

// #173: UPPERCASE hex of the device's own pubkey -- the connect-time default for a
// broker's jwt_owner (#95). Renders "" when the identity is unset or on host builds
// (no identity_), so the caller simply omits jwt_owner_resolved in that case.
void MqttBrokerPool::deviceOwnerHex(char* out, size_t out_len) const {
    if (out == nullptr || out_len == 0) return;
    out[0] = '\0';
#if defined(ARDUINO)
    if (identity_ == nullptr || out_len < 2 * PUB_KEY_SIZE + 1) return;
    for (size_t i = 0; i < PUB_KEY_SIZE; ++i) {
        snprintf(&out[i * 2], 3, "%02X", identity_->pub_key[i]);
    }
    out[2 * PUB_KEY_SIZE] = '\0';
#endif
}

}  // namespace offband
