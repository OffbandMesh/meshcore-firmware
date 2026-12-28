#include "WifiMqttTransport.h"

#if defined(ENABLE_WIFI_TELEMETRY) && defined(ESP32)

// Local debug macro: independent of MESH_DEBUG so telemetry diagnostics
// remain available even when the repeater env compiles with MESH_DEBUG off
// for power. Override at build time with -D WIFI_TELEMETRY_DEBUG=0 once
// the module is stable.
#ifndef WIFI_TELEMETRY_DEBUG
#define WIFI_TELEMETRY_DEBUG 1
#endif

#if WIFI_TELEMETRY_DEBUG
  #define WIFI_TEL_DBG(fmt, ...) do { Serial.printf("[WTEL] " fmt "\n", ##__VA_ARGS__); } while (0)
#else
  #define WIFI_TEL_DBG(fmt, ...) do {} while (0)
#endif

// #2232: one line per station Wi-Fi event, with its reason and timing, always on
// (it is logged regardless of WIFI_TELEMETRY_DEBUG). #2377: the Arduino WiFi
// event task only records the event; loop() formats it on loopTask and sends it
// through MeshLog, so it reaches the capture ring and caplog forward, not only
// the console. The track's counters are written only on the event task;
// begin_ms/end_ms are written on loopTask and copied into the record on the
// event task, at worst one call stale, which is harmless for a diagnostic.
#include "WifiEventLog.h"
#include "MeshLog.h"
static offband::WifiEventTrack s_wtrack;

static void wifiEventLine(offband::WifiEv ev, uint8_t reason, int rssi) {
    offband::wifiEventQueue().push(
        offband::wifiEventCapture(s_wtrack, ev, millis(), reason, rssi));
}

// Formats and logs every queued station event. loopTask only. Bounded to one
// queue's worth per pass, so a burst of events can never hold loopTask.
static void drainWifiEvents() {
    auto& q = offband::wifiEventQueue();
    offband::WifiEventRecord r;
    char line[200];
    const uint32_t now = millis();
    for (size_t i = 0; i < offband::kWifiEventQueueDepth && q.pop(r); ++i) {
        if (offband::formatWifiEventRecord(line, sizeof(line), r) <= 0) continue;
        const uint8_t level = (r.ev == offband::WifiEv::Disconnected || r.ev == offband::WifiEv::LostIp)
                                  ? MLOG_ERROR : MLOG_DEBUG;
        // mesh_log_line() adds the [millis] stamp; no second one here.
        const uint32_t queued = offband::wifiEventQueuedMs(now, r.at_ms);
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

static void onWifiEvent(arduino_event_id_t id, arduino_event_info_t info) {
    switch (id) {
        case ARDUINO_EVENT_WIFI_STA_START:     wifiEventLine(offband::WifiEv::StaStart, 0, 0); break;
        case ARDUINO_EVENT_WIFI_STA_CONNECTED: wifiEventLine(offband::WifiEv::StaConnected, 0, WiFi.RSSI()); break;
        case ARDUINO_EVENT_WIFI_STA_GOT_IP:    wifiEventLine(offband::WifiEv::GotIp, 0, 0); break;
        case ARDUINO_EVENT_WIFI_STA_LOST_IP:   wifiEventLine(offband::WifiEv::LostIp, 0, 0); break;
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
            wifiEventLine(offband::WifiEv::Disconnected,
                          (uint8_t)info.wifi_sta_disconnected.reason, 0);
            break;
        case ARDUINO_EVENT_WIFI_STA_STOP:      wifiEventLine(offband::WifiEv::StaStop, 0, 0); break;
        default: break;
    }
}

// Singleton-instance pointer for the PubSubClient C-callback trampoline.
// Only one WifiMqttTransport exists per device; this is a safe assumption
// for the embedded use case and avoids the complexity of std::function or
// per-instance callback registration.
WifiMqttTransport* WifiMqttTransport::_instance = nullptr;

WifiMqttTransport::WifiMqttTransport(const char* ssid,
                                       const char* password,
                                       const char* mqtt_host,
                                       uint16_t mqtt_port,
                                       const char* mqtt_user,
                                       const char* mqtt_pass,
                                       const char* client_id)
    : _mqtt_port(0),
      _client_id(client_id),
      _mqtt(_wifi_client) {
    // #20: copy, never alias. See the member declarations for why.
    _ssid[0] = _password[0] = _mqtt_host[0] = '\0';
    _mqtt_user[0] = _mqtt_pass[0] = '\0';
    setCredentials(ssid, password, mqtt_host, mqtt_port, mqtt_user, mqtt_pass);

    _mqtt.setBufferSize(WIFI_TELEMETRY_PAYLOAD_MAX + WIFI_TELEMETRY_TOPIC_MAX + 32);

    // Register singleton + PubSubClient callback trampoline (per issue #86).
    // If a second WifiMqttTransport is ever constructed, the most recent one
    // wins; not expected to happen but logged via debug if it does.
    if (_instance != nullptr) {
        WIFI_TEL_DBG("ctor: WARNING - _instance already set; replacing (multi-instance not supported)");
    }
    _instance = this;
    _mqtt.setCallback(&WifiMqttTransport::pubsubTrampoline);
}

// #20: adopt credentials, reporting whether anything actually changed.
bool WifiMqttTransport::setCredentials(const char* ssid, const char* password,
                                       const char* mqtt_host, uint16_t mqtt_port,
                                       const char* mqtt_user, const char* mqtt_pass) {
    // Copy one field, reporting change. Truncation is a caller bug (see header);
    // it is still bounded here so a bad caller cannot overrun.
    auto adopt = [](char* dest, size_t dest_size, const char* src) -> bool {
        if (src == nullptr) src = "";
        if (strncmp(dest, src, dest_size - 1) == 0 && strlen(src) < dest_size) {
            return false;
        }
        strncpy(dest, src, dest_size - 1);
        dest[dest_size - 1] = '\0';
        return true;
    };

    bool changed = false;
    // Deliberately NOT short-circuiting: every field must be adopted even when
    // an earlier one already reported a change.
    changed |= adopt(_ssid,      sizeof(_ssid),      ssid);
    changed |= adopt(_password,  sizeof(_password),  password);
    changed |= adopt(_mqtt_host, sizeof(_mqtt_host), mqtt_host);
    changed |= adopt(_mqtt_user, sizeof(_mqtt_user), mqtt_user);
    changed |= adopt(_mqtt_pass, sizeof(_mqtt_pass), mqtt_pass);
    if (mqtt_port != _mqtt_port) {
        _mqtt_port = mqtt_port;
        changed = true;
    }
    return changed;
}

// #913: advance the bring-up by ONE step and return. Never waits.
//
// This used to block the Arduino loop task for up to ~20 s (15 s WiFi + 5 s
// MQTT). `delay()` is `vTaskDelay()`, so it yielded rather than spinning -- but
// it was the LOOP TASK yielding, and while it slept in here `mesh::Mesh::loop()`
// did not run, so `Dispatcher::checkRecv()` did not run and the LoRa receiver
// was unserviced. Measured on ST-P: a 28.2 s hole in received traffic
// containing two WiFi cycles (#910), seen from a client as a command that never
// gets a reply (#893).
//
// The decision logic lives in LinkStateMachine.h: pure, Arduino-free, and
// host-tested including both timeout boundaries. This function is only the
// side effects.
bool WifiMqttTransport::begin() {
    offband::LinkInputs in;
    in.wifi_connected = (WiFi.status() == WL_CONNECTED);
    in.mqtt_connected = _mqtt.connected();
    in.phase_elapsed_ms = millis() - _phase_started_ms;
    // 0 means 'never attempted', which must read as due -- otherwise the
    // very first MQTT retry would be gated behind a cadence that has no
    // start point.
    in.ms_since_last_mqtt_attempt =
        (_last_mqtt_attempt_ms == 0) ? offband::kMqttRetryIntervalMs
                                     : (millis() - _last_mqtt_attempt_ms);
    in.stop_requested = false;

    const offband::LinkTick t = offband::linkTick(_link, in);
    if (t.phase_changed) _phase_started_ms = millis();
    _link = t.state;

    switch (t.action) {
        case offband::LinkAction::StartWifi:
            // #2232: the caller's return address, decodable with addr2line
            // against the image's ELF, says which trigger started this join.
            mesh_log_print(MLOG_DEBUG, "[WIFI] begin from=%p link_was=%d status=%d\n",
                           __builtin_return_address(0), (int)_link, (int)WiFi.status());
            WIFI_TEL_DBG("begin: connecting WiFi...");
            startWifi();
            break;
        case offband::LinkAction::StartMqtt:
            WIFI_TEL_DBG("begin: WiFi connected, IP=%s RSSI=%d",
                         WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
            tryMqttConnect();
            break;
        case offband::LinkAction::ReportReady:
            WIFI_TEL_DBG("begin: MQTT connected to %s:%u", _mqtt_host, _mqtt_port);
            break;
        case offband::LinkAction::Teardown:
            // Reached only on a timeout. The state machine does NOT self-retry;
            // the 5-minute telemetry schedule owns the retry cadence.
            WIFI_TEL_DBG("begin: link FAILED (mqtt state=%d)", _last_mqtt_state);
            end();
            break;
        case offband::LinkAction::None:
            // Still connecting, inside budget. Do NOTHING -- and crucially, do
            // not wait. The caller returns to loop() and the mesh keeps running.
            //
            // An earlier version retried tryMqttConnect() here whenever WiFi was
            // up and MQTT was not. That ignored the machine's decision to wait
            // and produced an un-throttled retry loop: once callers drive this
            // from loop(), that is a blocking TCP connect on every pass against
            // a broker that is down. The retry cadence now lives in the state
            // machine (kMqttRetryIntervalMs) and arrives as StartMqtt.
            break;
    }
    return _link == offband::LinkState::Ready;
}

void WifiMqttTransport::end() {
    // #2232: every teardown is on the record with its caller, so a station leave
    // can be matched to the end() that caused it, or shown to have none.
    s_wtrack.end_ms = millis();
    mesh_log_print(MLOG_DEBUG, "[WIFI] end from=%p link=%d status=%d mqtt=%d\n",
                   __builtin_return_address(0), (int)_link, (int)WiFi.status(),
                   (int)_mqtt.connected());
    if (_before_teardown != nullptr) _before_teardown();   // #2232: WiFi still up here
    if (_mqtt.connected()) {
        // Let PubSubClient flush any pending writes before we tear down TCP.
        _mqtt.loop();
        _mqtt.disconnect();
    }
    WiFi.disconnect(true);  // also disable WiFi radio
    WiFi.mode(WIFI_OFF);

    // #913: reset the state machine. WITHOUT THIS THE TRANSPORT HANGS FOREVER.
    // The machine deliberately never leaves Failed on its own (self-retry would
    // hammer a down access point), so the caller clears it by tearing down. If
    // end() left _link == Failed, the radio would be off, every later begin()
    // would do nothing, and telemetry would be dead until a power cycle.
    // Found by adversarial review.
    _link = offband::LinkState::Idle;
    _phase_started_ms = millis();
    _last_mqtt_attempt_ms = 0;

    WIFI_TEL_DBG("end: WiFi + MQTT torn down");
}

bool WifiMqttTransport::isReady() {
    return (WiFi.status() == WL_CONNECTED) && _mqtt.connected();
}

bool WifiMqttTransport::publish(const char* topic, const char* payload, bool retain) {
    if (!isReady()) {
        WIFI_TEL_DBG("publish: transport not ready (wifi=%d mqtt=%d)",
                     (int)(WiFi.status() == WL_CONNECTED),
                     (int)_mqtt.connected());
        return false;
    }
    bool ok = _mqtt.publish(topic, payload, retain);
    if (!ok) {
        WIFI_TEL_DBG("publish: FAILED topic=%s len=%u state=%d",
                     topic, (unsigned)strlen(payload), _mqtt.state());
    }
    return ok;
}

void WifiMqttTransport::loop() {
    drainWifiEvents();   // #2377: every pass, Wi-Fi up or down, so a leave is logged promptly
    if (_mqtt.connected()) {
        _mqtt.loop();
    }
}

// #913: kick WiFi off and RETURN. No wait.
//
// WiFi.begin() is genuinely asynchronous -- it hands the request to the ESP-IDF
// WiFi task and returns; progress is observed by polling WiFi.status(). The
// state machine does that polling across loop() passes, so the 15 s wait that
// used to sit on the loop task is now ZERO blocking.
void WifiMqttTransport::startWifi() {
    if (WiFi.status() == WL_CONNECTED) return;
    static bool events_registered = false;
    if (!events_registered) {
        WiFi.onEvent(onWifiEvent);   // #2232: before the first join, so none is missed
        events_registered = true;
    }
    s_wtrack.begin_ms = millis();
    WiFi.mode(WIFI_STA);
    WiFi.begin(_ssid, _password);
}

// ---- Subscribe / message-callback API (issue #86) ----

bool WifiMqttTransport::subscribe(const char* topic, uint8_t qos) {
    if (!isReady()) {
        WIFI_TEL_DBG("subscribe: transport not ready, topic=%s", topic);
        return false;
    }
    bool ok = _mqtt.subscribe(topic, qos);
    if (!ok) {
        WIFI_TEL_DBG("subscribe: FAILED topic=%s qos=%u state=%d",
                     topic, (unsigned)qos, _mqtt.state());
    } else {
        WIFI_TEL_DBG("subscribe: ok topic=%s qos=%u", topic, (unsigned)qos);
    }
    return ok;
}

void WifiMqttTransport::setMessageCallback(MessageCallback cb, void* user_data) {
    _user_cb = cb;
    _user_cb_data = user_data;
}

// Static trampoline. PubSubClient delivers an incoming message via this C
// function pointer; we dispatch back through the singleton instance to the
// user-supplied callback with the original user_data context.
void WifiMqttTransport::pubsubTrampoline(char* topic, uint8_t* payload, unsigned int length) {
    if (_instance == nullptr) return;
    if (_instance->_user_cb == nullptr) {
        WIFI_TEL_DBG("trampoline: no user callback registered, dropping topic=%s len=%u",
                     topic, length);
        return;
    }
    _instance->_user_cb(topic,
                         (const uint8_t*)payload,
                         (size_t)length,
                         _instance->_user_cb_data);
}

// #913: ONE bounded attempt, then return. The retry loop is gone.
//
// HONEST LIMITATION, recorded rather than glossed: PubSubClient::connect()
// performs a BLOCKING TCP connect and exposes no asynchronous form, so unlike
// WiFi this cannot be reduced to zero blocking. What it can be is BOUNDED --
// setSocketTimeout() caps a single attempt, and the state machine retries
// across loop() passes within its 5 s budget instead of sitting in a
// `while (!ok) { ...; delay(500); }` loop.
//
// Net effect on the defect: the worst-case loop stall drops from ~20 s (15 s
// WiFi + 5 s MQTT, both fully on the loop task) to roughly one socket timeout.
// The remaining stall is the subject of the residual note in the design record.
bool WifiMqttTransport::tryMqttConnect() {
    if (_mqtt.connected()) {
        _last_mqtt_state = _mqtt.state();
        return true;
    }

    _mqtt.setServer(_mqtt_host, _mqtt_port);
    // Explicit, not left to the library default: the default is generous
    // (seconds) and is exactly the kind of unstated assumption that produced
    // this defect. Bounded here so one attempt cannot dominate a loop pass.
    _mqtt.setSocketTimeout(kMqttSocketTimeoutSec);
    _last_mqtt_attempt_ms = millis();   // stamp BEFORE the attempt: the
                                        // cadence must count from when we
                                        // started, not when we gave up.

    const bool ok = (_mqtt_user && _mqtt_user[0])
                        ? _mqtt.connect(_client_id, _mqtt_user, _mqtt_pass)
                        : _mqtt.connect(_client_id);
    _last_mqtt_state = _mqtt.state();
    return ok;
}

#endif // ENABLE_WIFI_TELEMETRY && ESP32
