// src/helpers/TelemetryCredential.h
//
// #20: assigning one runtime telemetry credential (WiFi SSID / passphrase, MQTT
// host / user / password) into its NodePrefs buffer.
//
// Pure and header-only on purpose. The rule it encodes -- refuse anything too
// long, never truncate -- is the whole reason this is not an inline strncpy at
// each call site, and a rule that matters is a rule worth testing on the host
// rather than only on a board. No Arduino, no FreeRTOS, no NodePrefs: it takes
// a buffer and a string, so test/test_telemetry_creds can exercise every
// boundary without a device.
//
// WHY REFUSE RATHER THAN TRUNCATE. A truncated SSID or passphrase is still a
// well-formed string. The node accepts it, reports OK, then silently fails to
// associate -- and the operator goes looking at antennas, placement and the
// broker before suspecting the one thing that cannot be seen from the outside.
// `set syslog.host` refuses for the identical reason (#1194): a cut hostname
// resolves somewhere else and sends the logs to the wrong place.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace offband {

// Outcome of one credential assignment.
enum class CredResult : uint8_t {
  Ok = 0,           // written (possibly cleared, when value was empty)
  TooLong = 1,      // refused: nothing was written
  QuotedEmpty = 2,  // refused: value was a literal "" -- see assignCredential
  NotHexPsk = 3,    // refused: 64 chars but not a raw PSK -- see assignWifiPass
  TooShort = 4,     // refused: below a security minimum -- see assignSecret
  BadUrl = 5,       // refused: not a usable relay URL -- see assignRelayUrl
};

// The shortest remote-command secret accepted. It authenticates wifi-on, OTA
// start, reboot and arbitrary CLI over a broker, so it is a password guarding
// code execution, not a convenience string. 16 is deliberately modest: long
// enough that it cannot be a habit or a word, short enough to type once over
// serial. The existing deployments use a 32-character value.
inline constexpr size_t kTelCmdSecretMin = 16;

// True when `s` is exactly 64 hexadecimal digits: a raw WPA2 PSK.
inline bool isHexPsk(const char* s) {
  if (s == nullptr) return false;
  size_t i = 0;
  for (; s[i] != '\0'; ++i) {
    if (i >= 64) return false;
    const char c = s[i];
    const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                     (c >= 'A' && c <= 'F');
    if (!hex) return false;
  }
  return i == 64;
}

// Assign `value` into `dest` (capacity `dest_size`, including the NUL).
//
// An EMPTY value clears the field and returns Ok. That is deliberate: clearing
// the SSID is how an operator turns telemetry publishing back off without a
// reflash, so an empty assignment is a legitimate value and not an error.
//
// A LITERAL PAIR OF DOUBLE QUOTES IS REFUSED, not stored. `set <key> ""` is the
// obvious way to try to clear a field and, because this CLI does no tokenizing
// or quote stripping, it would otherwise store the two quote characters -- a
// two-character SSID that looks cleared in every reply but is not. The caller
// turns this into a message naming the form that does work. (WifiConfigProvider
// hit the same trap and solved it with a dedicated `wifi clear` verb, #689/#696.)
//
// On TooLong or QuotedEmpty, `dest` is left EXACTLY as it was -- a rejected set
// must not half-apply, or a failed command would still change what the node does.
inline CredResult assignCredential(char* dest, size_t dest_size,
                                   const char* value) {
  if (dest == nullptr || dest_size == 0 || value == nullptr) {
    return CredResult::TooLong;   // nothing writable; refuse rather than fault
  }
  const size_t max = dest_size - 1;         // reserve room for the NUL
  const size_t len = strlen(value);
  if (len == 2 && value[0] == '"' && value[1] == '"') {
    return CredResult::QuotedEmpty;
  }
  if (len > max) {
    return CredResult::TooLong;
  }
  memcpy(dest, value, len);
  dest[len] = '\0';
  return CredResult::Ok;
}

// The operator-facing message for a refusal. Separate from the assignment so
// the firmware's fixed 160-byte CLI reply contract stays at the call site and
// this header keeps no opinion about buffer sizes it does not own.
//
// `what` names the field in the operator's words ("SSID", "passphrase"), so the
// reply says which value was too long when several are set in sequence.
inline void credTooLongMessage(char* reply, size_t reply_size,
                               const char* what, size_t dest_size) {
  if (reply == nullptr || reply_size == 0) return;
  if (dest_size == 0) {
    // Guard the subtraction: dest_size - 1 would wrap to UINT_MAX and the
    // operator would read "max 4294967295 chars". assignCredential refuses a
    // zero-sized target, so this is reachable from any caller that pairs the
    // two, and a nonsense limit in the reply is worse than no limit at all.
    snprintf(reply, reply_size, "Error, %s cannot be set", what);
    return;
  }
  snprintf(reply, reply_size, "Error, %s max %u chars", what,
           (unsigned)(dest_size - 1));
}

// The WiFi passphrase specifically. WPA2 takes EITHER an 8..63-character
// passphrase OR a 64-hex-digit raw PSK -- nothing of length 64 that is not hex
// is valid. The buffer holds 64 to accept a real PSK, which otherwise also lets
// a 64-character typo through: ESP32 would accept it and the node would simply
// never associate, which is the silent failure this module exists to prevent.
inline CredResult assignWifiPass(char* dest, size_t dest_size,
                                 const char* value) {
  if (value != nullptr && strlen(value) == 64 && !isHexPsk(value)) {
    return CredResult::NotHexPsk;
  }
  return assignCredential(dest, dest_size, value);
}

inline void credNotHexPskMessage(char* reply, size_t reply_size) {
  if (reply == nullptr || reply_size == 0) return;
  snprintf(reply, reply_size,
           "Error, 64 chars must be a hex PSK (else max 63)");
}

// Is there a secret to authenticate against at all?
//
// Its own predicate because getting it wrong fails OPEN, and it lives in this
// pure header so the rule that guards OTA start, reboot and arbitrary CLI is
// host-testable rather than a static buried in an Arduino translation unit.
inline bool authSecretUsable(const char* expected) {
  // Length is checked HERE, not only at the CLI. ConfigSerializer loads
  // /prefs.json straight into the buffer, so a hand-edited or hand-copied file
  // can hold a four-character secret that `set` would have refused. Enforcing
  // the minimum at the point of use means such a value authenticates nothing
  // rather than guarding OTA and CLI behind something guessable.
  return expected != nullptr && strlen(expected) >= kTelCmdSecretMin;
}

// Constant-time comparison of a presented secret against the configured one.
//
// Returns FALSE when no secret is configured. That is the load-bearing line: a
// plain length-then-compare matches an empty candidate against an empty
// expected (0 == 0, zero iterations, no difference found), so an unprovisioned
// node would accept `"auth": ""` from anyone who could reach its broker.
inline bool secretMatches(const char* candidate, size_t candidate_len,
                          const char* expected) {
  if (!authSecretUsable(expected)) return false;
  if (candidate == nullptr) return false;
  const size_t expected_len = strlen(expected);
  if (candidate_len != expected_len) return false;
  uint8_t diff = 0;
  for (size_t i = 0; i < expected_len; i++) {
    diff |= (uint8_t)candidate[i] ^ (uint8_t)expected[i];
  }
  return diff == 0;
}

// The relay base URL. Validated because the node sends its bearer token to
// whatever this names, and because the value is concatenated with
// "/devices/<node>/cmds" before reaching HTTPClient::begin.
//
// What this checks: an http:// or https:// scheme, something after it, no
// trailing slash (the device appends one), and no space, quote, control
// character or '?' / '#' that would smuggle a query or fragment ahead of the
// appended path. What it deliberately does NOT try to do is decide whether the
// host is the operator's: an authenticated mesh admin can already run arbitrary
// CLI, so the host itself is a trust decision, not a validation problem.
inline CredResult assignRelayUrl(char* dest, size_t dest_size,
                                 const char* value) {
  if (value != nullptr && value[0] != '\0' &&
      !(strlen(value) == 2 && value[0] == '"' && value[1] == '"')) {
    const bool http  = strncmp(value, "http://", 7) == 0;
    const bool https = strncmp(value, "https://", 8) == 0;
    if (!http && !https) return CredResult::BadUrl;
    const size_t scheme = http ? 7 : 8;
    const size_t len = strlen(value);
    if (len <= scheme) return CredResult::BadUrl;       // scheme and nothing else
    if (value[len - 1] == '/') return CredResult::BadUrl;  // device appends it
    for (size_t i = 0; value[i] != '\0'; ++i) {
      const unsigned char c = (unsigned char)value[i];
      if (c <= 0x20 || c == 0x7f || c == '"' || c == '?' || c == '#') {
        return CredResult::BadUrl;
      }
    }
  }
  return assignCredential(dest, dest_size, value);
}

inline void credBadUrlMessage(char* reply, size_t reply_size) {
  if (reply == nullptr || reply_size == 0) return;
  snprintf(reply, reply_size,
           "Error, expected http://host:port or https://host:port, no trailing /");
}

// The remote-command secret. Clearing it is allowed and is how the channel is
// turned off; any non-empty value must meet kTelCmdSecretMin, so there is no
// way to leave a node reachable behind a two-character secret.
inline CredResult assignSecret(char* dest, size_t dest_size, const char* value) {
  if (value != nullptr && value[0] != '\0' && strlen(value) < kTelCmdSecretMin &&
      !(strlen(value) == 2 && value[0] == '"' && value[1] == '"')) {
    return CredResult::TooShort;   // the `""` case keeps its own clearer message
  }
  return assignCredential(dest, dest_size, value);
}

inline void credTooShortMessage(char* reply, size_t reply_size,
                                const char* what) {
  if (reply == nullptr || reply_size == 0) return;
  snprintf(reply, reply_size, "Error, %s min %u chars", what,
           (unsigned)kTelCmdSecretMin);
}

// The operator-facing message for a literal `""`, naming the form that works.
inline void credQuotedEmptyMessage(char* reply, size_t reply_size,
                                   const char* key) {
  if (reply == nullptr || reply_size == 0) return;
  snprintf(reply, reply_size, "Error, to clear use: set %s", key);
}

}  // namespace offband
