/**
 * WifiMqttTransport — ESP32 WiFi + MQTT publish transport.
 *
 * Use case: duty-cycled publish from a solar-powered Repeater.
 * Recommended pattern:
 *   - Call begin() just before publishing
 *   - Call publish() once (or drain a small queue)
 *   - Call end() to drop WiFi + MQTT and save power
 *
 * Target: average added current ~5 mA at 15-minute publish interval.
 *
 * Build dependencies:
 *   - Arduino-ESP32 framework (WiFi.h)
 *   - knolleary/PubSubClient (MQTT client)
 */
#pragma once

#include "WifiTelemetry.h"

#if defined(ENABLE_WIFI_TELEMETRY) && defined(ESP32)

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <PubSubClient.h>

// #913: bound on a single MQTT connect attempt, in SECONDS (PubSubClient's unit).
//
// `[verified: PubSubClient.h:34-36]` the library default is MQTT_SOCKET_TIMEOUT
// = 15, and this code never overrode it. So one `_mqtt.connect()` could block
// for ~15 s -- the old outer loop's nominal 5 s budget could not bound it,
// because the elapsed check ran only AFTER an attempt returned. Worst case was
// therefore ~15 s WiFi + ~15 s MQTT, which matches the 28.2 s stall measured on
// ST-P (#910) better than the 20 s originally estimated.
//
// 2 s is ample for a LAN broker and caps what a single attempt can cost the
// loop; the state machine retries across ticks within its own budget.
static constexpr uint16_t kMqttSocketTimeoutSec = 2;

class WifiMqttTransport : public TelemetryTransport {
public:
    // ssid/password/mqtt_* must outlive this object (typically build-flag literals).
    WifiMqttTransport(const char* ssid,
                      const char* password,
                      const char* mqtt_host,
                      uint16_t mqtt_port,
                      const char* mqtt_user,
                      const char* mqtt_pass,
                      const char* client_id);

    // #913: NON-BLOCKING. Starts or advances the bring-up by one step and
    // returns true only when the link is Ready NOW. It no longer waits, so a
    // caller must either loop until isReady() or consult linkState() to tell
    // "still connecting" from "failed".
    bool begin() override;
    void end() override;
    bool isReady() override;
    offband::LinkState linkState() override { return _link; }

    // #20: adopt a new set of credentials. Returns TRUE when any of the six
    // differs from what this object already holds.
    //
    // The caller uses that return to tear the link down, which is the whole
    // point: nothing else makes `set telemetry.mqtt.host` take effect on a node
    // that is already connected. Without it the operator re-points the broker,
    // gets OK, and the node keeps publishing to the old one until it happens to
    // reconnect -- or forever, in persistent mode.
    //
    // Over-long input is TRUNCATED here, not refused: this is the last line
    // before the radio and it cannot report to an operator. Every caller is
    // expected to have validated first (offband::assignCredential refuses), and
    // the sizes match NodePrefs exactly, so truncation means a caller bug.
    bool setCredentials(const char* ssid, const char* password,
                        const char* mqtt_host, uint16_t mqtt_port,
                        const char* mqtt_user, const char* mqtt_pass);
    bool publish(const char* topic, const char* payload, bool retain) override;
    void loop() override;

    // PubSubClient state code from last attempt, for diagnostic readout via CLI.
    // -4: timeout, -3: connection lost, -2: connect failed, -1: disconnected,
    // 0: connected, 1-5: protocol/auth errors. Returns 99 if no MQTT attempt yet.
    int getMqttState() { return _last_mqtt_state; }

    // ---- Subscribe / message-callback API (added per issue #86) ----
    // Subscribe to an MQTT topic. Must be called after begin() (MQTT must be
    // connected). Re-subscription needed after reconnect; the caller is
    // responsible for re-subscribing if the connection drops.
    // Returns false if MQTT is not connected.
    bool subscribe(const char* topic, uint8_t qos = 0);

    // C-style callback signature delivered to the registered user callback.
    // topic is NUL-terminated. payload is NOT NUL-terminated (binary-safe).
    typedef void (*MessageCallback)(const char* topic,
                                    const uint8_t* payload,
                                    size_t length,
                                    void* user_data);

    // Register a single callback to receive MQTT messages for all subscribed
    // topics. Internally bridges PubSubClient's C callback to user_data-aware
    // dispatch. Pass nullptr to clear.
    void setMessageCallback(MessageCallback cb, void* user_data);

    // #2232: called at the top of end(), while WiFi is still up, so anything
    // else using the link (the broker pool) can stop cleanly first. Without it
    // the teardown fails the pool's live connections and each burst counts as
    // a broker failure. Pass nullptr to clear.
    typedef void (*TeardownHook)();
    void setBeforeTeardown(TeardownHook hook) { _before_teardown = hook; }

private:
    TeardownHook _before_teardown = nullptr;
    // PubSubClient takes a C function pointer for incoming messages. We use a
    // static trampoline that dispatches via _instance back to the registered
    // user callback. Single-instance assumption (only one WifiMqttTransport
    // exists per device); see _instance comment.
    static void pubsubTrampoline(char* topic, uint8_t* payload, unsigned int length);
    static WifiMqttTransport* _instance;

    MessageCallback _user_cb = nullptr;
    void* _user_cb_data = nullptr;

    // #20: the transport OWNS its credentials rather than pointing at the
    // caller's buffers.
    //
    // It used to hold `const char*` into NodePrefs, which the mesh-admin CLI
    // rewrites in place. That is genuinely reentrant: _mqtt.loop() dispatches a
    // broker message through pubsubTrampoline into RemoteCommandHandler, whose
    // `cli` action calls handleCommand -> handleSetCmd, so a remote
    // `set telemetry.mqtt.host ...` rewrites the very buffer this object is
    // reading, from inside this object's own loop() call. Copies make that
    // harmless and make a credential change detectable (see setCredentials).
    //
    // Sizes mirror NodePrefs and are asserted against the caller's values.
    char _ssid[33];
    char _password[65];     // 63-char passphrase or 64-hex PSK, + NUL
    char _mqtt_host[64];
    uint16_t _mqtt_port;
    char _mqtt_user[33];
    char _mqtt_pass[65];
    const char* _client_id; // compile-time constant; not operator-settable

    WiFiClient _wifi_client;
    PubSubClient _mqtt;
    int _last_mqtt_state = 99;  // last PubSubClient state code, 99 = never attempted

    // #913: link bring-up state, advanced one step per begin() call. The
    // decision logic is in LinkStateMachine.h -- pure, Arduino-free and
    // host-tested; this class keeps only the calls that need a radio.
    offband::LinkState _link = offband::LinkState::Idle;
    uint32_t _phase_started_ms = 0;      // when the CURRENT phase began
    uint32_t _last_mqtt_attempt_ms = 0;  // rate-limits MQTT retries (#913)

    // Non-blocking: kicks WiFi off and returns immediately. WiFi.begin() is
    // genuinely asynchronous -- progress is observed via WiFi.status().
    void startWifi();

    // ONE bounded MQTT connect attempt. PubSubClient::connect() performs a
    // blocking TCP connect and cannot be made asynchronous, so it is BOUNDED
    // via setSocketTimeout() and retried across ticks instead. This is the one
    // place the loop can still stall, and only for that bound.
    bool tryMqttConnect();
};

#endif // ENABLE_WIFI_TELEMETRY && ESP32
