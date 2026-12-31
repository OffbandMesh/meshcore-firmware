#include <Arduino.h>
#include "CommonCLI.h"
#include "prefs/PrefsLayout.h"   // #627 legacy-layout detection
#include "TelemetryCredential.h"   // #20: the refuse-don't-truncate rule
#include "TxPowerLimit.h"   // #2761: save a TX request at the board's maximum
#if defined(ESP32)
  #include <Preferences.h>   // #627: cw_boot marker probe
#endif
#include "ClockSanity.h"  // #607
#include "SaveCheck.h"    // #2948: did a save reach flash?
#include "diagnostics/CrashLog.h"   // #1075: the [shutdown] line
#include "TxtDataHelpers.h"
#include "AdvertDataHelpers.h"
#include "TxtDataHelpers.h"
#include <RTClib.h>
#include "MeshLog.h"   // serial-capture sink control (#395 caplog verbs)
#include <helpers/diagnostics/CrashLog.h>   // #1055: offband::i2cScan() for the i2cscan verb
#include <helpers/diagnostics/I2cScanReply.h>   // #1055: the verb's reply text, host-tested
// #1060: `caplog forward` and the forward fields of `caplog status`, shared with
// the observer. With OFFBAND_CAPLOG_FORWARD the role provides caplogForwarder()
// and caplogForwardLinkUp(); nothing else of its WiFi stack is needed here.
// Included on every build for the `set syslog.host` length check (#1194).
#include "CaplogForwardCli.h"
#include "OtaCli.h"   // #2435: `ota end` / `ota status` replies, on every build

// Plan 2 v2 Task 11 / #538 / #554: ObserverCli dispatcher (the broker-config
// CLI). Reached as a fall-through from the real command terminals -- bare
// "mqtt ..." verbs in handleCommand, "set mqtt.*" in handleSetCmd, and
// "get mqtt.*" in handleGetCmd (search "#554"). Compiles in for OFFBAND_OBSERVER
// (observer) and OFFBAND_MQTT_POOL (repeater multi-broker pool); other envs have
// zero impact.
//   #554 note: the Plan 2 v2 wiring lived inside handleRegionCmd, which is only
//   entered for "region"-prefixed input -- so mqtt verbs never reached it and the
//   broker CLI was unreachable over serial AND over the client RemoteCommand path
//   on the repeater. Moving it to the actual terminals fixed that.
// ObserverCli.h declares BOTH dispatchObserverCli and wifiObserverPool(); the
// observer pipeline header (WifiObserver.h) stays observer-only.
#if defined(OFFBAND_OBSERVER) || defined(OFFBAND_MQTT_POOL)
  #include "wifi_observer/ObserverCli.h"
#endif
#ifdef OFFBAND_OBSERVER
  #include "wifi_observer/WifiObserver.h"  // wifiObserverPool() accessor
#endif

// #462: role-agnostic shared config-CLI bridge. Any role that compiles
// helpers/config AND defines OFFBAND_CONFIG_CLI routes generic `set/get <key>`
// through the shared dispatcher here. NOT defined on observer envs -- observer
// keeps dispatchObserverCli's richer grammar and stays byte-identical (see #462;
// unifying observer onto the bridge is deferred to #511).
#if defined(OFFBAND_CONFIG_CLI)
  #include "config/ConfigDispatch.h"
#endif

// #200 / LoRa-wek: embed the Offband identity blob in .rodata so the
// flash-history parser (scripts/firmware_identity.py) can recover BUILD-time
// identity by scanning the firmware binary, rather than re-running git at
// flash time against a working tree that may have advanced past the build.
// CommonCLI.cpp is compiled into every env via build_src_filter
// +<helpers/*.cpp>, so this is the right place to anchor it.
//
// #213 / LoRa-x09: constructor-based keepalive (replaces an earlier
// in-version-handler keepalive that worked on ESP32 but was dead-code-
// eliminated on nRF52 builds where the CLI "version" handler itself is
// unreachable from main, e.g. RAK_4631_companion_radio_ble which runs as a
// BLE peripheral with no serial CLI loop).
//
// Why a constructor is universally safe:
//   `__attribute__((used))` alone keeps the symbol in the .o file but the
//   linker's --gc-sections pass (active on every supported platform) still
//   drops the section if no reachable code references it. Newer toolchains
//   support `__attribute__((retain))` (SHF_GNU_RETAIN, GCC 11+ / binutils
//   2.36+) but our arm-none-eabi-gcc is 7.2.1 / binutils 2.29 (2017-era)
//   which silently ignores it. Constructors instead get placed in
//   .init_array.* sections, which are KEEP()'d by every C++ runtime's
//   linker script (mandatory for static-init to work). Verified for nRF52:
//   nrf52_common.ld:122-123 has KEEP(*(SORT(.init_array.*))) and
//   KEEP(*(.init_array)); the project's boards/nrf52840_s140_v6.ld
//   INCLUDEs that. The constructor's body references _xwire_identity_blob,
//   so the marker section becomes reachable from the kept .init_array
//   entry and survives --gc-sections on every platform.
//
// See scripts/inject_offband_version.py "ON-WIRE ABI WARNING" for format.
__attribute__((used))
static const char _xwire_identity_blob[] = OFFBAND_IDENTITY_BLOB;

// Volatile pointer the constructor writes to. volatile prevents the optimizer
// from concluding the constructor body has no observable effect and elising
// the reference (which would defeat the keepalive).
const char* volatile _xwire_identity_blob_kept = nullptr;

// File-scope constructor — runs once at static-init time before setup()/main(),
// before any user code. The function pointer goes into .init_array.65535,
// which the C++ runtime walks at startup and which the linker is required to
// KEEP for static-init correctness. This creates a reachability chain from
// the kept .init_array section all the way down to _xwire_identity_blob,
// ensuring the marker survives --gc-sections on every supported platform.
__attribute__((constructor))
static void _xwire_keepalive_ctor() {
    _xwire_identity_blob_kept = _xwire_identity_blob;
}

#ifndef BRIDGE_MAX_BAUD
#define BRIDGE_MAX_BAUD 115200
#endif

#ifdef ENABLE_WIFI_TELEMETRY
// Bridge to the WiFi telemetry admin API defined in the example's main.cpp.
// Allows the `wifi`/`telemetry` CLI commands to introspect and control the
// duty-cycled WiFi+MQTT publisher over the always-on LoRa admin channel.
extern "C" {
  void wifi_telemetry_set_disabled(int);
  int  wifi_telemetry_is_disabled(void);
  void wifi_telemetry_force_now(void);
  void wifi_telemetry_reset_state(void);
  int  wifi_telemetry_get_status(char* buf, int buflen);
  // D2/D3 persistent-mode controls
  void wifi_telemetry_set_persistent(uint32_t duration_ms);
  int  wifi_telemetry_is_persistent(void);
  uint32_t wifi_telemetry_persistent_remaining_ms(void);
#ifdef CMD_TRANSPORT_HTTP
  // LoRa#216: HTTP cmd-poll controls
  void     wifi_telemetry_cmd_poll_now(void);
  uint32_t wifi_telemetry_set_cmd_poll_burst_interval(uint32_t seconds);
  uint32_t wifi_telemetry_get_cmd_poll_burst_interval(void);
#endif
}
#endif

// Believe it or not, this std C function is busted on some platforms!
static uint32_t _atoi(const char* sp) {
  uint32_t n = 0;
  while (*sp && *sp >= '0' && *sp <= '9') {
    n *= 10;
    n += (*sp++ - '0');
  }
  return n;
}

static bool isValidName(const char *n) {
  while (*n) {
    if (*n == '[' || *n == ']' || *n == '\\' || *n == ':' || *n == ',' || *n == '?' || *n == '*') return false;
    n++;
  }
  return true;
}


// #627: collect the evidence identifyLegacyPrefs() decides on. Reads only the
// file length and bytes 290-294 -- the window where the two layouts disagree --
// plus, on ESP32, whether Offband's cw_boot NVS namespace exists. cw_boot is
// written every boot by heartbeatBegin() via crashLogStandardInit(), and
// upstream opens NO NVS namespace at all, so its presence proves an Offband
// boot. It is a no-op on nRF52, hence corroboration only, never a requirement.
offband::PrefsLayoutEvidence CommonCLI::gatherLegacyEvidence(FILESYSTEM* fs, const char* filename) {
  offband::PrefsLayoutEvidence ev;
#if defined(RP2040_PLATFORM)
  File file = fs->open(filename, "r");
#else
  File file = fs->open(filename);
#endif
  if (file) {
    ev.length = (size_t)file.size();
    if (ev.length >= 295) {
      file.seek(290);
      uint8_t buf[5] = {0, 0, 0, 0, 0};
      if (file.read(buf, sizeof(buf)) == sizeof(buf)) {
        ev.tail.valid = true;
        ev.tail.b290 = buf[0]; ev.tail.b291 = buf[1]; ev.tail.b292 = buf[2];
        ev.tail.b293 = buf[3]; ev.tail.b294 = buf[4];
      }
    }
    file.close();
  }
#if defined(ESP32)
  {
    Preferences p;
    // readOnly open succeeds only if the namespace already exists.
    if (p.begin("cw_boot", true)) { ev.offband_nvs_marker = true; p.end(); }
    ev.nvs_marker_supported = true;
  }
#endif
  return ev;
}

// #631 diagnostics: single choke point for applying the caplog setting.
// Under OFFBAND_FORCE_CAPLOG the setting is IGNORED and logging is pinned on, so
// a diagnostic build cannot be silenced by stored prefs or by `caplog stop`.
static inline void offband_applyCaplog(uint8_t level, bool enabled) {
#ifdef OFFBAND_FORCE_CAPLOG
  (void)level; (void)enabled;
  meshLogSetLevel(MLOG_DEBUG);
  meshLogSetEnabled(true);
#else
  meshLogSetLevel(level);
  meshLogSetEnabled(enabled);
#endif
}

void CommonCLI::loadPrefs(FILESYSTEM* fs) {
#ifdef OFFBAND_FORCE_CAPLOG
  // DIAGNOSTIC BUILD ONLY -- opt-in via -D OFFBAND_FORCE_CAPLOG, never shipped.
  // Forces runtime logging ON before anything else runs, and the `caplog stop`
  // verb cannot turn it back off (see handleCommand). Needed because every
  // MESH_DEBUG_PRINTLN in the firmware is gated on g_meshLogEnabled, which is
  // false until prefs load -- so the entire boot path, including the prefs
  // migration itself, is mute on exactly the boot being investigated.
  meshLogSetLevel(MLOG_DEBUG);
  meshLogSetEnabled(true);
#endif
  // #562: common caplog defaults, set before any file load. An old prefs file
  // predating these fields short-reads to EOF in loadPrefsInt and leaves these
  // intact; a fresh node with no prefs file keeps them too.
  _prefs->caplog_enabled = 0;
  _prefs->caplog_level = MLOG_DEBUG;
  // #566: seed the syslog forward sink from build flags (if any); a node with no
  // flag starts with no sink (forward off until `set syslog.host`).
#ifdef WIFI_SYSLOG_HOST
  strncpy(_prefs->syslog_host, WIFI_SYSLOG_HOST, sizeof(_prefs->syslog_host) - 1);
  _prefs->syslog_host[sizeof(_prefs->syslog_host) - 1] = '\0';
#else
  _prefs->syslog_host[0] = '\0';
#endif
#ifdef WIFI_SYSLOG_PORT
  _prefs->syslog_port = WIFI_SYSLOG_PORT;
#else
  _prefs->syslog_port = 514;
#endif
  // #20: telemetry credentials start EMPTY. They are runtime state (`set
  // telemetry.*`), not build state, which is what makes a telemetry image
  // releasable -- a public build defines none of the macros below, so it ships
  // with no SSID and no broker and publishes nothing until provisioned.
  //
  // The optional seeds are kept for a maintainer's own unit, which can still
  // define them in the per-host platformio.local.ini exactly as #1410 does for
  // device identity. They are NOT set in any tracked env, and must not be.
  //
  // static_assert, not strncpy: a seed that does not fit is a BUILD error. The
  // earlier strncpy here truncated silently, which broke the module's own
  // refuse-never-truncate rule at the one place the operator cannot see the
  // result -- and a 64-hex-digit WPA2 PSK is exactly the value that would have
  // been cut (it needs all 65 bytes).
  #ifdef WIFI_TELEMETRY_WIFI_SSID
  static_assert(sizeof(WIFI_TELEMETRY_WIFI_SSID) <= 33,
                "WIFI_TELEMETRY_WIFI_SSID does not fit NodePrefs::tel_wifi_ssid");
  offband::assignCredential(_prefs->tel_wifi_ssid, sizeof(_prefs->tel_wifi_ssid),
                            WIFI_TELEMETRY_WIFI_SSID);
  #endif
  #ifdef WIFI_TELEMETRY_WIFI_PASS
  static_assert(sizeof(WIFI_TELEMETRY_WIFI_PASS) <= 65,
                "WIFI_TELEMETRY_WIFI_PASS does not fit NodePrefs::tel_wifi_pass");
  offband::assignCredential(_prefs->tel_wifi_pass, sizeof(_prefs->tel_wifi_pass),
                            WIFI_TELEMETRY_WIFI_PASS);
  #endif
  #ifdef WIFI_TELEMETRY_MQTT_HOST
  static_assert(sizeof(WIFI_TELEMETRY_MQTT_HOST) <= 64,
                "WIFI_TELEMETRY_MQTT_HOST does not fit NodePrefs::tel_mqtt_host");
  offband::assignCredential(_prefs->tel_mqtt_host, sizeof(_prefs->tel_mqtt_host),
                            WIFI_TELEMETRY_MQTT_HOST);
  #endif
  #ifdef WIFI_TELEMETRY_MQTT_PORT
  _prefs->tel_mqtt_port = WIFI_TELEMETRY_MQTT_PORT;
  #endif
  #ifdef WIFI_TELEMETRY_MQTT_USER
  static_assert(sizeof(WIFI_TELEMETRY_MQTT_USER) <= 33,
                "WIFI_TELEMETRY_MQTT_USER does not fit NodePrefs::tel_mqtt_user");
  offband::assignCredential(_prefs->tel_mqtt_user, sizeof(_prefs->tel_mqtt_user),
                            WIFI_TELEMETRY_MQTT_USER);
  #endif
  #ifdef WIFI_TELEMETRY_MQTT_PASS
  static_assert(sizeof(WIFI_TELEMETRY_MQTT_PASS) <= 65,
                "WIFI_TELEMETRY_MQTT_PASS does not fit NodePrefs::tel_mqtt_pass");
  offband::assignCredential(_prefs->tel_mqtt_pass, sizeof(_prefs->tel_mqtt_pass),
                            WIFI_TELEMETRY_MQTT_PASS);
  #endif
  // The remote-command channel keeps the ORIGINAL macro names, so a maintainer's
  // existing platformio.local.ini sections carry over untouched.
  #ifdef OTA_TRIGGER_SECRET
  static_assert(sizeof(OTA_TRIGGER_SECRET) <= 65,
                "OTA_TRIGGER_SECRET does not fit NodePrefs::tel_cmd_secret");
  static_assert(sizeof(OTA_TRIGGER_SECRET) > offband::kTelCmdSecretMin,
                "OTA_TRIGGER_SECRET is shorter than kTelCmdSecretMin");
  // assignSecret / assignRelayUrl, not assignCredential: a seed must clear the
  // same bar as a `set`. A seed that fails simply does not apply, leaving the
  // channel inert -- which is the safe direction, and better than storing a
  // value the runtime would then refuse to authenticate with anyway.
  offband::assignSecret(_prefs->tel_cmd_secret, sizeof(_prefs->tel_cmd_secret),
                        OTA_TRIGGER_SECRET);
  #endif
  #ifdef CMDRELAY_URL
  static_assert(sizeof(CMDRELAY_URL) <= 128,
                "CMDRELAY_URL does not fit NodePrefs::tel_cmd_url");
  offband::assignRelayUrl(_prefs->tel_cmd_url, sizeof(_prefs->tel_cmd_url),
                          CMDRELAY_URL);
  #endif
  if (fs->exists("/prefs.json")) {
#if defined(RP2040_PLATFORM)
    File file = fs->open("/prefs.json", "r");
#else
    File file = fs->open("/prefs.json");
#endif
    if (file) {
      _prefs->loadSerial(file);   // keyed format -- offsets no longer exist
      file.close();
    }
    // REGRESSION FIX: apply the loaded caplog settings.
    //
    // The two LEGACY loaders (loadPrefsInt / loadPrefsUpstreamInt) both end with
    // this pair, but the 1.17 /prefs.json path did not -- so once a node had
    // migrated, g_meshLogEnabled stayed false forever regardless of what
    // caplog_enabled said. `caplog start` persisted (#562) and was then silently
    // dropped on every reboot, killing runtime diagnostics fleet-wide on upgrade.
    // That is why a crash-looping node reported nothing at all.
    offband_applyCaplog(_prefs->caplog_level, _prefs->caplog_enabled != 0);
  } else {
    // One-time migration of the legacy binary record into /prefs.json.
    //
    // The record may have been written by Offband OR by stock MeshCore, and the
    // two put DIFFERENT FIELDS at offsets 291-294. Reading one with the other's
    // table silently mis-assigns values that are then persisted -- so decide
    // which writer produced it before reading a single field. #627.
    const char* legacy = fs->exists("/com_prefs") ? "/com_prefs"
                       : (fs->exists("/node_prefs") ? "/node_prefs" : NULL);
    if (legacy) {
      offband::PrefsLayoutEvidence ev = gatherLegacyEvidence(fs, legacy);
      offband::PrefsIdentity id = offband::identifyLegacyPrefs(ev);
      MESH_DEBUG_PRINTLN("[prefs] legacy %s len=%u -> family=%s layout=%s (%s)",
                         legacy, (unsigned)ev.length,
                         offband::toString(id.family), offband::toString(id.layout),
                         offband::toString(id.reason));
      // Persistent record. MESH_DEBUG_PRINTLN above is runtime-gated on caplog,
      // which CANNOT be on this early (its enable lives in the file being
      // migrated), so the debug line is discarded on exactly the boot that
      // matters. The safety log is NVS-backed and survives the reboot.
      {
        char d[48];
        snprintf(d, sizeof(d), "%s len=%u %s", offband::toString(id.layout),
                 (unsigned)ev.length, offband::toString(id.reason));
        _board->appendSafetyEvent(
            (id.layout == offband::PrefsLayout::Offband ||
             id.layout == offband::PrefsLayout::Upstream)
                ? mesh::EVT_PREFS_MIGRATED : mesh::EVT_PREFS_REFUSED, d);
      }
      // #668-review: the FAMILY must match this loader's path, not just the layout.
      // identifyLegacyPrefs() reports which RECORD FAMILY the length belongs to, and
      // that was previously computed, logged, and then ignored -- so a Path B record
      // sitting at /com_prefs (role swap: a node that ran as a companion, re-flashed
      // as a repeater, leaving a 150-byte /new_prefs-shaped file) came back as
      // family=Companion layout=Offband, passed a layout-only check, and would have
      // been read with the Path A offset table. That is the silent cross-family
      // corruption this whole mechanism exists to prevent.
      if (id.family == offband::PrefsFamily::Common &&
          (id.layout == offband::PrefsLayout::Offband || id.layout == offband::PrefsLayout::Upstream)) {
        if (id.layout == offband::PrefsLayout::Offband) {
          loadPrefsInt(fs, legacy);          // Offband offsets
        } else {
          loadPrefsUpstreamInt(fs, legacy);  // stock MeshCore offsets
        }
        // The values are loaded either way; persisting them is what completes the
        // migration. If the write fails (filesystem full, I/O error) /prefs.json
        // never appears and this whole path re-runs on EVERY boot -- so surface it
        // rather than let it retry silently forever. The node still runs on the
        // values just loaded; only the persist failed.
        if (!savePrefs(fs)) {
          MESH_DEBUG_PRINTLN("[prefs] ERROR: migrated %s but FAILED to write "
                             "/prefs.json -- running on the loaded values, and this "
                             "migration will be retried on next boot.", legacy);
          _board->appendSafetyEvent(mesh::EVT_PREFS_SAVE_FAIL, legacy);
        }
      } else {
        // FAIL CLOSED. Do NOT migrate and do NOT fall back to either table --
        // guessing here is the corruption path this whole mechanism exists to
        // prevent. Leave the legacy file untouched, run this boot on defaults,
        // and make it loud so an operator intervenes.
        MESH_DEBUG_PRINTLN("[prefs] ERROR: cannot determine legacy layout of %s "
                           "(len=%u) -- MIGRATION REFUSED, booting on defaults. "
                           "The legacy file is untouched.", legacy, (unsigned)ev.length);
      }
      // NOTE: the legacy file is deliberately RETAINED after a successful
      // migration too, so a wrong determination stays recoverable.
    }
  }
}

void CommonCLI::loadPrefsInt(FILESYSTEM* fs, const char* filename) {  // Legacy prefs loader
#if defined(RP2040_PLATFORM)
  File file = fs->open(filename, "r");
#else
  File file = fs->open(filename);
#endif
  if (file) {
    uint8_t pad[8];

    file.read((uint8_t *)&_prefs->airtime_factor, sizeof(_prefs->airtime_factor));    // 0
    file.read((uint8_t *)&_prefs->node_name, sizeof(_prefs->node_name));              // 4
    file.read(pad, 4);                                                                // 36
    file.read((uint8_t *)&_prefs->node_lat, sizeof(_prefs->node_lat));                // 40
    file.read((uint8_t *)&_prefs->node_lon, sizeof(_prefs->node_lon));                // 48
    file.read((uint8_t *)&_prefs->password[0], sizeof(_prefs->password));             // 56
    file.read((uint8_t *)&_prefs->freq, sizeof(_prefs->freq));                        // 72
    file.read((uint8_t *)&_prefs->tx_power_dbm, sizeof(_prefs->tx_power_dbm));        // 76
    file.read((uint8_t *)&_prefs->disable_fwd, sizeof(_prefs->disable_fwd));          // 77
    file.read((uint8_t *)&_prefs->advert_interval, sizeof(_prefs->advert_interval));  // 78
    file.read(pad, 1);                                                                // 79 : 1 byte unused (was rx_boosted_gain in v1.14.1, moved to end for upgrade compat)
    file.read((uint8_t *)&_prefs->rx_delay_base, sizeof(_prefs->rx_delay_base));      // 80
    file.read((uint8_t *)&_prefs->tx_delay_factor, sizeof(_prefs->tx_delay_factor));  // 84
    file.read((uint8_t *)&_prefs->guest_password[0], sizeof(_prefs->guest_password)); // 88
    file.read((uint8_t *)&_prefs->direct_tx_delay_factor, sizeof(_prefs->direct_tx_delay_factor)); // 104
    file.read(pad, 4); // 108 : 4 bytes unused
    file.read((uint8_t *)&_prefs->sf, sizeof(_prefs->sf));                                         // 112
    file.read((uint8_t *)&_prefs->cr, sizeof(_prefs->cr));                                         // 113
    file.read((uint8_t *)&_prefs->allow_read_only, sizeof(_prefs->allow_read_only));               // 114
    file.read((uint8_t *)&_prefs->multi_acks, sizeof(_prefs->multi_acks));                         // 115
    file.read((uint8_t *)&_prefs->bw, sizeof(_prefs->bw));                                         // 116
    file.read((uint8_t *)&_prefs->agc_reset_interval, sizeof(_prefs->agc_reset_interval));         // 120
    file.read((uint8_t *)&_prefs->path_hash_mode, sizeof(_prefs->path_hash_mode));                 // 121
    file.read((uint8_t *)&_prefs->loop_detect, sizeof(_prefs->loop_detect));                       // 122
    file.read(pad, 1);                                                                             // 123
    file.read((uint8_t *)&_prefs->flood_max, sizeof(_prefs->flood_max));                           // 124
    file.read((uint8_t *)&_prefs->flood_advert_interval, sizeof(_prefs->flood_advert_interval));   // 125
    file.read((uint8_t *)&_prefs->interference_threshold, sizeof(_prefs->interference_threshold)); // 126
    file.read((uint8_t *)&_prefs->bridge_enabled, sizeof(_prefs->bridge_enabled));                 // 127
    file.read((uint8_t *)&_prefs->bridge_delay, sizeof(_prefs->bridge_delay));                     // 128
    file.read((uint8_t *)&_prefs->bridge_pkt_src, sizeof(_prefs->bridge_pkt_src));                 // 130
    file.read((uint8_t *)&_prefs->bridge_baud, sizeof(_prefs->bridge_baud));                       // 131
    file.read((uint8_t *)&_prefs->bridge_channel, sizeof(_prefs->bridge_channel));                 // 135
    file.read((uint8_t *)&_prefs->bridge_secret, sizeof(_prefs->bridge_secret));                   // 136
    file.read((uint8_t *)&_prefs->powersaving_enabled, sizeof(_prefs->powersaving_enabled));       // 152
    file.read(pad, 3);                                                                             // 153
    file.read((uint8_t *)&_prefs->gps_enabled, sizeof(_prefs->gps_enabled));                       // 156
    file.read((uint8_t *)&_prefs->gps_interval, sizeof(_prefs->gps_interval));                     // 157
    file.read((uint8_t *)&_prefs->advert_loc_policy, sizeof (_prefs->advert_loc_policy));          // 161
    file.read((uint8_t *)&_prefs->discovery_mod_timestamp, sizeof(_prefs->discovery_mod_timestamp)); // 162
    file.read((uint8_t *)&_prefs->adc_multiplier, sizeof(_prefs->adc_multiplier));                 // 166
    file.read((uint8_t *)_prefs->owner_info, sizeof(_prefs->owner_info));                          // 170
    file.read((uint8_t *)&_prefs->rx_boosted_gain, sizeof(_prefs->rx_boosted_gain));              // 290
    file.read((uint8_t *)&_prefs->radio_fem_rxgain, sizeof(_prefs->radio_fem_rxgain));            // 291
    file.read((uint8_t *)&_prefs->flood_max_unscoped, sizeof(_prefs->flood_max_unscoped));        // 292
    file.read((uint8_t *)&_prefs->flood_max_advert, sizeof(_prefs->flood_max_advert));            // 293
    file.read((uint8_t *)&_prefs->ui_led_enabled, sizeof(_prefs->ui_led_enabled));                // 294
    file.read((uint8_t *)&_prefs->ui_display_mode, sizeof(_prefs->ui_display_mode));              // 295
    file.read((uint8_t *)&_prefs->caplog_enabled, sizeof(_prefs->caplog_enabled));                // 296  (#562)
    file.read((uint8_t *)&_prefs->caplog_level, sizeof(_prefs->caplog_level));                    // 297  (#562)
    file.read((uint8_t *)_prefs->syslog_host, sizeof(_prefs->syslog_host));                       // 298  (#566)
    file.read((uint8_t *)&_prefs->syslog_port, sizeof(_prefs->syslog_port));                      // 362  (#566)
    // next: 364
    // NOTE: radio_fem_rxgain stays at offset 291 (its pre-1.16 offset) so existing Offband prefs
    // files survive the 1.16.0 base-update; the new upstream flood fields append after it. For old
    // SPIFFS files predating a field, file.read returns 0 bytes and the field keeps its in-memory
    // default (radio_fem_rxgain: MyMesh ctor = 1 = LNA on).

    // sanitise bad pref values
    _prefs->rx_delay_base = constrain(_prefs->rx_delay_base, 0, 20.0f);
    _prefs->tx_delay_factor = constrain(_prefs->tx_delay_factor, 0, 2.0f);
    _prefs->direct_tx_delay_factor = constrain(_prefs->direct_tx_delay_factor, 0, 2.0f);
    _prefs->airtime_factor = constrain(_prefs->airtime_factor, 0, 9.0f);
    _prefs->freq = constrain(_prefs->freq, 150.0f, 2500.0f);
    _prefs->bw = constrain(_prefs->bw, 7.8f, 500.0f);
    _prefs->sf = constrain(_prefs->sf, 5, 12);
    _prefs->cr = constrain(_prefs->cr, 5, 8);
    _prefs->tx_power_dbm = offband::limitTxPower(_prefs->tx_power_dbm, offband::kBoardTxPowerMax).value;   // #2761
    _prefs->multi_acks = constrain(_prefs->multi_acks, 0, 1);
    _prefs->adc_multiplier = constrain(_prefs->adc_multiplier, 0.0f, 10.0f);
    _prefs->path_hash_mode = constrain(_prefs->path_hash_mode, 0, 2);   // NOTE: mode 3 reserved for future

    // sanitise bad bridge pref values
    _prefs->bridge_enabled = constrain(_prefs->bridge_enabled, 0, 1);
    _prefs->bridge_delay = constrain(_prefs->bridge_delay, 0, 10000);
    _prefs->bridge_pkt_src = constrain(_prefs->bridge_pkt_src, 0, 1);
    _prefs->bridge_baud = constrain(_prefs->bridge_baud, 9600, BRIDGE_MAX_BAUD);
    _prefs->bridge_channel = constrain(_prefs->bridge_channel, 0, 14);

    _prefs->powersaving_enabled = constrain(_prefs->powersaving_enabled, 0, 1);

    _prefs->gps_enabled = constrain(_prefs->gps_enabled, 0, 1);
    _prefs->advert_loc_policy = constrain(_prefs->advert_loc_policy, 0, 2);

    // sanitise settings
    _prefs->rx_boosted_gain = constrain(_prefs->rx_boosted_gain, 0, 1); // boolean
    _prefs->radio_fem_rxgain = constrain(_prefs->radio_fem_rxgain, 0, 1); // boolean
    _prefs->ui_led_enabled = constrain(_prefs->ui_led_enabled, 0, 1); // boolean (#542)
    _prefs->ui_display_mode = constrain(_prefs->ui_display_mode, 0, 2); // #542 A2 tristate
    _prefs->caplog_enabled = constrain(_prefs->caplog_enabled, 0, 1);       // #562 boolean
    _prefs->caplog_level = constrain(_prefs->caplog_level, 0, MLOG_PACKET); // #562 level bound
    _prefs->syslog_host[sizeof(_prefs->syslog_host) - 1] = '\0';            // #566 NUL-terminate
    _prefs->flood_quiet = constrain(_prefs->flood_quiet, 0, 1);             // #2251 boolean
    _prefs->flood_retry = constrain(_prefs->flood_retry, 0, 1);             // #2251 boolean
    if (_prefs->syslog_port == 0) _prefs->syslog_port = 514;                // #566 sane default

    // #562: apply persisted caplog state at boot (common across roles). Capture
    // is independent of the serial mirror, so this is safe on a USB-serial
    // companion too.
    offband_applyCaplog(_prefs->caplog_level, _prefs->caplog_enabled != 0);
    _prefs->cad_enabled = constrain(_prefs->cad_enabled, 0, 1); // boolean

    file.close();
  }
}

// #627: legacy reader for a record written by STOCK MeshCore. Identical to
// loadPrefsInt() up to offset 290, then upstream's field order for 290-294 --
// where the two layouts disagree (they permute fem_rxgain against the flood
// limits). Selected by identifyLegacyPrefs(); never guessed.
void CommonCLI::loadPrefsUpstreamInt(FILESYSTEM* fs, const char* filename) {
#if defined(RP2040_PLATFORM)
  File file = fs->open(filename, "r");
#else
  File file = fs->open(filename);
#endif
  if (file) {
    uint8_t pad[8];

    file.read((uint8_t *)&_prefs->airtime_factor, sizeof(_prefs->airtime_factor));    // 0
    file.read((uint8_t *)&_prefs->node_name, sizeof(_prefs->node_name));              // 4
    file.read(pad, 4);                                                                // 36
    file.read((uint8_t *)&_prefs->node_lat, sizeof(_prefs->node_lat));                // 40
    file.read((uint8_t *)&_prefs->node_lon, sizeof(_prefs->node_lon));                // 48
    file.read((uint8_t *)&_prefs->password[0], sizeof(_prefs->password));             // 56
    file.read((uint8_t *)&_prefs->freq, sizeof(_prefs->freq));                        // 72
    file.read((uint8_t *)&_prefs->tx_power_dbm, sizeof(_prefs->tx_power_dbm));        // 76
    file.read((uint8_t *)&_prefs->disable_fwd, sizeof(_prefs->disable_fwd));          // 77
    file.read((uint8_t *)&_prefs->advert_interval, sizeof(_prefs->advert_interval));  // 78
    file.read(pad, 1);                                                                // 79 : 1 byte unused (was rx_boosted_gain in v1.14.1, moved to end for upgrade compat)
    file.read((uint8_t *)&_prefs->rx_delay_base, sizeof(_prefs->rx_delay_base));      // 80
    file.read((uint8_t *)&_prefs->tx_delay_factor, sizeof(_prefs->tx_delay_factor));  // 84
    file.read((uint8_t *)&_prefs->guest_password[0], sizeof(_prefs->guest_password)); // 88
    file.read((uint8_t *)&_prefs->direct_tx_delay_factor, sizeof(_prefs->direct_tx_delay_factor)); // 104
    file.read(pad, 4); // 108 : 4 bytes unused
    file.read((uint8_t *)&_prefs->sf, sizeof(_prefs->sf));                                         // 112
    file.read((uint8_t *)&_prefs->cr, sizeof(_prefs->cr));                                         // 113
    file.read((uint8_t *)&_prefs->allow_read_only, sizeof(_prefs->allow_read_only));               // 114
    file.read((uint8_t *)&_prefs->multi_acks, sizeof(_prefs->multi_acks));                         // 115
    file.read((uint8_t *)&_prefs->bw, sizeof(_prefs->bw));                                         // 116
    file.read((uint8_t *)&_prefs->agc_reset_interval, sizeof(_prefs->agc_reset_interval));         // 120
    file.read((uint8_t *)&_prefs->path_hash_mode, sizeof(_prefs->path_hash_mode));                 // 121
    file.read((uint8_t *)&_prefs->loop_detect, sizeof(_prefs->loop_detect));                       // 122
    file.read(pad, 1);                                                                             // 123
    file.read((uint8_t *)&_prefs->flood_max, sizeof(_prefs->flood_max));                           // 124
    file.read((uint8_t *)&_prefs->flood_advert_interval, sizeof(_prefs->flood_advert_interval));   // 125
    file.read((uint8_t *)&_prefs->interference_threshold, sizeof(_prefs->interference_threshold)); // 126
    file.read((uint8_t *)&_prefs->bridge_enabled, sizeof(_prefs->bridge_enabled));                 // 127
    file.read((uint8_t *)&_prefs->bridge_delay, sizeof(_prefs->bridge_delay));                     // 128
    file.read((uint8_t *)&_prefs->bridge_pkt_src, sizeof(_prefs->bridge_pkt_src));                 // 130
    file.read((uint8_t *)&_prefs->bridge_baud, sizeof(_prefs->bridge_baud));                       // 131
    file.read((uint8_t *)&_prefs->bridge_channel, sizeof(_prefs->bridge_channel));                 // 135
    file.read((uint8_t *)&_prefs->bridge_secret, sizeof(_prefs->bridge_secret));                   // 136
    file.read((uint8_t *)&_prefs->powersaving_enabled, sizeof(_prefs->powersaving_enabled));       // 152
    file.read(pad, 3);                                                                             // 153
    file.read((uint8_t *)&_prefs->gps_enabled, sizeof(_prefs->gps_enabled));                       // 156
    file.read((uint8_t *)&_prefs->gps_interval, sizeof(_prefs->gps_interval));                     // 157
    file.read((uint8_t *)&_prefs->advert_loc_policy, sizeof (_prefs->advert_loc_policy));          // 161
    file.read((uint8_t *)&_prefs->discovery_mod_timestamp, sizeof(_prefs->discovery_mod_timestamp)); // 162
    file.read((uint8_t *)&_prefs->adc_multiplier, sizeof(_prefs->adc_multiplier));                 // 166
    file.read((uint8_t *)_prefs->owner_info, sizeof(_prefs->owner_info));                          // 170
    file.read((uint8_t *)&_prefs->rx_boosted_gain, sizeof(_prefs->rx_boosted_gain));               // 290
    file.read((uint8_t *)&_prefs->flood_max_unscoped, sizeof(_prefs->flood_max_unscoped));         // 291
    file.read((uint8_t *)&_prefs->flood_max_advert, sizeof(_prefs->flood_max_advert));             // 292
    file.read((uint8_t *)&_prefs->radio_fem_rxgain, sizeof(_prefs->radio_fem_rxgain));             // 293
    file.read((uint8_t *)&_prefs->cad_enabled, sizeof(_prefs->cad_enabled));                       // 294
    // next: 295

    // sanitise bad pref values
    _prefs->rx_delay_base = constrain(_prefs->rx_delay_base, 0, 20.0f);
    _prefs->tx_delay_factor = constrain(_prefs->tx_delay_factor, 0, 2.0f);
    _prefs->direct_tx_delay_factor = constrain(_prefs->direct_tx_delay_factor, 0, 2.0f);
    _prefs->airtime_factor = constrain(_prefs->airtime_factor, 0, 9.0f);
    _prefs->freq = constrain(_prefs->freq, 150.0f, 2500.0f);
    _prefs->bw = constrain(_prefs->bw, 7.8f, 500.0f);
    _prefs->sf = constrain(_prefs->sf, 5, 12);
    _prefs->cr = constrain(_prefs->cr, 5, 8);
    _prefs->tx_power_dbm = offband::limitTxPower(_prefs->tx_power_dbm, offband::kBoardTxPowerMax).value;   // #2761
    _prefs->multi_acks = constrain(_prefs->multi_acks, 0, 1);
    _prefs->adc_multiplier = constrain(_prefs->adc_multiplier, 0.0f, 10.0f);
    _prefs->path_hash_mode = constrain(_prefs->path_hash_mode, 0, 2);   // NOTE: mode 3 reserved for future

    // sanitise bad bridge pref values
    _prefs->bridge_enabled = constrain(_prefs->bridge_enabled, 0, 1);
    _prefs->bridge_delay = constrain(_prefs->bridge_delay, 0, 10000);
    _prefs->bridge_pkt_src = constrain(_prefs->bridge_pkt_src, 0, 1);
    _prefs->bridge_baud = constrain(_prefs->bridge_baud, 9600, BRIDGE_MAX_BAUD);
    _prefs->bridge_channel = constrain(_prefs->bridge_channel, 0, 14);

    _prefs->powersaving_enabled = constrain(_prefs->powersaving_enabled, 0, 1);

    _prefs->gps_enabled = constrain(_prefs->gps_enabled, 0, 1);
    _prefs->advert_loc_policy = constrain(_prefs->advert_loc_policy, 0, 2);

    // sanitise settings
    _prefs->rx_boosted_gain = constrain(_prefs->rx_boosted_gain, 0, 1); // boolean
    _prefs->radio_fem_rxgain = constrain(_prefs->radio_fem_rxgain, 0, 1); // boolean
    _prefs->ui_led_enabled = constrain(_prefs->ui_led_enabled, 0, 1); // boolean (#542)
    _prefs->ui_display_mode = constrain(_prefs->ui_display_mode, 0, 2); // #542 A2 tristate
    _prefs->caplog_enabled = constrain(_prefs->caplog_enabled, 0, 1);       // #562 boolean
    _prefs->caplog_level = constrain(_prefs->caplog_level, 0, MLOG_PACKET); // #562 level bound
    _prefs->syslog_host[sizeof(_prefs->syslog_host) - 1] = '\0';            // #566 NUL-terminate
    _prefs->flood_quiet = constrain(_prefs->flood_quiet, 0, 1);             // #2251 boolean
    _prefs->flood_retry = constrain(_prefs->flood_retry, 0, 1);             // #2251 boolean
    if (_prefs->syslog_port == 0) _prefs->syslog_port = 514;                // #566 sane default

    // #562: apply persisted caplog state at boot (common across roles). Capture
    // is independent of the serial mirror, so this is safe on a USB-serial
    // companion too.
    offband_applyCaplog(_prefs->caplog_level, _prefs->caplog_enabled != 0);
    _prefs->cad_enabled = constrain(_prefs->cad_enabled, 0, 1); // boolean

    file.close();
  }
}

bool CommonCLI::savePrefs(FILESYSTEM* fs) {
  const bool saved = writePrefs(fs);
  if (!saved) _save_failed = true;   // #2948: handleCommand() then reports it
  return saved;
}

bool CommonCLI::writePrefs(FILESYSTEM* fs) {
  offband::SaveCheck check;   // #2948
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove("/prefs.json");
  File file = fs->open("/prefs.json", FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  File file = fs->open("/prefs.json", "w");
#else
  File file = fs->open("/prefs.json", "w", true);
#endif
  if (file) {
    bool success = _prefs->saveSerial(file);
    file.close();
    return success && check.reachedFlash();
  }
  return false;
}

#define MIN_LOCAL_ADVERT_INTERVAL   60

void CommonCLI::savePrefs() {
  if (_prefs->advert_interval * 2 < MIN_LOCAL_ADVERT_INTERVAL) {
    _prefs->advert_interval = 0;  // turn it off, now that device has been manually configured
  }
  _callbacks->savePrefs();
}

uint8_t CommonCLI::buildAdvertData(uint8_t node_type, uint8_t* app_data) {
  if (_prefs->advert_loc_policy == ADVERT_LOC_NONE) {
    AdvertDataBuilder builder(node_type, _prefs->node_name);
    return builder.encodeTo(app_data);
  } else if (_prefs->advert_loc_policy == ADVERT_LOC_SHARE) {
    AdvertDataBuilder builder(node_type, _prefs->node_name, _sensors->node_lat, _sensors->node_lon);
    return builder.encodeTo(app_data);
  } else {
    AdvertDataBuilder builder(node_type, _prefs->node_name, _prefs->node_lat, _prefs->node_lon);
    return builder.encodeTo(app_data);
  }
}

void CommonCLI::handleCommand(uint32_t sender_timestamp, char* command, char* reply) {
  _save_failed = false;
  runCommand(sender_timestamp, command, reply);
  // #2948: whatever the command answered, settings that a restart would lose are an error.
  if (_save_failed) strcpy(reply, "Error: not saved, storage write failed");
}

void CommonCLI::runCommand(uint32_t sender_timestamp, char* command, char* reply) {
#ifdef OFFBAND_CLI_TRACE
    // #657 DIAGNOSTIC -- opt-in via -D OFFBAND_CLI_TRACE, never in a shipping
    // image. `led` and `display` fall through to "Unknown command" on the
    // 1.17.0 base while `fem` (the branch immediately above) and `telemetry`
    // (immediately below) both answer. Source, DWARF line table and the emitted
    // memcmp were all verified correct, so the only remaining question is what
    // bytes actually reach this function -- and whether memcmp agrees with them
    // HERE, at entry, on the same pointer the chain will use.
    {
      const size_t n = strlen(command);
      Serial.printf("[cli] len=%u raw='", (unsigned)n);
      for (size_t i = 0; i < n && i < 40; i++) {
        const unsigned char c = (unsigned char)command[i];
        if (c >= 32 && c < 127) Serial.print((char)c); else Serial.printf("\\x%02X", c);
      }
      Serial.print("' hex=");
      for (size_t i = 0; i < n && i < 16; i++) Serial.printf("%02X ", (unsigned char)command[i]);
      // Same comparisons the chain performs, evaluated at entry. If these
      // disagree with the chain's behaviour, something between here and the
      // branch is mutating `command`.
      Serial.printf("| memcmp led=%d fem=%d display=%d ptr=%p\n",
                    memcmp(command, "led", 3),
                    memcmp(command, "fem", 3),
                    memcmp(command, "display", 7),
                    (void*)command);
      Serial.flush();
    }
#endif
    if (memcmp(command, "poweroff", 8) == 0 || memcmp(command, "shutdown", 8) == 0) {
      // #1075: name the operator as the cause before the board goes down.
      offband::crashLogShutdown("user", _board->getBattMilliVolts());
      _board->powerOff();  // doesn't return
    } else if (memcmp(command, "reboot", 6) == 0) {
      _board->reboot();  // doesn't return
#ifdef OFFBAND_WDT_HANGTEST
    } else if (memcmp(command, "hangtest", 8) == 0) {
      // DEBUG-ONLY -- gated by -D OFFBAND_WDT_HANGTEST=1, so it is NEVER present
      // in a shipping image (verify with: strings firmware.bin | grep hangtest).
      //
      // Deliberately wedges the MAIN LOOP to produce the falsifiable bench test
      // both #257 and #275 require, in one shot:
      //   - #257: the hardware watchdog is fed ONLY from the main loop, so
      //     spinning here starves the feed -> NVIC reset with RESETREAS=DOG,
      //     surfaced as "Watchdog" on the next boot banner, within the
      //     startWatchdog() timeout (~30 s on rak3401).
      //   - #275: the green-LED heartbeat is loop-driven, so it MUST freeze
      //     here. A heartbeat that kept blinking through this would prove the
      //     blink is NOT a true liveness signal.
      //
      // The nop prevents the compiler from eliding a side-effect-free infinite
      // loop (C++ forward-progress rules). Does not return -- by design.
      Serial.println("hangtest: wedging main loop on purpose -- expect LED freeze then Watchdog reset (~30s)");
      Serial.flush();
      for (;;) { __asm__ __volatile__("nop"); }
    } else if (memcmp(command, "resetreason", 11) == 0) {
      // DEBUG-ONLY -- same gate. Reports the reset/shutdown reason captured at
      // boot by the early constructor (NRF52Board nrf52_early_reset_capture).
      //
      // Why this is needed at all: on these boards the reason is otherwise
      // UNREADABLE after the fact -- there is no SWD/J-Link probe on this bench
      // (so no RTT), and the boot banner prints before a USB-CDC host can
      // attach, so it goes to the void. Without this you cannot prove WHY a
      // field node rebooted.
      //
      // The captured values live in RAM for the lifetime of THIS boot, so
      // querying after a watchdog reset reports that reset -- which is exactly
      // how #257's "RESETREAS = Watchdog" acceptance gets evidenced.
      //
      // Superseded by #351 (persistent + permissioned + queryable over the
      // mesh). The MainBoard virtuals used here already exist fleet-wide and
      // return "Not available" on boards that don't implement them, so this is
      // portable, not nRF52-only.
      uint32_t rr = _board->getResetReason();
      uint8_t  sr = _board->getShutdownReason();
      sprintf(reply, "Last reset: %s (0x%lX) | Shutdown: %s (0x%02X)",
              _board->getResetReasonString(rr), (unsigned long)rr,
              _board->getShutdownReasonString(sr), (unsigned)sr);
#endif
    } else if (memcmp(command, "version", 7) == 0 && (command[7] == 0 || command[7] == ' ')) {
      // #1391: `version` and `ver` return the SAME canonical Offband string
      // (OB-first <ob>-<stock>, SHA when tagless), matching the companion device-info
      // field the client displays. The full sha/branch/build-date remain on the serial
      // boot banner (main.cpp) for deep diagnostics.
      // #2383: no wrapper -- getFirmwareVer() returns FIRMWARE_VERSION, which IS that
      // string, composed at build time. There is no longer a path that reports the
      // bare MeshCore base here.
      snprintf(reply, 160, "%s", _callbacks->getFirmwareVer());  // reply[160] CLI contract
      // #213: the in-handler keepalive moved to a file-scope constructor
      // (_xwire_keepalive_ctor near top of this file). The constructor
      // approach works on every platform; the in-handler line was
      // dead-code-eliminated on nRF52 because this handler isn't reachable
      // from main on BLE-companion builds.
    } else if (memcmp(command, "clkreboot", 9) == 0) {
      // Reset clock
      getRTCClock()->setCurrentTime(1715770351);  // 15 May 2024, 8:50pm
      _board->reboot();  // doesn't return
     } else if (memcmp(command, "advert.zerohop", 14) == 0 && (command[14] == 0 || command[14] == ' ')) {
      // send zerohop advert
      _callbacks->sendSelfAdvertisement(1500, false);  // longer delay, give CLI response time to be sent first
      strcpy(reply, "OK - zerohop advert sent");
    } else if (memcmp(command, "advert", 6) == 0) {
      // send flood advert
      _callbacks->sendSelfAdvertisement(1500, true);  // longer delay, give CLI response time to be sent first
      strcpy(reply, "OK - Advert sent");
    } else if (memcmp(command, "clock sync", 10) == 0) {
      // #607 OWNER DECISION: authenticated admin path (serial console or
      // logged-in remote CLI) -- accepted in BOTH directions. The old
      // "cannot go backwards" refusal locked in future-poisoned clocks.
      uint32_t curr = getRTCClock()->getCurrentTime();
      getRTCClock()->setCurrentTime(sender_timestamp + 1);
      offband::logClockSet("cli-clock-sync", curr, sender_timestamp + 1);
      uint32_t now = getRTCClock()->getCurrentTime();
      DateTime dt = DateTime(now);
      sprintf(reply, "OK - clock set: %02d:%02d - %d/%d/%d UTC", dt.hour(), dt.minute(), dt.day(), dt.month(), dt.year());
    } else if (memcmp(command, "start ota", 9) == 0) {
      if (!_board->startOTAUpdate(_prefs->node_name, reply)) {
        strcpy(reply, "Error");
      }
    } else if (memcmp(command, "clock", 5) == 0) {
      uint32_t now = getRTCClock()->getCurrentTime();
      DateTime dt = DateTime(now);
      sprintf(reply, "%02d:%02d - %d/%d/%d UTC", dt.hour(), dt.minute(), dt.day(), dt.month(), dt.year());
    } else if (memcmp(command, "time ", 5) == 0) {  // set time (to epoch seconds)
      uint32_t secs = _atoi(&command[5]);
      uint32_t curr = getRTCClock()->getCurrentTime();
      // #607 OWNER DECISION: authenticated owner path -- both directions.
      if (secs > 0) {
        getRTCClock()->setCurrentTime(secs);
        offband::logClockSet("cli-time", curr, secs);
        uint32_t now = getRTCClock()->getCurrentTime();
        DateTime dt = DateTime(now);
        sprintf(reply, "OK - clock set: %02d:%02d - %d/%d/%d UTC", dt.hour(), dt.minute(), dt.day(), dt.month(), dt.year());
      } else {
        strcpy(reply, "(ERR: clock cannot go backwards)");
      }
    } else if (memcmp(command, "neighbors", 9) == 0) {
      _callbacks->formatNeighborsReply(reply);
    } else if (memcmp(command, "neighbor.remove ", 16) == 0) {
      const char* hex = &command[16];
      uint8_t pubkey[PUB_KEY_SIZE];
      int hex_len = min((int)strlen(hex), PUB_KEY_SIZE*2);
      int pubkey_len = hex_len / 2;
      if (mesh::Utils::fromHex(pubkey, pubkey_len, hex)) {
        _callbacks->removeNeighbor(pubkey, pubkey_len);
        strcpy(reply, "OK");
      } else {
        strcpy(reply, "ERR: bad pubkey");
      }
    } else if (memcmp(command, "tempradio ", 10) == 0) {
      strcpy(tmp, &command[10]);
      const char *parts[5];
      int num = mesh::Utils::parseTextParts(tmp, parts, 5);
      float freq  = num > 0 ? strtof(parts[0], nullptr) : 0.0f;
      float bw    = num > 1 ? strtof(parts[1], nullptr) : 0.0f;
      uint8_t sf  = num > 2 ? atoi(parts[2]) : 0;
      uint8_t cr  = num > 3 ? atoi(parts[3]) : 0;
      int temp_timeout_mins  = num > 4 ? atoi(parts[4]) : 0;
      if (freq >= 150.0f && freq <= 2500.0f && sf >= 5 && sf <= 12 && cr >= 5 && cr <= 8 && bw >= 7.0f && bw <= 500.0f && temp_timeout_mins > 0) {
        _callbacks->applyTempRadioParams(freq, bw, sf, cr, temp_timeout_mins);
        sprintf(reply, "OK - temp params for %d mins", temp_timeout_mins);
      } else {
        strcpy(reply, "Error, invalid params");
      }
    } else if (memcmp(command, "password ", 9) == 0) {
      // change admin password
      StrHelper::strncpy(_prefs->password, &command[9], sizeof(_prefs->password));
      savePrefs();
      sprintf(reply, "password now: ");
      StrHelper::strncpy(&reply[14], _prefs->password, 160-15);   // echo back just to let admin know for sure!!
    } else if (memcmp(command, "clear stats", 11) == 0) {
      _callbacks->clearStats();
      strcpy(reply, "(OK - stats reset)");
    } else if (memcmp(command, "get ", 4) == 0) {
      handleGetCmd(sender_timestamp, command, reply);
    } else if (memcmp(command, "set ", 4) == 0) {
      handleSetCmd(sender_timestamp, command, reply);
    } else if (sender_timestamp == 0 && strcmp(command, "erase") == 0) {
      bool s = _callbacks->formatFileSystem();
      sprintf(reply, "File system erase: %s", s ? "OK" : "Err");
    } else if (memcmp(command, "ver", 3) == 0) {
      snprintf(reply, 160, "%s", _callbacks->getFirmwareVer());  // #1391: identical to 'version'. #2383: composed at build time
    } else if (memcmp(command, "board", 5) == 0) {
      sprintf(reply, "%s", _board->getManufacturerName());
    } else if (memcmp(command, "sensor get ", 11) == 0) {
      const char* key = command + 11;
      const char* val = _sensors->getSettingByKey(key);
      if (val != NULL) {
        sprintf(reply, "> %s", val);
      } else {
        strcpy(reply, "null");
      }
    } else if (memcmp(command, "sensor set ", 11) == 0) {
      strcpy(tmp, &command[11]);
      const char *parts[2];
      int num = mesh::Utils::parseTextParts(tmp, parts, 2, ' ');
      const char *key = (num > 0) ? parts[0] : "";
      const char *value = (num > 1) ? parts[1] : "null";
      if (_sensors->setSettingValue(key, value)) {
        strcpy(reply, "ok");
      } else {
        strcpy(reply, "can't find custom var");
      }
    } else if (memcmp(command, "sensor list", 11) == 0) {
      char* dp = reply;
      int start = 0;
      int end = _sensors->getNumSettings();
      if (strlen(command) > 11) {
        start = _atoi(command+12);
      }
      if (start >= end) {
        strcpy(reply, "no custom var");
      } else {
        sprintf(dp, "%d vars\n", end);
        dp = strchr(dp, 0);
        int i;
        for (i = start; i < end && (dp-reply < 134); i++) {
          sprintf(dp, "%s=%s\n",
            _sensors->getSettingName(i),
            _sensors->getSettingValue(i));
          dp = strchr(dp, 0);
        }
        if (i < end) {
          sprintf(dp, "... next:%d", i);
        } else {
          *(dp-1) = 0; // remove last CR
        }
      }
    } else if (memcmp(command, "region", 6) == 0) {
      handleRegionCmd(command, reply);
#if ENV_INCLUDE_GPS == 1
    } else if (memcmp(command, "gps on", 6) == 0) {
      if (_sensors->setSettingValue("gps", "1")) {
        _prefs->gps_enabled = 1;
        savePrefs();
        strcpy(reply, "ok");
      } else {
        strcpy(reply, "gps toggle not found");
      }
    } else if (memcmp(command, "gps off", 7) == 0) {
      if (_sensors->setSettingValue("gps", "0")) {
        _prefs->gps_enabled = 0;
        savePrefs();
        strcpy(reply, "ok");
      } else {
        strcpy(reply, "gps toggle not found");
      }
    } else if (memcmp(command, "gps sync", 8) == 0) {
      LocationProvider * l = _sensors->getLocationProvider();
      if (l != NULL) {
        l->syncTime();
        strcpy(reply, "ok");
      } else {
        strcpy(reply, "gps provider not found");
      }
    } else if (memcmp(command, "gps setloc", 10) == 0) {
      _prefs->node_lat = _sensors->node_lat;
      _prefs->node_lon = _sensors->node_lon;
      savePrefs();
      strcpy(reply, "ok");
    } else if (memcmp(command, "gps advert", 10) == 0) {
      if (strlen(command) == 10) {
        switch (_prefs->advert_loc_policy) {
          case ADVERT_LOC_NONE:
            strcpy(reply, "> none");
            break;
          case ADVERT_LOC_PREFS:
            strcpy(reply, "> prefs");
            break;
          case ADVERT_LOC_SHARE:
            strcpy(reply, "> share");
            break;
          default:
            strcpy(reply, "error");
        }
      } else if (memcmp(command+11, "none", 4) == 0) {
        _prefs->advert_loc_policy = ADVERT_LOC_NONE;
        savePrefs();
        strcpy(reply, "ok");
      } else if (memcmp(command+11, "share", 5) == 0) {
        _prefs->advert_loc_policy = ADVERT_LOC_SHARE;
        savePrefs();
        strcpy(reply, "ok");
      } else if (memcmp(command+11, "prefs", 5) == 0) {
        _prefs->advert_loc_policy = ADVERT_LOC_PREFS;
        savePrefs();
        strcpy(reply, "ok");
      } else {
        strcpy(reply, "error");
      }
    } else if (memcmp(command, "gps", 3) == 0) {
      LocationProvider * l = _sensors->getLocationProvider();
      if (l != NULL) {
        bool enabled = l->isEnabled(); // is EN pin on ?
        bool fix = l->isValid();       // has fix ?
        int sats = l->satellitesCount();
        bool active = !strcmp(_sensors->getSettingByKey("gps"), "1");
        if (enabled) {
          // #152: GPS time + clock-sync state (visible on any GPS path), appended to
          // the status line and formatted like `clock` so both compare at a glance.
          long gps_epoch = l->getTimestamp();
          bool synced = _sensors->getGpsClockSyncTime() != 0;
          char gbuf[48];
          if (gps_epoch >= (long)GPS_CLOCK_SANE_MIN) {
            DateTime gdt = DateTime((uint32_t)gps_epoch);
            snprintf(gbuf, sizeof(gbuf), "gps %02d:%02d - %d/%d/%d UTC, %s",
              gdt.hour(), gdt.minute(), gdt.day(), gdt.month(), gdt.year(),
              synced ? "synced" : "unsynced");
          } else {
            snprintf(gbuf, sizeof(gbuf), "gps --, %s", synced ? "synced" : "unsynced");
          }
          snprintf(reply, 160, "on, %s, %s, %d sats, %s",
            active?"active":"deactivated",
            fix?"fix":"no fix",
            sats, gbuf);
        } else {
          strcpy(reply, "off");
        }
      } else {
        strcpy(reply, "Can't find GPS");
      }
#endif
    } else if (memcmp(command, "powersaving on", 14) == 0) {
#if defined(NRF52_PLATFORM)
      _prefs->powersaving_enabled = 1;
      savePrefs();
      strcpy(reply, "on - Immediate effect");
#elif defined(ESP32) && !defined(WITH_BRIDGE)
      _prefs->powersaving_enabled = 1;
      savePrefs();
      strcpy(reply, "on - After 2 minutes");
#elif defined(WITH_BRIDGE)
      strcpy(reply, "Bridge not supported");
#else
      strcpy(reply, "Board not supported");
#endif
    } else if (memcmp(command, "powersaving off", 15) == 0) {
      _prefs->powersaving_enabled = 0;
      savePrefs();
      strcpy(reply, "off");
    } else if (memcmp(command, "powersaving", 11) == 0) {
      if (_prefs->powersaving_enabled) {
        strcpy(reply, "on");
      } else {
        strcpy(reply, "off");
      }
    } else if (memcmp(command, "fem on", 6) == 0) {
      _prefs->radio_fem_rxgain = 1;
      _board->setLoRaFemLnaEnabled(true);
      savePrefs();
      strcpy(reply, "ok");
    } else if (memcmp(command, "fem off", 7) == 0) {
      _prefs->radio_fem_rxgain = 0;
      _board->setLoRaFemLnaEnabled(false);
      savePrefs();
      strcpy(reply, "ok");
    } else if (memcmp(command, "fem", 3) == 0) {
      sprintf(reply, "fem lna: %s, controllable: %s, hw_state: %s",
              _prefs->radio_fem_rxgain ? "on" : "off",
              _board->canControlLoRaFemLna() ? "yes" : "no",
              _board->isLoRaFemLnaEnabled() ? "on" : "off");
    } else if (memcmp(command, "led on", 6) == 0) {
      _prefs->ui_led_enabled = 1;
      _board->setLedEnabled(true);
      savePrefs();
      strcpy(reply, "ok");
    } else if (memcmp(command, "led off", 7) == 0) {
      _prefs->ui_led_enabled = 0;
      _board->setLedEnabled(false);
      savePrefs();
      strcpy(reply, "ok");
    } else if (memcmp(command, "led", 3) == 0) {
      sprintf(reply, "led: %s, controllable: %s",
              _prefs->ui_led_enabled ? "on" : "off",
              _board->canControlLed() ? "yes" : "no");
    } else if (memcmp(command, "display always on", 17) == 0) {
#ifdef DISPLAY_CLASS
      _prefs->ui_display_mode = DISPLAY_MODE_ALWAYS_ON;
      savePrefs();
      strcpy(reply, "display: always on (screen stays lit)");
#else
      strcpy(reply, "display: unsupported (no display on this build)");
#endif
    } else if (memcmp(command, "display always off", 18) == 0) {
#ifdef DISPLAY_CLASS
      _prefs->ui_display_mode = DISPLAY_MODE_ALWAYS_OFF;
      savePrefs();
      strcpy(reply, "display: always off (screen dark)");
#else
      strcpy(reply, "display: unsupported (no display on this build)");
#endif
    } else if (memcmp(command, "display auto", 12) == 0) {
#ifdef DISPLAY_CLASS
      _prefs->ui_display_mode = DISPLAY_MODE_AUTO;
      savePrefs();
      strcpy(reply, "display: auto (on, blanks after timeout)");
#else
      strcpy(reply, "display: unsupported (no display on this build)");
#endif
    } else if (memcmp(command, "display", 7) == 0) {
#ifdef DISPLAY_CLASS
      const char* m = _prefs->ui_display_mode == DISPLAY_MODE_ALWAYS_ON  ? "always on"
                    : _prefs->ui_display_mode == DISPLAY_MODE_ALWAYS_OFF ? "always off"
                    : "auto";
      sprintf(reply, "display: %s", m);
#else
      strcpy(reply, "display: unsupported (no display on this build)");
#endif
    // #2435: on every build, not only Wi-Fi telemetry ones. `start ota` opens an
    // open soft AP, and `ota end` is the way to shut it short of a reboot.
    // Matched before the bare station-mode "ota" verb below (memcmp of 3 would
    // otherwise swallow them). scripts/check_ota_cli_placement.py keeps them here.
    } else if (memcmp(command, "ota end", 7) == 0) {
      char before[80];
      const bool was_running = _board->getOTAStatus(before, sizeof(before));
      _board->stopOTAUpdate();
      offband::otaEndReply(reply, 160, was_running);
    } else if (memcmp(command, "ota status", 10) == 0) {
      reply[0] = 0;
      _board->getOTAStatus(reply, 160);
      offband::otaStatusReply(reply, 160, reply);
#ifdef ENABLE_WIFI_TELEMETRY
    } else if (memcmp(command, "telemetry off", 13) == 0) {
      wifi_telemetry_set_disabled(1);
      strcpy(reply, "ok");
    } else if (memcmp(command, "telemetry on", 12) == 0) {
      wifi_telemetry_set_disabled(0);
      strcpy(reply, "ok");
    } else if (memcmp(command, "telemetry now", 13) == 0) {
      wifi_telemetry_force_now();
      strcpy(reply, "ok (scheduled for next loop pass)");
    } else if (memcmp(command, "telemetry", 9) == 0) {
      sprintf(reply, "telemetry: %s", wifi_telemetry_is_disabled() ? "off" : "on");
    } else if (memcmp(command, "wifi reset", 10) == 0) {
      wifi_telemetry_reset_state();
      strcpy(reply, "ok (will reconnect on next publish)");
    } else if (memcmp(command, "wifi off", 8) == 0) {
      // D3 / issue #57: revert to BURST mode immediately
      wifi_telemetry_set_persistent(0);
      strcpy(reply, "ok - burst mode");
    } else if (memcmp(command, "wifi on", 7) == 0) {
      // D3 / issue #57: enter PERSISTENT_STA mode.
      // Optional minutes argument: "wifi on" -> 15 min default, "wifi on N" -> N min.
      int minutes = 15;  // default
      if (command[7] == ' ' && command[8] != 0) {
        int parsed = atoi(&command[8]);
        if (parsed >= 1 && parsed <= 60) {
          minutes = parsed;
        } else if (parsed > 60) {
          minutes = 60;  // hard cap at 60 min (matches WIFI_PERSISTENT_MAX_MS)
        }
        // parsed < 1 or non-numeric leaves minutes at default 15
      }
      wifi_telemetry_set_persistent((uint32_t)minutes * 60000UL);
      sprintf(reply, "ok - persistent for %d min", minutes);
    } else if (memcmp(command, "wifi", 4) == 0) {
      wifi_telemetry_get_status(reply, 160);
#ifdef CMD_TRANSPORT_HTTP
    // LoRa#216: HTTP cmd-poll CLI commands.
    } else if (memcmp(command, "cmd_poll now", 12) == 0) {
      wifi_telemetry_cmd_poll_now();
      strcpy(reply, "ok (cmd-poll scheduled for next loop pass)");
    } else if (memcmp(command, "cmd_poll interval", 17) == 0) {
      // "cmd_poll interval N" -> N seconds. Out-of-range gets clamped by setter.
      uint32_t seconds = 0;
      if (command[17] == ' ' && command[18] != 0) {
        seconds = (uint32_t)atoi(command + 18);
      }
      if (seconds == 0) {
        // Bare "cmd_poll interval" returns current value, no change
        uint32_t cur_ms = wifi_telemetry_get_cmd_poll_burst_interval();
        snprintf(reply, 160, "cmd_poll burst interval = %lus",
                 (unsigned long)(cur_ms / 1000UL));
      } else {
        uint32_t set_ms = wifi_telemetry_set_cmd_poll_burst_interval(seconds);
        snprintf(reply, 160, "ok - cmd_poll burst interval = %lus (requested %lus)",
                 (unsigned long)(set_ms / 1000UL), (unsigned long)seconds);
      }
#endif
    // D5 / issue #59: STA-mode OTA start. "ota end" and "ota status" are matched
    // above, outside this block, on every build (#2435).
    } else if (memcmp(command, "ota", 3) == 0) {
      // Decision 1A: STA-mode OTA requires explicit `wifi on N` first so we don't
      // race against the BURST publisher tearing the radio down mid-upload.
      if (!wifi_telemetry_is_persistent()) {
        strcpy(reply, "ERR: run 'wifi on N' first");
      } else if (!_board->startOTAUpdateOverSTA(_prefs->node_name, _prefs->password, reply)) {
        // reply already populated by the failure path inside startOTAUpdateOverSTA
        // (e.g. "ERR: STA WiFi not connected", "ERR: OTA already running at ...")
      }
#endif
    // Epic E (#64) / E4 #68: safety/diagnostic log retrieval.
    // Order: "safety log" (10) and "safety state" (12) match before bare "safety" (6).
    // "safety state" must come before "safety log" in source order ONLY if its
    // shorter prefix "safety s" could match "safety log" - they cannot (different
    // 8th char), so order within these two is freely chosen. Bare "safety"
    // defaults to "safety state" per the issue spec.
    } else if (memcmp(command, "safety log tail", 15) == 0) {
      // Epic E / E10 #74: newest-first dump for diagnosing recent boots when
      // the oldest-first log truncates in the 160-byte buffer. Optional integer
      // arg sets max event count (default 5, cap 9 to stay within budget).
      uint8_t max_events = 5;
      if (command[15] == ' ' && command[16] != 0) {
        int parsed = atoi(&command[16]);
        if (parsed >= 1 && parsed <= 9) {
          max_events = (uint8_t)parsed;
        }
      }
      _board->getSafetyLogTail(reply, 160, max_events);
    } else if (memcmp(command, "safety log", 10) == 0) {
      _board->getSafetyLog(reply, 160);
    } else if (memcmp(command, "safety state", 12) == 0) {
      _board->getSafetyState(reply, 160);
    } else if (memcmp(command, "safety table", 12) == 0) {
      // #2297: is this unit on the partition table its firmware was built for?
      // A 4 MB board updated by OTA keeps its old table; this says so.
      _board->getPartitionTableState(reply, 160);
    } else if (memcmp(command, "safety partitions", 17) == 0) {
      // Epic E / E8 #72: dump all-partition state for OTA diagnostic visibility.
      _board->getPartitionsInfo(reply, 160);
    } else if (memcmp(command, "safety", 6) == 0) {
      // Bare "safety" -> state snapshot (most useful single-line summary).
      _board->getSafetyState(reply, 160);
    } else if (memcmp(command, "log start", 9) == 0) {
      _callbacks->setLoggingOn(true);
      strcpy(reply, "   logging on");
    } else if (memcmp(command, "log stop", 8) == 0) {
      _callbacks->setLoggingOn(false);
      strcpy(reply, "   logging off");
    } else if (memcmp(command, "log erase", 9) == 0) {
      _callbacks->eraseLogFile();
      strcpy(reply, "   log erased");
    } else if (sender_timestamp == 0 && memcmp(command, "log", 3) == 0) {
      _callbacks->dumpLogFile();
      strcpy(reply, "   EOF");
    // #395: serial-capture (caplog). Control + status are un-gated (bounded
    // replies, reachable over the companion/authenticated channel — same class
    // as the existing `set`/`ota`/`wifi` verbs, and required for the app flow
    // where an operator enables capture over the companion link). The full
    // `caplog dump` is local-console only (`sender_timestamp == 0`); the framed
    // remote download is #396. Each verb carries a terminator check
    // (`command[N] == 0 || ' '`) so a longer word (e.g. "caplog startle") is not
    // swallowed and falls through to "Unknown command".
    } else if (memcmp(command, "caplog start", 12) == 0 && (command[12] == 0 || command[12] == ' ')) {
      uint8_t lvl = MLOG_DEBUG;
      bool ok = true;
      if (command[12] == ' ' && command[13] != 0) {
        ok = meshLogLevelFromName(&command[13], &lvl);
      }
      if (!ok) {
        strcpy(reply, "ERR: level = boot|error|debug|packet");
      } else {
        meshLogSetLevel(lvl);
        meshLogSetEnabled(true);
        _prefs->caplog_level = lvl;        // #562: persist so capture survives reboot
        _prefs->caplog_enabled = 1;
        savePrefs();
        snprintf(reply, 160, "caplog on (level %s)", meshLogLevelName(lvl));
      }
    } else if (memcmp(command, "caplog forward", 14) == 0 && (command[14] == 0 || command[14] == ' ')) {
      // #561: live syslog forward -- stream captured lines off-device to the sink
      // in syslog.host/port (#566). #1060: gated on OFFBAND_CAPLOG_FORWARD, with
      // an until-off mode (`on`) that survives a reboot. Arming never switches
      // capture on and never touches the WiFi link (#1045): the reply names what
      // is missing instead. A malformed argument leaves a running forward alone.
#if defined(OFFBAND_CAPLOG_FORWARD)
      const offband::CaplogForwardArg arg =
          offband::caplogParseForwardArg((command[14] == ' ') ? &command[15] : "");
      const int until_off = offband::caplogApplyForwardArg(offband::caplogForwarder(), arg, millis());
      if (until_off >= 0 && _prefs->caplog_fwd != (uint8_t)until_off) {
        _prefs->caplog_fwd = (uint8_t)until_off;
        savePrefs();
      }
      offband::caplogForwardReply(reply, 160, arg, meshLogIsEnabled(), _prefs->syslog_host[0] != '\0',
                                  offband::caplogForwardLinkUp(), " (wifi on <min>)");
#else
      strcpy(reply, "caplog forward: not available on this build");
#endif
    } else if (memcmp(command, "caplog stop", 11) == 0 && (command[11] == 0 || command[11] == ' ')) {
      offband_applyCaplog(_prefs->caplog_level, false);
      _prefs->caplog_enabled = 0;          // #562: persist off across reboot
      savePrefs();
      strcpy(reply, "caplog off");
    } else if (memcmp(command, "caplog erase", 12) == 0 && (command[12] == 0 || command[12] == ' ')) {
      meshLogClear();
      strcpy(reply, "caplog erased");
    } else if (sender_timestamp == 0 && memcmp(command, "caplog dump", 11) == 0 && (command[11] == 0 || command[11] == ' ')) {
      meshLogDumpSerial();
      strcpy(reply, "   EOF");
    } else if (sender_timestamp == 0 && memcmp(command, "i2cscan", 7) == 0 && (command[7] == 0 || command[7] == ' ')) {
      // #1055: ask the board what is actually on its primary I2C bus. Serial-only,
      // same gate as `caplog dump`. The walk covers 0x08-0x77 on the bus AS
      // ALREADY CONFIGURED (-1, -1 = no Wire re-init), so the answer is about the
      // bus the firmware is using. On a healthy bus it takes about 17 ms (Photon-1W
      // C6, pioarduino 55.x, #2208). On the IDF 5.3 framework the same walk never
      // returned on that board and the task watchdog reset it (#2196), so it stays
      // local-console only: an operator there sees a hang, a remote caller would not.
      // Every ACK also goes through crashLogf, so the full list is in the caplog
      // ring even when the 160-byte reply has to truncate it.
#if defined(OFFBAND_CRASHLOG_ESP32) && defined(PIN_BOARD_SDA) && defined(PIN_BOARD_SCL) && (PIN_BOARD_SDA < 0 || PIN_BOARD_SCL < 0)
      // ESP32Board::begin() never starts Wire when a board declares its I2C pins
      // as -1 (Heltec CT62 and RCC6, generic ESP-NOW). Walking an unstarted bus
      // returns an error at every address, which would read as "no device
      // responded" -- a claim about a bus that does not exist.
      strcpy(reply, "i2cscan: this board has no I2C bus");
#elif defined(OFFBAND_CRASHLOG_ESP32)
      uint8_t found[16];
      const uint8_t n = offband::i2cScan(-1, -1, "cli", found, (uint8_t)sizeof(found));
      const uint8_t stored = (n < sizeof(found)) ? n : (uint8_t)sizeof(found);
      offband::formatI2cScanReply(reply, 160, found, stored, n);
#else
      strcpy(reply, "i2cscan: not available on this platform");
#endif
#if defined(WDT_TEST_HANG)
    } else if (sender_timestamp == 0 && memcmp(command, "wdt hang", 8) == 0 && (command[8] == 0 || command[8] == ' ')) {
      // #1159: prove the runtime watchdog on hardware. Console-only AND diag-only
      // (-D WDT_TEST_HANG): this is a deliberate hang, never reachable over the
      // mesh and never in a release image. The reply goes straight to the console
      // because handleCommand's caller prints `reply` only after we return, and
      // we do not return. No feed, no yield, no delay() -- delay() yields.
      Serial.printf("wdt: hanging the main loop -- expect a TASK_WDT reset in %u s\n",
                    (unsigned)WDT_TIMEOUT_SECS);
      Serial.flush();
      for (;;) { }
#endif
    } else if ((memcmp(command, "wdt", 3) == 0 && command[3] == 0)
               || (memcmp(command, "wdt status", 10) == 0 && (command[10] == 0 || command[10] == ' '))) {
      // #1159: the board's answer, not the build flag's (#1083: a watchdog that is
      // configured but never armed looks exactly like one that never had to fire).
      if (_board->isWatchdogArmed()) {
        snprintf(reply, 160, "wdt: armed, timeout %u s, fed from loop()", (unsigned)WDT_TIMEOUT_SECS);
      } else {
        strcpy(reply, "wdt: NOT armed on this board");
      }
    } else if ((memcmp(command, "caplog status", 13) == 0 && (command[13] == 0 || command[13] == ' '))
               || (memcmp(command, "caplog", 6) == 0 && command[6] == 0)) {
#if defined(OFFBAND_CAPLOG_FORWARD)
      // #1060: which forward mode is active, where it sends, and what it has sent
      // and lost, so an operator can tell until-off from a timed window.
      const offband::CaplogForwardStatus fwd = offband::caplogForwardStatusOf(
          offband::caplogForwarder(), millis(), _prefs->syslog_host, _prefs->syslog_port,
          offband::caplogForwardLinkUp());
      offband::caplogStatusLine(reply, 160, meshLogIsEnabled(), meshLogLevelName(meshLogGetLevel()),
                                (unsigned)meshLogBytesUsed(), (unsigned)meshLogCapacity(), &fwd);
#else
      snprintf(reply, 160, "caplog: %s level=%s used=%u/%u",
               meshLogIsEnabled() ? "on" : "off",
               meshLogLevelName(meshLogGetLevel()),
               (unsigned)meshLogBytesUsed(), (unsigned)meshLogCapacity());
#endif
    } else if (sender_timestamp == 0 && memcmp(command, "stats-packets", 13) == 0 && (command[13] == 0 || command[13] == ' ')) {
      _callbacks->formatPacketStatsReply(reply);
    } else if (sender_timestamp == 0 && memcmp(command, "stats-radio", 11) == 0 && (command[11] == 0 || command[11] == ' ')) {
      _callbacks->formatRadioStatsReply(reply);
    } else if (sender_timestamp == 0 && memcmp(command, "stats-core", 10) == 0 && (command[10] == 0 || command[10] == ' ')) {
      _callbacks->formatStatsReply(reply);
#if defined(OFFBAND_OBSERVER) || defined(OFFBAND_MQTT_POOL)
    // #554: broker-config CLI fall-through for BARE "mqtt ..." verbs
    // (status/enable/disable/view/clear). "get mqtt.*" / "set mqtt.*" are caught
    // earlier by the "get "/"set " intercepts (-> handleGetCmd / handleSetCmd),
    // which carry their own dispatchObserverCli fall-through.
    //
    // Previously the only dispatchObserverCli call site was stranded in
    // handleRegionCmd (reachable only via a "region"-prefixed command), so the
    // broker CLI was unreachable on the repeater (#554) -- both the serial admin
    // console and the client-over-RemoteCommand path route through here.
    //
    // reply is the CLI's fixed 160-byte reply contract (e.g. serial reply[160]);
    // handleCommand carries no reply_size, so 160 is the only size safe on every
    // caller. dispatchObserverCli is fully snprintf-bounded to reply_size, so this
    // never overruns; long "mqtt status" dumps truncate at 160 -- "mqtt view <N>"
    // gives full per-broker detail within the frame.
    } else if (offband::dispatchObserverCli(command, reply, /*reply_size=*/160,
                                             offband::wifiObserverPool())) {
      // handled by the broker-config CLI
#endif
    } else {
      strcpy(reply, "Unknown command");
    }
}

#if defined(ENABLE_WIFI_TELEMETRY)
// #20: assign one telemetry credential field. Returns true when `dest` was
// written, so the caller persists only on a real change.
//
// REFUSES anything too long rather than truncating. A cut SSID or passphrase
// still looks like a valid value and simply fails to associate, so the operator
// debugs antennas and signal while the real fault is a silently shortened
// string. Same reasoning as `set syslog.host` (#1194), which refuses for the
// same reason -- a truncated hostname sends to the wrong place.
//
// An EMPTY value clears the field. That is deliberate and is how telemetry is
// turned off again: the call site treats an empty SSID as "do not bring WiFi
// up", so a bare `set telemetry.wifi.ssid` -- NO argument at all -- disables
// publishing without a reflash. A literal `set telemetry.wifi.ssid ""` is
// REFUSED, because nothing here strips quotes and it would otherwise store the
// two quote characters as the SSID.
// Which extra rule applies on top of refuse-don't-truncate.
enum class TelKind : uint8_t {
  Plain,      // SSID, host, user, MQTT password
  WifiPass,   // also: 64 chars must be a hex PSK
  Secret,     // also: a non-empty value meets kTelCmdSecretMin
  RelayUrl,   // also: http(s):// scheme, no trailing slash, no smuggling
};

static bool setTelemetryStr(char* dest, size_t dest_size, const char* value,
                            const char* what, const char* key, char* reply,
                            TelKind kind = TelKind::Plain) {
  // The rules themselves live in TelemetryCredential.h so they are
  // host-testable; this wrapper only binds them to the CLI's fixed 160-byte
  // reply contract (see handleCommand).
  offband::CredResult r;
  switch (kind) {
    case TelKind::WifiPass: r = offband::assignWifiPass(dest, dest_size, value); break;
    case TelKind::Secret:   r = offband::assignSecret(dest, dest_size, value);   break;
    case TelKind::RelayUrl: r = offband::assignRelayUrl(dest, dest_size, value); break;
    default:                r = offband::assignCredential(dest, dest_size, value);
  }
  switch (r) {
    case offband::CredResult::Ok:
      strcpy(reply, "OK");
      return true;
    case offband::CredResult::QuotedEmpty:
      offband::credQuotedEmptyMessage(reply, 160, key);
      return false;
    case offband::CredResult::NotHexPsk:
      offband::credNotHexPskMessage(reply, 160);
      return false;
    case offband::CredResult::TooShort:
      offband::credTooShortMessage(reply, 160, what);
      return false;
    case offband::CredResult::BadUrl:
      offband::credBadUrlMessage(reply, 160);
      return false;
    case offband::CredResult::TooLong:
    default:
      offband::credTooLongMessage(reply, 160, what, dest_size);
      return false;
  }
}

// #20: match `telemetry.<key>` with EITHER a value after it or nothing at all,
// and return the value (possibly empty). Returns nullptr when `config` is a
// different command.
//
// Matching the bare key matters: `set telemetry.wifi.ssid` with no argument is
// how a field is cleared, and a handler that required a trailing space would
// make clearing reachable only by typing an invisible character. That is also
// why a literal `""` is refused rather than stored -- see assignCredential.
static const char* telSetValue(const char* config, const char* key) {
  const size_t n = strlen(key);
  if (strncmp(config, key, n) != 0) return nullptr;
  if (config[n] == '\0') return &config[n];        // bare key: clear
  if (config[n] == ' ')  return &config[n + 1];    // key + value
  return nullptr;                                  // a longer, different key
}
#endif

void CommonCLI::handleSetCmd(uint32_t sender_timestamp, char* command, char* reply) {
  const char* config = &command[4];
#if defined(ENABLE_WIFI_TELEMETRY)
  const char* tv = nullptr;   // #20: telSetValue's result, declared for the chain
#endif
  if (memcmp(config, "dutycycle ", 10) == 0) {
    float dc = atof(&config[10]);
    if (dc < 1 || dc > 100) {
      strcpy(reply, "ERROR: dutycycle must be 1-100");
    } else {
      _prefs->airtime_factor = (100.0f / dc) - 1.0f;
      savePrefs();
      float actual = 100.0f / (_prefs->airtime_factor + 1.0f);
      int a_int = (int)actual;
      int a_frac = (int)((actual - a_int) * 10.0f + 0.5f);
      sprintf(reply, "OK - %d.%d%%", a_int, a_frac);
    }
  } else if (memcmp(config, "af ", 3) == 0) {
    _prefs->airtime_factor = atof(&config[3]);
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "int.thresh ", 11) == 0) {
    _prefs->interference_threshold = atoi(&config[11]);
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "cad ", 4) == 0) {
    _prefs->cad_enabled = memcmp(&config[4], "on", 2) == 0;
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "agc.reset.interval ", 19) == 0) {
    _prefs->agc_reset_interval = atoi(&config[19]) / 4;
    savePrefs();
    sprintf(reply, "OK - interval rounded to %d", ((uint32_t) _prefs->agc_reset_interval) * 4);
  } else if (memcmp(config, "multi.acks ", 11) == 0) {
    _prefs->multi_acks = atoi(&config[11]);
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "allow.read.only ", 16) == 0) {
    _prefs->allow_read_only = memcmp(&config[16], "on", 2) == 0;
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "flood.advert.interval ", 22) == 0) {
    int hours = _atoi(&config[22]);
    if ((hours > 0 && hours < 3) || (hours > 168)) {
      strcpy(reply, "Error: interval range is 3-168 hours");
    } else {
      _prefs->flood_advert_interval = (uint8_t)(hours);
      _callbacks->updateFloodAdvertTimer();
      savePrefs();
      strcpy(reply, "OK");
    }
  } else if (memcmp(config, "advert.interval ", 16) == 0) {
    int mins = _atoi(&config[16]);
    if ((mins > 0 && mins < MIN_LOCAL_ADVERT_INTERVAL) || (mins > 240)) {
      sprintf(reply, "Error: interval range is %d-240 minutes", MIN_LOCAL_ADVERT_INTERVAL);
    } else {
      _prefs->advert_interval = (uint8_t)(mins / 2);
      _callbacks->updateAdvertTimer();
      savePrefs();
      strcpy(reply, "OK");
    }
  } else if (memcmp(config, "guest.password ", 15) == 0) {
    StrHelper::strncpy(_prefs->guest_password, &config[15], sizeof(_prefs->guest_password));
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "prv.key ", 8) == 0) {
    uint8_t prv_key[PRV_KEY_SIZE];
    bool success = mesh::Utils::fromHex(prv_key, PRV_KEY_SIZE, &config[8]);
    // only allow rekey if key is valid
    if (success && mesh::LocalIdentity::validatePrivateKey(prv_key)) {
      mesh::LocalIdentity new_id;
      new_id.readFrom(prv_key, PRV_KEY_SIZE);
      _callbacks->saveIdentity(new_id);
      strcpy(reply, "OK, reboot to apply! New pubkey: ");
      mesh::Utils::toHex(&reply[33], new_id.pub_key, PUB_KEY_SIZE);
    } else {
      strcpy(reply, "Error, bad key");
    }
  } else if (memcmp(config, "name ", 5) == 0) {
    if (isValidName(&config[5])) {
      StrHelper::strncpy(_prefs->node_name, &config[5], sizeof(_prefs->node_name));
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, bad chars");
    }
  } else if (memcmp(config, "repeat ", 7) == 0) {
    _prefs->disable_fwd = memcmp(&config[7], "off", 3) == 0;
    savePrefs();
    strcpy(reply, _prefs->disable_fwd ? "OK - repeat is now OFF" : "OK - repeat is now ON");
  } else if (memcmp(config, "radio.rxgain ", 13) == 0) {
    bool enabled = memcmp(&config[13], "on", 2) == 0;
    _prefs->rx_boosted_gain = enabled;
    savePrefs();
    if (_callbacks->setRxBoostedGain(enabled)) {
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error: unsupported");
    }
  } else if (memcmp(config, "radio.fem.rxgain ", 17) == 0) {
    if (!_board->canControlLoRaFemLna()) {
      strcpy(reply, "Error: unsupported");
    } else if (memcmp(&config[17], "on", 2) == 0) {
      if (_board->setLoRaFemLnaEnabled(true)) {
        _prefs->radio_fem_rxgain = 1;
        savePrefs();
        strcpy(reply, "OK - LoRa FEM RX gain on");
      } else {
        strcpy(reply, "Error: failed to apply LoRa FEM RX gain");
      }
    } else if (memcmp(&config[17], "off", 3) == 0) {
      if (_board->setLoRaFemLnaEnabled(false)) {
        _prefs->radio_fem_rxgain = 0;
        savePrefs();
        strcpy(reply, "OK - LoRa FEM RX gain off");
      } else {
        strcpy(reply, "Error: failed to apply LoRa FEM RX gain");
      }
    } else {
      strcpy(reply, "Error: state must be on or off");
    }
  } else if (memcmp(config, "radio ", 6) == 0) {
    strcpy(tmp, &config[6]);
    // #299: parse one MORE part than we consume. parseTextParts silently discards
    // anything past max_num, so 'set radio 910.525,62.5,7,5,foobar' used to apply
    // the first four and drop the junk without a word -- the same misleading
    // silent-accept as the 'get' side. Asking for 5 lets us see the extra and reject.
    const char *parts[5];
    int num = mesh::Utils::parseTextParts(tmp, parts, 5);
    float freq  = num > 0 ? strtof(parts[0], nullptr) : 0.0f;
    float bw    = num > 1 ? strtof(parts[1], nullptr) : 0.0f;
    uint8_t sf  = num > 2 ? atoi(parts[2]) : 0;
    uint8_t cr  = num > 3 ? atoi(parts[3]) : 0;
    if (num > 4) {
      strcpy(reply, "Error, too many params (expected freq,bw,sf,cr)");
    } else if (freq >= 150.0f && freq <= 2500.0f && sf >= 5 && sf <= 12 && cr >= 5 && cr <= 8 && bw >= 7.0f && bw <= 500.0f) {
      _prefs->sf = sf;
      _prefs->cr = cr;
      _prefs->freq = freq;
      _prefs->bw = bw;
      _callbacks->savePrefs();
      strcpy(reply, "OK - reboot to apply");
    } else {
      strcpy(reply, "Error, invalid radio params");
    }
  } else if (memcmp(config, "lat ", 4) == 0) {
    _prefs->node_lat = atof(&config[4]);
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "lon ", 4) == 0) {
    _prefs->node_lon = atof(&config[4]);
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "rxdelay ", 8) == 0) {
    float db = atof(&config[8]);
    if (db >= 0 && db <= 20.0f) {
      _prefs->rx_delay_base = db;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-20");
    }
  } else if (memcmp(config, "txdelay ", 8) == 0) {
    float f = atof(&config[8]);
    if (f >= 0 && f <= 2.0f) {
      _prefs->tx_delay_factor = f;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-2");
    }
  } else if (memcmp(config, "flood.max.unscoped ", 19) == 0) {
    uint8_t m = atoi(&config[19]);
    if (m <= 64) {
      _prefs->flood_max_unscoped = m;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, max 64");
    } 
  } else if (memcmp(config, "flood.max.advert ", 17) == 0) {
    uint8_t m = atoi(&config[17]);
    if (m <= 64) {
      _prefs->flood_max_advert = m;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, max 64");
    }
  } else if (memcmp(config, "syslog.host ", 12) == 0) {
    // #566: runtime caplog syslog-forward sink host (empty = forward off).
    // #1194: a name too long to keep whole is refused, never cut -- a cut name
    // would send to the wrong place while the reply said OK.
    if (offband::caplogCheckSinkHost(&config[12], sizeof(_prefs->syslog_host) - 1, reply, 160)) {
      strncpy(_prefs->syslog_host, &config[12], sizeof(_prefs->syslog_host) - 1);
      _prefs->syslog_host[sizeof(_prefs->syslog_host) - 1] = '\0';
      savePrefs();
      strcpy(reply, "OK");
    }
  } else if (memcmp(config, "syslog.port ", 12) == 0) {
    int p = atoi(&config[12]);
    if (p > 0 && p <= 65535) {
      _prefs->syslog_port = (uint16_t)p;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, port 1-65535");
    }
#if defined(ENABLE_WIFI_TELEMETRY)
  // #20: telemetry credentials at runtime, so a released image carries none.
  // A value too long is REFUSED, never truncated: a cut SSID or passphrase
  // fails to associate while the reply says OK, and the operator then debugs
  // the radio instead of the typo. Same rule as `set syslog.host` (#1194).
  } else if ((tv = telSetValue(config, "telemetry.wifi.ssid")) != nullptr) {
    if (setTelemetryStr(_prefs->tel_wifi_ssid, sizeof(_prefs->tel_wifi_ssid),
                        tv, "SSID", "telemetry.wifi.ssid", reply)) {
      savePrefs();
    }
  } else if ((tv = telSetValue(config, "telemetry.wifi.pass")) != nullptr) {
    if (setTelemetryStr(_prefs->tel_wifi_pass, sizeof(_prefs->tel_wifi_pass),
                        tv, "passphrase", "telemetry.wifi.pass", reply,
                        TelKind::WifiPass)) {
      savePrefs();
    }
  } else if ((tv = telSetValue(config, "telemetry.mqtt.host")) != nullptr) {
    if (setTelemetryStr(_prefs->tel_mqtt_host, sizeof(_prefs->tel_mqtt_host),
                        tv, "host", "telemetry.mqtt.host", reply)) {
      savePrefs();
    }
  } else if ((tv = telSetValue(config, "telemetry.mqtt.user")) != nullptr) {
    if (setTelemetryStr(_prefs->tel_mqtt_user, sizeof(_prefs->tel_mqtt_user),
                        tv, "user", "telemetry.mqtt.user", reply)) {
      savePrefs();
    }
  } else if ((tv = telSetValue(config, "telemetry.mqtt.pass")) != nullptr) {
    if (setTelemetryStr(_prefs->tel_mqtt_pass, sizeof(_prefs->tel_mqtt_pass),
                        tv, "password", "telemetry.mqtt.pass", reply)) {
      savePrefs();
    }
  } else if ((tv = telSetValue(config, "telemetry.cmd.secret")) != nullptr) {
    if (setTelemetryStr(_prefs->tel_cmd_secret, sizeof(_prefs->tel_cmd_secret),
                        tv, "secret", "telemetry.cmd.secret", reply,
                        TelKind::Secret)) {
      savePrefs();
    }
  } else if ((tv = telSetValue(config, "telemetry.cmd.url")) != nullptr) {
    if (setTelemetryStr(_prefs->tel_cmd_url, sizeof(_prefs->tel_cmd_url),
                        tv, "URL", "telemetry.cmd.url", reply,
                        TelKind::RelayUrl)) {
      savePrefs();
    }
  } else if ((tv = telSetValue(config, "telemetry.mqtt.port")) != nullptr) {
    // A bare `set telemetry.mqtt.port` clears it back to "unset", which makes
    // the call site fall through to 1883 -- the same clear-by-empty shape as
    // the five strings, rather than a second convention to remember.
    if (tv[0] == '\0') {
      _prefs->tel_mqtt_port = 0;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      int p = atoi(tv);
      if (p > 0 && p <= 65535) {
        _prefs->tel_mqtt_port = (uint16_t)p;
        savePrefs();
        strcpy(reply, "OK");
      } else {
        strcpy(reply, "Error, port 1-65535");
      }
    }
#endif
  } else if (memcmp(config, "flood.max ", 10) == 0) {
    uint8_t m = atoi(&config[10]);
    if (m <= 64) {
      _prefs->flood_max = m;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, max 64");
    }
  } else if (memcmp(config, "direct.txdelay ", 15) == 0) {
    float f = atof(&config[15]);
    if (f >= 0 && f <= 2.0f) {
      _prefs->direct_tx_delay_factor = f;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0-2");
    }
  } else if (memcmp(config, "owner.info ", 11) == 0) {
    config += 11;
    char *dp = _prefs->owner_info;
    while (*config && dp - _prefs->owner_info < sizeof(_prefs->owner_info)-1) {
      *dp++ = (*config == '|') ? '\n' : *config;    // translate '|' to newline chars
      config++;
    }
    *dp = 0;
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "path.hash.mode ", 15) == 0) {
    config += 15;
    uint8_t mode = atoi(config);
    if (mode < 3) {
      _prefs->path_hash_mode = mode;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error, must be 0,1, or 2");
    }
  } else if (memcmp(config, "loop.detect ", 12) == 0) {
    config += 12;
    uint8_t mode;
    if (memcmp(config, "off", 3) == 0) {
      mode = LOOP_DETECT_OFF;
    } else if (memcmp(config, "minimal", 7) == 0) {
      mode = LOOP_DETECT_MINIMAL;
    } else if (memcmp(config, "moderate", 8) == 0) {
      mode = LOOP_DETECT_MODERATE;
    } else if (memcmp(config, "strict", 6) == 0) {
      mode = LOOP_DETECT_STRICT;
    } else {
      mode = 0xFF;
      strcpy(reply, "Error, must be: off, minimal, moderate, or strict");
    }
    if (mode != 0xFF) {
      _prefs->loop_detect = mode;
      savePrefs();
      strcpy(reply, "OK");
    }
  } else if (memcmp(config, "tx ", 3) == 0) {
    // #2761: saved at the board's maximum (or -9) and reported, never unchecked.
    const offband::TxPowerLimited tx = offband::limitTxPower(atol(&config[3]), offband::kBoardTxPowerMax);
    _prefs->tx_power_dbm = tx.value;
    savePrefs();
    _callbacks->setTxPower(_prefs->tx_power_dbm);
    offband::formatTxReply(reply, tx);
  } else if (sender_timestamp == 0 && memcmp(config, "freq ", 5) == 0) {
    _prefs->freq = atof(&config[5]);
    savePrefs();
    strcpy(reply, "OK - reboot to apply");
#ifdef WITH_BRIDGE
  } else if (memcmp(config, "bridge.enabled ", 15) == 0) {
    _prefs->bridge_enabled = memcmp(&config[15], "on", 2) == 0;
    _callbacks->setBridgeState(_prefs->bridge_enabled);
    savePrefs();
    strcpy(reply, "OK");
  } else if (memcmp(config, "bridge.delay ", 13) == 0) {
    int delay = _atoi(&config[13]);
    if (delay >= 0 && delay <= 10000) {
      _prefs->bridge_delay = (uint16_t)delay;
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error: delay must be between 0-10000 ms");
    }
  } else if (memcmp(config, "bridge.source ", 14) == 0) {
    _prefs->bridge_pkt_src = memcmp(&config[14], "rx", 2) == 0;
    savePrefs();
    strcpy(reply, "OK");
#endif
#ifdef WITH_RS232_BRIDGE
  } else if (memcmp(config, "bridge.baud ", 12) == 0) {
    uint32_t baud = atoi(&config[12]);
    if (baud >= 9600 && baud <= BRIDGE_MAX_BAUD) {
      _prefs->bridge_baud = (uint32_t)baud;
      _callbacks->restartBridge();
      savePrefs();
      strcpy(reply, "OK");
    } else {
      sprintf(reply, "Error: baud rate must be between 9600-%d",BRIDGE_MAX_BAUD);
    }
#endif
#ifdef WITH_ESPNOW_BRIDGE
  } else if (memcmp(config, "bridge.channel ", 15) == 0) {
    int ch = atoi(&config[15]);
    if (ch > 0 && ch < 15) {
      _prefs->bridge_channel = (uint8_t)ch;
      _callbacks->restartBridge();
      savePrefs();
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Error: channel must be between 1-14");
    }
  } else if (memcmp(config, "bridge.secret ", 14) == 0) {
    StrHelper::strncpy(_prefs->bridge_secret, &config[14], sizeof(_prefs->bridge_secret));
    _callbacks->restartBridge();
    savePrefs();
    strcpy(reply, "OK");
#endif
  } else if (memcmp(config, "adc.multiplier ", 15) == 0) {
    _prefs->adc_multiplier = atof(&config[15]);
    if (_board->setAdcMultiplier(_prefs->adc_multiplier)) {
      savePrefs();
      if (_prefs->adc_multiplier == 0.0f) {
        strcpy(reply, "OK - using default board multiplier");
      } else {
        sprintf(reply, "OK - multiplier set to %.3f", _prefs->adc_multiplier);
      }
    } else {
      _prefs->adc_multiplier = 0.0f;
      strcpy(reply, "Error: unsupported");
    };
#if defined(OFFBAND_OBSERVER) || defined(OFFBAND_MQTT_POOL)
  // #554: "set mqtt.*" (mqtt.broker.<N>.*, mqtt.iata, mqtt.status_interval) ->
  // broker CLI. dispatchObserverCli strips the "set " head itself. 160 = the
  // fixed CLI reply contract (see handleCommand note); set-echo replies are short.
  } else if (offband::dispatchObserverCli(command, reply, /*reply_size=*/160,
                                          offband::wifiObserverPool())) {
    // handled by the broker-config CLI
#endif
  #if defined(USE_LR2021)
  } else if (memcmp(config, "extra.sf ", 9) == 0) {
    strcpy(tmp, &config[9]);
    const char *parts[4];
    uint8_t sideDetSFs[4];
    int num = mesh::Utils::parseTextParts(tmp, parts, 4);
    if (num > 3) {
      sprintf(reply, "Invalid extra SF config");
    } else {
      for (int i = 0; i < num; i++) {
        sideDetSFs[i] = atoi(parts[i]);
      }
      sideDetSFs[num] = 0;
      if (_callbacks->configSideDetectors(sideDetSFs, num, _prefs->bw)) {
        for (int i = 0; i <= num; i++) _prefs->extra_sf[i] = sideDetSFs[i];
        savePrefs();
        sprintf(reply, "OK - extra SFs set");
      } else {
        sprintf(reply, "Invalid extra SF config");
      }
    }
  #endif
  } else {
    strcpy(reply, "unknown config: ");
    StrHelper::strncpy(&reply[16], config, 160-17);
  }
}

// #299: exact-token match for CLI 'get' keys. The bare memcmp prefix compares that
// gated this chain let any garbage suffix through -- 'get radio foobar' matched the
// "radio" prefix and silently returned the radio settings instead of the standard
// unknown-command error (it also let a longer key be shadowed by a shorter sibling).
//
// The key must consume the WHOLE remaining token, not merely be followed by a space:
// EVERY 'get' key in this chain is valueless (each one just prints a pref), so a
// trailing term is always a user error -- typically a command copied from another
// fork or version, which is exactly the upstream repro (a user typed the
// non-existent 'get radio.fem.rxgain', got the radio settings back, and concluded
// the knob was broken). Accepting "key + space + anything" would leave that repro
// unfixed. Trailing whitespace alone is tolerated.
//
// strncmp (not memcmp) so a config shorter than the key cannot read past its NUL.
static bool isKey(const char* config, const char* key) {
  size_t n = strlen(key);
  if (strncmp(config, key, n) != 0) return false;
  const char* p = &config[n];
  while (*p == ' ') p++;
  return *p == 0;
}

void CommonCLI::handleGetCmd(uint32_t sender_timestamp, char* command, char* reply) {
  const char* config = &command[4];
  if (isKey(config, "dutycycle")) {
    float dc = 100.0f / (_prefs->airtime_factor + 1.0f);
    int dc_int = (int)dc;
    int dc_frac = (int)((dc - dc_int) * 10.0f + 0.5f);
    sprintf(reply, "> %d.%d%%", dc_int, dc_frac);
  } else if (isKey(config, "af")) {
    sprintf(reply, "> %s", StrHelper::ftoa(_prefs->airtime_factor));
  } else if (isKey(config, "int.thresh")) {
    sprintf(reply, "> %d", (uint32_t) _prefs->interference_threshold);
  } else if (isKey(config, "agc.reset.interval")) {
    sprintf(reply, "> %d", ((uint32_t) _prefs->agc_reset_interval) * 4);
  } else if (isKey(config, "cad")) {
    sprintf(reply, "> %s", _prefs->cad_enabled ? "on" : "off");
  } else if (isKey(config, "multi.acks")) {
    sprintf(reply, "> %d", (uint32_t) _prefs->multi_acks);
  } else if (isKey(config, "allow.read.only")) {
    sprintf(reply, "> %s", _prefs->allow_read_only ? "on" : "off");
  } else if (isKey(config, "flood.advert.interval")) {
    sprintf(reply, "> %d", ((uint32_t) _prefs->flood_advert_interval));
  } else if (isKey(config, "advert.interval")) {
    sprintf(reply, "> %d", ((uint32_t) _prefs->advert_interval) * 2);
  } else if (isKey(config, "guest.password")) {
    sprintf(reply, "> %s", _prefs->guest_password);
  } else if (sender_timestamp == 0 && isKey(config, "prv.key")) {  // from serial command line only
    uint8_t prv_key[PRV_KEY_SIZE];
    int len = _callbacks->getSelfId().writeTo(prv_key, PRV_KEY_SIZE);
    mesh::Utils::toHex(tmp, prv_key, len);
    sprintf(reply, "> %s", tmp);
  } else if (isKey(config, "name")) {
    sprintf(reply, "> %s", _prefs->node_name);
  } else if (isKey(config, "repeat")) {
    sprintf(reply, "> %s", _prefs->disable_fwd ? "off" : "on");
  } else if (isKey(config, "lat")) {
    sprintf(reply, "> %s", StrHelper::ftoa(_prefs->node_lat));
  } else if (isKey(config, "lon")) {
    sprintf(reply, "> %s", StrHelper::ftoa(_prefs->node_lon));
  } else if (isKey(config, "radio.rxgain")) {
    sprintf(reply, "> %s", _prefs->rx_boosted_gain ? "on" : "off");
  } else if (isKey(config, "radio.fem.rxgain")) {
    if (!_board->canControlLoRaFemLna()) {
      strcpy(reply, "Error: unsupported");
    } else {
      sprintf(reply, "> %s", _board->isLoRaFemLnaEnabled() ? "on" : "off");
    }
  } else if (isKey(config, "radio")) {
    char freq[16], bw[16];
    strcpy(freq, StrHelper::ftoa3(_prefs->freq));
    strcpy(bw, StrHelper::ftoa3(_prefs->bw));
    sprintf(reply, "> %s,%s,%d,%d", freq, bw, (uint32_t)_prefs->sf, (uint32_t)_prefs->cr);
  } else if (isKey(config, "rxdelay")) {
    sprintf(reply, "> %s", StrHelper::ftoa(_prefs->rx_delay_base));
  } else if (isKey(config, "txdelay")) {
    sprintf(reply, "> %s", StrHelper::ftoa(_prefs->tx_delay_factor));
  } else if (isKey(config, "flood.max.advert")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->flood_max_advert);
  } else if (isKey(config, "flood.max.unscoped")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->flood_max_unscoped);
  } else if (isKey(config, "flood.max")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->flood_max);
  } else if (isKey(config, "direct.txdelay")) {
    sprintf(reply, "> %s", StrHelper::ftoa(_prefs->direct_tx_delay_factor));
  } else if (isKey(config, "syslog.host")) {
    sprintf(reply, "> %s", _prefs->syslog_host);       // #566 (empty = forward off)
  } else if (isKey(config, "syslog.port")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->syslog_port); // #566
#if defined(ENABLE_WIFI_TELEMETRY)
  // #20: the two secrets are WRITE-ONLY, reported as (set)/(unset) and never
  // echoed -- the same rule ConfigSchema already applies to a broker password.
  // This CLI is reachable over the mesh by any authenticated admin, so a GET
  // that returned the WiFi passphrase would put it on the air.
  } else if (isKey(config, "telemetry.wifi.ssid")) {
    sprintf(reply, "> %s", _prefs->tel_wifi_ssid);
  } else if (isKey(config, "telemetry.wifi.pass")) {
    sprintf(reply, "> %s", _prefs->tel_wifi_pass[0] ? "(set)" : "(unset)");
  } else if (isKey(config, "telemetry.mqtt.host")) {
    sprintf(reply, "> %s", _prefs->tel_mqtt_host);
  } else if (isKey(config, "telemetry.mqtt.port")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->tel_mqtt_port);
  } else if (isKey(config, "telemetry.mqtt.user")) {
    sprintf(reply, "> %s", _prefs->tel_mqtt_user);
  } else if (isKey(config, "telemetry.mqtt.pass")) {
    sprintf(reply, "> %s", _prefs->tel_mqtt_pass[0] ? "(set)" : "(unset)");
  } else if (isKey(config, "telemetry.cmd.secret")) {
    // Write-only for the same reason, and more so: this one authenticates OTA
    // start and arbitrary CLI, so echoing it would hand over the node.
    sprintf(reply, "> %s", _prefs->tel_cmd_secret[0] ? "(set)" : "(unset)");
  } else if (isKey(config, "telemetry.cmd.url")) {
    sprintf(reply, "> %s", _prefs->tel_cmd_url);
#endif
  } else if (isKey(config, "owner.info")) {
    auto start = reply;
    *reply++ = '>';
    *reply++ = ' ';
    const char* sp = _prefs->owner_info;
    while (*sp && reply - start < 159) {
      *reply++ = (*sp == '\n') ? '|' : *sp;    // translate newline back to orig '|'
      sp++;
    }
    *reply = 0;  // set null terminator
  } else if (isKey(config, "path.hash.mode")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->path_hash_mode);
  } else if (isKey(config, "loop.detect")) {
    if (_prefs->loop_detect == LOOP_DETECT_OFF) {
      strcpy(reply, "> off");
    } else if (_prefs->loop_detect == LOOP_DETECT_MINIMAL) {
      strcpy(reply, "> minimal");
    } else if (_prefs->loop_detect == LOOP_DETECT_MODERATE) {
      strcpy(reply, "> moderate");
    } else {
      strcpy(reply, "> strict");
    }
  } else if (isKey(config, "tx")) {
    sprintf(reply, "> %d", (int32_t) _prefs->tx_power_dbm);
  } else if (isKey(config, "freq")) {
    sprintf(reply, "> %s", StrHelper::ftoa3(_prefs->freq));
  } else if (isKey(config, "public.key")) {
    strcpy(reply, "> ");
    mesh::Utils::toHex(&reply[2], _callbacks->getSelfId().pub_key, PUB_KEY_SIZE);
  } else if (isKey(config, "role")) {
    sprintf(reply, "> %s", _callbacks->getRole());
  } else if (isKey(config, "bridge.type")) {
    sprintf(reply, "> %s",
#ifdef WITH_RS232_BRIDGE
            "rs232"
#elif WITH_ESPNOW_BRIDGE
            "espnow"
#else
            "none"
#endif
    );
#ifdef WITH_BRIDGE
  } else if (isKey(config, "bridge.enabled")) {
    sprintf(reply, "> %s", _prefs->bridge_enabled ? "on" : "off");
  } else if (isKey(config, "bridge.delay")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->bridge_delay);
  } else if (isKey(config, "bridge.source")) {
    sprintf(reply, "> %s", _prefs->bridge_pkt_src ? "logRx" : "logTx");
#endif
#ifdef WITH_RS232_BRIDGE
  } else if (isKey(config, "bridge.baud")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->bridge_baud);
#endif
#ifdef WITH_ESPNOW_BRIDGE
  } else if (isKey(config, "bridge.channel")) {
    sprintf(reply, "> %d", (uint32_t)_prefs->bridge_channel);
  } else if (isKey(config, "bridge.secret")) {
    sprintf(reply, "> %s", _prefs->bridge_secret);
#endif
  } else if (isKey(config, "bootloader.ver")) {
  #ifdef NRF52_PLATFORM
      char ver[32];
      if (_board->getBootloaderVersion(ver, sizeof(ver))) {
          sprintf(reply, "> %s", ver);
      } else {
          strcpy(reply, "> unknown");
      }
  #else
      strcpy(reply, "Error: unsupported");
  #endif
  } else if (isKey(config, "adc.multiplier")) {
    float adc_mult = _board->getAdcMultiplier();
    if (adc_mult == 0.0f) {
      strcpy(reply, "Error: unsupported");
    } else {
      sprintf(reply, "> %.3f", adc_mult);
    }
  // Power management commands
  } else if (isKey(config, "pwrmgt.support")) {
#ifdef NRF52_POWER_MANAGEMENT
    strcpy(reply, "> supported");
#else
    strcpy(reply, "> unsupported");
#endif
  } else if (isKey(config, "pwrmgt.source")) {
#ifdef NRF52_POWER_MANAGEMENT
    strcpy(reply, _board->isExternalPowered() ? "> external" : "> battery");
#else
    strcpy(reply, "ERROR: Power management not supported");
#endif
  } else if (isKey(config, "pwrmgt.bootreason")) {
#ifdef NRF52_POWER_MANAGEMENT
    sprintf(reply, "> Reset: %s; Shutdown: %s",
      _board->getResetReasonString(_board->getResetReason()),
      _board->getShutdownReasonString(_board->getShutdownReason()));
#else
    strcpy(reply, "ERROR: Power management not supported");
#endif
  } else if (isKey(config, "pwrmgt.bootmv")) {
#ifdef NRF52_POWER_MANAGEMENT
    sprintf(reply, "> %u mV", _board->getBootVoltage());
#else
    strcpy(reply, "ERROR: Power management not supported");
#endif
#if defined(OFFBAND_OBSERVER) || defined(OFFBAND_MQTT_POOL)
  // #554: "get mqtt.broker.<N>.<key>" -> broker CLI (symmetric read of the
  // "set mqtt.broker.*" surface). dispatchObserverCli strips the "get " head.
  // 160 = the fixed CLI reply contract (see handleCommand note).
  } else if (offband::dispatchObserverCli(command, reply, /*reply_size=*/160,
                                          offband::wifiObserverPool())) {
    // handled by the broker-config CLI
#endif
  } else if (isKey(config, "extra.sf")) {
    char* tmp = reply;
    for (int i = 0; i < 3 && _prefs->extra_sf[i] != 0; i++) {
      tmp += sprintf(tmp, "%s%d", (i == 0) ? "" : ",", _prefs->extra_sf[i]);
    } 
    if (tmp == reply) {
      sprintf(reply, "No extra SF configured");
    }
  } else {
    sprintf(reply, "??: %s", config);
  }
}

static char* skipSpaces(char* s) {
  while (*s == ' ') s++;
  return s;
}

static void rtrimSpaces(char* s) {
  char* e = s + strlen(s);
  while (e > s && e[-1] == ' ') *--e = '\0';
}

static char* takeToken(char** cursor) {
  char* p = skipSpaces(*cursor);
  if (*p == '\0') { *cursor = p; return nullptr; }
  char* tok = p;
  while (*p && *p != ' ') p++;
  if (*p) *p++ = '\0';
  *cursor = p;
  return tok;
}

static char* splitNameJump(char* tok) {
  for (char* q = tok; *q; q++) {
    if (*q == '|' || *q == ',') {
      *q = '\0';
      char* jump = skipSpaces(q + 1);
      rtrimSpaces(jump);
      return jump;
    }
  }
  return nullptr;
}

static bool processRegionDefSegment(RegionMap* map, char* tok, RegionEntry** cursor, char* reply) {
  char* jump = splitNameJump(tok);
  char* name = skipSpaces(tok);
  if (*name == '\0') { snprintf(reply, 160, "Err - empty name"); return false; }
  if (jump && *jump == '\0') { snprintf(reply, 160, "Err - empty jump"); return false; }

  RegionEntry* r = map->putRegion(name, (*cursor)->id);
  if (r == NULL) { snprintf(reply, 160, "Err - put failed: %s", name); return false; }
  r->flags = 0;

  if (jump) {
    RegionEntry* j = map->findByNamePrefix(jump);
    if (j == NULL) { snprintf(reply, 160, "Err - unknown jump: %s", jump); return false; }
    *cursor = j;
  } else {
    *cursor = r;
  }
  return true;
}

void CommonCLI::handleRegionCmd(char* command, char* reply) {
  reply[0] = 0;

  // `region def`: must run before parseTextParts mutates the buffer
  char* cmd = skipSpaces(command);
  if (strncmp(cmd, "region def", 10) == 0 && (cmd[10] == ' ' || cmd[10] == '\0')) {
    char* payload = skipSpaces(cmd + 10);
    rtrimSpaces(payload);
    if (*payload == '\0') { snprintf(reply, 160, "Err - empty def"); return; }

    RegionEntry* cursor = &_region_map->getWildcard();
    for (char* tok; (tok = takeToken(&payload)) != nullptr; ) {
      if (!processRegionDefSegment(_region_map, tok, &cursor, reply)) return;
    }
    _region_map->exportTo(reply, 160);
    return;
  }

  const char* parts[4];
  int n = mesh::Utils::parseTextParts(command, parts, 4, ' ');
  if (n == 1) {
    _region_map->exportTo(reply, 160);
  } else if (n >= 2 && strcmp(parts[1], "load") == 0) {
    _callbacks->startRegionsLoad();
  } else if (n >= 2 && strcmp(parts[1], "save") == 0) {
    _prefs->discovery_mod_timestamp = getRTCClock()->getCurrentTime();   // this node is now 'modified' (for discovery info)
    savePrefs();
    bool success = _callbacks->saveRegions();
    strcpy(reply, success ? "OK" : "Err - save failed");
  } else if (n >= 3 && strcmp(parts[1], "allowf") == 0) {
    auto region = _region_map->findByNamePrefix(parts[2]);
    if (region) {
      region->flags &= ~REGION_DENY_FLOOD;
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Err - unknown region");
    }
  } else if (n >= 3 && strcmp(parts[1], "denyf") == 0) {
    auto region = _region_map->findByNamePrefix(parts[2]);
    if (region) {
      region->flags |= REGION_DENY_FLOOD;
      strcpy(reply, "OK");
    } else {
      strcpy(reply, "Err - unknown region");
    }
  } else if (n >= 3 && strcmp(parts[1], "get") == 0) {
    auto region = _region_map->findByNamePrefix(parts[2]);
    if (region) {
      auto parent = _region_map->findById(region->parent);
      if (parent && parent->id != 0) {
        sprintf(reply, " %s (%s) %s", region->name, parent->name, (region->flags & REGION_DENY_FLOOD) ? "" : "F");
      } else {
        sprintf(reply, " %s %s", region->name, (region->flags & REGION_DENY_FLOOD) ? "" : "F");
      }
    } else {
      strcpy(reply, "Err - unknown region");
    }
  } else if (n >= 3 && strcmp(parts[1], "home") == 0) {
    auto home = _region_map->findByNamePrefix(parts[2]);
    if (home) {
      _region_map->setHomeRegion(home);
      sprintf(reply, " home is now %s", home->name);
    } else {
      strcpy(reply, "Err - unknown region");
    }
  } else if (n == 2 && strcmp(parts[1], "home") == 0) {
    auto home = _region_map->getHomeRegion();
    sprintf(reply, " home is %s", home ? home->name : "*");
  } else if (n >= 3 && strcmp(parts[1], "default") == 0) {
    if (strcmp(parts[2], "<null>") == 0) {
      _region_map->setDefaultRegion(NULL);
      _callbacks->onDefaultRegionChanged(NULL);
      _callbacks->saveRegions();  // persist in one atomic step
      sprintf(reply, " default scope is now <null>");
    } else {
      auto def = _region_map->findByNamePrefix(parts[2]);
      if (def == NULL) {
        def = _region_map->putRegion(parts[2], 0);  // auto-create the default region
      }
      if (def) {
        def->flags = 0;   // make sure allow flood enabled
        _region_map->setDefaultRegion(def);
        _callbacks->onDefaultRegionChanged(def);
        _callbacks->saveRegions();  // persist in one atomic step
        sprintf(reply, " default scope is now %s", def->name);
      } else {
        strcpy(reply, "Err - region table full");
      }
    }
  } else if (n == 2 && strcmp(parts[1], "default") == 0) {
    auto def = _region_map->getDefaultRegion();
    sprintf(reply, " default scope is %s", def ? def->name : "<null>");
  } else if (n >= 3 && strcmp(parts[1], "put") == 0) {
    auto parent = n >= 4 ? _region_map->findByNamePrefix(parts[3]) : &(_region_map->getWildcard());
    if (parent == NULL) {
      strcpy(reply, "Err - unknown parent");
    } else {
      auto region = _region_map->putRegion(parts[2], parent->id);
      if (region == NULL) {
        strcpy(reply, "Err - unable to put");
      } else {
        region->flags = 0;   // New default: enable flood
        strcpy(reply, "OK - (flood allowed)");
      }
    }
  } else if (n >= 3 && strcmp(parts[1], "remove") == 0) {
    auto region = _region_map->findByName(parts[2]);
    if (region) {
      if (_region_map->removeRegion(*region)) {
        strcpy(reply, "OK");
      } else {
        strcpy(reply, "Err - not empty");
      }
    } else {
      strcpy(reply, "Err - not found");
    }
  } else if (n >= 3 && strcmp(parts[1], "list") == 0) {
    uint8_t mask = 0;
    bool invert = false;
    
    if (strcmp(parts[2], "allowed") == 0) {
      mask = REGION_DENY_FLOOD;
      invert = false;  // list regions that DON'T have DENY flag
    } else if (strcmp(parts[2], "denied") == 0) {
      mask = REGION_DENY_FLOOD;
      invert = true;   // list regions that DO have DENY flag
    } else {
      strcpy(reply, "Err - use 'allowed' or 'denied'");
      return;
    }
    
    int len = _region_map->exportNamesTo(reply, 160, mask, invert);
    if (len == 0) {
      strcpy(reply, "-none-");
    }
  // #554: the dispatchObserverCli fall-through that used to sit HERE was dead --
  // handleRegionCmd is only entered for "region"-prefixed commands, so mqtt verbs
  // never reached it. Moved to the real terminals of handleCommand / handleSetCmd
  // / handleGetCmd (search "#554"). Left this note so it is not re-added here.
#if defined(OFFBAND_CONFIG_CLI)
  } else if (offband::config::dispatchCliLine(command, reply, /*reply_size=*/1024)) {
    // #462: shared config-CLI bridge -- generic `set <key> <value>` / `get <key>`
    // routed to the registered config providers. Runs AFTER the observer CLI so
    // a combined build lets the observer's richer grammar win first; on a
    // non-observer role this is the whole config CLI surface.
#endif
  } else {
    strcpy(reply, "Err - ??");
  }
}
