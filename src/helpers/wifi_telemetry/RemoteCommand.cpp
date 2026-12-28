/**
 * RemoteCommand.cpp - implementation. See header for full design comments.
 *
 * Per issue #86 / LoRa-xci. Implements an MQTT-triggered command handler
 * with defense-in-depth security (broker auth + shared secret + rate limit
 * + safety-log forensic record).
 */
#include "RemoteCommand.h"

#if defined(ENABLE_WIFI_TELEMETRY) && defined(ESP32)

#include <ArduinoJson.h>
#include <cstring>
#include <helpers/TelemetryCredential.h>   // #20: offband::secretMatches / authSecretUsable

// #20: OTA_TRIGGER_SECRET is no longer required at build time, and this used to
// be a hard #error demanding it. The secret is runtime state now
// (`set telemetry.cmd.secret`, RemoteCommandCallbacks::authSecret), because a
// build-time secret is exactly what kept heltec_v4_repeater_telemetry out of
// every release.
//
// Nothing replaces the #error, and nothing needs to: a build that carries no
// secret is not insecure, it is inert. authSecretUsable() refuses every remote
// command until an operator provisions one, which is the correct state for an
// image a stranger just downloaded.

// Event types - kept in sync with MeshCore.h's SafetyEventType enum
// (mesh::EVT_REMOTE_CMD_ACCEPTED = 11, mesh::EVT_REMOTE_CMD_REJECTED = 12,
// added 2026-05-16 per issue #86). Logged via callbacks->logSafetyEvent.
// NOTE: numeric values are wire-format for NVS-stored safety log entries
// and must never be renumbered.
static constexpr uint8_t EVT_REMOTE_CMD_ACCEPTED = 11;
static constexpr uint8_t EVT_REMOTE_CMD_REJECTED = 12;

// ---------------------------------------------------------------------------
// Per-action rate-limit minimum interval (milliseconds).
// Index by static_cast<uint8_t>(RemoteCmd).
// ---------------------------------------------------------------------------
const uint32_t RemoteCommandHandler::kRateLimitMs[kRateLimitSlots] = {
    0,            // UNKNOWN (unused)
    5 * 60 * 1000,   // OTA_ENABLE        - 5 min between attempts
    60 * 1000,       // OTA_DISABLE       - 1 min
    60 * 1000,       // OTA_STATUS        - 1 min (read-only but still rate-limit)
    60 * 1000,       // WIFI_KEEPALIVE    - 1 min
    60 * 1000,       // REBOOT            - 1 min
    30 * 1000,       // SAFETY_LOG_DUMP   - 30 sec (read-only, lighter rate-limit)
    1000,            // CLI (#538)        - 1 sec; allows a config sequence, blocks flooding
};

// ---------------------------------------------------------------------------
// Constant-time string compare. Avoids timing oracle on secret length / contents.
// length of `expected` is treated as known (compile-time constant); we use it
// as the canonical iteration count to avoid revealing the candidate's length
// via the compare phase. Length mismatch is short-circuited (the length of
// the expected secret is not a secret).
// ---------------------------------------------------------------------------
// #20: the comparison lives in helpers/TelemetryCredential.h as
// offband::secretMatches, so the rule that decides whether a stranger may start
// an OTA is covered by host tests instead of being a static in an Arduino-only
// translation unit. Both call sites below use it directly.
//
// A local shim taking the old four-argument signature was tried and removed: it
// ignored its exp_len, which reads as though a caller may pass a bounded,
// non-NUL-terminated expected buffer when the implementation strlen()s it.

// ---------------------------------------------------------------------------
// Map action string -> enum. Strict whitelist; UNKNOWN if no match.
// ---------------------------------------------------------------------------
static RemoteCmd parseActionString(const char* s)
{
    if (!s) return RemoteCmd::UNKNOWN;
    if (strcmp(s, "ota_enable")      == 0) return RemoteCmd::OTA_ENABLE;
    if (strcmp(s, "ota_disable")     == 0) return RemoteCmd::OTA_DISABLE;
    if (strcmp(s, "ota_status")      == 0) return RemoteCmd::OTA_STATUS;
    if (strcmp(s, "wifi_keepalive")  == 0) return RemoteCmd::WIFI_KEEPALIVE;
    if (strcmp(s, "reboot")          == 0) return RemoteCmd::REBOOT;
    if (strcmp(s, "safety_log_dump") == 0) return RemoteCmd::SAFETY_LOG_DUMP;
    if (strcmp(s, "cli")             == 0) return RemoteCmd::CLI;
    return RemoteCmd::UNKNOWN;
}

static const char* actionToString(RemoteCmd a)
{
    switch (a) {
        case RemoteCmd::OTA_ENABLE:      return "ota_enable";
        case RemoteCmd::OTA_DISABLE:     return "ota_disable";
        case RemoteCmd::OTA_STATUS:      return "ota_status";
        case RemoteCmd::WIFI_KEEPALIVE:  return "wifi_keepalive";
        case RemoteCmd::REBOOT:          return "reboot";
        case RemoteCmd::SAFETY_LOG_DUMP: return "safety_log_dump";
        case RemoteCmd::CLI:             return "cli";
        default:                         return "unknown";
    }
}

static const char* rejectReasonString(RemoteCmdReject r)
{
    switch (r) {
        case RemoteCmdReject::PARSE_FAIL:     return "parse_fail";
        case RemoteCmdReject::UNKNOWN_ACTION: return "unknown_action";
        case RemoteCmdReject::AUTH_FAIL:      return "auth_fail";
        case RemoteCmdReject::RATE_LIMITED:   return "rate_limited";
        case RemoteCmdReject::OVERSIZED:      return "oversized";
        case RemoteCmdReject::INTERNAL_ERROR: return "internal_error";
        default:                              return "unknown";
    }
}

// ---------------------------------------------------------------------------
// Constructor + topic builders
// ---------------------------------------------------------------------------
RemoteCommandHandler::RemoteCommandHandler(const char* node_id,
                                            const char* mqtt_prefix,
                                            RemoteCommandCallbacks& callbacks)
    : _node_id(node_id),
      _mqtt_prefix(mqtt_prefix),
      _callbacks(callbacks)
{
    memset(_last_accept_ms, 0, sizeof(_last_accept_ms));
}

void RemoteCommandHandler::buildCmdTopic(char* buf, size_t buflen) const
{
    snprintf(buf, buflen, "%s/%s/cmd", _mqtt_prefix, _node_id);
}

void RemoteCommandHandler::buildResponseTopic(char* buf, size_t buflen) const
{
    snprintf(buf, buflen, "%s/%s/cmd/response", _mqtt_prefix, _node_id);
}

// ---------------------------------------------------------------------------
// onMessage - top-level entry point. Parses, validates, dispatches.
// ---------------------------------------------------------------------------
bool RemoteCommandHandler::onMessage(const uint8_t* payload, size_t len,
                                      bool (*publish_response)(const char*, const char*, void*),
                                      void* publish_user_data)
{
    // MQTT path: parse + auth check + execute. Auth check is the anti-oracle
    // silent-fail variety appropriate for an MQTT broker where any
    // subscriber-capable peer could publish to the cmd topic.
    if (len == 0 || len > kInPayloadMax) {
        publishReject(RemoteCmdReject::OVERSIZED, RemoteCmd::UNKNOWN, 0,
                      publish_response, publish_user_data);
        return false;
    }

    RemoteCommandRequest req;
    req.cmd_id = 0;  // MQTT path has no server-assigned cmd_id
    if (!parse(payload, len, req)) {
        publishReject(RemoteCmdReject::PARSE_FAIL, RemoteCmd::UNKNOWN, 0,
                      publish_response, publish_user_data);
        return false;
    }

    if (req.action == RemoteCmd::UNKNOWN) {
        publishReject(RemoteCmdReject::UNKNOWN_ACTION, req.action, 0,
                      publish_response, publish_user_data);
        return false;
    }

    // Auth check - constant-time. Re-deserialize for the auth field; parse()
    // doesn't carry it out (security-sensitive value, handled locally to a
    // single parse-and-check for auditability).
    JsonDocument doc;
    if (deserializeJson(doc, payload, len)) {
        publishReject(RemoteCmdReject::INTERNAL_ERROR, req.action, 0,
                      publish_response, publish_user_data);
        return false;
    }
    const char* auth_ptr = doc["auth"];
    size_t auth_len = auth_ptr ? strlen(auth_ptr) : 0;
    const char* expected = _callbacks.authSecret();   // #20: runtime, not a macro

    // An unprovisioned node rejects everything. secretMatches refuses an unset
    // or too-short secret itself; logged like any other auth failure and silent
    // on the wire, so it is not an oracle for "no secret set here" either.
    if (!auth_ptr || !offband::secretMatches(auth_ptr, auth_len, expected)) {
        // SILENT - anti-oracle. Log only.
        char detail[64];
        snprintf(detail, sizeof(detail), "auth_fail:%s", actionToString(req.action));
        _callbacks.logSafetyEvent(EVT_REMOTE_CMD_REJECTED, detail);
        return false;
    }

    return executeAuthenticated(req, publish_response, publish_user_data);
}

// ---------------------------------------------------------------------------
// onHttpCmd - HTTP cmd-relay path (Strycher/LoRa#188 / H3).
// Skips in-payload auth (HTTP layer authed via bearer header). Extracts
// cmd_id from JSON for response correlation. publish_response callback is
// expected to POST to /devices/<node>/responses; the response_topic
// parameter is unused on the HTTP path.
// ---------------------------------------------------------------------------
bool RemoteCommandHandler::onHttpCmd(JsonObject cmd_obj,
                                       bool (*publish_response)(const char*, const char*, void*),
                                       void* publish_user_data)
{
    RemoteCommandRequest req;

    if (!parseFromJson(cmd_obj, req)) {
        // Couldn't extract action. cmd_id was populated by parseFromJson
        // (always set first) so we can still correlate the response.
        publishReject(RemoteCmdReject::PARSE_FAIL, RemoteCmd::UNKNOWN, req.cmd_id,
                      publish_response, publish_user_data);
        return false;
    }

    if (req.action == RemoteCmd::UNKNOWN) {
        publishReject(RemoteCmdReject::UNKNOWN_ACTION, req.action, req.cmd_id,
                      publish_response, publish_user_data);
        return false;
    }

    // NO auth check here. HTTP transport authed via Authorization header
    // before this cmd was delivered to us.
    return executeAuthenticated(req, publish_response, publish_user_data);
}

// ---------------------------------------------------------------------------
// parseFromJson - extract cmd fields from a JsonObject (HTTP path).
// Shape from server: {cmd_id, ts_queued, action, params: {window_sec, ...}}
// Sets out.cmd_id BEFORE any field validation so reject responses
// downstream can correlate even on parse failure.
// ---------------------------------------------------------------------------
bool RemoteCommandHandler::parseFromJson(JsonObject cmd_obj, RemoteCommandRequest& out)
{
    out.cmd_id = cmd_obj["cmd_id"] | 0;
    out.action = RemoteCmd::UNKNOWN;
    out.window_sec = 600;

    const char* action_str = cmd_obj["action"];
    if (!action_str) return false;
    out.action = parseActionString(action_str);

    // window_sec preferred from params object (HTTP cmd shape); fall back
    // to top-level for any sender that flattens.
    JsonVariant params = cmd_obj["params"];
    if (!params.isNull() && params.is<JsonObject>()) {
        JsonObject params_obj = params.as<JsonObject>();
        if (!params_obj["window_sec"].isNull()) {
            out.window_sec = params_obj["window_sec"].as<unsigned long>();
        }
    } else if (!cmd_obj["window_sec"].isNull()) {
        out.window_sec = cmd_obj["window_sec"].as<unsigned long>();
    }

    // #538: CLI line for RemoteCmd::CLI -- prefer params.cmd, fall back to a
    // top-level cmd for flattened senders. Empty for every other action.
    out.cli_cmd[0] = '\0';
    const char* cli = nullptr;
    if (!params.isNull() && params.is<JsonObject>()) {
        cli = params.as<JsonObject>()["cmd"];
    }
    if (cli == nullptr) cli = cmd_obj["cmd"];
    if (cli != nullptr) {
        strncpy(out.cli_cmd, cli, sizeof(out.cli_cmd) - 1);
        out.cli_cmd[sizeof(out.cli_cmd) - 1] = '\0';
    }
    return true;
}

// ---------------------------------------------------------------------------
// executeAuthenticated - shared post-auth path used by both onMessage (after
// MQTT in-payload auth) and onHttpCmd (after HTTP-layer auth). Handles
// rate-limit, window clamp, accept-log, dispatch.
// ---------------------------------------------------------------------------
bool RemoteCommandHandler::executeAuthenticated(RemoteCommandRequest& req,
                                                   bool (*publish_response)(const char*, const char*, void*),
                                                   void* publish_user_data)
{
    uint32_t now = millis();
    if (!rateLimitOk(req.action, now)) {
        publishReject(RemoteCmdReject::RATE_LIMITED, req.action, req.cmd_id,
                      publish_response, publish_user_data);
        char detail[64];
        snprintf(detail, sizeof(detail), "rate_limited:%s", actionToString(req.action));
        _callbacks.logSafetyEvent(EVT_REMOTE_CMD_REJECTED, detail);
        return false;
    }

    if (req.window_sec < 60)     req.window_sec = 60;
    if (req.window_sec > 1800)   req.window_sec = 1800;

    recordAccept(req.action, now);

    char accept_detail[64];
    snprintf(accept_detail, sizeof(accept_detail), "%s:%lus",
             actionToString(req.action), (unsigned long)req.window_sec);
    _callbacks.logSafetyEvent(EVT_REMOTE_CMD_ACCEPTED, accept_detail);

    dispatch(req, publish_response, publish_user_data);
    return true;
}

// ---------------------------------------------------------------------------
// parse - JSON deserialize + field extraction. Returns false on any error.
// On success, fills `out` with action enum (may be UNKNOWN) and window_sec.
// ---------------------------------------------------------------------------
bool RemoteCommandHandler::parse(const uint8_t* payload, size_t len,
                                  RemoteCommandRequest& out)
{
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload, len);
    if (err) return false;

    const char* action_str = doc["action"];
    if (!action_str) return false;
    out.action = parseActionString(action_str);

    // window_sec: optional. Default 600. Out-of-range values caught by
    // clamping in onMessage().
    uint32_t window_default = 600;
    out.window_sec = doc["window_sec"] | window_default;

    // #538: CLI line for RemoteCmd::CLI (flat MQTT shape). Empty otherwise.
    out.cli_cmd[0] = '\0';
    const char* cli = doc["cmd"];
    if (cli != nullptr) {
        strncpy(out.cli_cmd, cli, sizeof(out.cli_cmd) - 1);
        out.cli_cmd[sizeof(out.cli_cmd) - 1] = '\0';
    }

    // auth not extracted here - re-extracted in onMessage for the
    // constant-time compare. Keeping the auth handling localized makes
    // the security-sensitive code path obvious to a reviewer.
    return true;
}

// ---------------------------------------------------------------------------
// authMatches helper - not currently used externally; constant-time compare
// is inlined into onMessage where the secret has clear lifecycle.
// Kept declared in header for testability / future split.
// ---------------------------------------------------------------------------
bool RemoteCommandHandler::authMatches(const char* candidate, size_t candidate_len)
{
    // #20: runtime secret, and secretMatches refuses an unset or too-short one.
    return offband::secretMatches(candidate, candidate_len,
                                  _callbacks.authSecret());
}

// ---------------------------------------------------------------------------
// rateLimitOk - returns true if action is permitted now (not within
// rate-limit window from previous accept).
// ---------------------------------------------------------------------------
bool RemoteCommandHandler::rateLimitOk(RemoteCmd action, uint32_t now_ms)
{
    uint8_t idx = static_cast<uint8_t>(action);
    if (idx >= kRateLimitSlots) return false;
    uint32_t last = _last_accept_ms[idx];
    if (last == 0) return true;  // never accepted before
    uint32_t min_interval = kRateLimitMs[idx];
    uint32_t since = now_ms - last;  // wraps cleanly on uint32 overflow
    return since >= min_interval;
}

void RemoteCommandHandler::recordAccept(RemoteCmd action, uint32_t now_ms)
{
    uint8_t idx = static_cast<uint8_t>(action);
    if (idx < kRateLimitSlots) {
        _last_accept_ms[idx] = now_ms;
        if (_last_accept_ms[idx] == 0) _last_accept_ms[idx] = 1; // avoid 0 collision with "never"
    }
}

// ---------------------------------------------------------------------------
// dispatch - route to action handler, build response, publish.
// ---------------------------------------------------------------------------
void RemoteCommandHandler::dispatch(const RemoteCommandRequest& req,
                                     bool (*publish_response)(const char*, const char*, void*),
                                     void* user_data)
{
    char response_topic[128];
    buildResponseTopic(response_topic, sizeof(response_topic));

    // Build response JSON manually with snprintf - keeps the response
    // builder simple and avoids any JSON-library output overhead.
    static char out_buf[kOutPayloadMax];

    bool action_ok = true;
    char status_str[16] = "ok";
    char message[160] = "";
    char data_json[512] = "{}";

    switch (req.action) {
    case RemoteCmd::OTA_ENABLE: {
        bool wifi_ok = _callbacks.wifiOn(req.window_sec);
        if (!wifi_ok) {
            action_ok = false;
            strcpy(status_str, "error");
            strcpy(message, "wifi_on failed");
            break;
        }
        char ota_url[kUrlBufMax];
        bool ota_ok = _callbacks.otaStart(ota_url, sizeof(ota_url));
        if (!ota_ok) {
            action_ok = false;
            strcpy(status_str, "error");
            strcpy(message, "ota_start failed (wifi up, ota not)");
            break;
        }
        snprintf(message, sizeof(message),
                 "OTA endpoint up for %lus", (unsigned long)req.window_sec);
        snprintf(data_json, sizeof(data_json),
                 "{\"ota_url\":\"%s\",\"window_sec\":%lu}",
                 ota_url, (unsigned long)req.window_sec);
        break;
    }
    case RemoteCmd::OTA_DISABLE: {
        _callbacks.otaStop();
        _callbacks.wifiOff();
        strcpy(message, "OTA endpoint stopped, WiFi off");
        break;
    }
    case RemoteCmd::OTA_STATUS: {
        char status_buf[160];
        if (_callbacks.getOtaStatus(status_buf, sizeof(status_buf))) {
            snprintf(message, sizeof(message), "%s", status_buf);
            snprintf(data_json, sizeof(data_json),
                     "{\"status_text\":\"%s\"}", status_buf);
        } else {
            strcpy(message, "OTA status not available");
        }
        break;
    }
    case RemoteCmd::WIFI_KEEPALIVE: {
        bool wifi_ok = _callbacks.wifiOn(req.window_sec);
        if (!wifi_ok) {
            action_ok = false;
            strcpy(status_str, "error");
            strcpy(message, "wifi_on failed");
            break;
        }
        snprintf(message, sizeof(message),
                 "WiFi keepalive %lus", (unsigned long)req.window_sec);
        break;
    }
    case RemoteCmd::REBOOT: {
        // Schedule reboot with delay; response gets published first.
        _callbacks.rebootAfter(2000);
        strcpy(message, "Rebooting in 2 seconds");
        break;
    }
    case RemoteCmd::SAFETY_LOG_DUMP: {
        // Issue #206: log_buf is `static` (BSS-allocated, not stack) because
        // the arduino-esp32 loopTask default stack is only 8192 bytes; a 4 KB
        // stack allocation plus ~800B of other dispatch() locals plus the
        // call-chain frames above (HTTPClient + JsonDocument in cmd-poll path)
        // blew the stack budget and panicked the device. See PR #5 fix.
        static char log_buf[kOutSafetyLogMax];
        _callbacks.getSafetyLog(log_buf, sizeof(log_buf));

        // Issue #217: truncate to leave headroom for JSON escape expansion +
        // structural overhead inside the 512-byte data_json. 400 input bytes
        // is conservative; we signal truncation via data.truncated=true so
        // the consumer knows it's an excerpt.
        //
        // NOTE: this only detects truncation imposed HERE by our 400-cap. The
        // upstream callback `_callbacks.getSafetyLog(buf, buflen)` may also
        // truncate (per RemoteCommand.h: "Truncates if log exceeds buflen.")
        // but its `void` return signature provides no channel for surfacing
        // that. Detecting upstream truncation cleanly requires a callback API
        // change (return bool / out-param) -- separate follow-up issue.
        bool truncated = false;
        if (strlen(log_buf) > 400) {
            log_buf[400] = '\0';
            truncated = true;
        }

        // Issue #217: use ArduinoJson for RFC 8259-compliant escape of the
        // log content. The v1 manual escape only handled `"` and `\r` (the
        // latter by lossy in-place substitution to space), leaving literal
        // `\n` inside the resulting JSON string -- malformed JSON, rejected
        // by cmdrelay with HTTP 422. The in-place substitution pattern can
        // never do correct JSON escape because escapes EXPAND
        // (`\n` -> `\\n` is a 1-byte -> 2-byte substitution).
        //
        // ArduinoJson is already linked in this file (line 12) for inbound
        // parsing; using it on the output side too is the natural fix.
        JsonDocument doc;
        doc["log_text"] = log_buf;
        if (truncated) doc["truncated"] = true;

        size_t n = serializeJson(doc, data_json, sizeof(data_json));
        if (n == 0) {
            // serializeJson returns 0 if the destination buffer is too small
            // after escape expansion. Realistically this only happens if the
            // log content is escape-heavy (lots of control chars). Surface
            // as an error response so the consumer doesn't see a silent fail.
            action_ok = false;
            strcpy(status_str, "error");
            strcpy(message, "log dump serialization overflowed");
            strcpy(data_json, "{}");
        } else {
            strcpy(message, "Safety log dump");
        }
        break;
    }
    case RemoteCmd::CLI: {
        // #538: run the CLI line (post-auth) via the callback -> MyMesh::
        // handleCommand -> the broker-config CLI. The reply may contain newlines
        // and quotes, so it goes into `data.reply` through ArduinoJson (RFC-8259
        // escaped), exactly like SAFETY_LOG_DUMP; `message` stays a short,
        // control-char-free summary (it is snprintf'd UNescaped below).
        if (req.cli_cmd[0] == '\0') {
            action_ok = false;
            strcpy(status_str, "error");
            strcpy(message, "cli: empty command");
            break;
        }
        static char cli_reply[1024];   // static (BSS): loopTask stack budget, #206
        cli_reply[0] = '\0';
        if (!_callbacks.runCli(req.cli_cmd, cli_reply, sizeof(cli_reply))) {
            action_ok = false;
            strcpy(status_str, "error");
            strcpy(message, "cli: not available on this build");
            break;
        }
        bool truncated = false;
        if (strlen(cli_reply) > 400) { cli_reply[400] = '\0'; truncated = true; }
        JsonDocument doc;
        doc["reply"] = cli_reply;
        if (truncated) doc["truncated"] = true;
        size_t n = serializeJson(doc, data_json, sizeof(data_json));
        if (n == 0) {
            action_ok = false;
            strcpy(status_str, "error");
            strcpy(message, "cli reply serialization overflowed");
            strcpy(data_json, "{}");
        } else {
            strcpy(message, "cli executed");
        }
        break;
    }
    default:
        action_ok = false;
        strcpy(status_str, "error");
        strcpy(message, "unhandled action");
        break;
    }

    // Response payload includes cmd_id when nonzero (HTTP path correlates
    // by cmd_id; MQTT path historically didn't carry one and req.cmd_id
    // stays 0 there).
    if (req.cmd_id != 0) {
        snprintf(out_buf, sizeof(out_buf),
            "{\"cmd_id\":%lu,"
            "\"action\":\"%s\","
            "\"ts_unix\":%lu,"
            "\"status\":\"%s\","
            "\"message\":\"%s\","
            "\"data\":%s}",
            (unsigned long)req.cmd_id,
            actionToString(req.action),
            (unsigned long)(millis() / 1000),
            status_str, message, data_json);
    } else {
        snprintf(out_buf, sizeof(out_buf),
            "{\"action\":\"%s\","
            "\"ts_unix\":%lu,"
            "\"status\":\"%s\","
            "\"message\":\"%s\","
            "\"data\":%s}",
            actionToString(req.action),
            (unsigned long)(millis() / 1000),
            status_str, message, data_json);
    }

    if (publish_response) {
        publish_response(response_topic, out_buf, user_data);
    }
}

// ---------------------------------------------------------------------------
// publishReject - common path for any rejection. Logs to safety log and
// publishes a response.
// For AUTH_FAIL specifically: callers should NOT call this - the auth check
// path is silent (no publish), only logs.
// ---------------------------------------------------------------------------
void RemoteCommandHandler::publishReject(RemoteCmdReject reason, RemoteCmd action,
                                          uint32_t cmd_id,
                                          bool (*publish_response)(const char*, const char*, void*),
                                          void* user_data)
{
    char response_topic[128];
    buildResponseTopic(response_topic, sizeof(response_topic));

    char out_buf[256];
    // Include cmd_id when nonzero (HTTP path).
    if (cmd_id != 0) {
        snprintf(out_buf, sizeof(out_buf),
            "{\"cmd_id\":%lu,"
            "\"action\":\"%s\","
            "\"ts_unix\":%lu,"
            "\"status\":\"error\","
            "\"message\":\"rejected: %s\","
            "\"data\":{\"reject_reason\":\"%s\"}}",
            (unsigned long)cmd_id,
            actionToString(action),
            (unsigned long)(millis() / 1000),
            rejectReasonString(reason),
            rejectReasonString(reason));
    } else {
        snprintf(out_buf, sizeof(out_buf),
            "{\"action\":\"%s\","
            "\"ts_unix\":%lu,"
            "\"status\":\"error\","
            "\"message\":\"rejected: %s\","
            "\"data\":{\"reject_reason\":\"%s\"}}",
            actionToString(action),
            (unsigned long)(millis() / 1000),
            rejectReasonString(reason),
            rejectReasonString(reason));
    }

    if (publish_response) {
        publish_response(response_topic, out_buf, user_data);
    }

    // Log to safety log too
    char detail[64];
    snprintf(detail, sizeof(detail), "%s:%s",
             rejectReasonString(reason), actionToString(action));
    _callbacks.logSafetyEvent(EVT_REMOTE_CMD_REJECTED, detail);
}

#endif // ENABLE_WIFI_TELEMETRY && ESP32
