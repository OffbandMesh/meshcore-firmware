#include "MyMesh.h"

#include <Arduino.h> // needed for PlatformIO
#include <Mesh.h>
#include <MeshLog.h>  // #396: serial-capture buffer access for the caplog download
// #1316: crashLogf() for stream-abandonment reports. Chosen over mesh_log_line because
// capture is OFF by default on a shipping build (#428), so mesh_log_line reaches nothing
// on the images testers actually run -- while the crashlog ring is always present and
// survives a reset. Safe on a USB companion: since #1087 crashLogSerialWrite suppresses
// its Serial echo when the console carries the framed protocol.
#include "helpers/diagnostics/CrashLog.h"
#include "helpers/TxPowerLimit.h"   // #2761
#include "helpers/StreamAbandonReport.h"   // #1316: the rate limit + wording, unit-tested
#include <helpers/ClockSanity.h>  // #607: owner-path clock sets + audit log
#include <helpers/ClientRepeatPolicy.h>  // #1653: the repeat frequency rule, host-tested
#include "helpers/CdcConsoleFlush.h"   // #1035: right-flush (ZLP) for the USB-Serial-JTAG console
// #1621: ble_frame::bleSafeFrame() -- the frame bound a builder may use when the link
// it will be delivered over is not known yet (offline-queued frames).
#include <helpers/BleFrameSizing.h>
// #1523: the per-channel tune's encoding. Header-only constexpr, and the builtin table is
// internal-linkage, so a variant that only names the unset value emits nothing of it.
#include <helpers/ui/TuneSlots.h>
#include <helpers/ChannelNotify.h>
#include <helpers/AckTable.h>            // #999: what reusing a pending ACK slot costs
#include <helpers/OffbandInfoAdvert.h>   // #1994: the 0xC5 0x1C capability advert
#include <helpers/IndicatorCaps.h>      // #2068: what this radio may claim about its indicators
#include <helpers/OffbandInfoPlan.h>    // #2214: which advert records, in which order
#include <helpers/ConferenceFrames.h>   // #2642: the Queen City Con switch over 0xC5
#include <helpers/AlertOutputFrames.h>  // #2855: the alert output over 0xC5
#include <helpers/ChannelSlotGuard.h>   // #1865: no channel written over another
#include <helpers/ChannelKeys.h>        // #1896: Public's key, for the slot guard
#include <helpers/BlePin.h>             // #2222: a PIN set while running is used at once
#ifdef OFFBAND_BENCH_SOAK
  #include <helpers/diagnostics/BenchSoak.h>   // #2674 E1: bench only, set by no build config
#endif
#ifdef PIN_BUZZER
  #include "ToneEngine.h"   // #1788: the tune sub-codes reach the UI's engine
#endif

// The arriving-message rule that can ask every badge in earshot to sound the un-listed
// tune. Opt-in per variant: only the env that defines this compiles any of it, so the
// sixty-odd other variants building this file are untouched.
#ifdef OFFBAND_TUNE_TRIGGER
  #include <helpers/ui/TuneTrigger.h>
  // Which channel is in scope. A name, not a key: the conference channels are hashtag
  // channels, so a channel's key is derived from its name (variants/qcc_badge/
  // QccChannels.h shows the derivation), which means name and key carry the SAME
  // information and matching the key would buy nothing against a forged sender. What a
  // key would buy is surviving a local rename, and that is not worth a base64 decode on
  // every received message. A renamed channel stops triggering; that is the trade.
  #ifndef OFFBAND_TUNE_TRIGGER_CHANNEL
    #define OFFBAND_TUNE_TRIGGER_CHANNEL "#queencitycon"
  #endif
#endif

// Offband fork-only companion-API frame codes (config 0xC0 / GPS 0xC1 / block 0xC2)
// + shared enums. Self-contained (only <stdint.h>); included unconditionally so the
// block cap bit and 0xC2 codes resolve on EVERY companion build, not just observer
// ones. The config *backend* (ConfigSchema/ObserverCli) stays observer-gated below. #241.
#include "OffbandConfigProtocol.h"

// #606: the per-channel mode is described in two places -- the wire contract
// (OFFBAND_CHNOTIFY_*) and the host-testable decision header (offband::kChanNotify*) --
// and the device scope in two more. ChannelNotify.h mirrors rather than including
// NodePrefs.h, which is companion-only and pulls Arduino. These assert the mirrors still
// agree, so a drift breaks the build here instead of quietly changing whether a radio
// sounds.
static_assert(offband::kChanNotifyUnset    == offband::OFFBAND_CHNOTIFY_UNSET, "chnotify wire/decision drift");
static_assert(offband::kChanNotifyAll      == offband::OFFBAND_CHNOTIFY_ALL, "chnotify wire/decision drift");
static_assert(offband::kChanNotifyMentions == offband::OFFBAND_CHNOTIFY_MENTIONS, "chnotify wire/decision drift");
static_assert(offband::kChanNotifyOff      == offband::OFFBAND_CHNOTIFY_OFF, "chnotify wire/decision drift");
static_assert(offband::kChanNotifyCount    == offband::OFFBAND_CHNOTIFY_COUNT, "chnotify wire/decision drift");
static_assert(offband::kScopeAll  == NOTIFY_SCOPE_ALL,  "notify scope mirror drift");
static_assert(offband::kScopeSelf == NOTIFY_SCOPE_SELF, "notify scope mirror drift");
static_assert(offband::kScopeNone == NOTIFY_SCOPE_NONE, "notify scope mirror drift");
// #606: NodePrefs's in-struct default is the literal 1, because the scope constants are
// defined below the struct. This pins what that 1 means.
static_assert(NOTIFY_SCOPE_SELF == 1, "NodePrefs defaults notify_scope to a literal 1");

#ifdef OFFBAND_NAME_FROM_BLE_MAC
// #1598: on a fresh flash a badge names itself from its BLE MAC, so the name on the badge
// matches the device in the phone's pairing list. Both headers are gated on the flag, so
// the ~60 other variants that compile this file are untouched -- the nRF52 FICR header in
// particular must not reach an ESP32 build.
#include <helpers/NodeNameFromMac.h>
#include <helpers/nrf52/BleMacAddress.h>
#ifndef OFFBAND_NAME_FROM_BLE_MAC_CHARS
// 5, so prefix + chars lands on the same 8 characters the pubkey-hex default has always
// produced and nothing sized against that width has to change.
#define OFFBAND_NAME_FROM_BLE_MAC_CHARS 5
#endif
#endif

#ifdef OFFBAND_OBSERVER_BLE_COMPANION
// Plan 3 Task 10 (Strycher/LoRa#272): reserved-slot CLI intercepts +
// system-channel status posting. Build-flag-gated so the upstream
// MyMesh translation unit is unchanged when the observer is not
// compiled in.
#include "helpers/wifi_observer/SystemChannelCli.h"
#endif

#ifdef OFFBAND_PREFLASH_CHANNELS
// #1364: the channels a fresh board ships holding, beyond Public. The table lives with
// the variant that wants them, so this translation unit is unchanged for every board that
// does not set the flag.
#include "QccChannels.h"
#endif

// #2810: the default channel set every companion build with room ships. Unlike the badge
// table above this is NOT variant-gated -- the scope rules are capacity and role, and they
// live in the header beside the table.
#include <helpers/DefaultChannels.h>

#ifdef OFFBAND_OBSERVER
// Strycher/LoRa#325: the observer config CLI must be reachable over
// ANY connection type, not just the BLE _sys channel. cliPassthrough
// is the same allowlist+dispatch surface the _sys channel uses; here
// we feed it plain-text lines typed into the USB serial console so a
// USB-cabled observer can be configured without a phone. Gated on the
// broad OFFBAND_OBSERVER flag (not the BLE-companion flag) so it is
// present on every observer build, including future BLE-disabled ones.
#include "helpers/wifi_observer/CliPassthrough.h"
// Epic F: the config command codes (#160 contract) live in OffbandConfigProtocol.h,
// now included unconditionally above (#241). Its typed dispatch backend (#165):
#include "helpers/wifi_observer/ObserverCli.h"   // dispatchObserverCli + broker enumeration
#include "helpers/config/ConfigDispatch.h"       // #364: role-agnostic config set/get
#include "helpers/ClockSanity.h"                 // #1399: plausibleEpoch for /neighbors ages
#include "helpers/wifi_observer/MqttBrokerPool.h"   // #1399: publishNeighbors
#ifdef BOARD_HAS_PSRAM
#include <new>                                   // #1398: placement new for the PSRAM scope walk
#include <esp_heap_caps.h>
#endif
// wifiObserverPool() lives in WifiObserver.h (heavy transitive includes); forward-
// declare it here as CliPassthrough.cpp does. Still needed by the VIEW passthrough
// and the F3 broker enumeration below; the config set/get path no longer takes a
// pool ref (#364 -- the shared dispatcher must not know about MqttBrokerPool, so
// the observer's provider fetches the pool itself).
namespace offband { MqttBrokerPool& wifiObserverPool(); }
#endif
#if defined(OFFBAND_OBSERVER) && defined(OFFBAND_CAPLOG_FORWARD)
#include "helpers/wifi_observer/ObserverCaplogForward.h"   // #1194: observerCaplogSetCapture
#endif

#define CMD_APP_START                 1
#define CMD_SEND_TXT_MSG              2
#define CMD_SEND_CHANNEL_TXT_MSG      3
#define CMD_GET_CONTACTS              4 // with optional 'since' (for efficient sync)
#define CMD_GET_DEVICE_TIME           5
#define CMD_SET_DEVICE_TIME           6
#define CMD_SEND_SELF_ADVERT          7
#define CMD_SET_ADVERT_NAME           8
#define CMD_ADD_UPDATE_CONTACT        9
#define CMD_SYNC_NEXT_MESSAGE         10
#define CMD_SET_RADIO_PARAMS          11
#define CMD_SET_RADIO_TX_POWER        12
#define CMD_RESET_PATH                13
#define CMD_SET_ADVERT_LATLON         14
#define CMD_REMOVE_CONTACT            15
#define CMD_SHARE_CONTACT             16
#define CMD_EXPORT_CONTACT            17
#define CMD_IMPORT_CONTACT            18
#define CMD_REBOOT                    19
#define CMD_GET_BATT_AND_STORAGE      20   // was CMD_GET_BATTERY_VOLTAGE
#define CMD_SET_TUNING_PARAMS         21
#define CMD_DEVICE_QUERY              22
#define CMD_EXPORT_PRIVATE_KEY        23
#define CMD_IMPORT_PRIVATE_KEY        24
#define CMD_SEND_RAW_DATA             25
#define CMD_SEND_LOGIN                26
#define CMD_SEND_STATUS_REQ           27
#define CMD_HAS_CONNECTION            28
#define CMD_LOGOUT                    29 // 'Disconnect'
#define CMD_GET_CONTACT_BY_KEY        30
#define CMD_GET_CHANNEL               31
#define CMD_SET_CHANNEL               32
#define CMD_SIGN_START                33
#define CMD_SIGN_DATA                 34
#define CMD_SIGN_FINISH               35
#define CMD_SEND_TRACE_PATH           36
#define CMD_SET_DEVICE_PIN            37
#define CMD_SET_OTHER_PARAMS          38
#define CMD_SEND_TELEMETRY_REQ        39  // can deprecate this
#define CMD_GET_CUSTOM_VARS           40
#define CMD_SET_CUSTOM_VAR            41
#define CMD_GET_ADVERT_PATH           42
#define CMD_GET_TUNING_PARAMS         43
// NOTE: CMD range 44..49 parked, potentially for WiFi operations
#define CMD_SEND_BINARY_REQ           50
#define CMD_FACTORY_RESET             51
#define CMD_SEND_PATH_DISCOVERY_REQ   52
#define CMD_SET_FLOOD_SCOPE_KEY       54   // v8+
#define CMD_SEND_CONTROL_DATA         55   // v8+
#define CMD_GET_STATS                 56   // v8+, second byte is stats type
#define CMD_SEND_ANON_REQ             57
#define CMD_SET_AUTOADD_CONFIG        58
#define CMD_GET_AUTOADD_CONFIG        59
#define CMD_GET_ALLOWED_REPEAT_FREQ   60
#define CMD_SET_PATH_HASH_MODE        61
#define CMD_SEND_CHANNEL_DATA         62
#define CMD_SET_DEFAULT_FLOOD_SCOPE   63
#define CMD_GET_DEFAULT_FLOOD_SCOPE   64
#define CMD_SEND_RAW_PACKET           65

// Offband fork-only frame codes -- 0xC0+ extension space (see OffbandConfigProtocol.h),
// far above upstream's command max (65) so upstream growth never collides. The whole
// pair is companion-available (no observer gate) and is never submitted upstream.
#define CMD_OFFBAND_GPS               0xC1  // request: GPS status query
#define RESP_CODE_OFFBAND_GPS         0xC1  // reply: ASCII "enabled=.. detected=.. fix=.. lat=.. ..."
// #396: Offband fork-only serial-capture download (companion-only, never on the
// mesh). Request 0xC4 -> reply START[total 4B LE] -> CHUNK* -> END, streamed one
// frame per idle main-loop pass (F8 #169 queue-safe). Sub-code in reply byte[1].
// NOTE (#408): 0xC4, NOT 0xC3 -- 0xC3 is CMD_OFFBAND_FEM_LNA (OffbandConfigProtocol.h).
// The 0xC-range allocation map lives in that header; keep new codes in sync there.
#define CMD_OFFBAND_CAPLOG            0xC4  // request: [0xC4, req_sub, args...]
#define RESP_CODE_OFFBAND_CAPLOG      0xC4  // reply:   [0xC4, resp_sub, ...]
// #417: request sub-code in cmd_frame[1] (absent/len==1 => DOWNLOAD, back-compat).
// Control ops let a COMPANION enable/erase/inspect capture (it has no CLI; the
// #395 CommonCLI verbs cover repeater/room-server only).
#define CAPLOG_REQ_DOWNLOAD           0x01  // [0xC4] or [0xC4,0x01]      -> START/CHUNK*/END
#define CAPLOG_REQ_ENABLE             0x02  // [0xC4,0x02,(level)]        -> ACK  (level: MLOG_*; default DEBUG)
#define CAPLOG_REQ_DISABLE            0x03  // [0xC4,0x03]                -> ACK
#define CAPLOG_REQ_ERASE              0x04  // [0xC4,0x04]                -> ACK
#define CAPLOG_REQ_STATUS             0x05  // [0xC4,0x05]                -> STATUS
// response sub-code in out_frame[1]:
#define CAPLOG_SUB_START              0x01  // download: [0xC4,0x01, total_len(4B LE)]
#define CAPLOG_SUB_CHUNK              0x02  // download: [0xC4,0x02, <up to MAX_FRAME_SIZE-2 bytes>]
#define CAPLOG_SUB_END                0x03  // download: [0xC4,0x03]
#define CAPLOG_RESP_ACK               0x10  // control:  [0xC4,0x10, req_op, ok(0|1)]
#define CAPLOG_RESP_STATUS            0x11  // status:   [0xC4,0x11, enabled, level, used(4B LE), cap(4B LE)]

// #718: abort an in-flight download after this long with the transport refusing every
// frame. Measured from the last ACCEPTED chunk, so a slow but advancing drain never
// trips it. Shorter than the client's 30 s downloadCaplog timeout so the device frees
// its own state first and the client sees a clean stop rather than a wedged radio.
#define CAPLOG_STALL_ABORT_MS         15000UL
// #1283 (D1): the same bound for every OTHER streamed response, and for the same
// reason -- once a refused frame is retried instead of dropped, a host that never
// drains would hold the stream open forever, and each stream's in-flight flag
// (_iter_started, _blk_listing, _ob_stream) rejects a fresh request while set.
// Measured from the last ACCEPTED frame, so a slow-but-advancing stream is never
// aborted. Trading silent data loss for a wedged stream would be no bargain.
#define STREAM_STALL_ABORT_MS         15000UL

// #1891: a signing session keeps other clients out only while its owner is still sending.
// A client sends the data back to back, and USB never reports that its client has gone.
#define SIGN_IDLE_MS                  30000UL

// Stats sub-types for CMD_GET_STATS
#define STATS_TYPE_CORE               0
#define STATS_TYPE_RADIO              1
#define STATS_TYPE_PACKETS             2

#define RESP_CODE_OK                  0
#define RESP_CODE_ERR                 1
#define RESP_CODE_CONTACTS_START      2  // first reply to CMD_GET_CONTACTS
#define RESP_CODE_CONTACT             3  // multiple of these (after CMD_GET_CONTACTS)
#define RESP_CODE_END_OF_CONTACTS     4  // last reply to CMD_GET_CONTACTS
#define RESP_CODE_SELF_INFO           5  // reply to CMD_APP_START
#define RESP_CODE_SENT                6  // reply to CMD_SEND_TXT_MSG
#define RESP_CODE_CONTACT_MSG_RECV    7  // a reply to CMD_SYNC_NEXT_MESSAGE (ver < 3)
#define RESP_CODE_CHANNEL_MSG_RECV    8  // a reply to CMD_SYNC_NEXT_MESSAGE (ver < 3)
#define RESP_CODE_CURR_TIME           9  // a reply to CMD_GET_DEVICE_TIME
#define RESP_CODE_NO_MORE_MESSAGES    10 // a reply to CMD_SYNC_NEXT_MESSAGE
#define RESP_CODE_EXPORT_CONTACT      11
#define RESP_CODE_BATT_AND_STORAGE    12 // a reply to a CMD_GET_BATT_AND_STORAGE
#define RESP_CODE_DEVICE_INFO         13 // a reply to CMD_DEVICE_QUERY
#define RESP_CODE_PRIVATE_KEY         14 // a reply to CMD_EXPORT_PRIVATE_KEY
#define RESP_CODE_DISABLED            15
#define RESP_CODE_CONTACT_MSG_RECV_V3 16 // a reply to CMD_SYNC_NEXT_MESSAGE (ver >= 3)
#define RESP_CODE_CHANNEL_MSG_RECV_V3 17 // a reply to CMD_SYNC_NEXT_MESSAGE (ver >= 3)
#define RESP_CODE_CHANNEL_INFO        18 // a reply to CMD_GET_CHANNEL
#define RESP_CODE_SIGN_START          19
#define RESP_CODE_SIGNATURE           20
#define RESP_CODE_CUSTOM_VARS         21
#define RESP_CODE_ADVERT_PATH         22
#define RESP_CODE_TUNING_PARAMS       23
#define RESP_CODE_STATS               24   // v8+, second byte is stats type
#define RESP_CODE_AUTOADD_CONFIG      25
#define RESP_ALLOWED_REPEAT_FREQ      26
#define RESP_CODE_CHANNEL_DATA_RECV   27
#define RESP_CODE_DEFAULT_FLOOD_SCOPE 28

// #1621: bounded by what a BLE notification can DELIVER, not by the frame buffer.
// The 9 is this frame's header, counted in onChannelDataRecv(): code, SNR, reserved1,
// reserved2, channel_idx, path_len, data_type lo, data_type hi, data_len. Against the
// raw buffer that gave 167, so a full payload built a 176-byte frame -- 3 more than an
// ESP32 BLE link delivers, since begin() pins our MTU to MAX_FRAME_SIZE and one
// notification carries MTU-3.
//
// Channel data is BINARY and type-tagged, so a clipped frame is corruption, not a
// shortened message. Dropping an over-long payload at the door (the two call sites
// below) is therefore the only safe answer, and this limit is what makes the drop
// happen three bytes earlier instead of letting the link do it silently.
//
// Kept an INT expression, as `MAX_FRAME_SIZE - 9` was. bleSafeFrame() returns size_t,
// and letting that leak out would flip `payload_len > MAX_CHANNEL_DATA_LENGTH` at the
// CMD_SEND_CHANNEL_DATA site into an unsigned comparison -- harmless today because that
// payload_len is floored at 0, a wrap waiting for the first caller that is not.
#define MAX_CHANNEL_DATA_LENGTH       ((int)ble_frame::bleSafeFrame(MAX_FRAME_SIZE) - 9)

// #1621: the unit tests in test/test_frame_size cover bleSafeFrame() itself, but they
// would all still pass if someone reverted this limit to the raw buffer size -- the
// helper would be correct and unused. These assertions are what actually pin the
// PRODUCTION choice, and they fire in every one of the 72 matrix builds.
static_assert(MAX_CHANNEL_DATA_LENGTH < MAX_FRAME_SIZE - 9,
              "#1621: channel-data limit must come from the DELIVERABLE frame, not the "
              "frame buffer -- a full payload sized against the buffer builds a frame "
              "3 bytes larger than an ESP32 BLE link carries");
static_assert(MAX_CHANNEL_DATA_LENGTH == (int)ble_frame::bleSafeFrame(MAX_FRAME_SIZE) - 9,
              "#1621: channel-data limit must stay derived from bleSafeFrame()");
static_assert(MAX_CHANNEL_DATA_LENGTH > 0, "channel-data limit must leave room for data");

#define SEND_TIMEOUT_BASE_MILLIS        500
#define FLOOD_SEND_TIMEOUT_FACTOR       16.0f
#define DIRECT_SEND_PERHOP_FACTOR       6.0f
#define DIRECT_SEND_PERHOP_EXTRA_MILLIS 250
#define LAZY_CONTACTS_WRITE_DELAY       5000

#define PUBLIC_GROUP_PSK                "izOH6cXN6mrJ5e26oRXNcg=="

// these are _pushed_ to client app at any time
#define PUSH_CODE_ADVERT                0x80
#define PUSH_CODE_PATH_UPDATED          0x81
#define PUSH_CODE_SEND_CONFIRMED        0x82
#define PUSH_CODE_MSG_WAITING           0x83
#define PUSH_CODE_RAW_DATA              0x84
#define PUSH_CODE_LOGIN_SUCCESS         0x85
#define PUSH_CODE_LOGIN_FAIL            0x86
#define PUSH_CODE_STATUS_RESPONSE       0x87
#define PUSH_CODE_LOG_RX_DATA           0x88
#define PUSH_CODE_TRACE_DATA            0x89
#define PUSH_CODE_NEW_ADVERT            0x8A
#define PUSH_CODE_TELEMETRY_RESPONSE    0x8B
#define PUSH_CODE_BINARY_RESPONSE       0x8C
#define PUSH_CODE_PATH_DISCOVERY_RESPONSE 0x8D
#define PUSH_CODE_CONTROL_DATA          0x8E   // v8+
#define PUSH_CODE_CONTACT_DELETED       0x8F // used to notify client app of deleted contact when overwriting oldest
#define PUSH_CODE_CONTACTS_FULL         0x90 // used to notify client app that contacts storage is full

#define ERR_CODE_UNSUPPORTED_CMD        1
#define ERR_CODE_NOT_FOUND              2
#define ERR_CODE_TABLE_FULL             3
#define ERR_CODE_BAD_STATE              4
#define ERR_CODE_FILE_IO_ERROR          5
#define ERR_CODE_ILLEGAL_ARG            6

#define MAX_SIGN_DATA_LEN               (8 * 1024) // 8K

// Auto-add config bitmask
// Bit 0: If set, overwrite oldest non-favourite contact when contacts file is full
// Bits 1-4: these indicate which contact types to auto-add when manual_contact_mode = 0x01
#define AUTO_ADD_OVERWRITE_OLDEST (1 << 0)  // 0x01 - overwrite oldest non-favourite when full
#define AUTO_ADD_CHAT             (1 << 1)  // 0x02 - auto-add Chat (Companion) (ADV_TYPE_CHAT)
#define AUTO_ADD_REPEATER         (1 << 2)  // 0x04 - auto-add Repeater (ADV_TYPE_REPEATER)
#define AUTO_ADD_ROOM_SERVER      (1 << 3)  // 0x08 - auto-add Room Server (ADV_TYPE_ROOM)
#define AUTO_ADD_SENSOR           (1 << 4)  // 0x10 - auto-add Sensor (ADV_TYPE_SENSOR)

// #611: record the on-air hash of an outgoing channel message. A repeat of the same
// (timestamp, channel) key OVERWRITES in place rather than adding a second entry, so
// a lookup can never return a stale hash for a key the client is asking about now.
// The client is responsible for not reusing a key across two DIFFERENT message texts
// (see the 0xC6 contract in OffbandConfigProtocol.h) -- same text under the same key
// is deterministic (AES-128 ECB, no IV) and therefore yields the same hash anyway.
void MyMesh::recordSentPktHash(uint32_t msg_timestamp, uint8_t channel_idx, const uint8_t* hash) {
  for (uint8_t s = 0; s < offband::OFFBAND_PKTHASH_RING_SLOTS; s++) {
    if (_pkthash_ring[s].used &&
        _pkthash_ring[s].msg_timestamp == msg_timestamp &&
        _pkthash_ring[s].channel_idx == channel_idx) {
      memcpy(_pkthash_ring[s].hash, hash, MAX_HASH_SIZE);
      return;
    }
  }
  SentPktHash& e = _pkthash_ring[_pkthash_next];
  e.msg_timestamp = msg_timestamp;
  e.channel_idx   = channel_idx;
  memcpy(e.hash, hash, MAX_HASH_SIZE);
  e.used = true;
  _pkthash_next = (uint8_t)((_pkthash_next + 1) % offband::OFFBAND_PKTHASH_RING_SLOTS);
}

// #611: returns the retained hash for a key, or nullptr if it was never sent this
// session or has been evicted (caller replies OFFBAND_PKTHASH_ERR_UNKNOWN_KEY).
const uint8_t* MyMesh::lookupSentPktHash(uint32_t msg_timestamp, uint8_t channel_idx) const {
  for (uint8_t s = 0; s < offband::OFFBAND_PKTHASH_RING_SLOTS; s++) {
    if (_pkthash_ring[s].used &&
        _pkthash_ring[s].msg_timestamp == msg_timestamp &&
        _pkthash_ring[s].channel_idx == channel_idx) {
      return _pkthash_ring[s].hash;
    }
  }
  return nullptr;
}

void MyMesh::writeOKFrame() {
  if (_cmd_save_failed) {   // #2948: never answer OK for settings that a restart would lose
    writeErrFrame(ERR_CODE_FILE_IO_ERROR);
    return;
  }
  uint8_t buf[1];
  buf[0] = RESP_CODE_OK;
  _serial->writeFrame(buf, 1);
}
void MyMesh::writeErrFrame(uint8_t err_code) {
  uint8_t buf[2];
  buf[0] = RESP_CODE_ERR;
  buf[1] = err_code;
  _serial->writeFrame(buf, 2);
}

void MyMesh::writeDisabledFrame() {
  uint8_t buf[1];
  buf[0] = RESP_CODE_DISABLED;
  _serial->writeFrame(buf, 1);
}

// Returns whether the transport took the whole frame. All three callers currently
// ignore it, so this is behavior-neutral -- it exists so #1299's instrumentation does
// not need a shared flag between this function and its caller (two of the three callers
// are not the contact stream, so a shared flag could be clobbered between the write and
// the read). Acting on this value would be the #1283 fix and is deliberately NOT done
// here: a build that repairs the defect cannot characterize it.
bool MyMesh::writeContactRespFrame(uint8_t code, const ContactInfo &contact) {
  int i = 0;
  out_frame[i++] = code;
  memcpy(&out_frame[i], contact.id.pub_key, PUB_KEY_SIZE);
  i += PUB_KEY_SIZE;
  out_frame[i++] = contact.type;
  out_frame[i++] = contact.flags;
  out_frame[i++] = contact.out_path_len;
  memcpy(&out_frame[i], contact.out_path, MAX_PATH_SIZE);
  i += MAX_PATH_SIZE;
  StrHelper::strzcpy((char *)&out_frame[i], contact.name, 32);
  i += 32;
  memcpy(&out_frame[i], &contact.last_advert_timestamp, 4);
  i += 4;
  memcpy(&out_frame[i], &contact.gps_lat, 4);
  i += 4;
  memcpy(&out_frame[i], &contact.gps_lon, 4);
  i += 4;
  memcpy(&out_frame[i], &contact.lastmod, 4);
  i += 4;
  // Comparing against the exact length, not against 0: on this transport a short write
  // already returns 0 (`ArduinoSerialInterface.cpp:40-83`, every short path is explicit),
  // but a transport that ever returned a partial count would otherwise read as success.
  return _serial->writeFrame(out_frame, i) == (size_t)i;
}

#if defined(OFFBAND_CONTACT_STREAM_COUNTERS) && OFFBAND_CONTACT_STREAM_COUNTERS
void MyMesh::csReset(uint32_t declared) {
  _cs_declared = declared;
  _cs_yielded = _cs_filtered = _cs_attempted = _cs_refused = _cs_end_refused = 0;
}

// One line per completed stream, into the capture ring. It cannot go to Serial on a
// USB companion -- that IS the companion protocol stream, and writing text into it is
// #1087. The ring is read afterwards with the 0xC4 caplog download, and the ring is
// plain RAM, so it must be downloaded before the next reboot or the run is lost.
void MyMesh::csReport() {
  mesh_log_line(MLOG_BOOT,
                "[contacts] declared=%u yielded=%u filtered=%u attempted=%u "
                "refused=%u end_refused=%u sent=%u\n",
                (unsigned)_cs_declared, (unsigned)_cs_yielded, (unsigned)_cs_filtered,
                (unsigned)_cs_attempted, (unsigned)_cs_refused,
                (unsigned)_cs_end_refused,
                (unsigned)(_cs_attempted - _cs_refused));
}
#endif

void MyMesh::reportStreamAbandoned(const char* stream, const char* phase, uint32_t stalled_ms,
                                   uint32_t progress, const char* unit, uint32_t total) {
  // Per-stream window plus a per-boot cap; abandonTake() owns and clears the suppressed
  // count. See StreamAbandonReport.h for why both limits exist and why the window is NOT
  // global across streams.
  const offband::AbandonDecision d =
      offband::abandonTake(_abandon_limiter, stream, millis());
  if (!d.emit) return;

  char line[176];
  offband::abandonFormat(line, sizeof(line), stream, phase, stalled_ms, progress, unit,
                         total, d.suppressed);

  // BOTH sinks, and neither is redundant. Hardware verification on a non-diag build is
  // what forced this; the first revision wrote only crashLogf, reasoning that the crashlog
  // ring is always present and survives a reset. Both of those are true of the WRITE. The
  // READ is the problem: the only readers are crashLogDump(), which goes to Serial and is
  // suppressed on exactly this transport since #1087, and a host-only test function. There
  // is no companion-protocol command and no CLI verb for the crashlog ring -- and a
  // companion has no CLI at all. So on the one build this task exists to serve, the report
  // was being written somewhere nobody can read it.
  //
  //   crashLogf      -> crashlog ring. Survives a reset, and reaches the raw UART mirror
  //                     on a bench build. This is the path that works when the device is
  //                     in front of us and the thing we care about is the boot BEFORE last.
  //   mesh_log_line  -> capture ring, downloadable over 0xC4 (MyMesh.cpp:2394, compiled
  //                     UNCONDITIONALLY, not gated on OFFBAND_FORCE_CAPLOG). Capture is off
  //                     by default per #428, but the client can enable it at runtime
  //                     (:2103), so the tester path is: turn capture on, reproduce, download.
  //                     This is the path that works when the device is in someone else's
  //                     hands on another continent.
  //
  // On a build that carries the UART mirror the line appears twice, once per sink. That is
  // accepted: a duplicated diagnostic on a bench build costs a reader two seconds, and the
  // alternative -- gating one sink on the other -- is how one of them silently stops firing.
  offband::crashLogf("%s", line);
  mesh_log_line(MLOG_ERROR, "%s\n", line);
}

void MyMesh::updateContactFromFrame(ContactInfo &contact, uint32_t& last_mod, const uint8_t *frame, int len) {
  int i = 0;
  uint8_t code = frame[i++]; // eg. CMD_ADD_UPDATE_CONTACT
  memcpy(contact.id.pub_key, &frame[i], PUB_KEY_SIZE);
  i += PUB_KEY_SIZE;
  contact.type = frame[i++];
  contact.flags = frame[i++];
  contact.out_path_len = frame[i++];
  memcpy(contact.out_path, &frame[i], MAX_PATH_SIZE);
  i += MAX_PATH_SIZE;
  memcpy(contact.name, &frame[i], 32);
  i += 32;
  memcpy(&contact.last_advert_timestamp, &frame[i], 4);
  i += 4;
  if (len >= i + 8) { // optional fields
    memcpy(&contact.gps_lat, &frame[i], 4);
    i += 4;
    memcpy(&contact.gps_lon, &frame[i], 4);
    i += 4;
    if (len >= i + 4) {
      memcpy(&last_mod, &frame[i], 4);
    }
  }
}

bool MyMesh::Frame::isChannelMsg() const {
  return buf[0] == RESP_CODE_CHANNEL_MSG_RECV || buf[0] == RESP_CODE_CHANNEL_MSG_RECV_V3 ||
         buf[0] == RESP_CODE_CHANNEL_DATA_RECV;
}

void MyMesh::addToOfflineQueue(const uint8_t frame[], int len) {
  if (offline_queue_len >= OFFLINE_QUEUE_SIZE) {
    MESH_DEBUG_PRINTLN("WARN: offline_queue is full!");
    int pos = 0;
    while (pos < offline_queue_len) {
      if (offline_queue[pos].isChannelMsg()) {
        for (int i = pos; i < offline_queue_len - 1; i++) { // delete oldest channel msg from queue
          offline_queue[i] = offline_queue[i + 1];
        }
        MESH_DEBUG_PRINTLN("INFO: removed oldest channel message from queue.");
        offline_queue[offline_queue_len - 1].len = len;
        memcpy(offline_queue[offline_queue_len - 1].buf, frame, len);
        return;
      }
      pos++;
    }
    MESH_DEBUG_PRINTLN("INFO: no channel messages to remove from queue.");
  } else {
    offline_queue[offline_queue_len].len = len;
    memcpy(offline_queue[offline_queue_len].buf, frame, len);
    offline_queue_len++;
  }
}

int MyMesh::getFromOfflineQueue(uint8_t frame[]) {
  if (offline_queue_len > 0) {         // check offline queue
    size_t len = offline_queue[0].len; // take from top of queue
    memcpy(frame, offline_queue[0].buf, len);

    offline_queue_len--;
    for (int i = 0; i < offline_queue_len; i++) { // delete top item from queue
      offline_queue[i] = offline_queue[i + 1];
    }
    return len;
  }
  return 0; // queue is empty
}

float MyMesh::getAirtimeBudgetFactor() const {
  return _prefs.airtime_factor;
}

int MyMesh::getInterferenceThreshold() const {
  return 0; // disabled for now, until currentRSSI() problem is resolved
}
bool MyMesh::getCADEnabled() const {
  return false; // hardware CAD before TX (disabled by default, until configurable)
}

int MyMesh::calcRxDelay(float score, uint32_t air_time) const {
  if (_prefs.rx_delay_base <= 0.0f) return 0;
  return (int)((pow(_prefs.rx_delay_base, 0.85f - score) - 1.0) * air_time);
}

uint32_t MyMesh::getRetransmitDelay(const mesh::Packet *packet) {
  uint32_t t = (_radio->getEstAirtimeFor(packet->getPathByteLen() + packet->payload_len + 2) * 0.5f);
  return getRNG()->nextInt(0, 5*t + 1);
}
uint32_t MyMesh::getDirectRetransmitDelay(const mesh::Packet *packet) {
  uint32_t t = (_radio->getEstAirtimeFor(packet->getPathByteLen() + packet->payload_len + 2) * 0.2f);
  return getRNG()->nextInt(0, 5*t + 1);
}

uint8_t MyMesh::getExtraAckTransmitCount() const {
  return _prefs.multi_acks;
}

#ifdef OFFBAND_OBSERVER
  #include "helpers/wifi_observer/ObserverPipeline.h"
#endif

void MyMesh::logRxRaw(float snr, float rssi, const uint8_t raw[], int len) {
  // #1621: this frame goes STRAIGHT to writeFrame() and only while connected, so the
  // live transport cap is both available and the right question -- the #453 pattern,
  // as used by caplogDrain() and the CLI builders. This one goes to every client, so it
  // is the push size (#1891). Against MAX_FRAME_SIZE instead,
  // a 174-176 byte raw-RX frame was emitted and then silently clipped by the link
  // (ESP32 BLE delivers 173). Dropping it, which this gate already did for larger
  // packets, beats handing the client a truncated packet it cannot tell from a short
  // one. The 3 is the header written below: code, SNR, RSSI.
  if (_serial->isConnected() && (size_t)len <= _serial->maxPushFramePayload(3)) {
    int i = 0;
    out_frame[i++] = PUSH_CODE_LOG_RX_DATA;
    out_frame[i++] = (int8_t)(snr * 4);
    out_frame[i++] = (int8_t)(rssi);
    memcpy(&out_frame[i], raw, len);
    i += len;

    _serial->writeFrame(out_frame, i);
  }

#ifdef OFFBAND_GUI
  _gui_metrics.snr.add(snr);
#endif

#ifdef OFFBAND_OBSERVER
  // Plan 2 v2 Task 9: tee every raw RX into the observer pipeline.
  // Non-blocking: trampoline -> ring-buffer copy + pool.publishRaw.
  // Pool publishes are MQTT enqueue (non-blocking even if broker is Down).
  offband::observerLogRxTrampoline(snr, rssi, raw, len);
#endif
}

#if defined(OFFBAND_OBSERVER) || OFFBAND_SCREEN_UI || defined(OFFBAND_GUI)
// Dispatcher::checkRecv calls logRx (Dispatcher.cpp:237) for every successfully-parsed
// packet BEFORE routing and before the duplicate filter, so it sees all heard traffic,
// repeats of our own packets included.
void MyMesh::logRx(mesh::Packet* pkt, int len, float score) {
  if (pkt == nullptr) return;
#ifdef OFFBAND_GUI
  _gui_metrics.heard.add(pkt->getPayloadType());
  // #1464: a repeater passing one of our channel sends on: "heard xN".
  {
    const uint32_t now_ms = _ms->getMillis();
    if (pkt->getPayloadType() == PAYLOAD_TYPE_GRP_TXT && _gui_repeats.watching(now_ms)) {
      uint8_t hash[MAX_HASH_SIZE];
      pkt->calculatePacketHash(hash);
      const uint32_t seq = _gui_repeats.heard(hash, now_ms);
      if (seq && _gui_store.addEcho(seq)) {
        _gui_store_flash.ringChanged(now_ms);
        guiStoreChanged(seq);
      }
    }
  }
#endif
#if OFFBAND_SCREEN_UI
  // #1232: a repeater passing one of the badge's channel sends on. The repeat carries
  // the send's payload unchanged, so it has the send's packet hash.
  const uint32_t now_ms = _ms->getMillis();
  if (pkt->getPayloadType() == PAYLOAD_TYPE_GRP_TXT && _badge_repeats.watching(now_ms)) {
    uint8_t hash[MAX_HASH_SIZE];
    pkt->calculatePacketHash(hash);
    const uint32_t seq = _badge_repeats.heard(hash, now_ms);
    if (seq != 0) _badge_store.setStatus(seq, offband::BadgeSend::Delivered);
  }
#endif
#ifdef OFFBAND_OBSERVER
  // Strycher/LoRa#335: tee every parsed RX packet into the observer pipeline's
  // /packets path. Unlike logRxRaw this hands us the parsed mesh::Packet, which the
  // /packets JSON needs for route/payload_type/path + the dedupe hash CoreScope keys
  // on. RSSI/SNR/airtime are still valid here: same checkRecv iteration, no new RX
  // between the radio read and this call. Score is scaled to MeshCore's milli
  // convention (matches the serial RX log + processRecvPacket).
  int   rssi        = (int)_radio->getLastRSSI();
  float snr         = _radio->getLastSNR();
  int   score_milli = (int)(score * 1000.0f);
  int   duration    = (int)_radio->getEstAirtimeFor(len);
  offband::observerLogRxParsedTrampoline(*pkt, rssi, snr, score_milli, duration);
#if MAX_NEIGHBOURS
  // #1386/#1398: adverts and discover answers both feed the neighbor table
  if (pkt->getPayloadType() == PAYLOAD_TYPE_ADVERT || pkt->getPayloadType() == PAYLOAD_TYPE_CONTROL) {
    _advert_rssi.stamp(pkt, rssi);
  }
#endif
#else
  (void)len;
  (void)score;
#endif
}
#endif

#if defined(OFFBAND_OBSERVER) && MAX_NEIGHBOURS
// #1386: the companion's zero-hop neighbor table, filled the way the repeater fills
// its own (simple_repeater MyMesh::onAdvertRecv): adverts heard directly, not relayed
// in by a 'Share', from repeaters only. The rule itself is offband::isNeighborAdvert.
void MyMesh::onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id, uint32_t timestamp,
                          const uint8_t* app_data, size_t app_data_len) {
  BaseChatMesh::onAdvertRecv(packet, id, timestamp, app_data, app_data_len);

  AdvertDataParser parser(app_data, app_data_len);
  const bool is_share = offband::isShareAdvert(packet->hasTransportCodes(),
                                               packet->transport_codes[0], packet->transport_codes[1]);
  if (!offband::isNeighborAdvert(packet->getPathHashCount(), is_share, parser.isValid(),
                                 parser.getType() == ADV_TYPE_REPEATER)) return;

  int8_t rssi = 0;
  const bool rssi_known = _advert_rssi.lookup(packet, &rssi);
  _neighbours.put(id.pub_key, timestamp, getRTCClock()->getCurrentTime(), packet->getSNR(), rssi, rssi_known);
}
static_assert(offband::kNeighborKeyLen == PUB_KEY_SIZE, "neighbor rows hold a whole public key");

// #1398: the reply comes back as a RESPONSE datagram, which only decrypts for a contact.
// A neighbor that is not one gets a transient ADV_TYPE_NONE contact, as the client's
// CMD_SEND_ANON_REQ does, through addContact(), which only ever recycles a transient
// slot (the one with the oldest lastmod) and never a saved contact; observer envs keep
// only three. While its request is in flight the transient this code added carries the
// current time, so a client request recycles an older slot instead of ours;
// releaseScopeTransient() sets it back to 0 when the request closes, in the same pass,
// so the next query recycles that same slot rather than one the client is waiting on.
// A walk therefore holds one transient slot. Only a transient this code added is ever
// stamped or reset: an existing contact of any type is used as it is. Not covered: when
// every slot holds a client request younger than ours, ours takes the oldest client one,
// and an advert from the node itself clears the transient; either way the query times out.
// The request goes zero-hop direct, whatever path a known contact has: the repeater
// answers a regions request only on a direct route, and a neighbor is zero hops away.
bool MyMesh::sendRegionsReq(const uint8_t* pub_key, uint32_t& tag) {
  ContactInfo* recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
  bool added = false;
  if (recipient == NULL) {
    ContactInfo anon;
    memset(&anon, 0, sizeof(anon));   // lastmod 0: free to recycle until the request is out
    memcpy(anon.id.pub_key, pub_key, PUB_KEY_SIZE);
    anon.out_path_len = 0;
    anon.type = ADV_TYPE_NONE;
    if (!addContact(anon)) return false;
    recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (recipient == NULL) return false;
    added = true;
  }

  uint8_t req[offband::kRegionsRequestLen];
  const uint32_t t = getRTCClock()->getCurrentTimeUnique();
  offband::buildRegionsRequest(t, req);
  mesh::Packet* pkt = createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, self_id, recipient->id,
                                         recipient->getSharedSecret(self_id), req, sizeof(req));
  if (pkt == NULL) return false;
  // A transient left from an earlier walk was reset to lastmod 0 and is first in line to
  // be recycled; protect it for this request too, and reset it again when it closes.
  if (added || recipient->type == ADV_TYPE_NONE) {
    recipient->lastmod = getRTCClock()->getCurrentTime();
    memcpy(_scope_added_key, pub_key, PUB_KEY_SIZE);
    _scope_added = true;
  }
  sendZeroHop(pkt);
  tag = t;   // only a request that went out has a tag worth matching
  return true;
}

// #1398: the walk's storage, created on first use. See _scope_run in MyMesh.h.
bool MyMesh::startScopeQuery() {
#ifdef BOARD_HAS_PSRAM
  if (_scope_run == NULL) {
    void* mem = heap_caps_malloc(sizeof(ScopeRun), MALLOC_CAP_SPIRAM);
    if (mem == NULL) {
      MESH_DEBUG_PRINTLN("scope query: no PSRAM for the walk (%u bytes); not started",
                         (unsigned)sizeof(ScopeRun));
      return false;
    }
    _scope_run = new (mem) ScopeRun();
  }
#endif
  _scope_run->start(_neighbours);
  MESH_DEBUG_PRINTLN("scope query: walk started over %d neighbors", _scope_run->resultCount());
  return true;
}

void MyMesh::scopeWalkSummary(offband::ScopeWalkSummary* out) const {
  memset(out, 0, sizeof(*out));
  if (_scope_run == NULL) return;
  out->running = _scope_run->running();
  out->total = _scope_run->resultCount();
  out->done = _scope_run->queriedCount();
  for (int i = 0; i < out->total; i++) {
    switch (_scope_run->result(i).status) {
      case offband::ScopeStatus::Responded:  out->responded++; break;
      case offband::ScopeStatus::Timeout:    out->timeout++; break;
      case offband::ScopeStatus::SendFailed: out->send_failed++; break;
      default: break;
    }
  }
}

// #1398: a reply to one of the scope query's regions requests. Matched on the sender's
// key AND the tag, so a reply the same node sends to one of the client's own requests is
// left to the client. A late reply to a request the walk already closed is still ours
// and is dropped, not passed on: the client's login/status branches match a sender on
// a key prefix alone and would misread it.
bool MyMesh::onRegionsReply(const ContactInfo& contact, const uint8_t* data, uint8_t len) {
  if (_scope_run == NULL || len < 4) return false;
  uint32_t tag;
  memcpy(&tag, data, 4);
  switch (_scope_run->classify(contact.id.pub_key, tag)) {
    case offband::ScopeReply::None:    return false;
    case offband::ScopeReply::Retired: return true;
    case offband::ScopeReply::Current: break;
  }
  char scopes[offband::kScopesLen];
  if (offband::parseRegionsResponse(data, len, tag, scopes, sizeof(scopes))) {
    MESH_DEBUG_PRINTLN("scope query: %02X%02X%02X%02X answered \"%s\"", contact.id.pub_key[0],
                       contact.id.pub_key[1], contact.id.pub_key[2], contact.id.pub_key[3], scopes);
    _scope_run->replied(scopes);
  } else {
    _scope_run->unusableReply();
  }
  return true;
}

// #1398: when the walk closes a request, the transient contact this code added for it
// goes back to lastmod 0, so the next query recycles that slot first.
void MyMesh::releaseScopeTransient() {
  uint8_t key[PUB_KEY_SIZE];
  if (_scope_run == NULL || !_scope_run->takeReleased(key)) return;
  if (!_scope_added || memcmp(key, _scope_added_key, PUB_KEY_SIZE) != 0) return;
  _scope_added = false;
  ContactInfo* c = lookupContactByPubKey(key, PUB_KEY_SIZE);
  if (c != NULL && c->type == ADV_TYPE_NONE) c->lastmod = 0;
}

// #1398: one step of the scope query walk per loop() pass. Sends at most one request,
// never waits: the reply arrives later through onRegionsReply().
void MyMesh::scopeQueryTick() {
  if (_scope_run == NULL) return;
  releaseScopeTransient();   // closed by a reply since the last pass
  if (!_scope_run->running()) return;
  const uint32_t now = _ms->getMillis();
  const uint8_t* next = _scope_run->poll(now);
  releaseScopeTransient();   // closed by a timeout inside poll(): free it before the next is taken
  if (next == NULL) return;
  uint32_t tag = 0;
  const bool ok = sendRegionsReq(next, tag);
  _scope_run->sent(ok, tag, now);
}

// #1398: discover.neighbors. The same exchange our repeater uses to fill its own table:
// one zero-hop control packet asking repeaters to identify themselves, answers accepted
// for kNodeDiscoverWindowMs. A repeater answers only with forwarding on, and at most a
// few times a minute, so silence is not proof it is absent.
// A second request while the first one's answer window is open is refused: it would
// re-tag the window, and late answers to the first would then reach the client.
offband::DiscoverResult MyMesh::sendNodeDiscoverReq(int* seconds_left) {
  if (_discover_tag != 0 && !millisHasNowPassed(_discover_until)) {
    if (seconds_left != NULL) {
      *seconds_left = (int)((_discover_until - _ms->getMillis() + 999) / 1000);
    }
    return offband::DiscoverResult::Busy;
  }
  uint32_t tag = 0;
  getRNG()->random((uint8_t*)&tag, sizeof(tag));
  if (tag == 0) tag = 1;   // 0 means "none pending"
  uint8_t data[offband::kNodeDiscoverReqLen];
  offband::buildNodeDiscoverRequest(tag, data);
  mesh::Packet* pkt = createControlData(data, sizeof(data));
  if (pkt == NULL) return offband::DiscoverResult::Failed;
  sendZeroHop(pkt);
  _discover_tag = tag;
  _discover_until = futureMillis(offband::kNodeDiscoverWindowMs);
  return offband::DiscoverResult::Queued;
}

// An answer to our discover.neighbors goes into the table and is not passed to the
// client, which did not ask for it. Every other control packet goes on to the client.
bool MyMesh::onNodeDiscoverResponse(mesh::Packet* packet) {
  if (_discover_tag == 0) return false;
  if (millisHasNowPassed(_discover_until)) {
    _discover_tag = 0;
    return false;
  }
  if (packet->getPathHashCount() != 0) return false;   // a neighbor answers zero-hop
  uint8_t key[PUB_KEY_SIZE];
  if (!offband::parseNodeDiscoverResponse(packet->payload, packet->payload_len, _discover_tag, key)) {
    return false;
  }
  if (memcmp(key, self_id.pub_key, PUB_KEY_SIZE) == 0) return true;
  int8_t rssi = 0;
  const bool rssi_known = _advert_rssi.lookup(packet, &rssi);
  // A discover answer carries no advert timestamp: advert_timestamp 0 means unknown.
  _neighbours.put(key, 0, getRTCClock()->getCurrentTime(), packet->getSNR(), rssi, rssi_known);
  return true;
}
static_assert(offband::kAdvTypeRepeater == ADV_TYPE_REPEATER, "discover filter is for repeaters");
static_assert(MAX_NEIGHBOURS <= 64, "buildNeighborsJson sorts at most 64 rows");
static_assert(sizeof(NodePrefs::default_scope_name) <= offband::kScopesLen,
              "the observer's own scope always fits the report's self.scopes uncut");

bool MyMesh::startScopeQueryManual() {
  if (!startScopeQuery()) return false;
  _nbr_schedule.manualWalkStarted();
  return true;
}

void MyMesh::configureNeighborsSchedule(bool enabled, uint16_t interval_hours) {
  _nbr_schedule.configure(enabled, offband::neighborsIntervalMs(interval_hours));
}

void MyMesh::neighborsScheduleStatus(offband::NeighborsScheduleStatus* out) const {
  const uint32_t now = _ms->getMillis();
  out->cycle_running = _nbr_schedule.cycleRunning();
  out->next_in_s = (int32_t)((_nbr_schedule.msUntilDue(now) + 999u) / 1000u);   // 0 = due; at most 336 h
  out->has_published = _nbr_schedule.hasPublished();
  out->last_ago_s = out->has_published ? (now - _nbr_schedule.lastPublishMs()) / 1000u : 0;
}

// #1399: one step of the /neighbors cycle per loop() pass (see NeighborsSchedule.h).
void MyMesh::neighborsCycleTick() {
  const uint32_t now = _ms->getMillis();
  const bool walk_running = _scope_run != NULL && _scope_run->running();
  // Only on the passes the schedule looks at it: it formats every broker's topic.
  const bool ready = _nbr_schedule.needsReady(now, walk_running) &&
                     offband::wifiObserverPool().neighborsReady(offband::plausibleEpoch);
  switch (_nbr_schedule.tick(now, walk_running, ready)) {
    case offband::NeighborsAction::Discover: {
      int seconds_left = 0;
      // Busy (a discover.neighbors by hand is already collecting) serves just as well.
      if (sendNodeDiscoverReq(&seconds_left) == offband::DiscoverResult::Failed) {
        MESH_DEBUG_PRINTLN("neighbors: discover request not queued (no free packet)");
      }
      break;
    }
    case offband::NeighborsAction::StartWalk:
      _nbr_schedule.walkStarted(startScopeQuery());
      break;
    case offband::NeighborsAction::Publish:
      _nbr_schedule.published(publishNeighborsReport(), now);
      break;
    default:
      break;
  }
}

// #1399: the walk's results and our own scope, handed to the broker pool, which adds
// the identity and timestamp and hands the report to each connected broker in turn.
bool MyMesh::publishNeighborsReport() {
  if (_scope_run == NULL) return false;
  offband::NeighborsReportInput in;
  memset(&in, 0, sizeof(in));
  in.self_scopes = _prefs.default_scope_name;   // plan decision 1 (A); "" when unset
  in.default_scope = _prefs.default_scope_name;
  in.rows = _scope_run->results();
  in.n_rows = _scope_run->resultCount();
  in.total_neighbors = _scope_run->totalCount();
  in.now = getRTCClock()->getCurrentTime();
  in.plausible = offband::plausibleEpoch;
  const uint8_t brokers = offband::wifiObserverPool().publishNeighbors(in);
  MESH_DEBUG_PRINTLN("neighbors: report of %d neighbors offered to %u broker(s)",
                     _scope_run->queriedCount(), (unsigned)brokers);
  return brokers > 0;
}
#endif

bool MyMesh::isAutoAddEnabled() const {
  return (_prefs.manual_add_contacts & 1) == 0;
}

bool MyMesh::shouldAutoAddContactType(uint8_t contact_type) const {
  if ((_prefs.manual_add_contacts & 1) == 0) {
    return true;
  }

  uint8_t type_bit = 0;
  switch (contact_type) {
    case ADV_TYPE_CHAT:
      type_bit = AUTO_ADD_CHAT;
      break;
    case ADV_TYPE_REPEATER:
      type_bit = AUTO_ADD_REPEATER;
      break;
    case ADV_TYPE_ROOM:
      type_bit = AUTO_ADD_ROOM_SERVER;
      break;
    case ADV_TYPE_SENSOR:
      type_bit = AUTO_ADD_SENSOR;
      break;
    default:
      return false;  // Unknown type, don't auto-add
  }

  return (_prefs.autoadd_config & type_bit) != 0;
}

bool MyMesh::shouldOverwriteWhenFull() const {
  return (_prefs.autoadd_config & AUTO_ADD_OVERWRITE_OLDEST) != 0;
}

uint8_t MyMesh::getAutoAddMaxHops() const {
  return _prefs.autoadd_max_hops;
}

#ifdef OFFBAND_GUI
// Estimated from the packet length: Dispatcher measures the real airtime but
// doesn't pass it to logTx.
void MyMesh::logTx(mesh::Packet* packet, int len) {
  (void)packet;
  _gui_metrics.airtime.addTx(_ms->getMillis(), _radio->getEstAirtimeFor(len));
}
#endif

void MyMesh::onContactOverwrite(const uint8_t* pub_key) {
    _store->deleteBlobByKey(pub_key, PUB_KEY_SIZE); // delete from storage
#ifdef OFFBAND_GUI
  _gui_metrics.contacts.forget(pub_key);
#endif
  // _serial is NULL during boot-time loadContacts (transport not set up yet);
  // guard it so the overwrite-oldest path during a populated-store load -- e.g.
  // after MAX_CONTACTS is reduced (#42) -- does not NULL-deref.
  if (_serial && _serial->isConnected()) {
    out_frame[0] = PUSH_CODE_CONTACT_DELETED;
    memcpy(&out_frame[1], pub_key, PUB_KEY_SIZE);
    _serial->writeFrame(out_frame, 1 + PUB_KEY_SIZE);
  }
}

void MyMesh::onContactsFull() {
  if (_serial->isConnected()) {
    out_frame[0] = PUSH_CODE_CONTACTS_FULL;
    _serial->writeFrame(out_frame, 1);
  }
}

void MyMesh::onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t* path) {
  // #2330: an introduced sender whose advert has now been auto-added is a contact, so
  // anything held from them is delivered. Only when the record is really in the table:
  // in manual-add mode this callback is handed a copy that was never stored.
  if (lookupContactByPubKey(contact.id.pub_key, PUB_KEY_SIZE) != NULL) releaseHeldIntros(contact);
#ifdef OFFBAND_GUI
  // The advert just received: the contact's last signal.
  _gui_metrics.contacts.onHeard(contact.id.pub_key, _radio->getLastSNR(), (int16_t)_radio->getLastRSSI());
#endif
  if (_serial->isConnected()) {
    if (is_new) {
      writeContactRespFrame(PUSH_CODE_NEW_ADVERT, contact);
    } else {
      out_frame[0] = PUSH_CODE_ADVERT;
      memcpy(&out_frame[1], contact.id.pub_key, PUB_KEY_SIZE);
      _serial->writeFrame(out_frame, 1 + PUB_KEY_SIZE);
    }
  } else {
#ifdef DISPLAY_CLASS
    if (_ui) _ui->notify(UIEventType::newContactMessage);
#endif
  }

  // add inbound-path to mem cache
  if (path && mesh::Packet::isValidPathLen(path_len)) {  // check path is valid
    AdvertPath* p = advert_paths;
    uint32_t oldest = 0xFFFFFFFF;
    for (int i = 0; i < ADVERT_PATH_TABLE_SIZE; i++) {   // check if already in table, otherwise evict oldest
      if (memcmp(advert_paths[i].pubkey_prefix, contact.id.pub_key, sizeof(AdvertPath::pubkey_prefix)) == 0) {
        p = &advert_paths[i];   // found
        break;
      }
      if (advert_paths[i].recv_timestamp < oldest) {
        oldest = advert_paths[i].recv_timestamp;
        p = &advert_paths[i];
      }
    }

    memcpy(p->pubkey_prefix, contact.id.pub_key, sizeof(p->pubkey_prefix));
    strcpy(p->name, contact.name);
    p->recv_timestamp = getRTCClock()->getCurrentTime();
    p->path_len = mesh::Packet::copyPath(p->path, path, path_len);
  }

  if (!is_new) dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY); // only schedule lazy write for contacts that are in contacts[]

#ifdef OFFBAND_BENCH_SOAK
  // #2674 E1: a repeater heard directly is the bench sender. Its advert's own time is
  // its number. The reply is a zero-hop ACK that no radio is waiting for: one short
  // packet, which the sender only counts.
  if (contact.type == ADV_TYPE_REPEATER && (path_len & 63) == 0 && offband::soak::g_phase != offband::soak::Phase::Done) {
    static uint32_t s_heard = 0, s_replies = 0;
    s_heard++;
    if (offband::soak::g_phase == offband::soak::Phase::AllThree) {
      mesh::Packet* reply = createAck(contact.last_advert_timestamp);
      if (reply) {
        s_replies++;
        sendZeroHop(reply);
      } else {
        mesh_log_line(MLOG_BOOT, "[soak] no packet free for a reply\n");
      }
    }
    mesh_log_line(MLOG_BOOT, "[soak] heard %lu from %02X at %lu, replies %lu, direct sent %lu\n",
                  (unsigned long)s_heard, unsigned(contact.id.pub_key[0]),
                  (unsigned long)contact.last_advert_timestamp, (unsigned long)s_replies,
                  (unsigned long)getNumSentDirect());
  }
#endif
}

static int sort_by_recent(const void *a, const void *b) {
  return ((AdvertPath *) b)->recv_timestamp - ((AdvertPath *) a)->recv_timestamp;
}

int MyMesh::getRecentlyHeard(AdvertPath dest[], int max_num) {
  if (max_num > ADVERT_PATH_TABLE_SIZE) max_num = ADVERT_PATH_TABLE_SIZE;
  qsort(advert_paths, ADVERT_PATH_TABLE_SIZE, sizeof(advert_paths[0]), sort_by_recent);

  for (int i = 0; i < max_num; i++) {
    dest[i] = advert_paths[i];
  }
  return max_num;
}

void MyMesh::onContactPathUpdated(const ContactInfo &contact) {
  out_frame[0] = PUSH_CODE_PATH_UPDATED;
  memcpy(&out_frame[1], contact.id.pub_key, PUB_KEY_SIZE);
  _serial->writeFrame(out_frame, 1 + PUB_KEY_SIZE); // NOTE: app may not be connected

  dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);
}

ContactInfo*  MyMesh::processAck(const uint8_t *data) {
#if OFFBAND_SCREEN_UI
  // #1227: an ACK for a DM typed on the badge. Checked first and kept from the phone,
  // which never sent it. Returning the recipient lets BaseChatMesh treat it as ours.
  uint32_t ack_crc;
  memcpy(&ack_crc, data, 4);
  const uint16_t badge_dm = _badge_dms.ack(ack_crc);
  if (badge_dm != 0) {
    _badge_store.setStatusForHandle(badge_dm, offband::BadgeSend::Delivered);   // #1229, late ones too
    const auto* dm = _badge_dms.find(badge_dm);
    return dm != NULL ? lookupContactByPubKey(dm->key, sizeof(dm->key)) : NULL;
  }
#endif
  // see if matches any in a table
  for (int i = 0; i < EXPECTED_ACK_TABLE_SIZE; i++) {
    if (memcmp(data, &expected_ack_table[i].ack, 4) == 0) { // got an ACK from recipient
      out_frame[0] = PUSH_CODE_SEND_CONFIRMED;
      memcpy(&out_frame[1], data, 4);
      uint32_t trip_time = _ms->getMillis() - expected_ack_table[i].msg_sent;
      memcpy(&out_frame[5], &trip_time, 4);
      _serial->writeFrame(out_frame, 9);

      // NOTE: the same ACK can be received multiple times!
      expected_ack_table[i].ack = 0; // clear expected hash, now that we have received ACK
      expected_ack_table[i].pinned = false;   // #2331: an accepted introduction is delivered
      // #2331: they ACKed a DM from us, so they hold our key.
      if (expected_ack_table[i].contact) _proven.add(expected_ack_table[i].contact->id.pub_key);
#ifdef OFFBAND_GUI
      if (_gui_ack_seq[i]) {   // #1464: the stored DM is delivered
        _gui_store.setDelivery(_gui_ack_seq[i], offband::gui::Delivery::Delivered);
        _gui_store_flash.ringChanged(_ms->getMillis());
        guiStoreChanged(_gui_ack_seq[i]);
        _gui_ack_seq[i] = 0;
      }
#endif
      return expected_ack_table[i].contact;
    }
  }
  // #2483 E2/E3: a held or revoked receipt for a DM that arrived direct comes as a bare
  // ACK, whose reason the mesh doesn't pass up. Consumed here, and NULL, so it is never delivery.
  // (Path-return receipts are consumed earlier, in onContactPathRecv.)
  uint32_t value;
  memcpy(&value, data, 4);
  if (handleIntroReceipt(value, 0)) return NULL;
  return checkConnectionsAck(data);
}

// ---- #2330 (Feature #2327): single-key DM introductions, receiving side ---------------
//
// The sender introduces itself with a signed DMK1 in an ANON_REQ (plan section 3b, K2-K6),
// then sends an ordinary TXT_MSG. What happens to the DMK1 is `dm_intro_mode`:
//   off  -> ignored. No reply, nothing pending, so the TXT_MSG is never decrypted.
//   ask  -> the sender becomes a verified pending sender, is offered to the client under
//           the name it signed (PUSH_CODE_NEW_ADVERT), and gets a DMR1. Its TXT_MSGs are
//           caught at the unknown-sender drop (onUnknownPeerDataRecv), held, and answered
//           with a held receipt. The user adding them releases the messages and the
//           ordinary ACKs.
//   auto -> the sender is added as a contact under that name, so its TXT_MSG is an
//           ordinary DM.
// Every hold that ends without delivery sends a revoked receipt, so the sender's
// "awaiting acceptance" always resolves (plan section 3a).

// Same hold-off as an ordinary DM's ACK (BaseChatMesh.cpp TXT_ACK_DELAY, file-local there).
static constexpr uint32_t kIntroReceiptDelayMs = 200;
// Keymind's hold-off for DMR1 (K7).
static constexpr uint32_t kIntroReplyDelayMs = 300;

// A fresh, not-yet-added contact for an introduced sender, under the name it signed, or a
// key prefix if none is known.
static void introContactFor(ContactInfo& ci, const uint8_t* pub_key, const char* name = nullptr) {
  memset(&ci, 0, sizeof(ci));
  ci.id = mesh::Identity(pub_key);
  ci.type = ADV_TYPE_CHAT;
  ci.out_path_len = OUT_PATH_UNKNOWN;
  // The same name the GUI's request list shows (#2870).
  offband::intro_dm::introSenderName(ci.name, sizeof(ci.name), pub_key, name);
}

// Byte length of a raw MeshCore path_len value. kArrivedDirect carries none.
static uint8_t pathBytes(uint8_t path_len) {
  if (path_len == offband::intro_dm::kArrivedDirect) return 0;
  return (uint8_t)(((path_len >> 6) + 1) * (path_len & 63));
}

void MyMesh::sendIntroReceipt(const mesh::Identity& to, const uint8_t* path, uint8_t path_len,
                              uint32_t value, int reason) {
  // [value:4][reason or 0][random]: six bytes like an ordinary ACK, so each receipt hashes
  // uniquely in the dedup tables. A stock sender finds no match for a masked value and
  // ignores it (IntroDm.h).
  uint8_t extra[6];
  memcpy(extra, &value, 4);
  extra[4] = (uint8_t)(reason < 0 ? 0 : reason);
  getRNG()->random(&extra[5], 1);

  // A message that arrived DIRECT gets a bare ACK, exactly as a stock DM's does: a path
  // return would carry an empty path, and the sender would replace a good multi-hop route
  // with zero hops (plan review finding 1). The reason rides at byte 4 as it does in a path
  // return, but Mesh::onAckRecv passes the sender only the first 4 bytes of an ACK, so the
  // sender of a direct message sees a revoke without its reason.
  if (path_len == offband::intro_dm::kArrivedDirect) {
    mesh::Packet* ack = createAck(extra, sizeof(extra));
    if (ack == NULL) {
      MESH_DEBUG_PRINTLN("[intro] receipt dropped: packet pool empty");
      return;
    }
    // As BaseChatMesh::sendAckTo (private there): direct along a known route, else flood.
    const ContactInfo* c = lookupContactByPubKey(to.pub_key, PUB_KEY_SIZE);
    if (c != NULL && c->out_path_len != OUT_PATH_UNKNOWN) {
      sendDirect(ack, c->out_path, c->out_path_len, kIntroReceiptDelayMs);
      return;
    }
    ContactInfo scope_for;   // no route to them: flood it, in their scope
    introContactFor(scope_for, to.pub_key);
    sendFloodScoped(scope_for, ack, kIntroReceiptDelayMs);
    return;
  }

  uint8_t secret[PUB_KEY_SIZE];
  self_id.calcSharedSecret(secret, to);
  mesh::Packet* rpath = createPathReturn(to, secret, path, path_len, PAYLOAD_TYPE_ACK, extra, sizeof(extra));
  if (rpath == NULL) {
    MESH_DEBUG_PRINTLN("[intro] receipt dropped: packet pool empty");
    return;
  }
  ContactInfo scope_for;   // sendFloodScoped picks the scope; the contact is not consulted
  introContactFor(scope_for, to.pub_key);
  sendFloodScoped(scope_for, rpath, kIntroReceiptDelayMs);
}

void MyMesh::revokeHeld(const offband::intro_dm::HeldIntro& h, offband::intro_dm::RevokeReason why) {
  sendIntroReceipt(mesh::Identity(h.pub_key), h.path, h.path_len,
                   offband::intro_dm::revokedAck(h.ack), (int)why);
  MESH_DEBUG_PRINTLN("[intro] revoked from=%02X%02X reason=%u", h.pub_key[0], h.pub_key[1], (uint32_t)why);
}

void MyMesh::deliverHeld(const ContactInfo& from, const offband::intro_dm::HeldIntro& h) {
  // queueMessage reads the packet's route, path and SNR, so rebuild a stand-in from what
  // the hold kept. The SNR of an hours-old packet is not known, so it reads 0.
  mesh::Packet stand_in;
  const bool direct = h.path_len == offband::intro_dm::kArrivedDirect;
  stand_in.header = (PAYLOAD_TYPE_TXT_MSG << PH_TYPE_SHIFT) | (direct ? ROUTE_TYPE_DIRECT : ROUTE_TYPE_FLOOD);
  stand_in.path_len = direct ? 0 : h.path_len;
  memcpy(stand_in.path, h.path, pathBytes(h.path_len));
  stand_in._snr = 0;
  char text[offband::intro_dm::kMaxHeldText + 1];
  memcpy(text, h.text, h.text_len);
  text[h.text_len] = 0;
  onMessageRecv(from, &stand_in, h.timestamp, text);
  // The ordinary ACK for that attempt: the sender's client resolves it to delivered.
  sendIntroReceipt(from.id, h.path, h.path_len, h.ack, 0);
}

size_t MyMesh::releaseHeldIntros(const ContactInfo& from) {
  _pending_intros.forget(from.id.pub_key);   // a contact now: its DMs decrypt normally
  size_t n = _held_intros.release(from.id.pub_key, [&](const offband::intro_dm::HeldIntro& h) {
    deliverHeld(from, h);
  });
  if (n > 0) {
    // #2494: only when something was released. onDiscoveredContact calls this for every
    // advert from an existing contact, and a notice per advert would be noise.
    _intro_inbound.changed(from.id.pub_key);
    MESH_DEBUG_PRINTLN("[intro] released %u held from %02X%02X", (uint32_t)n, from.id.pub_key[0],
                       from.id.pub_key[1]);
  }
  return n;
}

bool MyMesh::addContactAndRelease(ContactInfo& contact, offband::contacts::AddIntent intent, AddReply reply) {
  // The order (add, lazy write, reply, release) is offband::intro_dm::addAndRelease, so it
  // is host-tested; this only says what each step is on the radio (#2870). #2330: release
  // delivers what was held and sends the ordinary ACK. A full table with no repeater to
  // give up refuses, and the hold stays until it expires.
  struct Ops {
    MyMesh& m;
    ContactInfo& c;
    offband::contacts::AddIntent intent;
    bool add() { return m.addContact(c, intent); }
    void markDirty() { m.dirty_contacts_expiry = m.futureMillis(LAZY_CONTACTS_WRITE_DELAY); }
    const ContactInfo* find() { return m.lookupContactByPubKey(c.id.pub_key, PUB_KEY_SIZE); }
    void replyOk() { m.writeOKFrame(); }
    bool connected() { return m._serial->isConnected(); }
    void push(const ContactInfo& a) { m.writeContactRespFrame(PUSH_CODE_NEW_ADVERT, a); }
    void release(const ContactInfo& a) { m.releaseHeldIntros(a); }
  } ops{*this, contact, intent};
  return offband::intro_dm::addAndRelease(ops, reply);
}

size_t MyMesh::declineIntro(const uint8_t* pub_key) {
  const size_t n = offband::intro_dm::declineSender(
      _held_intros, _pending_intros, pub_key,
      [&](const offband::intro_dm::HeldIntro& h) { revokeHeld(h, offband::intro_dm::RevokeReason::Declined); });
  if (n > 0) _intro_inbound.changed(pub_key);   // #2494: the request clears
  MESH_DEBUG_PRINTLN("[intro] declined from=%02X%02X dropped=%u", pub_key[0], pub_key[1], (uint32_t)n);
  return n;
}

#ifdef OFFBAND_GUI
// The client's accept is its add of the sender, from the contact the radio offered it
// (introContactFor, under the signed name). The GUI's is the same add.
bool MyMesh::acceptIntro(const uint8_t* pub_key) {
  ContactInfo* known = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
  if (known) {   // added some other way since: just release what is held
    releaseHeldIntros(*known);
    return true;
  }
  if (_held_intros.countFrom(pub_key) == 0) return false;   // nothing is waiting: not a request
  ContactInfo ci;
  const offband::intro_dm::PendingSender* p = _pending_intros.get(pub_key);
  introContactFor(ci, pub_key, p ? p->name : nullptr);
  ci.lastmod = getRTCClock()->getCurrentTime();
  ci.sync_since = 0;
  const bool ok = addContactAndRelease(ci, offband::contacts::AddIntent::Introduction, AddReply::PushContact);
  MESH_DEBUG_PRINTLN("[intro] gui accept from=%02X%02X %s", pub_key[0], pub_key[1], ok ? "added" : "table full");
  return ok;
}
#endif

// ---- #2331 (Feature #2327): single-key DM introductions, sending side ------------------

uint32_t MyMesh::pinnedAckSlots() const {
  uint32_t mask = 0;
  for (int i = 0; i < EXPECTED_ACK_TABLE_SIZE && i < 32; i++)
    if (expected_ack_table[i].pinned) mask |= (1u << i);
  return mask;
}

// The rule is IntroDm.h shouldIntroduce(), host-tested; chat contacts only (D13).
bool MyMesh::introEligible(const ContactInfo& to, uint8_t attempt, const char* text) const {
  // `held`: a held receipt is still outstanding for a DM to this contact, so they have us
  // pending and a retry needs no introduction (review finding 2).
  bool held = false;
  for (int i = 0; i < EXPECTED_ACK_TABLE_SIZE; i++)
    if (expected_ack_table[i].pinned && expected_ack_table[i].contact == &to) held = true;
  return offband::intro_dm::shouldIntroduce(to.type == ADV_TYPE_CHAT, _prefs.dm_intro_mode,
                                            _proven.contains(to.id.pub_key), _introduced.replied(to.id.pub_key),
                                            held, strlen(text), attempt);
}

// A plain DM, behind a DMK1 when the contact may not hold our key (E3). Every DM path goes
// through here: the phone, the GUI (both via cmdSendDirect) and the badge (review finding 5).
int MyMesh::sendDm(const ContactInfo& to, uint32_t timestamp, uint8_t attempt, const char* text,
                   uint32_t& expected_ack, uint32_t& est_timeout) {
  if (introEligible(to, attempt, text))
    return sendIntroduction(to, timestamp, attempt, text, expected_ack, est_timeout);
  return sendMessage(to, timestamp, attempt, text, expected_ack, est_timeout);
}

// The DMK1 (K1-K4). Returns how long to hold the DM back so it arrives after the
// introduction, or 0 if the introduction couldn't be sent.
uint32_t MyMesh::sendDmk1(const ContactInfo& to) {
  using namespace offband::intro_dm;
  if (to.type != ADV_TYPE_CHAT) return 0;   // belt and braces: see introEligible()
  const uint32_t tag = getRTCClock()->getCurrentTimeUnique();
  uint8_t plain[kMaxIntroLen];
  auto sign = [this](uint8_t* sig, const uint8_t* m, int n) { self_id.sign(sig, m, n); };
  const size_t n = encodeIntro(plain, sizeof(plain), tag, _prefs.node_name, self_id.pub_key, to.id.pub_key, sign);
  if (n == 0) return 0;
  mesh::Packet* pkt = createAnonDatagram(PAYLOAD_TYPE_ANON_REQ, self_id, to.id, to.getSharedSecret(self_id), plain, n);
  if (pkt == NULL) return 0;
  const uint32_t airtime = _radio->getEstAirtimeFor(pkt->getRawLength());
  uint32_t delay;
  if (to.out_path_len == OUT_PATH_UNKNOWN) {
    delay = calcFloodTimeoutMillisFor(airtime) / 2;
    sendFloodScoped(to, pkt);
  } else {
    delay = (airtime * 3 + 500) * ((to.out_path_len & 63) + 1);
    sendDirect(pkt, to.out_path, to.out_path_len);
  }
  _introduced.introduced(to.id.pub_key, tag);
  MESH_DEBUG_PRINTLN("[intro] DMK1 to=%02X%02X tag=%08X %s, DM in %lums", to.id.pub_key[0], to.id.pub_key[1],
                     (unsigned)tag, to.out_path_len == OUT_PATH_UNKNOWN ? "flood" : "direct", (unsigned long)delay);
  return delay;
}

// The introduction, then the ordinary TXT_MSG after K4's delay. The DM is exactly what
// sendMessage() would send, with the same expected ACK, so a recipient that already holds
// us reads it as an ordinary DM and the introduction costs only one packet.
int MyMesh::sendIntroduction(const ContactInfo& to, uint32_t timestamp, uint8_t attempt, const char* text,
                             uint32_t& expected_ack, uint32_t& est_timeout) {
  const uint32_t delay = sendDmk1(to);   // 0 if it couldn't go: the DM is sent at once
  return sendMessage(to, timestamp, attempt, text, expected_ack, est_timeout, delay);
}

static uint32_t ackValueOf(const uint8_t* p) {
  uint32_t v;
  memcpy(&v, p, 4);
  return v;
}

// A DMR1 (K7, K8), checked before any other response handling. True if `data` is shaped
// like one, whatever its fate: a DMR1 that fails its checks is ignored and is NEVER passed
// on as a login, status or other response (plan section 6, E3).
bool MyMesh::handleDmr1(const ContactInfo& from, const uint8_t* data, uint8_t len) {
  using namespace offband::intro_dm;
  auto verify = [&from](const uint8_t* sig, const uint8_t* m, int n) { return from.id.verify(sig, m, n); };
  const ReplyResult r = checkReply(data, len, self_id.pub_key, from.id.pub_key, verify, _introduced);
  if (r == ReplyResult::NotReply) return false;
  if (r == ReplyResult::Accepted) {
    // They verified us and hold our messages for their user: no more introductions to
    // them. NOT "awaiting acceptance": that comes only from a held receipt, because this
    // reply can leave before our DM has even been sent (review finding 2). Choice 9: no
    // 0x91 push to the client.
    MESH_DEBUG_PRINTLN("[intro] DMR1 from %02X%02X: introductions stop", from.id.pub_key[0], from.id.pub_key[1]);
  } else {
    MESH_DEBUG_PRINTLN("[intro] DMR1 from %02X%02X ignored (signature or tag)", from.id.pub_key[0], from.id.pub_key[1]);
  }
  return true;
}

// An ACK value that is one of our pending acks XOR a receipt mask: a held or revoked
// receipt. `reason` is 0 when the receipt came as a bare ACK: the mesh passes up only 4 bytes.
// Returns true if it was a receipt (consumed: never treated as delivery).
bool MyMesh::handleIntroReceipt(uint32_t value, uint8_t reason) {
  using namespace offband::intro_dm;
  for (int i = 0; i < EXPECTED_ACK_TABLE_SIZE; i++) {
    AckTableEntry& e = expected_ack_table[i];
    if (e.ack == 0) continue;
    const Receipt r = classify(value, e.ack);
    if (r == Receipt::None) continue;
    if (r == Receipt::Held) {
      if (!e.pinned) { e.pinned = true; e.pinned_at = _ms->getMillis(); }
      // Earlier attempts of this message will never be answered: free them (IntroDm.h).
      const uint32_t stale = supersededAttempts(expected_ack_table, EXPECTED_ACK_TABLE_SIZE, i);
      for (int j = 0; j < EXPECTED_ACK_TABLE_SIZE; j++)
        if (stale & (1u << j)) { expected_ack_table[j].ack = 0; expected_ack_table[j].pinned = false; }
      if (_intro_clients.any()) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_INTRO_HELD;
        memcpy(&out_frame[2], &e.ack, 4);
        writeIntroNotice(6);
      }
      MESH_DEBUG_PRINTLN("[intro] held, ack=%08X", (unsigned)e.ack);
#ifdef OFFBAND_GUI
      // Epic Z (#2633): "Waiting for them to accept", not "sending" forever. The seq stays
      // in _gui_ack_seq: an accept on the far side still ACKs, and that reads Delivered.
      if (_gui_ack_seq[i] && _gui_store.setDelivery(_gui_ack_seq[i], offband::gui::Delivery::Waiting)) {
        _gui_store_flash.ringChanged(_ms->getMillis());
        guiStoreChanged(_gui_ack_seq[i]);
      }
#endif
    } else {
      if (_intro_clients.any()) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_INTRO_REVOKED;
        memcpy(&out_frame[2], &e.ack, 4);
        out_frame[6] = reason;
        writeIntroNotice(7);
      }
      MESH_DEBUG_PRINTLN("[intro] revoked, ack=%08X reason=%u", (unsigned)e.ack, (uint32_t)reason);
#ifdef OFFBAND_GUI
      if (_gui_ack_seq[i]) {   // Epic Z (#2633): not accepted, and why (introStatus)
        _gui_store.setNotAccepted(_gui_ack_seq[i], reason);
        _gui_store_flash.ringChanged(_ms->getMillis());
        guiStoreChanged(_gui_ack_seq[i]);
        _gui_ack_seq[i] = 0;
      }
#endif
      e.ack = 0;          // that message is over: free the slot
      e.pinned = false;
    }
    return true;
  }
  return false;
}

void MyMesh::onAnonDataRecv(mesh::Packet* packet, const uint8_t* secret, const mesh::Identity& sender,
                            uint8_t* data, size_t len) {
  using namespace offband::intro_dm;
  Intro in;
  auto verify = [&sender](const uint8_t* sig, const uint8_t* m, int n) { return sender.verify(sig, m, n); };
  if (packet->getPayloadType() != PAYLOAD_TYPE_ANON_REQ || !readIntro(data, len, self_id.pub_key, verify, in)) {
    mesh::Mesh::onAnonDataRecv(packet, secret, sender, data, len);   // counted as discarded (#2437)
    return;
  }
  // A blocked key, introductions off, or someone we already know (K6): ignore it. Nothing
  // goes pending, so the TXT_MSG that follows is never decrypted, and no reply is sent.
  //
  // `!kHoldingEnabled` is a board built with -D OFFBAND_INTRO_HELD=0 (#2557): it has no
  // queue to hold the message in, so it declines here rather than accepting an
  // introduction it cannot complete. Deciding at the gate, and not by refusing after the
  // fact, is what keeps a board with no queue from answering every inbound introduction --
  // including a replay a real queue drops silently -- with a transmission back along the
  // path the packet supplied. Compile-time constant, so the whole arm folds away on a
  // board that does hold.
  if (!offband::intro_dm::kHoldingEnabled || _blocks.contains(sender.pub_key) ||
      _prefs.dm_intro_mode == 0 ||
      lookupContactByPubKey(sender.pub_key, PUB_KEY_SIZE) != NULL) {
    MESH_DEBUG_PRINTLN("[intro] DMK1 from=%02X%02X ignored (blocked, off or known)", sender.pub_key[0], sender.pub_key[1]);
    return;
  }

  ContactInfo ci;
  if (_prefs.dm_intro_mode == 2) {
    // auto: added straight away, without passing through the pending list, so a full list
    // never loses a real pending sender to someone who is added at once (review finding 3).
    introContactFor(ci, sender.pub_key, in.name);
    ci.lastmod = getRTCClock()->getCurrentTime();
    // Pushed to a connected client, then anything held from an earlier `ask` released and
    // the pending entry forgotten: the same sequence as the GUI's Accept (#2870).
    if (addContactAndRelease(ci, offband::contacts::AddIntent::Automatic, AddReply::PushContact)) {
      MESH_DEBUG_PRINTLN("[intro] DMK1 from=%02X%02X added as \"%s\"", sender.pub_key[0], sender.pub_key[1], ci.name);
      return;
    }
    // A full table under auto falls back to ask (B4): hold rather than lose the DM.
  }

  const NoteResult noted = _pending_intros.note(sender.pub_key, in.name, in.name_len, in.tag);
  if (noted == NoteResult::Invalid) {
    mesh::Mesh::onAnonDataRecv(packet, secret, sender, data, len);   // counted as discarded
    return;
  }
  const PendingSender* p = _pending_intros.get(sender.pub_key);
  introContactFor(ci, sender.pub_key, p ? p->name : nullptr);
  ci.lastmod = getRTCClock()->getCurrentTime();

  // ask: offer the sender to the client under the name it signed (K6), but only the first
  // time it becomes pending (#2493). An Offband sender introduces again before every attempt
  // until it hears back, and each re-offer makes the Offband client run another contacts
  // reconcile. A later introduction refreshes the name; a full contacts sync offers it again.
  // A replay, resend or backwards clock (Stale) changes nothing but is still answered below.
  if (offband::intro_dm::offerOnIntro(noted)) {
    if (_serial->isConnected() && !_intro_offer_q.push(sender.pub_key)) {
      // Nine new introducers before one idle pass. Walk every pending sender, held or not:
      // this one is pending (just noted) and usually has nothing held yet.
      _intro_pending_sweep.start();
      MESH_DEBUG_PRINTLN("[intro] DMK1 from=%02X%02X offer queue full: sweeping pending senders",
                         sender.pub_key[0], sender.pub_key[1]);
    }
  } else {
    MESH_DEBUG_PRINTLN("[intro] DMK1 from=%02X%02X tag %08X %s: not offered again", sender.pub_key[0],
                       sender.pub_key[1], (unsigned)in.tag, noted == NoteResult::Stale ? "not newer" : "already pending");
  }
  // Tell the sender we are holding its messages for our user (K7). Paced, so a replay
  // storm can't make us flood replies.
  if (_pending_intros.replyDue(sender.pub_key, (uint32_t)_ms->getMillis())) {
    uint8_t reply[kReplyLen];
    auto sign = [this](uint8_t* sig, const uint8_t* m, int n) { self_id.sign(sig, m, n); };
    const size_t rlen = encodeReply(reply, sizeof(reply), in.tag, sender.pub_key, sign);
    mesh::Packet* pkt = rlen ? createDatagram(PAYLOAD_TYPE_RESPONSE, sender, secret, reply, rlen) : NULL;
    if (pkt != NULL) sendFloodScoped(ci, pkt, kIntroReplyDelayMs);
  }
  MESH_DEBUG_PRINTLN("[intro] DMK1 from=%02X%02X pending as \"%s\"", sender.pub_key[0], sender.pub_key[1], ci.name);
}

// A TXT_MSG that matched no contact (Mesh.cpp, #2483 E2). If it decrypts with a verified
// pending sender's key, hold it (K9). TXT_MSG only: Mesh never calls this for anything else.
bool MyMesh::onUnknownPeerDataRecv(mesh::Packet* packet, uint8_t src_hash, const uint8_t* mac_and_data,
                                   int mac_and_data_len) {
  using namespace offband::intro_dm;
  return _pending_intros.forEachMatching(src_hash, [&](const PendingSender& p) {
    if (_blocks.contains(p.pub_key)) return false;
    mesh::Identity sender(p.pub_key);
    uint8_t secret[PUB_KEY_SIZE];
    self_id.calcSharedSecret(secret, sender);
    uint8_t data[MAX_PACKET_PAYLOAD];
    const int n = mesh::Utils::MACThenDecrypt(secret, data, mac_and_data, mac_and_data_len);
    if (n <= 0) return false;   // not this one: try the next with the same hash
    holdFromPending(packet, sender, data, (size_t)n);
    return true;                // decrypted: taken, whether or not it could be held
  });
}

void MyMesh::holdFromPending(mesh::Packet* packet, const mesh::Identity& sender, const uint8_t* data, size_t len) {
  using namespace offband::intro_dm;
  Decoded d;
  if (!readTxt(data, len, d)) {
    MESH_DEBUG_PRINTLN("[intro] from=%02X%02X not a plain text DM, dropped", sender.pub_key[0], sender.pub_key[1]);
    return;
  }
  // The ACK the sender expects for this attempt (BaseChatMesh::onPeerDataRecv).
  uint8_t ack_in[kMaxTxtAckInput];
  const size_t ack_len = ackInput(ack_in, sizeof(ack_in), d);
  uint32_t ack = 0;
  mesh::Utils::sha256((uint8_t*)&ack, 4, ack_in, (int)ack_len, sender.pub_key, PUB_KEY_SIZE);
  const bool flood = packet->isRouteFlood();
  const uint8_t in_path_len = flood ? (uint8_t)packet->path_len : kArrivedDirect;

  HeldIntro one;   // a single-entry view, for the revoke path that never queues
  memcpy(one.pub_key, sender.pub_key, PUB_KEY_SIZE);
  one.ack = ack;
  one.path_len = in_path_len;
  memcpy(one.path, packet->path, pathBytes(in_path_len));

  const uint32_t now = _intro_clock.update((uint32_t)_ms->getMillis());   // uptime seconds; see loop()
  HeldIntro replaced;
  const size_t held_before = _held_intros.countFrom(sender.pub_key);
  const HoldResult held =
      _held_intros.hold(sender.pub_key, d, ack, packet->path, in_path_len, pathBytes(in_path_len), now, &replaced);
  // A full queue made room by replacing its oldest: that sender is told it was not accepted.
  if (held == HoldResult::HeldReplaced) {
    revokeHeld(replaced, RevokeReason::Full);
    _intro_inbound.changed(replaced.pub_key);   // #2494: that sender's count went down
  }
  if (holdChangesCount(held)) {
    _intro_inbound.changed(sender.pub_key);   // #2494: not a duplicate
    // A running offer sweep walks slots in order, and this message may have landed in a slot
    // it already passed, so the sweep would skip this sender. Queue it instead; if the queue
    // is full, start the sweep over, which can only offer someone twice, never miss them.
    if (_intro_offer_sweep.active() && !_intro_offer_q.push(sender.pub_key)) _intro_offer_sweep.start();
  }
#ifdef DISPLAY_CLASS
  // #2495: alert on the radio for the first message waiting from this sender. The tone is
  // the DM alert under the same scope pref as a DM; the UI only shows (notifyIntro).
  if (_ui != NULL && introAlertDue(held, held_before, _held_intros.countFrom(sender.pub_key))) {
    ContactInfo named;
    const PendingSender* p = _pending_intros.get(sender.pub_key);
    introContactFor(named, sender.pub_key, p ? p->name : nullptr);   // signed name, or intro-XXYYZZ
    _ui->notifyIntro(named.name, 1);
    if (_prefs.notify_scope != NOTIFY_SCOPE_NONE) _ui->notify(UIEventType::contactMessage);
  }
#endif
  switch (held) {
    case HoldResult::Held:
    case HoldResult::HeldReplaced:
      sendIntroReceipt(sender, one.path, one.path_len, heldAck(ack), 0);
      MESH_DEBUG_PRINTLN("[intro] held from=%02X%02X len=%u", sender.pub_key[0], sender.pub_key[1],
                         (uint32_t)d.text_len);
      break;
    case HoldResult::Duplicate:    // a resend of a message already held: repeat the receipt
      sendIntroReceipt(sender, one.path, one.path_len, heldAck(ack), 0);
      break;
    case HoldResult::RefusedFull:
      revokeHeld(one, RevokeReason::Full);
      break;
    case HoldResult::Replay:
    case HoldResult::Invalid:
      MESH_DEBUG_PRINTLN("[intro] dropped from=%02X%02X (replay or invalid)", sender.pub_key[0], sender.pub_key[1]);
      break;
  }
}

// #456/#464: encode a received-packet RSSI (int dBm) into the int8 reserved2 byte
// (byte[3]) of the v3 msg/data-recv frames. NOTE the byte: reserved1 (byte[2]) is the
// #429 device-composed outgoing flag (client parses its bit0) -- RSSI must go in
// reserved2. Clamp to the int8 range first: LoRa RSSI can be weaker than -128 dBm, and
// a raw (int8_t) cast of e.g. -130 would WRAP to a bogus positive value (a false strong
// signal). 0 stays "no data" (a real RX RSSI is always negative).
static inline int8_t rssiToInt8(int rssi_dbm) {
  if (rssi_dbm < -128) return -128;
  if (rssi_dbm >  127) return  127;
  return (int8_t)rssi_dbm;
}

void MyMesh::queueMessage(const ContactInfo &from, uint8_t txt_type, mesh::Packet *pkt,
                          uint32_t sender_timestamp, const uint8_t *extra, int extra_len, const char *text) {
  // #241: receive-side user block -- the ONLY enforcement point. Drop a DM from a
  // blocked pubkey before it reaches the app queue/notification. This is the
  // app-push layer (after routing decisions); forwarding, relaying, adverts, and
  // channels are all untouched (contract §11). We only suppress local delivery to
  // the phone, so interoperability with stock MeshCore is unchanged.
  if (_blocks.contains(from.id.pub_key)) return;

#ifdef OFFBAND_GUI
  _gui_metrics.contacts.onHeard(from.id.pub_key, pkt->getSNR(), (int16_t)_radio->getLastRSSI());
  if (txt_type != TXT_TYPE_CLI_DATA) _gui_metrics.contacts.onDirectMessage(from.id.pub_key);
#endif

  int i = 0;
  if (app_target_ver >= 3) {
    out_frame[i++] = RESP_CODE_CONTACT_MSG_RECV_V3;
    out_frame[i++] = (int8_t)(pkt->getSNR() * 4);
    out_frame[i++] = 0; // reserved1 (byte[2]) = #429 device-composed outgoing flag; 0 for a received msg
    out_frame[i++] = rssiToInt8(_radio->getLastRSSI()); // #464: reserved2 (byte[3]) = RX RSSI (int8 dBm). MUST be byte[3] -- the client parses reserved1 bit0 as #429's outgoing flag. Built at receive time (this msg's RSSI), frozen into the stored frame for sync replay. App gates on res2 != 0.
  } else {
    out_frame[i++] = RESP_CODE_CONTACT_MSG_RECV;
  }
  memcpy(&out_frame[i], from.id.pub_key, 6);
  i += 6; // just 6-byte prefix
  uint8_t path_len = out_frame[i++] = pkt->isRouteFlood() ? pkt->path_len : 0xFF;
  out_frame[i++] = txt_type;
  memcpy(&out_frame[i], &sender_timestamp, 4);
  i += 4;
  if (extra_len > 0) {
    memcpy(&out_frame[i], extra, extra_len);
    i += extra_len;
  }
  int tlen = strlen(text); // TODO: UTF-8 ??
  // #1621: bound by what ANY BLE link will deliver, not by the frame buffer. This
  // frame is queued (addToOfflineQueue below) and drained later, so the live cap is
  // not usable here -- the queue exists for the disconnected case, where
  // maxFrameSize() reports the 20-byte MIN_ATT_MTU floor and would cut the message
  // to a few characters permanently. bleSafeFrame() needs no connection and holds for
  // every link that negotiates up to our pinned MTU.
  const int frame_cap = (int)ble_frame::bleSafeFrame(MAX_FRAME_SIZE);
  if (i + tlen > frame_cap) {
    tlen = frame_cap - i;
  }
  memcpy(&out_frame[i], text, tlen);
  i += tlen;
  addToOfflineQueue(out_frame, i);

  if (_serial->isConnected()) {
    uint8_t frame[1];
    frame[0] = PUSH_CODE_MSG_WAITING; // send push 'tickle'
    _serial->writeFrame(frame, 1);
  }

#if OFFBAND_SCREEN_UI
  // #1229: the badge's inbox keeps its own copy of each DM, before the UI hears of it.
  if (txt_type == TXT_TYPE_PLAIN || txt_type == TXT_TYPE_SIGNED_PLAIN) {
    const int c = _badge_store.convo(BadgeMsgStore::Contact, from.id.pub_key, from.name);
    if (c >= 0) {
      badgeClockCheck();   // #1233
      _badge_store.addIncoming(c, getRTCClock()->getCurrentTime(), "", text,
                               pkt->isRouteFlood() ? pkt->getPathHashCount() : 0xFF,
                               rssiToInt8(_radio->getLastRSSI()));
    }
  }
#endif

#ifdef OFFBAND_GUI
  // #1465: the on-device store keeps it too, alongside the phone's queue, so
  // the phone's download no longer means the device forgets.
  if (txt_type == TXT_TYPE_PLAIN || txt_type == TXT_TYPE_SIGNED_PLAIN) {
    const int t = guiThreadFor(from);
    if (t >= 0) {
      // A room server's message carries its author's key prefix: show who wrote it.
      const ContactInfo* author = NULL;
      if (txt_type == TXT_TYPE_SIGNED_PLAIN && extra_len >= 4) author = lookupContactByPubKey(extra, 4);
      const uint32_t seq =
          _gui_store.addIncoming(t, getRTCClock()->getCurrentTime(), author ? author->name : "", text,
                                 strlen(text), pkt->isRouteFlood() ? pkt->getPathHashCount() : 0xFF,
                                 (int8_t)(pkt->getSNR() * 4));
      _gui_store_flash.ringChanged(_ms->getMillis());
      if (seq && _ui) _ui->messageStored(seq, false);   // Epic Z: a DM's or room's banner
    }
  }
#endif

#ifdef DISPLAY_CLASS
  // we only want to show text messages on display, not cli data
  bool should_display = txt_type == TXT_TYPE_PLAIN || txt_type == TXT_TYPE_SIGNED_PLAIN;
  if (should_display && _ui) {
    _ui->newMsg(path_len, from.name, text, offline_queue_len);
    // #510: a DM is by definition addressed to this node, so it sounds in both ALL and
    // SELF; only NONE suppresses it. No text match needed.
    //
    // NOT gated on _serial->isConnected(). Upstream only sounded the buzzer when NO
    // client was attached, on the assumption the phone would do the notifying. That
    // assumption does not hold for this feature: the whole point is a pocketed tracker
    // audibly telling you a DM or an @[mention] arrived, and it is paired to the phone
    // exactly when you want that. The scope pref is now the single authority on whether
    // a sound happens; client connection state is irrelevant to it.
    if (_prefs.notify_scope != NOTIFY_SCOPE_NONE) {
      _ui->notify(UIEventType::contactMessage);
    }
  }
#endif
}

// #510: does `text` @[mention] this node by its advert name?
//
// CONTRACT WITH THE CLIENT -- do not change this rule unilaterally. The Offband client
// (meshcore-client, lib/connector/meshcore_connector.dart, _mentionsSelf) matches a
// case-insensitive `@[name]`, bracketed form only. Firmware matches the SAME rule so a
// message that beeps the device is exactly the set that notifies the app. Widening this
// (e.g. to accept a bare `@name`) is a BREAKING cross-repo change and must ship in the
// same aligned firmware+client build pair, never on one side alone.
//
// Bracketed-only is also what makes this safe: a bare-substring match on a short advert
// name would fire on ordinary prose constantly. The `@[` sigil and the closing `]` make
// a mention explicit.
//
// Independently implemented from that behavioural spec. Deliberately NOT derived from
// the wadamesh fork's equivalent -- that project is GPL-3 and Offband is MIT.
// #510: render `len` bytes of UTF-8 as human-inspectable text into the mesh log.
//
// Printable ASCII passes through literally so the string stays readable; anything
// else -- emoji, variation selectors, control chars, non-breaking spaces -- prints
// as <U+XXXX>. Two names that render identically on a terminal (the U+FE0F trap)
// therefore print DIFFERENTLY here, which is the entire point.
//
// Long values are SPLIT across numbered continuation lines rather than truncated.
// A truncated diagnostic is worse than none: it looks authoritative while having
// thrown away the tail, which is exactly where a stray codepoint hides.
static void logCodepoints(const char* label, const char* s, size_t len) {
  char out[160];
  size_t o = 0;
  int part = 1;
  size_t i = 0;
  while (i < len) {
    unsigned char c = (unsigned char)s[i];
    uint32_t cp; int adv;
    if (c < 0x80)            { cp = c;            adv = 1; }
    else if ((c & 0xE0)==0xC0){ cp = c & 0x1F;    adv = 2; }
    else if ((c & 0xF0)==0xE0){ cp = c & 0x0F;    adv = 3; }
    else if ((c & 0xF8)==0xF0){ cp = c & 0x07;    adv = 4; }
    else                     { cp = c;            adv = 1; }  // stray byte
    for (int k = 1; k < adv && (i + k) < len; k++) cp = (cp << 6) | ((unsigned char)s[i+k] & 0x3F);

    char piece[12];
    int plen;
    if (cp >= 0x20 && cp < 0x7F) { piece[0] = (char)cp; piece[1] = 0; plen = 1; }
    else                         { plen = snprintf(piece, sizeof(piece), "<U+%04X>", (unsigned)cp); }

    if (o + plen >= sizeof(out) - 1) {                 // flush this line, continue
      out[o] = 0;
      MESH_DEBUG_PRINTLN("[mention] %s(%d) = %s", label, part, out);
      part++; o = 0;
    }
    memcpy(&out[o], piece, plen); o += plen;
    i += adv;
  }
  out[o] = 0;
  if (part == 1) MESH_DEBUG_PRINTLN("[mention] %s = %s", label, out);
  else           MESH_DEBUG_PRINTLN("[mention] %s(%d) = %s", label, part, out);
}

// #510: name the first codepoint where two strings diverge, in plain terms, so the
// difference does not have to be spotted by eye between two look-alike lines.
static void logFirstDifference(const char* a, size_t alen, const char* b, size_t blen) {
  size_t i = 0, cp_idx = 0;
  while (i < alen && i < blen && a[i] == b[i]) {
    if (((unsigned char)a[i] & 0xC0) != 0x80) cp_idx++;
    i++;
  }
  unsigned av = (i < alen) ? (unsigned char)a[i] : 0;
  unsigned bv = (i < blen) ? (unsigned char)b[i] : 0;
  MESH_DEBUG_PRINTLN("[mention] differ at codepoint %u (byte %u): name=0x%02X cand=0x%02X",
                     (unsigned)cp_idx, (unsigned)i, av, bv);
}

// #524: ASCII whitespace test, byte-explicit on purpose.
//
// NOT isspace(): its argument is an int that must be representable as unsigned char
// or EOF, and passing a plain (signed) char >= 0x80 is undefined behaviour. Every
// byte of a multi-byte UTF-8 sequence is >= 0x80, so isspace() on a name containing
// an emoji is UB by construction. Comparing bytes explicitly also guarantees a UTF-8
// continuation byte can never be mistaken for whitespace and eaten off an edge.
static inline bool isAsciiSpace(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// #524: narrow [begin,len) to its whitespace-trimmed interior. Returns a VIEW --
// offset and length -- and never copies or modifies the source. The stored
// node_name is not touched: this is match-time tolerance only.
static void trimView(const char* s, size_t len, const char** out_begin, size_t* out_len) {
  size_t a = 0, b = len;
  while (a < b && isAsciiSpace(s[a])) a++;
  while (b > a && isAsciiSpace(s[b - 1])) b--;
  *out_begin = s + a;
  *out_len   = b - a;
}

bool MyMesh::textMentionsSelf(const char* text) const {
  if (text == NULL || _prefs.node_name[0] == 0) return false;
  const size_t name_len = strlen(_prefs.node_name);
  if (name_len == 0) return false;

  // #524: the trimmed VIEW of our own name, computed once. Stored name unmodified.
  const char* tname; size_t tname_len;
  trimView(_prefs.node_name, name_len, &tname, &tname_len);

  const char* best_cand = NULL;      // #510: remember the closest near-miss to report
  size_t      best_len  = 0;

  for (const char* p = text; *p != 0; p++) {
    if (p[0] != '@' || p[1] != '[') continue;
    const char* cand = p + 2;
    const char* close = strchr(cand, ']');
    if (close == NULL) continue;                     // unterminated -- not a mention
    const size_t cand_len = (size_t)(close - cand);
    if (best_cand == NULL) { best_cand = cand; best_len = cand_len; }

    // TIER 1 -- exact. The sender emitted our name byte-for-byte, which is what a
    // conforming sender is required to do (client#497 contract clause).
    if (cand_len == name_len && strncasecmp(cand, _prefs.node_name, name_len) == 0) {
      return true;
    }

    // TIER 2 -- whitespace-tolerant. #524 owner ruling: we cannot control or
    // guarantee client behaviour, so a mention composed by a client that trimmed
    // (or padded) the name must still resolve. Both sides are trimmed, which covers
    // every combination -- name padded and token not, token padded and name not,
    // leading or trailing, either side.
    //
    // Tolerance stops here. Only whitespace at the EDGES is forgiven; any
    // difference in a non-whitespace codepoint, or in interior whitespace, still
    // fails. This is not a fuzzy match.
    const char* tcand; size_t tcand_len;
    trimView(cand, cand_len, &tcand, &tcand_len);
    if (tname_len != 0 && tcand_len == tname_len &&
        strncasecmp(tcand, tname, tname_len) == 0) {
      return true;
    }
  }

  // NO SILENT FAILURE. A mention that did not match used to produce
  // nothing at all, so a field failure left zero evidence and cost several test
  // cycles to reconstruct. If the message carried a bracketed token but it did not
  // match us, say so and show BOTH sides in full, codepoint-rendered.
  if (best_cand != NULL) {
    MESH_DEBUG_PRINTLN("[mention] NO MATCH: tried exact AND whitespace-trimmed (#524)");
    MESH_DEBUG_PRINTLN("[mention] name %u bytes (%u trimmed), candidate %u bytes",
                       (unsigned)name_len, (unsigned)tname_len, (unsigned)best_len);
    logCodepoints("name", _prefs.node_name, name_len);
    logCodepoints("cand", best_cand, best_len);
    logFirstDifference(_prefs.node_name, name_len, best_cand, best_len);
  }
  return false;
}

// #510/#606: should a received CHANNEL message make a sound?
//
// A channel the user has SET decides for itself -- that is the whole point, and why the
// index is a parameter now: the mode lives on the channel record, so the decision has to
// know which channel this is. A channel nobody has set falls back to the device scope,
// which is what the scope is for. NONE is the one absolute: it mutes everything.
//
// A slot that cannot be read falls back to the scope-only answer rather than to silence.
// Failing loud is the right direction here -- a missed beep is the complaint this whole
// feature exists to fix.
// Not const: it reads the channel store through getChannel(), so this is no longer a
// pure function of the prefs the way the scope-only version was.
bool MyMesh::channelMsgShouldNotify(const char* text, uint8_t channel_idx) {
  uint8_t stored = offband::kChanNotifyUnset;
  ChannelDetails ch;
  if (getChannel(channel_idx, ch)) stored = ch.notify;

  const uint8_t resolved = offband::resolveChannelNotify(_prefs.notify_scope, stored);
  return offband::channelNotifyAlerts(resolved, textMentionsSelf(text));
}

bool MyMesh::filterRecvFloodPacket(mesh::Packet* packet) {
  // REVISIT: try to determine which Region (from transport_codes[1]) that Sender is indicating for replies/responses
  //    if unknown, fallback to finding Region from transport_codes[0], the 'scope' used by Sender
  return false;
}

// #1654: repeat brings its own advert limiting with it. Without this a relaying
// companion carries a periodic advert to the protocol ceiling where a repeater stops it
// at 8 hops -- the one flood limiter that actually fires in a default build of either
// role. See helpers/ClientRepeatPolicy.h for why adverts and only adverts.
bool MyMesh::allowPacketForward(const mesh::Packet* packet) {
  if (!_prefs.isRepeatEn()) return false;
  if (client_repeat::advertHopCapReached(packet->isRouteFlood(),
                                         packet->getPayloadType() == PAYLOAD_TYPE_ADVERT,
                                         packet->getPathHashCount())) {
    return false;
  }
  return true;
}

void MyMesh::sendFloodScoped(const TransportKey& scope, mesh::Packet* pkt, uint32_t delay_millis) {
  if (scope.isNull()) {
    sendFlood(pkt, delay_millis, _prefs.path_hash_mode + 1);
  } else {
    uint16_t codes[2];
    codes[0] = scope.calcTransportCode(pkt);
    codes[1] = 0;  // REVISIT: set to 'home' Region, for sender/return region?
    sendFlood(pkt, codes, delay_millis, _prefs.path_hash_mode + 1);
  }
}

void MyMesh::sendFloodScoped(const ContactInfo& recipient, mesh::Packet* pkt, uint32_t delay_millis) {
  // TODO: dynamic send_scope, depending on recipient and current 'home' Region
  if (send_unscoped) {
    sendFlood(pkt, delay_millis, _prefs.path_hash_mode + 1);  // app has explicitly requested un-scoped
  } else {
    TransportKey default_scope;
    memcpy(&default_scope.key, _prefs.default_scope_key, sizeof(default_scope.key));

    auto scope = send_scope.isNull() ? &default_scope : &send_scope;
    sendFloodScoped(*scope, pkt, delay_millis);
  }
}
void MyMesh::sendFloodScoped(const mesh::GroupChannel& channel, mesh::Packet* pkt, uint32_t delay_millis) {
  // TODO: have per-channel send_scope
  if (send_unscoped) {
    sendFlood(pkt, delay_millis, _prefs.path_hash_mode + 1);  // app has explicitly requested un-scoped
  } else {
    TransportKey default_scope;
    memcpy(&default_scope.key, _prefs.default_scope_key, sizeof(default_scope.key));

    auto scope = send_scope.isNull() ? &default_scope : &send_scope;
    sendFloodScoped(*scope, pkt, delay_millis);
  }
}

void MyMesh::onMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                           const char *text) {
  markConnectionActive(from); // in case this is from a server, and we have a connection
  _proven.add(from.id.pub_key);   // #2331: they DMed us, so they hold our key
#ifdef OFFBAND_TUNE_TRIGGER
  // A DM can ask for the tune too. Note what that does and does not reach: this handler
  // takes a ContactInfo, so a DM requires an existing contact and therefore a prior
  // advert exchange. Among strangers the channel path below is the one that fires; this
  // one only works between nodes that have already met.
  //
  // `from.name` is this badge's stored name for the contact, which is NUL-terminated and
  // not truncated the way a channel message's stored sender is -- so the plain form of
  // the rule is correct here, where the channel path needs the wire-splitting form.
  // Epic Y (#2632): and only while this build lets the conference behavior run.
  if (_ui != NULL && _ui->conferenceOn() && offband::messageFiresTrigger(from.name, text)) {
    // `accepted`, not `sounded` -- see the channel path below for why the distinction is
    // load-bearing on this board.
    const bool accepted = _ui->playTriggerTune();
    mesh_log_line(MLOG_DEBUG, "[trig] dm from=%s accepted=%d\n", from.name,
                  accepted ? 1 : 0);
  }
#endif
  queueMessage(from, TXT_TYPE_PLAIN, pkt, sender_timestamp, NULL, 0, text);
}

void MyMesh::onCommandDataRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                               const char *text) {
  markConnectionActive(from); // in case this is from a server, and we have a connection
  queueMessage(from, TXT_TYPE_CLI_DATA, pkt, sender_timestamp, NULL, 0, text);
}

void MyMesh::onSignedMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                                 const uint8_t *sender_prefix, const char *text) {
  markConnectionActive(from);
  // from.sync_since change needs to be persisted
  dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);
  queueMessage(from, TXT_TYPE_SIGNED_PLAIN, pkt, sender_timestamp, sender_prefix, 4, text);
}

void MyMesh::onChannelMessageRecv(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint32_t timestamp,
                                  const char *text) {
  int i = 0;
  if (app_target_ver >= 3) {
    out_frame[i++] = RESP_CODE_CHANNEL_MSG_RECV_V3;
    out_frame[i++] = (int8_t)(pkt->getSNR() * 4);
    out_frame[i++] = 0; // reserved1 (byte[2]) = #429 outgoing flag; 0 for received
    out_frame[i++] = rssiToInt8(_radio->getLastRSSI()); // #464: reserved2 (byte[3]) = RX RSSI, same as the contact frame.
  } else {
    out_frame[i++] = RESP_CODE_CHANNEL_MSG_RECV;
  }

  uint8_t channel_idx = findChannelIdx(channel);
  out_frame[i++] = channel_idx;
  uint8_t path_len = out_frame[i++] = pkt->isRouteFlood() ? pkt->path_len : 0xFF;

  out_frame[i++] = TXT_TYPE_PLAIN;
  memcpy(&out_frame[i], &timestamp, 4);
  i += 4;
  int tlen = strlen(text); // TODO: UTF-8 ??
  // #1621: same as the contact-message builder above -- queued frame, so the bound
  // must hold without a connection. See ble_frame::bleSafeFrame().
  const int frame_cap = (int)ble_frame::bleSafeFrame(MAX_FRAME_SIZE);
  if (i + tlen > frame_cap) {
    tlen = frame_cap - i;
  }
  memcpy(&out_frame[i], text, tlen);
  i += tlen;
  addToOfflineQueue(out_frame, i);

  if (_serial->isConnected()) {
    uint8_t frame[1];
    frame[0] = PUSH_CODE_MSG_WAITING; // send push 'tickle'
    _serial->writeFrame(frame, 1);
  }
#ifdef OFFBAND_TUNE_TRIGGER
  // A channel message can ask every badge that hears it to sound the un-listed tune.
  //
  // The RULE is in helpers/ui/TuneTrigger.h and is host-tested there. What belongs here
  // is the SCOPE: which channel, and nothing else. Keeping the two apart is why the rule
  // can be walked by 43 native tests without a radio.
  //
  // `text` is passed WHOLE, not split. The wire form is "<name>: <body>" and
  // messageFiresTriggerOnChannelText() does its own split for a load-bearing reason: the
  // badge store caps a sender at 15 bytes, the sender's mark is 4 bytes before any
  // variation selector, and so a long name keeps its mark on the air and loses it in the
  // store. Handing the rule the stored sender would work for short names and fail
  // silently for long ones, which nothing on any screen would reveal.
  if (_ui != NULL && _ui->conferenceOn()) {   // Epic Y (#2632): the switch, where a build has one
    ChannelDetails trig_ch;
    if (getChannel(channel_idx, trig_ch) &&
        offband::channelNameMatches(trig_ch.name, OFFBAND_TUNE_TRIGGER_CHANNEL) &&
        offband::messageFiresTriggerOnChannelText(text)) {
      // `accepted`, not `sounded`. The badge's MUTE slide switch is in series with BZ1,
      // downstream of the pin, so no software can tell whether anything was audible.
      // Logging this as "sounded" cost a bench session on 2026-10-18 -- it read 1 twice
      // while the owner heard nothing, and the switch was never in the picture.
      const bool accepted = _ui->playTriggerTune();
      mesh_log_line(MLOG_DEBUG, "[trig] ch=%s accepted=%d\n", trig_ch.name,
                    accepted ? 1 : 0);
    }
  }
#endif
#if OFFBAND_SCREEN_UI
  // #1229: and the badge's inbox keeps its own copy, filed by the channel's secret.
  ChannelDetails badge_channel;
  if (getChannel(channel_idx, badge_channel)) {
    char sender[BadgeMsgStore::kSenderLen];
    const char* body = offband::splitSender(text, sender, sizeof(sender));
    const int c = _badge_store.convo(BadgeMsgStore::Channel, badge_channel.channel.secret, badge_channel.name);
    if (c >= 0) {
      badgeClockCheck();   // #1233
      _badge_store.addIncoming(c, getRTCClock()->getCurrentTime(), sender, body,
                               pkt->isRouteFlood() ? pkt->getPathHashCount() : 0xFF,
                               rssiToInt8(_radio->getLastRSSI()));
    }
  }
#endif
#ifdef OFFBAND_GUI
  // #1465: the on-device store keeps it too, filed by the channel's secret.
  {
    const int t = guiThreadForChannel(channel_idx);
    if (t >= 0) {
      char sender[offband::gui::kMsgSenderLen];
      const char* body = offband::splitSender(text, sender, sizeof(sender));
      const uint32_t seq =
          _gui_store.addIncoming(t, getRTCClock()->getCurrentTime(), sender, body, strlen(body),
                                 pkt->isRouteFlood() ? pkt->getPathHashCount() : 0xFF,
                                 (int8_t)(pkt->getSNR() * 4));
      _gui_store_flash.ringChanged(_ms->getMillis());
      // Epic Z: the channel's banner, by its mode and the same mention match the sound uses.
      if (seq && _ui) _ui->messageStored(seq, textMentionsSelf(text));
      // #2234: and the sender's whole name, for a mention from Compose.
      char whole[offband::gui::kMentionNameLen];
      offband::splitSender(text, whole, sizeof(whole));
      _gui_senders.heard(t, whole);
    }
  }
#endif
#ifdef DISPLAY_CLASS
  // #510: the notification scope decides whether this sounds -- NOT the client
  // connection state.
  //
  // This deliberately runs whether or not a client is attached. Upstream had the
  // notify() call in the `else` of the isConnected() branch, so a device with a phone
  // paired NEVER sounded; that silently made this entire feature inoperative in the
  // configuration it exists for (a pocketed tracker, phone paired, wanting to hear a
  // DM or an @[mention]). The push 'tickle' above still fires for the client; these
  // are independent concerns and are no longer nested.
  //
  // The text is available HERE but not inside notify(), which takes only an event
  // type -- so the policy decision stays in the mesh layer and the UI layer stays
  // dumb. That also avoids changing the AbstractUITask signature, which all three
  // UITask implementations (ui-orig, ui-new, ui-tiny) would otherwise have to follow.
  //
  // #1524 keeps that split. Which channel this is does go through, because a tune set on
  // one channel cannot be resolved without it -- but through notifyChannel(), whose
  // default forwards to notify(channelMessage), so UIEventType is unchanged and every UI
  // that does not care inherits exactly what it did before. The decision of WHETHER to
  // alert is still made here; only the question of what it sounds like moves.
#ifdef OFFBAND_GUI
  // #1500: GUI builds also obey the channel's own mode (All / Mentions / Off,
  // set from the conversation's bell); the global scope above stays the
  // master switch.
  // Setup › Messages & alerts: notifications and Channel messages are master
  // switches over every channel's own mode (Epic G).
  // #606: BOTH terms apply on GUI builds, for now. channelMsgShouldNotify() consults the
  // channel record, and gui.channelMode() still consults the GUI's own array -- the two
  // stores the owner's ruling collapses into one. Leaving both AND-ed until the carry-over
  // lands can only make a device QUIETER than one store alone would, never louder, so no
  // GUI user starts hearing a channel they had silenced. ChartreuseOtter retires
  // gui.channel_notify onto the channel record and drops the second term with it.
  const bool alert = _prefs.gui.notify_on && _prefs.gui.notify_channels &&
                     channelMsgShouldNotify(text, channel_idx) &&
                     offband::gui::channelAlerts(_prefs.gui.channelMode(channel_idx), textMentionsSelf(text));
#else
  const bool alert = channelMsgShouldNotify(text, channel_idx);
#endif
  if (_ui && alert) _ui->notifyChannel(channel_idx);
#endif
#ifdef DISPLAY_CLASS
  // Get the channel name from the channel index
  const char *channel_name = "Unknown";
  ChannelDetails channel_details;
  if (getChannel(channel_idx, channel_details)) {
    channel_name = channel_details.name;
  }
  if (_ui) _ui->newMsg(path_len, channel_name, text, offline_queue_len);
#endif
}

#ifdef OFFBAND_OBSERVER_BLE_COMPANION
// Plan 3 Task 10 (Strycher/LoRa#272): post a status / CLI-reply
// message onto the locked system channel slot. Same frame layout
// as onChannelMessageRecv() so the MeshCore app renders it as a
// normal incoming channel message; the source distinguishes only
// in that it never traversed LoRa (RX SNR field is 0 + path_len
// is 0xFF "direct").
//
// Frame layout (v>=3):
//   [0]  RESP_CODE_CHANNEL_MSG_RECV_V3 (17)
//   [1]  snr*4 as int8_t (0 for synthesized)
//   [2]  reserved1 -- #429 device-composed outgoing flag (bit0); 0 for received
//   [3]  reserved2 -- #456/#464 RX RSSI (int8 dBm, clamped); 0 = no data
//   [4]  channel_idx (kSystemChannelSlot)
//   [5]  path_len (0xFF = no path, direct)
//   [6]  TXT_TYPE_PLAIN
//   [7..10]  timestamp (uint32 little-endian; getRTCClock seconds)
//   [11..]   text
//
// Pre-v3 (RESP_CODE_CHANNEL_MSG_RECV = 8) drops the snr +
// reserved bytes; layout is the same minus 3 bytes.
void MyMesh::postSystemChannelText(const char* text, size_t text_len) {
  if (text == nullptr || text_len == 0) return;
  int i = 0;
  if (app_target_ver >= 3) {
    out_frame[i++] = RESP_CODE_CHANNEL_MSG_RECV_V3;
    out_frame[i++] = 0;  // snr*4 -- synthesized (no real RX)
    out_frame[i++] = 0;  // reserved1
    out_frame[i++] = 0;  // reserved2
  } else {
    out_frame[i++] = RESP_CODE_CHANNEL_MSG_RECV;
  }
  out_frame[i++] = offband::kSystemChannelSlot;
  out_frame[i++] = 0xFF;             // path_len: 0xFF = direct
  out_frame[i++] = TXT_TYPE_PLAIN;
  uint32_t ts = (uint32_t)getRTCClock()->getCurrentTime();
  memcpy(&out_frame[i], &ts, 4);
  i += 4;
  // Clamp text to leave room for the header. #1621: the bound is what a BLE link will
  // DELIVER, not the frame buffer -- this frame is queued and drained later, so the
  // live cap is unavailable (and would be the 20-byte floor while disconnected).
  // Subtracting from a size_t needs the floor: bleSafeFrame() cannot return less than
  // the header here, but writing it this way means a smaller buffer can never wrap the
  // subtraction into a huge avail, which is the underflow maxFramePayload() exists to
  // prevent.
  const size_t frame_cap = ble_frame::bleSafeFrame(MAX_FRAME_SIZE);
  size_t avail = frame_cap > (size_t)i ? frame_cap - (size_t)i : 0;
  if (text_len > avail) text_len = avail;
  memcpy(&out_frame[i], text, text_len);
  i += (int)text_len;
  addToOfflineQueue(out_frame, i);

  if (_serial != nullptr && _serial->isConnected()) {
    uint8_t frame[1] = { PUSH_CODE_MSG_WAITING };
    _serial->writeFrame(frame, 1);
  }
}
#endif

void MyMesh::onChannelDataRecv(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint16_t data_type,
                               const uint8_t *data, size_t data_len) {
  if (data_len > MAX_CHANNEL_DATA_LENGTH) {
    MESH_DEBUG_PRINTLN("onChannelDataRecv: dropping payload_len=%d exceeds frame limit=%d",
                       (uint32_t)data_len, (uint32_t)MAX_CHANNEL_DATA_LENGTH);
    return;
  }

  int i = 0;
  out_frame[i++] = RESP_CODE_CHANNEL_DATA_RECV;
  out_frame[i++] = (int8_t)(pkt->getSNR() * 4);
  out_frame[i++] = 0; // reserved1 (byte[2]) = #429 outgoing flag; 0 for received
  out_frame[i++] = rssiToInt8(_radio->getLastRSSI()); // #464: reserved2 (byte[3]) = RX RSSI, same as the msg-recv frames.

  uint8_t channel_idx = findChannelIdx(channel);
  out_frame[i++] = channel_idx;
  out_frame[i++] = pkt->isRouteFlood() ? pkt->path_len : 0xFF;
  out_frame[i++] = (uint8_t)(data_type & 0xFF);
  out_frame[i++] = (uint8_t)(data_type >> 8);
  out_frame[i++] = (uint8_t)data_len;

  int copy_len = (int)data_len;
  if (copy_len > 0) {
    memcpy(&out_frame[i], data, copy_len);
    i += copy_len;
  }
  addToOfflineQueue(out_frame, i);

  if (_serial->isConnected()) {
    uint8_t frame[1];
    frame[0] = PUSH_CODE_MSG_WAITING; // send push 'tickle'
    _serial->writeFrame(frame, 1);
  }
}

uint8_t MyMesh::onContactRequest(const ContactInfo &contact, uint32_t sender_timestamp, const uint8_t *data,
                                 uint8_t len, uint8_t *reply) {
  if (data[0] == REQ_TYPE_GET_TELEMETRY_DATA) {
    uint8_t permissions = 0;
    uint8_t cp = contact.flags >> 1; // LSB used as 'favourite' bit (so only use upper bits)

    if (_prefs.telemetry_mode_base == TELEM_MODE_ALLOW_ALL) {
      permissions = TELEM_PERM_BASE;
    } else if (_prefs.telemetry_mode_base == TELEM_MODE_ALLOW_FLAGS) {
      permissions = cp & TELEM_PERM_BASE;
    }

    if (_prefs.telemetry_mode_loc == TELEM_MODE_ALLOW_ALL) {
      permissions |= TELEM_PERM_LOCATION;
    } else if (_prefs.telemetry_mode_loc == TELEM_MODE_ALLOW_FLAGS) {
      permissions |= cp & TELEM_PERM_LOCATION;
    }

    if (_prefs.telemetry_mode_env == TELEM_MODE_ALLOW_ALL) {
      permissions |= TELEM_PERM_ENVIRONMENT;
    } else if (_prefs.telemetry_mode_env == TELEM_MODE_ALLOW_FLAGS) {
      permissions |= cp & TELEM_PERM_ENVIRONMENT;
    }

    uint8_t perm_mask = ~(data[1]);    // NEW: first reserved byte (of 4), is now inverse mask to apply to permissions
    permissions &= perm_mask;

    if (permissions & TELEM_PERM_BASE) { // only respond if base permission bit is set
      telemetry.reset();
      telemetry.addVoltage(TELEM_CHANNEL_SELF, (float)board.getBattMilliVolts() / 1000.0f);
      // query other sensors -- target specific
      sensors.querySensors(permissions, telemetry);

      float temperature = board.getMCUTemperature();
      if(!isnan(temperature)) { // Supported boards with built-in temperature sensor. ESP32-C3 may return NAN
        telemetry.addTemperature(TELEM_CHANNEL_SELF, temperature); // Built-in MCU Temperature
      }

      memcpy(reply, &sender_timestamp,
             4); // reflect sender_timestamp back in response packet (kind of like a 'tag')

      uint8_t tlen = telemetry.getSize();
      memcpy(&reply[4], telemetry.getBuffer(), tlen);
      return 4 + tlen;
    }
  }
  return 0; // unknown
}

void MyMesh::onContactResponse(const ContactInfo &contact, const uint8_t *data, uint8_t len) {
  // #2483 E3: a DMR1 first, before any login, status or other response matching (K8). It
  // must never reach the client as anything else.
  if (handleDmr1(contact, data, len)) return;
#if defined(OFFBAND_OBSERVER) && MAX_NEIGHBOURS
  if (onRegionsReply(contact, data, len)) return;   // #1398: our scope query, by key + tag
#endif
  uint32_t tag;
  memcpy(&tag, data, 4);

  if (pending_login && memcmp(&pending_login, contact.id.pub_key, 4) == 0) { // check for login response
    // yes, is response to pending sendLogin()
    pending_login = 0;

    int i = 0;
    if (memcmp(&data[4], "OK", 2) == 0) { // legacy Repeater login OK response
      out_frame[i++] = PUSH_CODE_LOGIN_SUCCESS;
      out_frame[i++] = 0; // legacy: is_admin = false
      memcpy(&out_frame[i], contact.id.pub_key, 6);
      i += 6;                                     // pub_key_prefix
    } else if (data[4] == RESP_SERVER_LOGIN_OK) { // new login response
      uint16_t keep_alive_secs = ((uint16_t)data[5]) * 16;
      if (keep_alive_secs > 0) {
        startConnection(contact, keep_alive_secs);
      }
      out_frame[i++] = PUSH_CODE_LOGIN_SUCCESS;
      out_frame[i++] = data[6]; // permissions (eg. is_admin)
      memcpy(&out_frame[i], contact.id.pub_key, 6);
      i += 6; // pub_key_prefix
      memcpy(&out_frame[i], &tag, 4);
      i += 4; // NEW: include server timestamp
      out_frame[i++] = data[7]; // NEW (v7): ACL permissions
      out_frame[i++] = data[12]; // FIRMWARE_VER_LEVEL
    } else {
      out_frame[i++] = PUSH_CODE_LOGIN_FAIL;
      out_frame[i++] = 0; // reserved
      memcpy(&out_frame[i], contact.id.pub_key, 6);
      i += 6; // pub_key_prefix
    }
    _serial->writeFrame(out_frame, i);
    postGuiReply(GUI_REPLY_LOGIN, contact.id.pub_key, tag, out_frame[0] == PUSH_CODE_LOGIN_SUCCESS,
                 &out_frame[2], i - 2);
  } else if (len > 4 && // check for status response
             pending_status &&
             memcmp(&pending_status, contact.id.pub_key, 4) == 0 // legacy matching scheme
                                                                 // FUTURE: tag == pending_status
  ) {
    pending_status = 0;

    int i = 0;
    out_frame[i++] = PUSH_CODE_STATUS_RESPONSE;
    out_frame[i++] = 0; // reserved
    memcpy(&out_frame[i], contact.id.pub_key, 6);
    i += 6; // pub_key_prefix
    memcpy(&out_frame[i], &data[4], len - 4);
    i += (len - 4);
    _serial->writeFrame(out_frame, i);
    postGuiReply(GUI_REPLY_STATUS, contact.id.pub_key, tag, true, &out_frame[2], i - 2);
  } else if (len > 4 && tag == pending_telemetry) {  // check for matching response tag
    pending_telemetry = 0;

    int i = 0;
    out_frame[i++] = PUSH_CODE_TELEMETRY_RESPONSE;
    out_frame[i++] = 0; // reserved
    memcpy(&out_frame[i], contact.id.pub_key, 6);
    i += 6; // pub_key_prefix
    memcpy(&out_frame[i], &data[4], len - 4);
    i += (len - 4);
    _serial->writeFrame(out_frame, i);
  } else if (len > 4 && tag == pending_req) {  // check for matching response tag
    pending_req = 0;

    int i = 0;
    out_frame[i++] = PUSH_CODE_BINARY_RESPONSE;
    out_frame[i++] = 0; // reserved
    memcpy(&out_frame[i], &tag, 4);   // app needs to match this to RESP_CODE_SENT.tag
    i += 4;
    memcpy(&out_frame[i], &data[4], len - 4);
    i += (len - 4);
    _serial->writeFrame(out_frame, i);
  }
}

bool MyMesh::onContactPathRecv(ContactInfo& contact, uint8_t* in_path, uint8_t in_path_len, uint8_t* out_path, uint8_t out_path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) {
  if (extra_type == PAYLOAD_TYPE_RESPONSE && extra_len > 4) {
    uint32_t tag;
    memcpy(&tag, extra, 4);

    if (tag == pending_discovery) {  // check for matching response tag)
      pending_discovery = 0;

      if (!mesh::Packet::isValidPathLen(in_path_len) || !mesh::Packet::isValidPathLen(out_path_len)) {
        MESH_DEBUG_PRINTLN("onContactPathRecv, invalid path sizes: %d, %d", in_path_len, out_path_len);
      } else {
        int i = 0;
        out_frame[i++] = PUSH_CODE_PATH_DISCOVERY_RESPONSE;
        out_frame[i++] = 0; // reserved
        memcpy(&out_frame[i], contact.id.pub_key, 6);
        i += 6; // pub_key_prefix
        out_frame[i++] = out_path_len;
        i += mesh::Packet::writePath(&out_frame[i], out_path, out_path_len);
        out_frame[i++] = in_path_len;
        i += mesh::Packet::writePath(&out_frame[i], in_path, in_path_len);
        // NOTE: telemetry data in 'extra' is discarded at present

        _serial->writeFrame(out_frame, i);
        postGuiReply(GUI_REPLY_PATH, contact.id.pub_key, tag, true, &out_frame[2], i - 2);
      }
      return false;  // DON'T send reciprocal path!
    }
  }
  // #2331: a held or revoked receipt for an introduction rides in an ACK extra. Consume it
  // here, where extra_len is known, and let the base update the path without treating it
  // as delivery. A receipt is NOT proof they hold our key: they answered from the key the
  // introduction carried, and haven't added us yet, so a plain DM still wouldn't decrypt.
  // #2483 E2: a receipt only comes as a path return for a DM that arrived by flood, so the
  // path it carries is real; one that arrived direct is answered with a bare ACK instead.
  if (extra_type == PAYLOAD_TYPE_ACK && extra != NULL && extra_len >= 4 &&
      handleIntroReceipt(ackValueOf(extra), extra_len >= 5 ? extra[4] : 0)) {
    BaseChatMesh::onContactPathRecv(contact, in_path, in_path_len, out_path, out_path_len, 0, NULL, 0);
    return false;   // no reciprocal path: they hold no contact for us yet, and would drop it
  }
  // #2331: a path return carrying no ACK comes from a node that holds us as a contact. One
  // carrying an ACK proves that only if the ACK is ours, and processAck() adds it then. An
  // unmatched one may be a late held or revoked receipt, which proves nothing.
  if (extra_type != PAYLOAD_TYPE_ACK) _proven.add(contact.id.pub_key);
  // let base class handle received path and data
  return BaseChatMesh::onContactPathRecv(contact, in_path, in_path_len, out_path, out_path_len, extra_type, extra, extra_len);
}

void MyMesh::onControlDataRecv(mesh::Packet *packet) {
#if defined(OFFBAND_OBSERVER) && MAX_NEIGHBOURS
  if (onNodeDiscoverResponse(packet)) return;   // #1398: an answer to our discover.neighbors
#endif
  if (packet->payload_len + 4 > sizeof(out_frame)) {
    MESH_DEBUG_PRINTLN("onControlDataRecv(), payload_len too long: %d", packet->payload_len);
    return;
  }
  int i = 0;
  out_frame[i++] = PUSH_CODE_CONTROL_DATA;
  out_frame[i++] = (int8_t)(_radio->getLastSNR() * 4);
  out_frame[i++] = (int8_t)(_radio->getLastRSSI());
  out_frame[i++] = packet->path_len;
  memcpy(&out_frame[i], packet->payload, packet->payload_len);
  i += packet->payload_len;

  if (_serial->isConnected()) {
    _serial->writeFrame(out_frame, i);
  } else {
    MESH_DEBUG_PRINTLN("onControlDataRecv(), data received while app offline");
  }
}

void MyMesh::onRawDataRecv(mesh::Packet *packet) {
  if (packet->payload_len + 4 > sizeof(out_frame)) {
    MESH_DEBUG_PRINTLN("onRawDataRecv(), payload_len too long: %d", packet->payload_len);
    return;
  }
  int i = 0;
  out_frame[i++] = PUSH_CODE_RAW_DATA;
  out_frame[i++] = (int8_t)(_radio->getLastSNR() * 4);
  out_frame[i++] = (int8_t)(_radio->getLastRSSI());
  out_frame[i++] = 0xFF; // reserved (possibly path_len in future)
  memcpy(&out_frame[i], packet->payload, packet->payload_len);
  i += packet->payload_len;

  if (_serial->isConnected()) {
    _serial->writeFrame(out_frame, i);
  } else {
    MESH_DEBUG_PRINTLN("onRawDataRecv(), data received while app offline");
  }
}

void MyMesh::onTraceRecv(mesh::Packet *packet, uint32_t tag, uint32_t auth_code, uint8_t flags,
                         const uint8_t *path_snrs, const uint8_t *path_hashes, uint8_t path_len) {
  uint8_t path_sz = flags & 0x03;  // NEW v1.11+
  if (12 + path_len + (path_len >> path_sz) + 1 > sizeof(out_frame)) {
    MESH_DEBUG_PRINTLN("onTraceRecv(), path_len is too long: %d", (uint32_t)path_len);
    return;
  }
  int i = 0;
  out_frame[i++] = PUSH_CODE_TRACE_DATA;
  out_frame[i++] = 0; // reserved
  out_frame[i++] = path_len;
  out_frame[i++] = flags;
  memcpy(&out_frame[i], &tag, 4);
  i += 4;
  memcpy(&out_frame[i], &auth_code, 4);
  i += 4;
  memcpy(&out_frame[i], path_hashes, path_len);
  i += path_len;

  memcpy(&out_frame[i], path_snrs, path_len >> path_sz);
  i += path_len >> path_sz;
  out_frame[i++] = (int8_t)(packet->getSNR() * 4); // extra/final SNR (to this node)

  postGuiReply(GUI_REPLY_TRACE, nullptr, tag, true, &out_frame[2], i - 2);
  if (_serial->isConnected()) {
    _serial->writeFrame(out_frame, i);
  } else {
    MESH_DEBUG_PRINTLN("onTraceRecv(), data received while app offline");
  }
}

uint32_t MyMesh::calcFloodTimeoutMillisFor(uint32_t pkt_airtime_millis) const {
  return SEND_TIMEOUT_BASE_MILLIS + (FLOOD_SEND_TIMEOUT_FACTOR * pkt_airtime_millis);
}
uint32_t MyMesh::calcDirectTimeoutMillisFor(uint32_t pkt_airtime_millis, uint8_t path_len) const {
  uint8_t path_hash_count = path_len & 63;
  return SEND_TIMEOUT_BASE_MILLIS +
         ((pkt_airtime_millis * DIRECT_SEND_PERHOP_FACTOR + DIRECT_SEND_PERHOP_EXTRA_MILLIS) *
          (path_hash_count + 1));
}

void MyMesh::onSendTimeout() {}

#if OFFBAND_SCREEN_UI
// #1227: a channel message typed on the badge. The same call and bookkeeping as the
// phone path (CMD_SEND_CHANNEL_TXT_MSG); channels have no delivery receipt.
bool MyMesh::uiSendChannel(int channel_idx, const char* text) {
  if (text == NULL || text[0] == 0) return false;
  // sendGroupMessage sends "<name>: <text>" and silently cuts it at MAX_TEXT_LEN. Refuse
  // text that won't fit rather than send it truncated; the compose screen stops typing
  // at the same limit.
  if (strlen(_prefs.node_name) + 2 + strlen(text) > MAX_TEXT_LEN) return false;
  ChannelDetails channel;
  if (!getChannel(channel_idx, channel)) return false;
  badgeClockCheck();   // #1233: the GPS may have set the clock since the last loop
  const uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
  uint8_t sent_hash[MAX_HASH_SIZE];
  if (!sendGroupMessage(timestamp, channel.channel, _prefs.node_name, text, strlen(text), sent_hash)) {
    return false;
  }
  recordSentPktHash(timestamp, (uint8_t)channel_idx, sent_hash);
  // #1229: into the channel's thread. A channel send has no receipt; #1232 watches for
  // a repeater passing it on instead, which ticks it.
  const int c = _badge_store.convo(BadgeMsgStore::Channel, channel.channel.secret, channel.name);
  if (c >= 0) {
    const uint32_t seq = _badge_store.addOutgoing(c, timestamp, text, 0, offband::BadgeSend::Sending);
    _badge_repeats.watch(sent_hash, seq, _ms->getMillis());
  }
  return true;
}

// #1227: a DM typed on the badge. Returns a handle for uiSendStatus(), or 0 when the text
// is empty or kBadgeDmSlots DMs are still waiting. A first attempt the mesh can't send
// still returns a handle, which reports Failed.
uint16_t MyMesh::uiSendDirect(const ContactInfo& contact, const char* text) {
  if (text == NULL || text[0] == 0) return 0;
  badgeClockCheck();   // #1233: the GPS may have set the clock since the last loop
  const uint32_t timestamp = getRTCClock()->getCurrentTimeUnique();
  const uint16_t handle = _badge_dms.begin(contact.id.pub_key, timestamp, text);
  if (handle == 0) return 0;
  uint32_t expected_ack = 0, est_timeout = 0;
  if (sendDm(contact, timestamp, 0, text, expected_ack, est_timeout) == MSG_SEND_FAILED) {
    _badge_dms.sendFailed(handle);
  } else {
    _badge_dms.sent(handle, expected_ack, _ms->getMillis(), est_timeout);
  }
  // #1229: into the contact's thread, still sending or already failed.
  const int c = _badge_store.convo(BadgeMsgStore::Contact, contact.id.pub_key, contact.name);
  if (c >= 0) _badge_store.addOutgoing(c, timestamp, text, handle, _badge_dms.status(handle));
  return handle;
}

MyMesh::UiSend MyMesh::uiSendTo(int convo, const char* text) {
  const auto* v = _badge_store.convoAt(convo);
  if (v == NULL) return UiSend::Gone;
  if (v->kind == BadgeMsgStore::Channel) {
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
      ChannelDetails ch;
      if (getChannel(i, ch) && memcmp(ch.channel.secret, v->key, PUB_KEY_SIZE) == 0) {
        return uiSendChannel(i, text) ? UiSend::Sent : UiSend::NotSent;
      }
    }
    return UiSend::Gone;
  }
  ContactInfo* contact = lookupContactByPubKey(v->key, PUB_KEY_SIZE);
  if (contact == NULL) return UiSend::Gone;
  return uiSendDirect(*contact, text) != 0 ? UiSend::Sent : UiSend::Busy;
}

bool MyMesh::uiAdvert(bool flood) {
  if (!flood) return advert();
  mesh::Packet* pkt = (_prefs.advert_loc_policy == ADVERT_LOC_NONE)
                          ? createSelfAdvert(_prefs.node_name)
                          : createSelfAdvert(_prefs.node_name, sensors.node_lat, sensors.node_lon);
  if (pkt == NULL) return false;
  TransportKey default_scope;   // as CMD_SEND_SELF_ADVERT floods it
  memcpy(&default_scope.key, _prefs.default_scope_key, sizeof(default_scope.key));
  sendFloodScoped(default_scope, pkt, 0);
  return true;
}

bool MyMesh::uiResend(uint32_t seq) {
  const auto* m = _badge_store.msg(seq);
  if (m == NULL || !m->outgoing || m->status != offband::BadgeSend::Failed) return false;
  // Copied first: the send can evict the old message to make room for the new one.
  char text[MAX_TEXT_LEN + 1];
  memcpy(text, m->text, sizeof(text));
  const int convo = m->convo;
  if (uiSendTo(convo, text) != UiSend::Sent) return false;
  _badge_store.remove(seq);
  return true;
}

// #1227: the next attempt for any badge DM whose ACK didn't come in time. Each pass
// sends an attempt or fails the DM, so at most kBadgeDmSlots handles come back.
// #1233: the phone, the GPS or the CLI can set the clock under the badge's stored
// messages, and under the contacts and advert-table entries its Contacts and Nearby
// screens age. A jump the elapsed time doesn't account for moves this run's stamps by
// the same amount, so a message or a contact from a minute ago doesn't read as 19
// hours old once the phone corrects a clock that started from a stale contact time.
// Runs every loop and before each message is stored, so none gets stamped on the far
// side of an unapplied jump.
void MyMesh::badgeClockCheck() {
  const offband::ClockJump::Jump j = _badge_clock.check(getRTCClock()->getCurrentTime(), (uint32_t)_ms->getMillis());
  if (j.by == 0) return;
  _badge_store.shiftTimes(j.by);   // it only holds this run's messages
  // Saved contacts are older than this run's window only when the clock started from
  // them, which MeshCore does when their newest time is plausible. Started from its
  // fallback instead (May 2024), saved times from an earlier such run could fall inside
  // the window, so the contacts stay as they are.
  if (offband::plausibleEpoch(j.from)) shiftContactTimes(j.from, j.to, j.by);
  for (AdvertPath& a : advert_paths) {   // RAM only: every entry is this run's
    if (j.covers(a.recv_timestamp)) a.recv_timestamp = offband::ClockJump::moved(a.recv_timestamp, j.by);
  }
}

bool MyMesh::badgeClockTrusted() const {
  return _badge_clock_set_by_phone || sensors.getGpsClockSyncTime() != 0;
}

void MyMesh::badgeSendTick() {
  badgeClockCheck();   // #1233: before anything reads the stored times
  // #1229: a DM the tracker has finished with shows its outcome in the thread.
  _badge_store.refreshSending([this](uint16_t h) { return _badge_dms.status(h); });
  // #1232: a channel send stops waiting for a repeat after 30 s.
  _badge_store.expireChannelSends(getRTCClock()->getCurrentTime(), kBadgeRepeatWaitSecs);
  for (int i = 0; i < kBadgeDmSlots; i++) {
    const uint16_t handle = _badge_dms.due(_ms->getMillis());
    if (handle == 0) return;
    const auto* dm = _badge_dms.find(handle);
    ContactInfo* contact = (dm != NULL) ? lookupContactByPubKey(dm->key, sizeof(dm->key)) : NULL;
    uint32_t expected_ack = 0, est_timeout = 0;
    if (contact == NULL ||
        sendDm(*contact, dm->timestamp, dm->attempts, dm->text, expected_ack, est_timeout) == MSG_SEND_FAILED) {
      _badge_dms.sendFailed(handle);
    } else {
      _badge_dms.sent(handle, expected_ack, _ms->getMillis(), est_timeout);
    }
  }
}
#endif

MyMesh::MyMesh(mesh::Radio &radio, mesh::RNG &rng, mesh::RTCClock &rtc, SimpleMeshTables &tables, DataStore& store, AbstractUITask* ui)
    : BaseChatMesh(radio, *new ArduinoMillis(), rng, rtc, *new StaticPoolPacketManager(COMPANION_PACKET_POOL_SIZE), tables),
      _serial(NULL), telemetry(MAX_PACKET_PAYLOAD - 4), _store(&store), _ui(ui), _iter(0) {
  _iter_started = false;
  _cli_rescue = false;
  // #611: clear the packet-hash ring here rather than relying on the_mesh having
  // static storage duration (which zero-initializes it today). That guarantee is
  // non-local -- it silently disappears if this object is ever heap-allocated -- and
  // a garbage `used` flag would make lookupSentPktHash() return a bogus hash, which
  // the client would then correlate against CoreScope. Matches this constructor's
  // body-init convention.
  for (uint8_t s = 0; s < offband::OFFBAND_PKTHASH_RING_SLOTS; s++) {
    _pkthash_ring[s].used = false;
  }
  _pkthash_next = 0;
#ifdef OFFBAND_OBSERVER
  // Strycher/LoRa#325: init the USB-serial observer-CLI accumulator here
  // (matching this constructor's body-init convention) so _obs_cli_len is
  // guaranteed zero before the first checkObserverSerialCli() call.
  _obs_cli_len = 0;
  _obs_cli_redact = false;
  _obs_cli_buf[0] = 0;
  _ob_stream = OB_STREAM_NONE;   // F8 (#169): no config-response stream in flight
#if MAX_NEIGHBOURS
#ifdef BOARD_HAS_PSRAM
  _scope_run = NULL;                 // #1398: PSRAM, allocated on the first discover.scopes
#else
  _scope_run = &_scope_run_static;   // #1398: static on boards without PSRAM
#endif
  _scope_added = false;
  _discover_tag = 0;                 // #1398: no discover.neighbors pending
  _discover_until = 0;
#endif
#endif
  _blk_listing = false;   // #241: no block-LIST stream in flight
  _caplog_streaming = false;  // #396: no caplog download in flight
  _caplog_off = 0;
  _caplog_resume = false;
  _caplog_last_progress = 0;  // #718: stall clock
  offline_queue_len = 0;
  app_target_ver = 0;
  clearPendingReqs();
  next_ack_idx = 0;
  sign_data = NULL;
  dirty_contacts_expiry = 0;
  memset(advert_paths, 0, sizeof(advert_paths));
  memset(send_scope.key, 0, sizeof(send_scope.key));
  send_unscoped = false;

  // defaults
  _prefs.airtime_factor = 1.0;
  strcpy(_prefs.node_name, "NONAME");
  _prefs.freq = LORA_FREQ;
  _prefs.sf = LORA_SF;
  _prefs.bw = LORA_BW;
  _prefs.cr = LORA_CR;
  _prefs.tx_power_dbm = LORA_TX_POWER;
  _prefs.gps_enabled = DEFAULT_GPS_ENABLED;   // off unless the board says otherwise (#1236)  // gps-writer: default before the load
  _prefs.gps_interval = 0;      // No automatic GPS updates by default
  //_prefs.rx_delay_base = 10.0f;  enable once new algo fixed
  _prefs.setRepeatEn(false);
#if defined(USE_SX1262) || defined(USE_SX1268)
#ifdef SX126X_RX_BOOSTED_GAIN
  _prefs.rx_boosted_gain = SX126X_RX_BOOSTED_GAIN;
#else
  _prefs.rx_boosted_gain = 1; // enabled by default
#endif
#endif

  // #298: external FEM LNA enabled by default, matching the repeater default. Set here
  // (before loadPrefs) so a prefs file written before the field existed short-reads to
  // EOF and leaves this default in place. No-op on boards without a controllable FEM.
  _prefs.radio_fem_rxgain = 1;
  _prefs.ui_led_enabled = 1;    // #542 B1 default: LED on (set before loadPrefs)
  _prefs.ui_display_mode = 0;   // #542 B1 default: display auto

  // #510/#606: notification scope. Default SELF -- DMs and @[mentions] sound, other
  // channel traffic does not.
  //
  // This was ALL, chosen so an upgrade could not change what a device did. The owner
  // has ruled the other way (2026-11-03): upstream's "All" means a radio beeping for
  // nearly every notification, and a device in a pocket or on a badge is the wrong place
  // for that default.
  //
  // WHICH DEVICES THIS ACTUALLY REACHES, stated precisely, because an earlier version of
  // this comment got it wrong and the wrong version is the kind that gets believed:
  //
  //   * a fresh or wiped device, and any record written before the key existed  -> SELF
  //   * a device whose saved prefs already carry the key                        -> unchanged
  //
  // notify_scope is a SAVED KEY -- `def("notify", notify_scope)` in NodePrefs.h -- and
  // since the 1.17.0 base prefs are keyed JSON, not offsets in a binary record. So
  // loadPrefs puts the saved value back over this default whenever the key is present,
  // and setting it before loadPrefs buys only the pre-key case (where the key is absent
  // from the JSON, or the legacy binary record short-reads to EOF before offset 143).
  //
  // The earlier comment reasoned purely from that short-read and concluded the change
  // "DOES reach existing devices on upgrade". It does not. Any device flashed since #510
  // that has saved its prefs keeps the ALL it has -- which includes every bench unit
  // here. Rewriting a saved ALL to SELF would be a migration, and whether to do one is
  // the owner's call, not a side effect of a default.
  //
  // SELF is not a mute either way: nothing a device could do becomes unreachable, and the
  // triple press still walks ALL -> SELF -> NONE.
  _prefs.notify_scope = NOTIFY_SCOPE_SELF;

  // #509: button-matrix defaults preserve today's hardcoded behaviour exactly.
  // Single press stays UNASSIGNED (owner: opt-in only, never defaulted on).
  _prefs.button_actions[OFFBAND_UI_SEQ_SINGLE] = OFFBAND_UI_ACTION_NONE;
  _prefs.button_actions[OFFBAND_UI_SEQ_DOUBLE] = OFFBAND_UI_ACTION_ADVERT;
  _prefs.button_actions[OFFBAND_UI_SEQ_TRIPLE] = OFFBAND_UI_ACTION_CYCLE_SCOPE;
  _prefs.button_actions[OFFBAND_UI_SEQ_QUAD]   = OFFBAND_UI_ACTION_GPS_TOGGLE;

  // #428: caplog persistence. Default OFF, DEBUG level. Set BEFORE loadPrefs so a prefs
  // file written before these fields existed short-reads to EOF and leaves caplog OFF
  // (a pre-#428 device must never spuriously auto-capture after an upgrade).
  _prefs.caplog_enabled = 0;
#ifdef CAPLOG_ON_BOOT
  // Bench-diagnostic builds only (-DCAPLOG_ON_BOOT): start capture at boot so the
  // mention/notify logging is live with no client action required. NEVER set this on
  // a shipping env -- #428's default-OFF rule stands for released firmware.
  _prefs.caplog_enabled = 1;
#endif
  _prefs.caplog_level = MLOG_DEBUG;
}

void MyMesh::begin(bool has_display) {
  // #2068: retained, because the indicator capability has to be decided from it. The
  // argument was used once, for the BLE PIN, and thrown away; the capability decision
  // then reached for `#ifdef DISPLAY_CLASS` instead and advertised a screen that 15
  // variants do not have.
  _has_display = has_display;
  BaseChatMesh::begin();
  offline_queue.begin("offline_queue");   // #2862: before anything can queue a message
#ifdef OFFBAND_GUI
  // Before contacts load, so an overwrite during the load can forget its entry.
  // ~7 KB at 350 contacts; large allocations go to PSRAM where there is one.
  if (!_gui_metrics.contacts.begin(MAX_CONTACTS)) {
    MESH_DEBUG_PRINTLN("GUI contact stats: allocation failed, per-contact signal and unread off");
  }
#endif

  if (!_store->loadMainIdentity(self_id)) {
    self_id = radio_new_identity(); // create new random identity
    int count = 0;
    while (count < 10 && (self_id.pub_key[0] == 0x00 || self_id.pub_key[0] == 0xFF)) { // reserved id hashes
      self_id = radio_new_identity();
      count++;
    }
    _store->saveMainIdentity(self_id);
  }

// if name is provided as a build flag, use that as default node name instead
#ifdef ADVERT_NAME
  strcpy(_prefs.node_name, ADVERT_NAME);
#else
  bool named_from_mac = false;
  #ifdef OFFBAND_NAME_FROM_BLE_MAC
    // #1598: prefix + the last few hex characters of the BLE MAC, same 8-character width
    // as the pubkey default below. Read from FICR because the SoftDevice is not up yet at
    // this point in setup -- see helpers/nrf52/BleMacAddress.h for why the low bytes of
    // the FICR address and the advertised one are the same bytes.
    //
    // If the MAC reads back as all zeros or all ones the accessor failed, and every badge
    // would get the SAME name. The pubkey default below is at least unique, so fall
    // through to it rather than ship a room full of identical names.
    uint8_t ble_mac[offband::kBleMacBytes];
    named_from_mac = offband::bleMacFromFicr(ble_mac) && offband::formatNodeNameFromMac(
        _prefs.node_name, sizeof(_prefs.node_name), ble_mac, sizeof(ble_mac),
        OFFBAND_NAME_FROM_BLE_MAC, OFFBAND_NAME_FROM_BLE_MAC_CHARS);
  #endif
  if (!named_from_mac) {
    // use hex of first 4 bytes of identity public key as default node name
    char pub_key_hex[10];
    mesh::Utils::toHex(pub_key_hex, self_id.pub_key, 4);
    strcpy(_prefs.node_name, pub_key_hex);
  }
#endif

  // if build provides default-scope, init with that
#ifdef DEFAULT_FLOOD_SCOPE_NAME
  strcpy(_prefs.default_scope_name, DEFAULT_FLOOD_SCOPE_NAME);
  {
    TransportKeyStore temp;
    TransportKey key;
    temp.getAutoKeyFor(0, "#" DEFAULT_FLOOD_SCOPE_NAME, key);
    memcpy(_prefs.default_scope_key, key.key, sizeof(key.key));
  }
#endif

  // load persisted prefs
  _store->loadPrefs(_prefs);
  offband::nameForUnreadableStorage(_prefs.node_name, sizeof(_prefs.node_name), self_id.pub_key);   // #2949
#ifdef OFFBAND_GUI
  _prefs.gui.sanitize();   // #1457: a hand-edited or corrupt file must not reach the GUI as-is
#endif
  sensors.node_lat = _prefs.node_lat;
  sensors.node_lon = _prefs.node_lon;

  // sanitise bad pref values
  _prefs.rx_delay_base = constrain(_prefs.rx_delay_base, 0, 20.0f);
  _prefs.airtime_factor = constrain(_prefs.airtime_factor, 0, 9.0f);
  _prefs.freq = constrain(_prefs.freq, 150.0f, 2500.0f);
  _prefs.bw = constrain(_prefs.bw, 7.8f, 500.0f);
  _prefs.sf = constrain(_prefs.sf, 5, 12);
  _prefs.cr = constrain(_prefs.cr, 5, 8);
  _prefs.tx_power_dbm = constrain(_prefs.tx_power_dbm, -9, MAX_LORA_TX_POWER);
  _prefs.gps_enabled = constrain(_prefs.gps_enabled, 0, 1);  // Ensure boolean 0 or 1  // gps-writer: boot clamp of the loaded value
  _prefs.gps_interval = constrain(_prefs.gps_interval, 0, 86400);  // Max 24 hours
#if ENV_INCLUDE_GPS == 1
  // #2430: what was loaded is the user's selection until they select another.
  recordGpsSelection("the saved settings at boot");
#endif

  // #1655: a persisted repeat flag must not outlive the frequency it was granted on.
  // The frequency is checked when repeat is SET and never when a packet is forwarded, so
  // without this a node keeps relaying across a firmware update that narrowed the allowed
  // list. Deliberately after the freq constrain above, so the value tested is bounded.
  // The clear is PERSISTED: leaving it set on flash would re-enable relaying silently the
  // next time the list widened, which is the same stale-grant problem one update later.
  if (client_repeat::shouldClearStaleRepeat(_prefs.isRepeatEn(), _prefs.freq)) {
    _prefs.setRepeatEn(false);
    mesh_log_line(MLOG_BOOT, "[repeat] disabled: %u kHz is not an allowed repeat frequency\n",
                  (unsigned)client_repeat::freqMhzToKhz(_prefs.freq));
    if (!savePrefs()) {
      mesh_log_line(MLOG_ERROR, "[repeat] could not persist the disable; it is off for this boot only\n");
    }
  }

  // #428: restore caplog capture across reboot. Done here -- right after loadPrefs and
  // as early as the persisted flag is knowable -- so the sink is live before the mesh /
  // radio / interface boot diagnostics that follow, and they land in the capture ring.
  // The ring itself is a static global (always allocated); only the enabled flag needs
  // restoring. The pre-reboot ring is gone (plain-RAM non-retained); this captures the
  // FRESH boot log forward, per #428. Level is clamped to a valid MLOG_* band.
  _prefs.caplog_level = constrain(_prefs.caplog_level, MLOG_BOOT, MLOG_PACKET);
  if (_prefs.caplog_enabled) {
    meshLogSetLevel(_prefs.caplog_level);
    meshLogSetEnabled(true);
  }

#ifdef BLE_PIN_CODE // 123456 by default
  _active_ble_pin = _prefs.ble_pin != 0 ? _prefs.ble_pin : unsetBlePin();
#else
  _active_ble_pin = 0;
#endif

  resetContacts();
  _store->loadContacts(this);
  loadBlocks();   // #241: restore the persisted block list at boot
  bootstrapRTCfromContacts();
  addChannel("Public", PUBLIC_GROUP_PSK); // pre-configure Andy's public channel
  const bool had_stored_channels = _store->hasChannels();   // #1364: asked BEFORE the load
  _store->loadChannels(this);
  // #1896: every radio boots with Public in slot 0. The load replays every stored
  // slot over the seed above, so a radio whose slot 0 was taken, or that lost
  // Public, under older firmware would stay that way; this heals it, moving
  // (never wiping) whatever channel held slot 0. A radio already right writes nothing.
  placePublicInSlot0(nullptr, false);

#ifdef OFFBAND_GUI
  // #1463: the message store, in PSRAM, loaded from flash. Without PSRAM it
  // stays off and the GUI shows history as unavailable (PLAN.md §8).
  #ifndef GUI_MSG_CAPACITY
    #define GUI_MSG_CAPACITY 1000   // V4, flash only (PLAN.md §9 choice 7)
  #endif
  #ifndef GUI_MSG_THREADS
    #define GUI_MSG_THREADS 64
  #endif
  if (_gui_store.begin(GUI_MSG_CAPACITY, GUI_MSG_THREADS)) {
    FILESYSTEM* fs = _store->getSecondaryFS() ? _store->getSecondaryFS() : _store->getPrimaryFS();
    if (_gui_store_flash.begin(fs, &_gui_store)) _gui_store_flash.load();
  #ifdef PIN_SD_CS
    // The card's archive is this radio's (#1433): tagged by its public key.
    _gui_sd.begin(uint32_t(self_id.pub_key[0]) | uint32_t(self_id.pub_key[1]) << 8 |
                  uint32_t(self_id.pub_key[2]) << 16 | uint32_t(self_id.pub_key[3]) << 24);
  #endif
  #ifdef OFFBAND_GUI_STORE_FILL
    // #1470, bench only: fill the store to capacity so the C6 bench (#1466)
    // measures a full-size ring write and reload. Real traffic evicts these
    // first: their thread is the busiest.
    {
      uint8_t key[32];
      memset(key, 0xBF, sizeof(key));
      const int t = _gui_store.thread(offband::gui::ThreadKind::Channel, key, sizeof(key), "bench fill");
      char text[offband::gui::kMsgTextMax + 1];
      int added = 0;
      while (t >= 0 && _gui_store.count() < _gui_store.capacity()) {
        const int n = snprintf(text, sizeof(text), "bench fill message %04d ", added);
        memset(text + n, 'x', offband::gui::kMsgTextMax - n);   // full 160 bytes
        if (!_gui_store.addIncoming(t, getRTCClock()->getCurrentTime(), "bench", text,
                                    offband::gui::kMsgTextMax, 0xFF, 0)) break;
        added++;
      }
      _gui_store.markRead(t);
      if (added) _gui_store_flash.ringChanged(_ms->getMillis());
      mesh_log_line(MLOG_BOOT, "[store] bench fill: added %d, now %u of %u\n", added,
                    (unsigned)_gui_store.count(), (unsigned)_gui_store.capacity());
    }
  #endif
  } else {
    mesh_log_line(MLOG_BOOT, "[store] no memory for %u messages: history off\n", (unsigned)GUI_MSG_CAPACITY);
  }
#endif

#ifdef OFFBAND_PREFLASH_CHANNELS
  // #1364: a board may ship holding extra channels. FIRST BOOT ONLY -- only when this node
  // has no stored channel set at all.
  //
  // The guard is not caution, it is correctness. loadChannels() writes its slots through
  // setChannel() and never advances `num_channels`, which counts what addChannel() put
  // there. So on a configured node BOTH orderings corrupt the list: seed before the load
  // and the seeds survive in the slots past the stored ones, giving a list that grows at
  // every flash; seed after it and addChannel() appends at a stale `num_channels` -- 1,
  // just Public -- landing on top of a user's channel.
  if (!had_stored_channels) {
    bool added = false;
    for (int i = 0; i < offband::kQccPreflashChannelCount; i++) {
      const auto& c = offband::kQccPreflashChannels[i];
      ChannelDetails* seeded = addChannel(c.name, c.psk_base64);
      if (seeded != NULL) {
        // #1625: and its tune, for the channels that ship quiet. Written only when the
        // seed asks for one, so a channel left to inherit keeps the 0 that addChannel
        // already put there rather than being re-stamped with it.
        if (c.tune != offband::kChannelTuneUnset) seeded->tune = c.tune;
        added = true;
      } else {
        // Out of slots, or a key that is not 16 or 32 bytes once decoded.
        MESH_DEBUG_PRINTLN("preflash channel rejected: %s", c.name);
      }
    }
    if (added) saveChannels();
  }
#endif

// #2810: the default channels every COMPANION radio with room ships holding, beyond Public.
//
// The two terms are the owner's rules of 2026-12-28, and they are the same two that
// offband::defaultChannelsApply() carries, so the host test asserts on this condition
// rather than on a copy of it:
//   MAX_GROUP_CHANNELS > 8   -- strictly greater; a table of exactly 8 seeds nothing
//   !OFFBAND_OBSERVER        -- an observer is built on the companion tree but is not a
//                               companion node, so it seeds nothing either
// Repeater, room server, sensor and terminal-chat builds never reach this translation unit.
// The condition is written ONCE, here, and both the assert and the seeding block below use
// it. Writing it twice is how the assert and the code it guards drift apart: an edit to one
// copy leaves the other testing a rule the build no longer follows.
#if defined(MAX_GROUP_CHANNELS) && MAX_GROUP_CHANNELS > 8 && !defined(OFFBAND_OBSERVER)
  #define OFFBAND_SEEDS_DEFAULT_CHANNELS 1
#endif

// The assert is OUTSIDE the seeding block and checks BOTH directions, so it is compiled on
// every build rather than only on the ones that seed. A one-way assert inside the block
// would pass trivially on an excluded build -- it would not be compiled at all -- and would
// still pass if defaultChannelsApply() were loosened, because the macro above would go on
// being defined on the old rule. This way the two cannot disagree in either direction
// without a build error: change kDefaultChannelMinTable to 16 and a 9-slot board stops
// compiling until the condition above is changed to match.
#if defined(MAX_GROUP_CHANNELS)
  #if defined(OFFBAND_OBSERVER)
    static constexpr bool kOffbandBuildIsObserver = true;
  #else
    static constexpr bool kOffbandBuildIsObserver = false;
  #endif
  #if defined(OFFBAND_SEEDS_DEFAULT_CHANNELS)
    static constexpr bool kOffbandBuildSeedsDefaults = true;
  #else
    static constexpr bool kOffbandBuildSeedsDefaults = false;
  #endif
  static_assert(kOffbandBuildSeedsDefaults ==
                    offband::defaultChannelsApply(MAX_GROUP_CHANNELS, kOffbandBuildIsObserver),
                "#2810: the seeding condition and defaultChannelsApply() have drifted apart, "
                "so test_default_channels no longer pins what this build actually does");
#endif

#ifdef OFFBAND_SEEDS_DEFAULT_CHANNELS
  // FIRST BOOT ONLY, on the same flag and for the same reason as the preflash block above.
  if (!had_stored_channels) {
    bool added = false;
    // Reused across the scan: one of these on the stack rather than a copy of the table.
    // Zero-initialized so no iteration can ever read bytes left by the previous one, even
    // though getChannel() returning true is what gates every read of it.
    ChannelDetails ch = {};
    for (int i = 0; i < offband::kDefaultChannelCount; i++) {
      const auto& c = offband::kDefaultChannels[i];
      // Derived from the name rather than decoded from the literal: the two are proven
      // equal by test_default_channels, and the name is the source of record.
      uint8_t key[offband::kDefaultChannelKeyLen] = {};
      offband::hashtagChannelKey(c.name, key);

      // Walk the live table. addChannel() does NOT deduplicate -- it appends -- so without
      // this the badge, a companion build with a 40-slot table that carries #test, #echo and
      // #offband in its own preflash table, would hold three of these twice. Reading the
      // live table rather than a copy means a channel seeded earlier in THIS loop is already
      // visible here, with no slot bookkeeping to get wrong.
      bool held = false;
      for (int s = 0; s < MAX_GROUP_CHANNELS && !held; s++) {
        if (!getChannel(s, ch)) continue;
        held = offband::slotIsChannel(ch.name, ch.channel.secret, key);
      }
      if (held) {
        MESH_DEBUG_PRINTLN("default channel already held: %s", c.name);
        continue;
      }

      ChannelDetails* seeded = addChannel(c.name, c.psk_base64);
      if (seeded != NULL) {
        // Only when the seed asks for one, so a channel left to inherit keeps the 0
        // addChannel() already put there rather than being re-stamped with it (#1625).
        if (c.tune != offband::kChannelTuneUnset) seeded->tune = c.tune;
        added = true;
      } else {
        // Out of slots, or a key that is not 16 or 32 bytes once decoded. Cannot happen in
        // any in-scope configuration -- the roomiest table this seeds into holds 40 and the
        // most that can precede these four is Public plus the badge's seven -- so this is
        // recorded rather than recovered from.
        MESH_DEBUG_PRINTLN("default channel rejected: %s", c.name);
      }
    }
    if (added) saveChannels();
  }
#endif

#ifdef OFFBAND_GUI
  // Every channel this radio holds is in Chats, messages or not: a fresh radio
  // shows Public, and a channel nobody has posted on yet can still be written
  // to (#1741). After the preflash seeds, so they are included. A thread that
  // already exists is found, not added again.
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    ChannelDetails ch;
    if (getChannel(i, ch) && ch.name[0] != 0) guiThreadForChannel(uint8_t(i));
  }
#endif

#ifdef OFFBAND_OBSERVER_BLE_COMPANION
  // Plan 3 Task 10 (Strycher/LoRa#272): provision the locked
  // system CLI channel at slot 40. Idempotent: only persists
  // when the slot actually changed (returns true), to avoid
  // flash wear on every boot.
  if (offband::systemChannelInit(self_id)) {
    saveChannels();
  }
#endif

  radio_driver.setParams(_prefs.freq, _prefs.bw, _prefs.sf, _prefs.cr);
  radio_driver.setTxPower(_prefs.tx_power_dbm);
  radio_driver.setRxBoostedGainMode(_prefs.rx_boosted_gain);
  MESH_DEBUG_PRINTLN("RX Boosted Gain Mode: %s",
                     radio_driver.getRxBoostedGainMode() ? "Enabled" : "Disabled");

  // #298: the companion role never applied the external FEM LNA setting -- only
  // simple_repeater did (MyMesh.cpp:973-974) -- so Heltec V4 companions fell
  // through to the class default (lna_enabled=false, LNA bypassed) and ran with
  // degraded RX sensitivity. That is exactly the 1.16-base behavior reported
  // upstream (meshcore-dev/MeshCore#2732). Enable the LNA at boot to match the
  // repeater default.
  //
  // No-op on boards without a controllable FEM: base MainBoard::canControlLoRaFemLna()
  // returns false, and today only HeltecV4Board overrides it -- where the answer is
  // itself runtime-gated by the auto-detected FEM type (KCT8103L vs GC1109), so it
  // is a per-unit capability, not a per-model one.
  //
  // Driven by the persisted radio_fem_rxgain pref (default ON). The user-facing toggle
  // arrives with the #298 wire contract (capability bit + setter + device-info value),
  // which needs a matching client change; until that ships the pref stays at its default.
  if (board.canControlLoRaFemLna()) {
    board.setLoRaFemLnaEnabled(_prefs.radio_fem_rxgain != 0);
  }
  // #542 B1: apply persisted LED enable. No-op on boards without a controllable LED.
  // (Display mode is applied by ui_task.begin(), which reads the pref directly.)
  if (board.canControlLed()) {
    board.setLedEnabled(_prefs.ui_led_enabled != 0);
  }
}

const char *MyMesh::getNodeName() {
  return _prefs.node_name;
}
NodePrefs *MyMesh::getNodePrefs() {
  return &_prefs;
}

bool MyMesh::setCaplogCapture(bool on, uint8_t level) {
  if (on) meshLogSetLevel(level);
  if (_caplog_streaming) {
    // A download froze capture and restores _caplog_resume when it ends.
    // Switching the live flag now would unfreeze it mid-stream, and the end
    // would then undo this switch; set what the end restores instead.
    _caplog_resume = on;
  } else {
    meshLogSetEnabled(on);
  }
  // #428: persist SYNCHRONOUSLY so an "enable then reboot" sequence can't lose
  // the flag; MyMesh::begin() restores capture early on the next boot.
  if (on) _prefs.caplog_level = level;
  _prefs.caplog_enabled = on ? 1 : 0;
  return savePrefs();
}

#if defined(OFFBAND_OBSERVER) && defined(OFFBAND_CAPLOG_FORWARD)
// #1194 (option A): the observer CLI's `caplog start|stop`, through the same
// switch the app's caplog enable/disable uses.
bool offband::observerCaplogSetCapture(bool on, uint8_t level) {
  return the_mesh.setCaplogCapture(on, level);
}
#endif
uint32_t MyMesh::getBLEPin() {
  return _active_ble_pin;
}


// The PIN with none set: a random one each boot on a display board left at
// the default 123456 (the display shows it), otherwise the build's.
uint32_t MyMesh::unsetBlePin() {
#ifdef BLE_PIN_CODE
#ifdef DISPLAY_CLASS
  if (_has_display && BLE_PIN_CODE == 123456) {
    StdRNG rng;
    return rng.nextInt(100000, 999999);
  }
#endif
  return BLE_PIN_CODE;
#else
  return 0;
#endif
}

// #2222: a new PIN is used by the next pairing, with no reboot. The caller
// saves the prefs.
bool MyMesh::setBlePin(uint32_t pin) {
  if (!offband::blePinValid(pin)) return false;
#ifdef BLE_PIN_CODE
  const uint32_t stored = _prefs.ble_pin;
  // Only clearing a set PIN (or none in use yet) needs a new one, and a draw from the RNG.
  const uint32_t unset = (pin == 0 && (stored != 0 || _active_ble_pin == 0)) ? unsetBlePin() : 0;
  _active_ble_pin = offband::blePinAfterSet(stored, _active_ble_pin, pin, unset);
  if (_serial) _serial->setPin(_active_ble_pin);
#endif
  _prefs.ble_pin = pin;
  MESH_DEBUG_PRINTLN("ble pin set (%s): the next pairing uses it", pin ? "fixed" : "new each boot");
  return true;
}



// #1653: the table and the predicate moved to helpers/ClientRepeatPolicy.h so they can
// be unit-tested natively (test/test_client_repeat_policy). This method stays as a thin
// forwarder: the name is upstream's and the call site below is unchanged.
bool MyMesh::isValidClientRepeatFreq(uint32_t f) const {
  return client_repeat::isValidFreq(f);
}

void MyMesh::startInterface(BaseSerialInterface &serial) {
  _serial = &serial;
  serial.enable();

#ifdef OFFBAND_OBSERVER_BLE_COMPANION
  // Plan 3 Task 10 (Strycher/LoRa#272): wire the system-channel
  // post callback so SystemChannelCli can push messages into the
  // BLE offline queue without #include'ing MyMesh.h itself. The
  // trampoline keeps SystemChannelCli ignorant of MyMesh's type;
  // the_mesh is the file-scope singleton declared above.
  offband::systemChannelSetPostFunction(
      [](const char* text, size_t text_len) {
        the_mesh.postSystemChannelText(text, text_len);
      });
#endif
}

#ifdef OFFBAND_OBSERVER
// Emit one Offband-config scalar reply frame: [0]=RESP code, [1]=sub-type,
// [2..]=NUL-terminated text (truncated to the frame).
void MyMesh::writeOffbandConfigScalar(uint8_t sub, const char* text) {
  out_frame[0] = offband::RESP_CODE_OFFBAND_CONFIG;
  out_frame[1] = sub;
  size_t n = strlen(text);
  const size_t cap = _serial->maxFramePayload(3);   // [0],[1] header + trailing NUL (#453: transport/BLE-aware)
  if (n > cap) n = cap;
  memcpy(&out_frame[2], text, n);
  out_frame[2 + n] = 0;
  _serial->writeFrame(out_frame, 2 + n + 1);
}

// Offband config command (Epic F / F2, #161). Parse the wire frame and dispatch
// to the typed configSet/configGet (#165) -- NOT the CLI string parser, so the
// CLI grammar never enters the wire path. VIEW (a human text dump) routes to a
// whitelisted read-only dispatchObserverCli selector, chunked. The paginated
// broker GET (OCFG_BROKERS) lands in F3 (#162). Observer-only. Contract:
// OffbandConfigProtocol.h.
void MyMesh::handleOffbandConfigCmd(size_t len) {
  if (len < 2) { writeOffbandConfigScalar(offband::OCFG_R_ERR, "missing sub-type"); return; }
  uint8_t op = cmd_frame[1];
  cmd_frame[len] = 0;                                // NUL-terminate the payload
  char* payload = (char*)&cmd_frame[2];
  char reply[512];

  if (op == offband::OCFG_SET) {
    char* sp = strchr(payload, ' ');                 // split on FIRST space; value = remainder
    if (sp == nullptr) { writeOffbandConfigScalar(offband::OCFG_R_ERR, "set: expected '<key> <value>'"); return; }
    *sp = '\0';
    if (!offband::config::dispatchSet(payload, sp + 1, reply, sizeof(reply))) {
      writeOffbandConfigScalar(offband::OCFG_R_ERR, "unknown config key"); return;
    }
    bool err = (strncmp(reply, "ERROR", sizeof("ERROR") - 1) == 0);
    writeOffbandConfigScalar(err ? offband::OCFG_R_ERR : offband::OCFG_R_ACK, reply);
    return;
  }

  if (op == offband::OCFG_GET) {
    if (!offband::config::dispatchGet(payload, reply, sizeof(reply))) {
      writeOffbandConfigScalar(offband::OCFG_R_ERR, "unknown config key"); return;
    }
    bool err = (strncmp(reply, "ERROR", sizeof("ERROR") - 1) == 0);
    writeOffbandConfigScalar(err ? offband::OCFG_R_ERR : offband::OCFG_R_VALUE, reply);
    return;
  }

  if (op == offband::OCFG_VIEW) {
    // Read-only dumps only -- never a mutating selector through VIEW.
    bool ok = (strcmp(payload, "mqtt status") == 0) ||
              (strncmp(payload, "mqtt view ", 10) == 0) ||
              (strcmp(payload, "wifi status") == 0);
    if (!ok) { writeOffbandConfigScalar(offband::OCFG_R_ERR, "view: allowed: mqtt status | mqtt view <N> | wifi status"); return; }
    // Render into the streaming buffer, send START, then STREAM the chunks one
    // frame per main-loop pass (offbandStreamDrain) -- a synchronous flood would
    // overrun the 4-deep BLE queue and drop the tail incl. END (F8 #169).
    if (!offband::dispatchObserverCli(payload, _ob_buf, sizeof(_ob_buf), offband::wifiObserverPool())) {
      writeOffbandConfigScalar(offband::OCFG_R_ERR, "view: unrecognized selector"); return;
    }
    uint8_t hdr[2] = { offband::RESP_CODE_OFFBAND_CONFIG, offband::OCFG_R_VIEW_START };
    _serial->writeFrame(hdr, 2);
    _ob_off = 0;
    _ob_stream = OB_STREAM_VIEW;
    _ob_owner = _cmd_src;   // #1917: the drain replies to this client
    _ob_cut.clear();
    _ob_last_progress = millis();   // #1283 (D1): the stall abort's clock
    return;
  }

  if (op == offband::OCFG_BROKERS) {
    // Paginated broker-pool dump: START(count) -> BROKER_KV x N -> END, STREAMED one
    // frame per main-loop pass (offbandStreamDrain). ~30 frames written synchronously
    // would overrun the 4-deep BLE queue and drop the tail incl. END (F8 #169).
    int maxSlots = offband::configBrokerSlotCount();
    uint8_t count = 0;
    for (int s = 0; s < maxSlots; ++s)
      if (offband::configBrokerSlotPopulated((uint8_t)s)) count++;
    uint8_t hdr[3] = { offband::RESP_CODE_OFFBAND_CONFIG, offband::OCFG_R_BROKERS_START, count };
    _serial->writeFrame(hdr, 3);
    _ob_slot   = -1;          // drain advances to the first populated slot
    _ob_buf[0] = '\0';        // empty -> drain renders the next slot before emitting
    _ob_off    = 0;
    _ob_stream = OB_STREAM_BROKERS;
    _ob_owner = _cmd_src;   // #1917
    _ob_cut.clear();
    _ob_last_progress = millis();   // #1283 (D1): the stall abort's clock
    return;
  }

  writeOffbandConfigScalar(offband::OCFG_R_ERR, "bad config sub-type");
}

// F8 (#169): emit ONE frame of an in-flight multi-frame config response. Called
// from checkSerialInterface once per idle main-loop pass while !isWriteBusy(), so
// the BLE send queue (FRAME_QUEUE_SIZE=4, drops-when-full) drains between frames
// instead of being flooded. Mirrors the ContactsIterator streaming pattern.
void MyMesh::offbandStreamDrain() {
  if (_ob_stream == OB_STREAM_VIEW) {
    if (_ob_buf[_ob_off] == '\0') {                  // text exhausted -> END, done
      uint8_t hdr[2] = { offband::RESP_CODE_OFFBAND_CONFIG, offband::OCFG_R_VIEW_END };
      // #1283 (D1): retry a refused terminator rather than close the stream on it.
      if (_serial->writeFrame(hdr, 2) == 0) {
        if (millis() - _ob_last_progress > STREAM_STALL_ABORT_MS) {
          _ob_stream = OB_STREAM_NONE;
          reportStreamAbandoned("obconfig", "view-terminator", STREAM_STALL_ABORT_MS,
                                _ob_off, " bytes", 0);
        }
        return;
      }
      _ob_stream = OB_STREAM_NONE;
      return;
    }
    const size_t cap = _serial->maxFramePayload(3);   // #453: transport/BLE-aware
    size_t remaining = strlen(&_ob_buf[_ob_off]);
    size_t take = remaining < cap ? remaining : cap;
    out_frame[0] = offband::RESP_CODE_OFFBAND_CONFIG;
    out_frame[1] = offband::OCFG_R_VIEW_CHUNK;
    memcpy(&out_frame[2], &_ob_buf[_ob_off], take);
    out_frame[2 + take] = 0;
    // #1283 (D1): advance the read offset ONLY on a sent frame. Advancing on a
    // refusal silently truncates the config text the client asked for -- the
    // contacts defect, in a third stream. Not advancing re-offers the same chunk.
    if (_serial->writeFrame(out_frame, 2 + take + 1) == 0) {
      if (millis() - _ob_last_progress > STREAM_STALL_ABORT_MS) {
        _ob_stream = OB_STREAM_NONE;
        reportStreamAbandoned("obconfig", "view", STREAM_STALL_ABORT_MS, _ob_off,
                              " bytes", 0);
      }
      return;
    }
    _ob_last_progress = millis();
    _ob_off += take;
    return;
  }

  if (_ob_stream == OB_STREAM_BROKERS) {
    // Advance to the next populated slot whenever the current buffer is exhausted.
    while (_ob_buf[_ob_off] == '\0') {
      int maxSlots = offband::configBrokerSlotCount();
      int s = _ob_slot + 1;
      while (s < maxSlots && !offband::configBrokerSlotPopulated((uint8_t)s)) s++;
      if (s >= maxSlots) {                           // all populated slots streamed -> END
        uint8_t hdr[2] = { offband::RESP_CODE_OFFBAND_CONFIG, offband::OCFG_R_BROKERS_END };
        // #1283 (D1): retry a refused terminator rather than close the stream on it.
        if (_serial->writeFrame(hdr, 2) == 0) {
          if (millis() - _ob_last_progress > STREAM_STALL_ABORT_MS) {
            _ob_stream = OB_STREAM_NONE;
            reportStreamAbandoned("obconfig", "brokers-terminator", STREAM_STALL_ABORT_MS,
                                  _ob_off, " bytes", 0);
          }
          return;
        }
        _ob_stream = OB_STREAM_NONE;
        return;
      }
      _ob_slot = s;
      // #172/#173: pass the live runtime state + the device's default jwt_owner
      // (pubkey hex) so the dump also carries state/last_error + resolved-default
      // hints (additive -- old clients ignore the extra lines).
      const offband::BrokerRuntimeState& _rt =
          offband::wifiObserverPool().broker((uint8_t)s).runtime();
      char _owner_hex[2 * PUB_KEY_SIZE + 1];
      offband::wifiObserverPool().deviceOwnerHex(_owner_hex, sizeof(_owner_hex));
      // #175: also surface the ring send-backlog + lap flag for this slot.
      int32_t _lag = (int32_t)offband::wifiObserverPool().brokerLag((uint8_t)s);
      bool _lapped = offband::wifiObserverPool().brokerLapped((uint8_t)s);
      // #710: monotonic overrun-loss counter (ring_lapped self-erases on drain).
      uint32_t _dropped = offband::wifiObserverPool().brokerDropped((uint8_t)s);
      offband::configRenderBrokerSlot((uint8_t)s, _ob_buf, sizeof(_ob_buf), &_rt, _owner_hex, _lag, _lapped, _dropped);
      _ob_off = 0;
    }
    // Emit ONE "key=value" line as a BROKER_KV frame for the current slot.
    char* line = &_ob_buf[_ob_off];
    char* nl = strchr(line, '\n');
    size_t linelen = nl ? (size_t)(nl - line) : strlen(line);
    const size_t cap = _serial->maxFramePayload(4);           // [0],[1],[2]=slot + trailing NUL (#453: transport/BLE-aware)
    if (linelen > cap) linelen = cap;
    if (linelen > 0) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_CONFIG;
      out_frame[1] = offband::OCFG_R_BROKER_KV;
      out_frame[2] = (uint8_t)_ob_slot;
      memcpy(&out_frame[3], line, linelen);
      out_frame[3 + linelen] = 0;
      // #1283 (D1): hold the line on refusal -- advancing _ob_off past it drops a
      // broker row out of a dump the client was told the count of.
      if (_serial->writeFrame(out_frame, 3 + linelen + 1) == 0) {
        if (millis() - _ob_last_progress > STREAM_STALL_ABORT_MS) {
          _ob_stream = OB_STREAM_NONE;
          reportStreamAbandoned("obconfig", "brokers", STREAM_STALL_ABORT_MS, _ob_off,
                                " bytes", 0);
        }
        return;
      }
      _ob_last_progress = millis();
    }
    _ob_off += nl ? (size_t)(nl - line) + 1 : strlen(line);
    return;
  }
}
#endif  // OFFBAND_OBSERVER

// #2855 (plan A3/A9): the notify scope's SET, moved out of the 0xC5 handler unchanged so a
// later CLI key (Epic #2186) runs the same code.
uint8_t MyMesh::setNotifyScope(uint8_t want) {
  if (want >= NOTIFY_SCOPE_COUNT) return _prefs.notify_scope;
  // Persist only on a real change -- a client control bound to onChange can emit a
  // burst of SETs, and an unconditional savePrefs() would put that burst on flash.
  if (_prefs.notify_scope != want) {
    _prefs.notify_scope = want;
    // Keep the low-level mute consistent with the scope so a reboot restores the
    // same audible behaviour, matching what the triple-press handler does.
    _prefs.buzzer_quiet = (want == NOTIFY_SCOPE_NONE) ? 1 : 0;
    savePrefs();
  }
  // #510: log the resulting state for the same reason the button path does -- a
  // scope change over the wire must be as visible in caplog as one from a press,
  // or the record depends on which route the user happened to take.
  MESH_DEBUG_PRINTLN("[0xC5] notify scope -> %s (%d) via client",
                     _prefs.notify_scope == NOTIFY_SCOPE_ALL  ? "ALL"  :
                     _prefs.notify_scope == NOTIFY_SCOPE_SELF ? "SELF" : "NONE",
                     (int)_prefs.notify_scope);

  // Apply to the HARDWARE unconditionally, even when the pref already matched.
  //
  // This line is the whole bug this handler shipped with: setting the scope over
  // 0xC5 updated the pref and left the buzzer driver in whatever state boot put it
  // in. genericBuzzer::play() returns early while _is_quiet, so the device stayed
  // silent while replying success -- indistinguishable from a working feature.
  //
  // Unconditional, not inside the change guard, so a device whose driver has
  // drifted out of sync self-heals on any SET rather than needing a reboot. Same
  // rationale as the FEM LNA handler below: persist on change, apply always.
  if (_ui) _ui->applyBuzzerMute(_prefs.buzzer_quiet != 0);
  return _prefs.notify_scope;
}

// #2855: the alert output's SET. It never touches the drivers' own mute -- the value is read
// at notify() through helpers/ui/AlertOutput.h -- so the power-off chime and the button
// confirmations still play under Off. Applying is therefore just storing it.
uint8_t MyMesh::setAlertOutput(uint8_t want) {
  if (!offband::alertOutputValid(want)) return _prefs.alert_output;
  if (_prefs.alert_output != want) {
    _prefs.alert_output = want;
    savePrefs();
  }
  MESH_DEBUG_PRINTLN("[alert] output -> %d", (int)_prefs.alert_output);
  return _prefs.alert_output;
}

void MyMesh::handleCmdFrame(size_t len) {
  _cmd_save_failed = false;   // #2948
#ifdef OFFBAND_OBSERVER
  // Epic F (#161): the Offband config command routes to its own observer-only handler.
  if (cmd_frame[0] == offband::CMD_OFFBAND_CONFIG) {
    handleOffbandConfigCmd(len);
    return;
  }
#endif
  // Offband fork-only GPS status query (companion-available, never upstream). The
  // stock protocol can't poll GPS on demand -- position only ships in SELF_INFO at
  // connect. This returns the live state as ASCII for the client to render. #149.
  if (cmd_frame[0] == CMD_OFFBAND_GPS) {
    out_frame[0] = RESP_CODE_OFFBAND_GPS;
    char* txt = (char*)&out_frame[1];
    const size_t cap = _serial->maxFramePayload(2);   // [0] header + trailing NUL (#453: transport/BLE-aware)
    int n = snprintf(txt, cap, "enabled=%d ", (int)_prefs.gps_enabled);
    if (n < 0 || (size_t)n >= cap) n = 0;
    sensors.getGpsStatusText(txt + n, cap - (size_t)n);
    _serial->writeFrame(out_frame, 1 + strlen(txt) + 1);  // +1: NUL-terminated (Offband convention)
    return;
  }
  // #396/#417: serial-capture (companion-only). cmd_frame[1] selects the op:
  // ENABLE/DISABLE/ERASE/STATUS are single-frame acks; DOWNLOAD (default) freezes
  // the ring and streams START -> CHUNK* -> END one frame per idle pass.
  if (cmd_frame[0] == CMD_OFFBAND_CAPLOG) {
    uint8_t req = (len >= 2) ? cmd_frame[1] : CAPLOG_REQ_DOWNLOAD;

    // STATUS is read-only and always allowed. Every other op either mutates the
    // capture state or starts a stream, so reject it while any streamed response
    // is in flight -- racing caplogDrain() (e.g. an ERASE mid-download) would
    // corrupt the stream or the ring. Client sees RESP_CODE_ERR and can retry.
    if (req != CAPLOG_REQ_STATUS &&
        (_caplog_streaming || _blk_listing || _iter_started
#ifdef OFFBAND_OBSERVER
         || _ob_stream != OB_STREAM_NONE
#endif
        )) {
      out_frame[0] = RESP_CODE_ERR;
      _serial->writeFrame(out_frame, 1);
      return;
    }

    if (req == CAPLOG_REQ_STATUS) {
      uint32_t used = (uint32_t)meshLogBytesUsed();
      uint32_t cap = (uint32_t)meshLogCapacity();
      out_frame[0] = RESP_CODE_OFFBAND_CAPLOG;
      out_frame[1] = CAPLOG_RESP_STATUS;
      out_frame[2] = meshLogIsEnabled() ? 1 : 0;
      out_frame[3] = meshLogGetLevel();
      out_frame[4] = (uint8_t)(used & 0xFF);         // little-endian, explicit
      out_frame[5] = (uint8_t)((used >> 8) & 0xFF);
      out_frame[6] = (uint8_t)((used >> 16) & 0xFF);
      out_frame[7] = (uint8_t)((used >> 24) & 0xFF);
      out_frame[8] = (uint8_t)(cap & 0xFF);
      out_frame[9] = (uint8_t)((cap >> 8) & 0xFF);
      out_frame[10] = (uint8_t)((cap >> 16) & 0xFF);
      out_frame[11] = (uint8_t)((cap >> 24) & 0xFF);
      _serial->writeFrame(out_frame, 12);
      return;
    }
    if (req == CAPLOG_REQ_ENABLE) {
      uint8_t level = (len >= 3) ? cmd_frame[2] : (uint8_t)MLOG_DEBUG;
      // #428: persisted synchronously inside. Only ENABLE/DISABLE persist; the
      // transient DOWNLOAD freeze (below) must not touch the stored flag.
      setCaplogCapture(true, level);
      out_frame[0] = RESP_CODE_OFFBAND_CAPLOG; out_frame[1] = CAPLOG_RESP_ACK;
      out_frame[2] = CAPLOG_REQ_ENABLE; out_frame[3] = 1;
      _serial->writeFrame(out_frame, 4);
      return;
    }
    if (req == CAPLOG_REQ_DISABLE) {
      // #428: clears the persisted flag so capture does NOT auto-resume on the next boot.
      setCaplogCapture(false, _prefs.caplog_level);
      out_frame[0] = RESP_CODE_OFFBAND_CAPLOG; out_frame[1] = CAPLOG_RESP_ACK;
      out_frame[2] = CAPLOG_REQ_DISABLE; out_frame[3] = 1;
      _serial->writeFrame(out_frame, 4);
      return;
    }
    if (req == CAPLOG_REQ_ERASE) {
      meshLogClear();
      out_frame[0] = RESP_CODE_OFFBAND_CAPLOG; out_frame[1] = CAPLOG_RESP_ACK;
      out_frame[2] = CAPLOG_REQ_ERASE; out_frame[3] = 1;
      _serial->writeFrame(out_frame, 4);
      return;
    }
    if (req == CAPLOG_REQ_DOWNLOAD) {
      _caplog_resume = meshLogIsEnabled();          // restore this state at END
      meshLogSetEnabled(false);                     // freeze for a clean download
      uint32_t total = (uint32_t)meshLogBytesUsed();
      out_frame[0] = RESP_CODE_OFFBAND_CAPLOG;
      out_frame[1] = CAPLOG_SUB_START;
      out_frame[2] = (uint8_t)(total & 0xFF);
      out_frame[3] = (uint8_t)((total >> 8) & 0xFF);
      out_frame[4] = (uint8_t)((total >> 16) & 0xFF);
      out_frame[5] = (uint8_t)((total >> 24) & 0xFF);
      _serial->writeFrame(out_frame, 6);
      _caplog_off = 0;
      _caplog_streaming = true;
      _caplog_owner = _cmd_src;   // #1917: the drain replies to this client
      _caplog_cut.clear();
      _caplog_last_progress = millis();   // #718: stall clock starts now
      return;
    }
    // unknown sub-code -> explicit error (never silently fall through to download)
    out_frame[0] = RESP_CODE_ERR;
    _serial->writeFrame(out_frame, 1);
    return;
  }
  // #241: block-list sync (companion-API only; NEVER on the mesh). 0xC2.
  // Receive-side store maintenance: ADD/REMOVE/CLEAR are single-frame acks;
  // LIST streams (START -> one key/frame -> END) via blockListDrain so it never
  // bursts the send queue (drops-when-full, #169). Forwarding/relay untouched (§11).
  if (cmd_frame[0] == offband::CMD_OFFBAND_BLOCK && len >= 2) {
    uint8_t sub = cmd_frame[1];
    if (sub == offband::OFFBAND_BLOCK_ADD && len >= 2 + PUB_KEY_SIZE) {
      bool ok = _blocks.add(&cmd_frame[2]);
      if (ok) saveBlocks();
      // #2483 E2: a blocked introducer is no longer pending, and what it sent is not held.
      _pending_intros.forget(&cmd_frame[2]);
      if (_held_intros.drop(&cmd_frame[2], [&](const offband::intro_dm::HeldIntro& h) {
            revokeHeld(h, offband::intro_dm::RevokeReason::Blocked);
          }) > 0) {
        _intro_inbound.changed(&cmd_frame[2]);   // #2494: the request clears (count 0)
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_BLOCK; out_frame[1] = sub; out_frame[2] = ok ? 1 : 0;
      _serial->writeFrame(out_frame, 3);
    } else if (sub == offband::OFFBAND_BLOCK_REMOVE && len >= 2 + PUB_KEY_SIZE) {
      bool ok = _blocks.remove(&cmd_frame[2]);
      if (ok) saveBlocks();
      out_frame[0] = offband::RESP_CODE_OFFBAND_BLOCK; out_frame[1] = sub; out_frame[2] = ok ? 1 : 0;
      _serial->writeFrame(out_frame, 3);
    } else if (sub == offband::OFFBAND_BLOCK_CLEAR) {
      _blocks.clear(); saveBlocks();
      out_frame[0] = offband::RESP_CODE_OFFBAND_BLOCK; out_frame[1] = sub; out_frame[2] = 1;
      _serial->writeFrame(out_frame, 3);
    } else if (sub == offband::OFFBAND_BLOCK_LIST) {
      // START frame [.., 0xFF, count]; keys then stream one-per-idle-pass; then END.
      out_frame[0] = offband::RESP_CODE_OFFBAND_BLOCK; out_frame[1] = sub;
      out_frame[2] = 0xFF; out_frame[3] = _blocks.count();
      _serial->writeFrame(out_frame, 4);
      _blk_list_i = 0;
      _blk_listing = true;
      _blk_owner = _cmd_src;   // #1917: the drain replies to this client
      _blk_cut.clear();
      _blk_last_progress = millis();   // #1283 (D1): the stall abort's clock
    } else {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    }
    return;
  }
  // #298: external FEM LNA control (companion-API only; NEVER on the mesh -- it changes
  // only this node's own receive front-end, touching no forwarding/relay/advert path).
  // The client emits this only when OFFBAND_CAP_FEM_LNA is set, so the not-capable
  // branch is purely defensive against a mis-gated or stale client.
  // #509/#510: device-UI command. ONE code, sub-typed -- canonical wire contract is
  // documented in OffbandConfigProtocol.h and is the single source of truth shared
  // with the client. Gated on PIN_BUZZER because the capability bit is; a board that
  // never advertises OFFBAND_CAP2_NOTIFY_SCOPE must not answer 0xC5 either.
  // #611: on-air packet-hash query. Canonical contract in OffbandConfigProtocol.h.
  // Read-only lookup against the send-path ring -- no hardware gate (every companion
  // build has a channel-send path), so OFFBAND_CAP2_PKT_HASH is advertised
  // unconditionally and this needs no #ifdef.
  if (cmd_frame[0] == offband::CMD_OFFBAND_PKT_HASH && len >= 2) {
    if (cmd_frame[1] == offband::OFFBAND_PKTHASH_GET) {
      // [0xC6][0x01][ts:4][chan:1] -- exactly 7 bytes. Strict equality, not >=:
      // the contract documents a fixed length, so a longer frame is a client bug and
      // silently ignoring trailing bytes would hide it (Gemini review, #611).
      if (len != 7) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_PKT_HASH;
        out_frame[1] = offband::OFFBAND_PKTHASH_ERR;
        out_frame[2] = offband::OFFBAND_PKTHASH_ERR_MALFORMED;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      uint32_t ts;
      memcpy(&ts, &cmd_frame[2], 4);
      uint8_t chan = cmd_frame[6];
      const uint8_t* h = lookupSentPktHash(ts, chan);
      if (h == nullptr) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_PKT_HASH;
        out_frame[1] = offband::OFFBAND_PKTHASH_ERR;
        out_frame[2] = offband::OFFBAND_PKTHASH_ERR_UNKNOWN_KEY;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      // Echo the key so the client can match reply->request without relying on
      // ordering (the 0xC5 SET-echo precedent).
      int o = 0;
      out_frame[o++] = offband::RESP_CODE_OFFBAND_PKT_HASH;
      out_frame[o++] = offband::OFFBAND_PKTHASH_GET;
      memcpy(&out_frame[o], &ts, 4); o += 4;
      out_frame[o++] = chan;
      memcpy(&out_frame[o], h, MAX_HASH_SIZE); o += MAX_HASH_SIZE;
      _serial->writeFrame(out_frame, o);
      return;
    }
    out_frame[0] = offband::RESP_CODE_OFFBAND_PKT_HASH;
    out_frame[1] = offband::OFFBAND_PKTHASH_ERR;
    out_frame[2] = offband::OFFBAND_PKTHASH_ERR_MALFORMED;  // unknown sub-code
    _serial->writeFrame(out_frame, 3);
    return;
  }

  if (cmd_frame[0] == offband::CMD_OFFBAND_DEVICE_UI && len >= 2) {
    uint8_t sub = cmd_frame[1];
    // #2330 (Feature #2327): single-key DM introductions. No hardware behind them, so every
    // companion answers; advertised by OFFBAND_INFO_TAG_DM_INTRO. Frames per #2432.
    if (sub == offband::OFFBAND_UI_DMINTRO_GET || sub == offband::OFFBAND_UI_DMINTRO_SET) {
      if (sub == offband::OFFBAND_UI_DMINTRO_SET) {
        if (len < 4 || cmd_frame[2] > 2 || cmd_frame[3] > 1) {
          out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
          out_frame[1] = offband::OFFBAND_UI_ERR;
          out_frame[2] = offband::OFFBAND_UI_ERR_MALFORMED;
          _serial->writeFrame(out_frame, 3);
          return;
        }
        const uint8_t mode = cmd_frame[2];
        if (mode == 0 && _prefs.dm_intro_mode != 0) {
          // Turning introductions off ends every hold: tell each sender (reason 5).
          _held_intros.dropAll([&](const offband::intro_dm::HeldIntro& h) {
            revokeHeld(h, offband::intro_dm::RevokeReason::IntroOff);
            _intro_inbound.changed(h.pub_key);   // #2494: count read at write time, so 0
          });
          _pending_intros.clear();   // #2483 E2: and nothing more is decrypted for them
        }
        if (_prefs.dm_intro_mode != mode) {
          _prefs.dm_intro_mode = mode;
          savePrefs();
        }
        const bool signal = (cmd_frame[3] == 1);
        _intro_clients.set(_cmd_src, signal);
        // #2494: every set with signal=1 sweeps INTRO_INBOUND (the complete list, then the
        // end marker) after this echo; signal=0 stops it. The drain runs on later idle passes.
        // #2924: the sweep goes to every opted-in client. It's the complete list, so one that
        // has it already loses nothing. signal=0 stops it only when nobody else wants it.
        if (signal || !_intro_clients.any()) _intro_inbound.setSignal(signal);
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = _prefs.dm_intro_mode;
      out_frame[3] = _intro_clients.has(_cmd_src) ? 1 : 0;
      _serial->writeFrame(out_frame, 4);
      return;
    }
    // #2642 (Epic Y #2632): the Queen City Con switch. Asked of the UI before any hardware
    // gate below: it is a setting, not a part. Frames built in helpers/ConferenceFrames.h.
    if (offband::isConferenceSub(sub)) {
      static_assert(offband::kConfGet == offband::OFFBAND_UI_CONF_GET &&
                        offband::kConfSet == offband::OFFBAND_UI_CONF_SET &&
                        offband::kConfResp == offband::RESP_CODE_OFFBAND_DEVICE_UI &&
                        offband::kConfErr == offband::OFFBAND_UI_ERR &&
                        offband::kConfErrUnsupp == offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION &&
                        offband::kConfErrMalformed == offband::OFFBAND_UI_ERR_MALFORMED,
                    "ConferenceFrames.h drifted from the protocol registry");
      const bool has = _ui != NULL && _ui->hasConferenceSwitch();
      const size_t n = offband::conferenceReply(
          cmd_frame, (size_t)len, has, [&]() { return _ui->conferenceOn(); },
          [&](bool on, uint8_t* j, uint8_t* a, uint8_t* s) { return _ui->setConferenceFromApp(on, j, a, s); },
          out_frame);
      _serial->writeFrame(out_frame, n);
      return;
    }
    // #2855: the device-level alert output. Its own gate: a board with both sound and a
    // motor, the same answer the 0x0B advert tag gives. Frames in helpers/AlertOutputFrames.h.
    if (offband::isAlertOutputSub(sub)) {
      static_assert(offband::kAlertGet == offband::OFFBAND_UI_ALERT_GET &&
                        offband::kAlertSet == offband::OFFBAND_UI_ALERT_SET &&
                        offband::kAlertResp == offband::RESP_CODE_OFFBAND_DEVICE_UI &&
                        offband::kAlertErr == offband::OFFBAND_UI_ERR &&
                        offband::kAlertErrUnsupp == offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION &&
                        offband::kAlertErrMalformed == offband::OFFBAND_UI_ERR_MALFORMED,
                    "AlertOutputFrames.h drifted from the protocol registry");
      const size_t n = offband::alertOutputReply(
          cmd_frame, (size_t)len, hasAlertOutput(), [&]() { return _prefs.alert_output; },
          [&](uint8_t v) { return setAlertOutput(v); }, out_frame);
      _serial->writeFrame(out_frame, n);
      return;
    }
    if (sub == offband::OFFBAND_UI_INTRO_DECLINE) {
      if (len < 2 + PUB_KEY_SIZE) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_MALFORMED;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      declineIntro(&cmd_frame[2]);   // Epic Z (#2633): the body the GUI's Decline runs too
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      memcpy(&out_frame[2], &cmd_frame[2], PUB_KEY_SIZE);
      _serial->writeFrame(out_frame, 2 + PUB_KEY_SIZE);
      return;
    }
    // INTRO_HELD (0x20) and INTRO_REVOKED (0x21) are radio-to-client only; a request
    // carrying either falls through to the unknown-sub-code answer below.
    // #509: gate PER SUB-COMMAND, not for the whole command.
    //
    // This used to be one blanket `#ifndef PIN_BUZZER -> ERR_NO_BUZZER` covering the
    // entire 0xC5 surface. That was right when 0xC5 only carried notification scope,
    // and became wrong the moment it also carried the button matrix: a board with a
    // button and no buzzer was refused a feature its hardware can do perfectly well
    // (mapping "send advert" to double press needs nothing that makes noise).
    //
    // The two capabilities are independent and are advertised independently
    // (OFFBAND_CAP2_NOTIFY_SCOPE on PIN_BUZZER, OFFBAND_CAP2_BUTTON_MATRIX on
    // PIN_USER_BTN), so the command surface must match that split exactly.
    const bool is_scope_sub  = (sub == offband::OFFBAND_UI_SCOPE_GET ||
                                sub == offband::OFFBAND_UI_SCOPE_SET);
    // #1788: the tune sub-codes -- the slots (#1478), a channel's tune, an event's tune, an
    // audition, reading a slot back -- belong to the UI's tune engine, which a UI holds
    // only when every sound it makes goes through it. Gated on the engine rather than on
    // PIN_BUZZER alone: a board with a buzzer whose UI still plays fixed melodies would
    // store a choice and ignore it. Keeping the #509 rule: gate per sub-command, and match
    // the advertised capability exactly (OFFBAND_CAP2_TUNES).
    const bool is_tune_sub   = (sub == offband::OFFBAND_UI_SLOT_GET ||
                                sub == offband::OFFBAND_UI_SLOT_SET ||
                                sub == offband::OFFBAND_UI_CHTUNE_GET ||
                                sub == offband::OFFBAND_UI_CHTUNE_SET ||
                                sub == offband::OFFBAND_UI_EVTONE_GET ||
                                sub == offband::OFFBAND_UI_EVTONE_SET ||
                                sub == offband::OFFBAND_UI_TUNE_PLAY ||
                                sub == offband::OFFBAND_UI_SLOT_READ);
    // #1788: the screen settings, gated on a UI whose screens honor them
    // (OFFBAND_CAP2_SCREEN_SETTINGS).
    const bool is_screen_sub = (sub == offband::OFFBAND_UI_SCREEN_GET ||
                                sub == offband::OFFBAND_UI_TEXT_SET ||
                                sub == offband::OFFBAND_UI_SCROFF_SET ||
                                sub == offband::OFFBAND_UI_TZ_SET ||
                                sub == offband::OFFBAND_UI_BATT_SET);
    // #1791: GPS mode needs GPS, nothing else -- its own gate, matching OFFBAND_CAP2_GPS_MODE.
    const bool is_gps_sub    = (sub == offband::OFFBAND_UI_GPS_GET ||
                                sub == offband::OFFBAND_UI_GPS_SET);
    const bool is_matrix_sub = (sub == offband::OFFBAND_UI_MATRIX_GET ||
                                sub == offband::OFFBAND_UI_MATRIX_SET);
    // #542 B1: indicator sub-codes, gated on their own capability (not the buzzer).
    const bool is_display_sub = (sub == offband::OFFBAND_UI_DISPLAY_GET ||
                                 sub == offband::OFFBAND_UI_DISPLAY_SET);
    const bool is_led_sub     = (sub == offband::OFFBAND_UI_LED_GET ||
                                 sub == offband::OFFBAND_UI_LED_SET);
    // #606: per-channel notification mode. Buzzer-gated like the scope above, and
    // deliberately NOT part of is_tune_sub: the mode lives on the channel record and the
    // decision is made in the mesh layer, so it needs no tone engine. A board with a
    // buzzer but fixed melodies still has per-channel modes.
    const bool is_chnotify_sub = (sub == offband::OFFBAND_UI_CHNOTIFY_GET ||
                                  sub == offband::OFFBAND_UI_CHNOTIFY_SET);
    // #1990: rotation rides the same INDICATORS capability as display/LED.
    const bool is_rotation_sub = (sub == offband::OFFBAND_UI_ROTATION_GET ||
                                  sub == offband::OFFBAND_UI_ROTATION_SET);
#ifndef PIN_BUZZER
    if (is_scope_sub || is_chnotify_sub) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = offband::OFFBAND_UI_ERR;
      out_frame[2] = offband::OFFBAND_UI_ERR_NO_BUZZER;
      _serial->writeFrame(out_frame, 3);
      return;
    }
#endif
#ifndef PIN_USER_BTN
    if (is_matrix_sub) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = offband::OFFBAND_UI_ERR;
      out_frame[2] = offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION;
      _serial->writeFrame(out_frame, 3);
      return;
    }
#endif
    // #542 B1: display needs a display; led needs a controllable LED. Both are now
    // runtime questions (#2068) -- like FEM LNA, and unlike the compile-time gate this
    // used to be. Same NO_BUZZER-style typed error so the client shows WHY, not a bare
    // illegal-arg.
    // #1990: rotation joins display here -- no screen at all is reason 6, the same
    // answer a mode SET gets. "Cannot rotate" is a DIFFERENT condition (reason 10),
    // checked below, and only reachable on a build that has a display.
    //
    // #2068: RUNTIME, not `#ifndef DISPLAY_CLASS`. The macro is defined on boards whose
    // DISPLAY_CLASS is NullDisplayDriver -- a stub whose begin() returns false and is
    // marked "not present" -- so the compile-time gate let a display SET through on 15
    // variants that have no screen. It was then persisted to flash and echoed as the
    // stored value, which reads as success: the #1992 defect, on a different path.
    // `_has_display` is main.cpp's own answer (`disp != NULL`, and `disp` is only set
    // when `display.begin()` returned true), so it is the one signal that already knows
    // a stub from a screen.
    if (offband::refusesDisplaySubCode(_has_display) && (is_display_sub || is_rotation_sub)) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = offband::OFFBAND_UI_ERR;
      out_frame[2] = offband::OFFBAND_UI_ERR_UNSUPPORTED_INDICATOR;
      _serial->writeFrame(out_frame, 3);
      return;
    }
    // #1990: a display that exists but cannot be rotated. Runtime, not compile-time:
    // the same firmware image serves boards whose drivers differ, so the live driver
    // is the only thing that can answer. Refusing here is what keeps the no-op
    // default on AbstractUITask honest -- see #1992 for what a silent accept costs.
    if (is_rotation_sub && !(_ui && _ui->displaySupportsRotation())) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = offband::OFFBAND_UI_ERR;
      out_frame[2] = offband::OFFBAND_UI_ERR_NO_ROTATION;
      _serial->writeFrame(out_frame, 3);
      return;
    }
    if (is_led_sub && offband::refusesLedSubCode(board.canControlLed())) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = offband::OFFBAND_UI_ERR;
      out_frame[2] = offband::OFFBAND_UI_ERR_UNSUPPORTED_INDICATOR;
      _serial->writeFrame(out_frame, 3);
      return;
    }
#if ENV_INCLUDE_GPS != 1
    if (is_gps_sub) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = offband::OFFBAND_UI_ERR;
      out_frame[2] = offband::OFFBAND_UI_ERR_NO_GPS;
      _serial->writeFrame(out_frame, 3);
      return;
    }
#endif
    // One refusal shape for everything #1788 adds below: [0xC5][0x7F][reason].
    auto ui_err = [&](uint8_t reason) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = offband::OFFBAND_UI_ERR;
      out_frame[2] = reason;
      _serial->writeFrame(out_frame, 3);
    };
    offband::ToneEngine* tones = nullptr;
#ifdef PIN_BUZZER
    if (_ui != NULL) tones = _ui->toneEngine();
#endif
    if (is_tune_sub && tones == nullptr) {
#ifdef PIN_BUZZER
      ui_err(offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION);   // a buzzer, fixed melodies
#else
      ui_err(offband::OFFBAND_UI_ERR_NO_BUZZER);
#endif
      return;
    }
    AbstractUITask::ScreenSettings screen = {};
    if (is_screen_sub && (_ui == NULL || !_ui->clientScreenSettings(screen))) {
      ui_err(offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION);
      return;
    }
    (void)is_scope_sub; (void)is_matrix_sub; (void)is_display_sub; (void)is_led_sub;
    (void)is_gps_sub; (void)is_tune_sub; (void)is_screen_sub; (void)tones;
    (void)is_chnotify_sub;
{
#ifdef PIN_BUZZER
    // #1478: the custom tune slots, through the UI's tune engine (#1788). The engine and
    // its assembly buffer live in the UI, so a board without a buzzer pays nothing.
    if (sub == offband::OFFBAND_UI_SLOT_GET) {
      if (len < 3) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      const uint8_t slot = cmd_frame[2];
      uint8_t tune_len = 0;
      char name[16];
      if (!tones->slotInfo(slot, tune_len, name, sizeof(name))) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);   // a slot index past the eight
        return;
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = slot;
      out_frame[3] = tune_len;
      // Four header bytes plus the name. Capped against the TRANSPORT rather than the
      // buffer: BLE silently clips a frame longer than its MTU (#450/#453), and the
      // pre-negotiation floor is 20 bytes, so a 12-character name is the most that can
      // ever be promised here. maxFramePayload floors at 0, so this cannot underflow.
      const size_t room = _serial->maxFramePayload(4);
      size_t n = 0;
      while (name[n] != 0 && n < room && n < sizeof(name) - 1) n++;
      memcpy(&out_frame[4], name, n);
      _serial->writeFrame(out_frame, 4 + n);
      return;
    }
    if (sub == offband::OFFBAND_UI_SLOT_SET) {
      // [0xC5][0x0A][slot][offset][more][bytes...] -- five header bytes, the rest payload.
      if (len < 5) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      const uint8_t slot = cmd_frame[2];
      const uint8_t offset = cmd_frame[3];
      const bool more = cmd_frame[4] != 0;
      uint8_t accepted = 0;
      const uint8_t r = tones->feedSlot(slot, offset, more, &cmd_frame[5],
                                        (size_t)(len - 5), accepted);
      // Accepted (0) and Complete (1) are progress. A step error -- BadOffset (2) or
      // BadSlot (3) -- answers with the offset the device expects NEXT, so a client that
      // lost a frame can resume or restart knowing where it stands rather than guessing.
      // TooLong and BadByte are the client's own data being wrong, so they stay
      // MALFORMED: there is nothing to resume toward.
      if (r == 2 || r == 3) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_SLOT_OFFSET;
        out_frame[3] = accepted;
        _serial->writeFrame(out_frame, 4);
        return;
      }
      if (r > 1) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_MALFORMED;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      MESH_DEBUG_PRINTLN("[0xC5] tune slot %d <- %d bytes at %d, more=%d, r=%d",
                         (int)slot, (int)(len - 5), (int)offset, (int)more, (int)r);
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = slot;
      out_frame[3] = accepted;
      _serial->writeFrame(out_frame, 4);
      return;
    }
    // #1788: a slot's whole tune, read back in chunks so a client can edit what is there
    // rather than only replace it. Sized against the TRANSPORT, like SLOT_GET's name.
    if (sub == offband::OFFBAND_UI_SLOT_READ) {
      if (len < 4 || cmd_frame[2] >= offband::kSlotCount) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      char tune[offband::kMaxRtttl + 1];
      const size_t tune_len = tones->slotText(cmd_frame[2], tune, sizeof(tune));
      size_t n = 0;
      bool more = false;
      if (!offband::slotReadChunk(tune_len, cmd_frame[3], _serial->maxFramePayload(5), n,
                                  more)) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);   // an offset past the end
        return;
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = cmd_frame[2];
      out_frame[3] = cmd_frame[3];
      out_frame[4] = more ? 1 : 0;
      memcpy(&out_frame[5], &tune[cmd_frame[3]], n);
      _serial->writeFrame(out_frame, 5 + n);
      return;
    }
    // #1788: one event's tune -- DM, channel, room, new contact, ack, sent -- as the Tones
    // screen sets it. The reply carries the stored byte (0xFF = nothing chosen) and the
    // tune that actually plays, so a client can say "Default (Kerplop)".
    if (sub == offband::OFFBAND_UI_EVTONE_GET || sub == offband::OFFBAND_UI_EVTONE_SET) {
      const bool is_set = (sub == offband::OFFBAND_UI_EVTONE_SET);
      if (len < (is_set ? 4 : 3)) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      if (is_set) {
        // The event picker's rule, and nothing else: a named builtin or a filled slot.
        // It has no Default row, so neither does the wire.
        if (!tones->setEventTone(cmd_frame[2], cmd_frame[3])) {
          ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
          return;
        }
        savePrefs();
      }
      uint8_t stored = 0, effective = 0;
      if (!tones->eventTone(cmd_frame[2], stored, effective)) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      if (is_set) {
        MESH_DEBUG_PRINTLN("[0xC5] event %d tune -> %d via client", (int)cmd_frame[2],
                           (int)stored);
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = cmd_frame[2];
      out_frame[3] = stored;
      out_frame[4] = effective;
      _serial->writeFrame(out_frame, 5);
      return;
    }
    // #1788: an audition, as the picker plays one when the selection moves. Preview
    // priority, so it can never cut off a notification; the result says why nothing
    // played, so a client can say "sound is off" instead of appearing to do nothing.
    if (sub == offband::OFFBAND_UI_TUNE_PLAY) {
      if (len < 3 || !offband::tuneIdOffered(cmd_frame[2]) || !tones->listed(cmd_frame[2])) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = cmd_frame[2];
      out_frame[3] = (uint8_t)tones->preview(cmd_frame[2]);
      _serial->writeFrame(out_frame, 4);
      return;
    }
    // #1789: one channel's own tune. A keyboardless badge sets this from its conversation
    // picker; this is the same choice for a client. setChannelTune is the one writer, and
    // the picker's rule decides what is accepted: Default, a named builtin, or a FILLED
    // slot -- the picker skips empty ones, so the wire does too. Refused rather than
    // corrected: storing a different tune in place of the one asked for is a silent lie.
    if (sub == offband::OFFBAND_UI_CHTUNE_GET || sub == offband::OFFBAND_UI_CHTUNE_SET) {
      const bool is_set = (sub == offband::OFFBAND_UI_CHTUNE_SET);
      ChannelDetails ch;
      const bool ok = len >= (is_set ? 4 : 3) && getChannel(cmd_frame[2], ch) && ch.name[0] != 0 &&
                      (!is_set || (offband::channelTuneSettable(cmd_frame[3]) &&
                                   (cmd_frame[3] == offband::kChannelTuneUnset ||
                                    tones->listed(offband::decodeChannelTune(cmd_frame[3]))) &&
                                   setChannelTune(cmd_frame[2], cmd_frame[3]) &&
                                   getChannel(cmd_frame[2], ch)));
      if (!ok) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      if (is_set) {
        MESH_DEBUG_PRINTLN("[0xC5] channel %d tune -> stored %d via client",
                           (int)cmd_frame[2], (int)ch.tune);
      }
      // Reply what is stored, re-read after the write, never an echo of the request.
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = cmd_frame[2];
      out_frame[3] = ch.tune;
      _serial->writeFrame(out_frame, 4);
      return;
    }
    // #606: the per-channel notification mode, addressed by slot and stored on the same
    // channel record. Mirrors CHTUNE above deliberately -- same validation, and the reply
    // is the value RE-READ after the write rather than an echo, so a client always
    // renders what the device holds rather than what it asked for.
    //
    // No tone-engine dependency: unlike CHTUNE this decides WHETHER the radio sounds,
    // not what it sounds like, so a buzzer with fixed melodies still has modes.
    if (sub == offband::OFFBAND_UI_CHNOTIFY_GET || sub == offband::OFFBAND_UI_CHNOTIFY_SET) {
      const bool is_set = (sub == offband::OFFBAND_UI_CHNOTIFY_SET);
      ChannelDetails ch;
      const bool ok = len >= (is_set ? 4 : 3) && getChannel(cmd_frame[2], ch) && ch.name[0] != 0 &&
                      (!is_set || (offband::channelNotifySettable(cmd_frame[3]) &&
                                   setChannelNotify(cmd_frame[2], cmd_frame[3]) &&
                                   getChannel(cmd_frame[2], ch)));
      if (!ok) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      if (is_set) {
        // On a screenless board caplog is the only record that a client changed this.
        MESH_DEBUG_PRINTLN("[0xC5] channel %d notify -> stored %d via client",
                           (int)cmd_frame[2], (int)ch.notify);
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = cmd_frame[2];
      out_frame[3] = ch.notify;
      _serial->writeFrame(out_frame, 4);
      return;
    }
#endif  // PIN_BUZZER
    // #1994: THE CAPABILITY ADVERT. One request, the whole list.
    //
    // This is where Offband stops announcing itself inside upstream's device-info frame.
    // Six features had announced themselves by appending a byte there and incrementing
    // UPSTREAM's FIRMWARE_VER_CODE (ver codes 18..23), and three then independently
    // computed "the next free byte" as offset 87 -- each correct in isolation, because
    // that frame is built by out_frame[i++] with no declared layout. A position clash
    // there is a plausible wrong number with no error raised on either side.
    //
    // A TAG'S PRESENCE IS THE CAPABILITY. No bitmap: the tags already answer "is this
    // supported", so a bitmap beside them would be a second source of truth for one
    // question. A board that lacks a feature OMITS its tag; it does not send a zero.
    //
    // Values are NOT carried here. A client reads them through each feature's own
    // sub-code, which is what keeps this frame small enough to be one round trip. The
    // single exception is ACK_CAPACITY, which has no sub-code of its own.
    //
    // Contract: docs/offband_info_frame_contract.md. Registry: OFFBAND_INFO_TAG_* in
    // OffbandConfigProtocol.h. Tag order MUST ascend -- InfoAdvert enforces it, because the
    // resume cursor names a tag and an unordered advert would make the cursor silently drop
    // records. Since #2214 the order is not maintained here at all: it is the statement
    // order of buildInfoPlan() in helpers/OffbandInfoPlan.h, which the host suite asserts
    // ascending over every combination of inputs. A NEW TAG GOES IN THERE, at its numeric
    // position. Appending one to the end of a list is the mistake that shipped in 1.7.1.
    if (sub == offband::OFFBAND_UI_INFO_GET) {
      // The writer mirrors the CONTINUE tag rather than including the companion-only
      // protocol header; tie the two so a drift breaks the build, not the behaviour.
      static_assert(offband::InfoAdvert::kInfoTagContinue == offband::OFFBAND_INFO_TAG_CONTINUE,
                    "advert CONTINUE tag drifted from the protocol registry");

      // len counts the whole command frame: [0]=0xC5, [1]=sub, optional [2]=cursor.
      // Anything longer is malformed. A ZERO-PAYLOAD request is also what a client uses
      // to probe: an older device answers ERR_MALFORMED from the terminal arm below, and
      // reason 5 is unambiguous as "not implemented" only for a zero-payload request,
      // because a known sub-code with a short payload returns the same reason.
      if (len > 3) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      const uint8_t cursor = (len == 3) ? cmd_frame[2] : 0;

      // [0],[1] are the header; the rest is the record area. Transport-aware, never a
      // constant: maxFramePayload() reports the 20-byte MIN_ATT_MTU floor until BLE
      // negotiates and ~244 after.
      const size_t cap = _serial->maxFramePayload(2);
      if (cap < offband::kInfoMinCapacity) {
        // Below the floor neither a record nor the CONTINUE announcing its absence fits,
        // and an EMPTY advert is a confident claim that the device has no capabilities.
        // Refusing is the only honest answer. Unreachable on any real link.
        //
        // NOT ERR_MALFORMED, deliberately. The contract tells a client that reason 5 in
        // reply to a zero-payload request means "this device predates the advert", at
        // which point it falls back to the old absolute offsets and stops asking. A
        // capacity shortfall answered with reason 5 would therefore be misdiagnosed as
        // old firmware -- permanently, on a device that supports the advert perfectly
        // well. The request is well formed; the transport cannot carry the answer.
        ui_err(offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION);
        return;
      }

      // #2214: the tag list and its ORDER live in helpers/OffbandInfoPlan.h, and the five
      // mirrored tag values are tied to this registry so a drift breaks the build. They
      // used to be five `if` blocks right here, appended to as tags were claimed, and that
      // is how 1.7.1 went out emitting 0x01, 0x02, 0x04, 0x05, 0x03: add() refuses a
      // non-ascending tag and returns false, this call site discarded the return, and every
      // board with a display or a controllable LED sent an advert with ACK_CAPACITY missing
      // and no CONTINUE record saying so.
      static_assert(offband::kPlanTagChanNotify == offband::OFFBAND_INFO_TAG_CHAN_NOTIFY &&
                    offband::kPlanTagDisplayRotation == offband::OFFBAND_INFO_TAG_DISPLAY_ROTATION &&
                    offband::kPlanTagAckCapacity == offband::OFFBAND_INFO_TAG_ACK_CAPACITY &&
                    offband::kPlanTagDisplayControl == offband::OFFBAND_INFO_TAG_DISPLAY_CONTROL &&
                    offband::kPlanTagLedControl == offband::OFFBAND_INFO_TAG_LED_CONTROL &&
                    offband::kPlanTagDmIntro == offband::OFFBAND_INFO_TAG_DM_INTRO &&
                    offband::kPlanTagConference == offband::OFFBAND_INFO_TAG_CONFERENCE &&
                    offband::kPlanTagAlertOutput == offband::OFFBAND_INFO_TAG_ALERT_OUTPUT,
                    "advert plan tags drifted from the protocol registry");

      offband::InfoPlanInputs inputs;
#ifdef PIN_BUZZER
      // #606: per-channel notification modes, gated on the buzzer like the device-wide
      // scope -- a board that cannot sound must not offer the control. PIN_BUZZER is a
      // build flag, not a part that is fitted; the permissiveness is deliberate and the
      // reason is at the caps2 CHAN_NOTIFY bit.
      inputs.buzzer_fitted = true;
#endif
      // #1990: emitted only where the UI can actually rotate, so a fixed-orientation
      // display omits the tag rather than claiming a capability it will refuse.
      inputs.supports_rotation = (_ui != NULL && _ui->displaySupportsRotation());
      // #2068: display control and LED control are SEPARATE capabilities (#2067 claimed the
      // tags). One caps2 bit answered both, so a board with a working screen and an
      // uncontrollable LED advertised LED control and then refused the write -- owner-seen
      // on a T096, a T1000-E and a QCC badge (#2065).
      //
      // `_has_display` rather than `#ifdef DISPLAY_CLASS`: NullDisplayDriver satisfies the
      // macro on 15 variants while reporting no screen. `canControlLed()` is the board's
      // own answer, and #2075 is what widened it past the two Heltec V4 classes.
      inputs.has_display = _has_display;
      inputs.can_control_led = board.canControlLed();
      // #1001: outstanding-ACK capacity, carrying its byte by the contract's one exception
      // -- one byte, fixed for the build, no sub-code of its own to read it from. This
      // replaces the byte feat/994-delivery-observability put at offset 87, and needs no
      // FIRMWARE_VER_CODE bump: the tag's presence is the version.
      inputs.ack_capacity = (uint8_t)EXPECTED_ACK_TABLE_SIZE;
      // #2331 (Feature #2327): this radio sends and accepts single-key DM introductions and,
      // once the client opts in with 0xC5 0x1F, pushes 0xC5 0x20/0x21. Every companion.
      // Same tag (0x09), same place on the wire as when it was added after the plan; #2642
      // moved it into the plan so the tag above it is checked for order with the rest.
      inputs.dm_intro = true;
      // #2642: the Queen City Con switch, readable and settable over 0x23/0x24.
      inputs.conference_switch = (_ui != NULL && _ui->hasConferenceSwitch());
      // #2855: the alert output, readable and settable over 0x26/0x27, on a board with both
      // sound and a motor.
      inputs.alert_output = hasAlertOutput();

      offband::InfoAdvert advert(&out_frame[2], cap);
      offband::InfoRecord plan[offband::kInfoPlanMax];
      const size_t planned = offband::buildInfoPlan(inputs, plan);
      const offband::InfoPlanOutcome outcome =
          offband::writeInfoPlan(advert, plan, planned, cursor);

      if (outcome == offband::InfoPlanOutcome::Misordered) {
        // add() refused a record while there was still room: a non-ascending tag, a zero
        // tag, or a null value. All plan bugs, none of them anything the client did, and
        // all of them excluded exhaustively by test_offband_info_plan over every
        // combination of inputs -- so this is unreachable rather than merely unlikely.
        //
        // It is still answered, because the alternative is what shipped: an advert that is
        // quietly one record short with nothing announcing it. Refusing is wrong in a way
        // the client can see. Same reason code as the capacity cases below, and not
        // MALFORMED for the same reason -- reason 5 to a zero-payload request is the
        // contract's "this device predates the advert", and a client told that stops asking
        // and falls back to the old absolute offsets permanently.
        ui_err(offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION);
        return;
      }
      const size_t area = advert.finish();
      if (outcome == offband::InfoPlanOutcome::Stalled) {
        // Nothing fit at this capacity, so there is no cursor worth sending: a CONTINUE
        // here would name a tag the device refuses again at the same capacity, and a
        // client following the contract would re-request from it forever. Raising the
        // capacity floor does not prevent this -- records vary in length, so any floor
        // that admits a 2-byte flag can still stall on a 3-byte one. Same reason code as
        // the floor check above, and for the same reason it is not MALFORMED.
        ui_err(offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION);
        return;
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      _serial->writeFrame(out_frame, 2 + area);
      return;
    }
    // #1788: the screen settings -- both text sizes, Screen off, time zone, and the
    // battery's full point -- through the UI, whose setters carry the screens' own rules.
    // Every reply is the whole set, re-read after any write, so a client always renders
    // what the device holds.
    if (is_screen_sub) {
      bool ok = true;
      if (sub == offband::OFFBAND_UI_TEXT_SET) {
        ok = len >= 4 && cmd_frame[2] <= 1 &&
             _ui->clientSetTextSize(cmd_frame[2] == 1, cmd_frame[3]);
      } else if (sub == offband::OFFBAND_UI_SCROFF_SET) {
        uint16_t secs = 0;
        if (len >= 4) memcpy(&secs, &cmd_frame[2], 2);
        ok = len >= 4 && _ui->clientSetScreenOff(secs);
      } else if (sub == offband::OFFBAND_UI_TZ_SET) {
        ok = len >= 3 && _ui->clientSetTimeZone(cmd_frame[2]);
      } else if (sub == offband::OFFBAND_UI_BATT_SET) {
        if (len < 3 || cmd_frame[2] > 1) {
          ok = false;
        } else if (cmd_frame[2] == 0) {
          ok = _ui->clientClearBattFull();
        } else {
          // The Battery screen's two refusals, as their own reasons, so a client can say
          // which way the reading was wrong rather than just "no".
          const uint8_t r = _ui->clientPinBattFull();
          if (r == 1) { ui_err(offband::OFFBAND_UI_ERR_BATT_TOO_HIGH); return; }
          if (r == 2) { ui_err(offband::OFFBAND_UI_ERR_BATT_NOT_CHARGED); return; }
          ok = (r == 0);
        }
      }
      if (!ok || !_ui->clientScreenSettings(screen)) {
        ui_err(offband::OFFBAND_UI_ERR_MALFORMED);
        return;
      }
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = screen.nav_text;
      out_frame[3] = screen.msg_text;
      memcpy(&out_frame[4], &screen.screen_stored, 2);
      memcpy(&out_frame[6], &screen.screen_secs, 2);
      out_frame[8] = screen.tz;
      memcpy(&out_frame[9], &screen.batt_stored, 2);
      memcpy(&out_frame[11], &screen.batt_full, 2);
      out_frame[13] = screen.batt_pinned;
      _serial->writeFrame(out_frame, 14);   // under the 20-byte BLE floor
      return;
    }
#if ENV_INCLUDE_GPS == 1
    // #1791: GPS mode and the Power-save interval. setGpsMode is the badge's GPS screen's
    // own writer, so a client choice and an on-device choice take the same path: both
    // fields written together, saved once, the power machine re-armed.
    if (sub == offband::OFFBAND_UI_GPS_GET || sub == offband::OFFBAND_UI_GPS_SET) {
      if (sub == offband::OFFBAND_UI_GPS_SET) {
        uint8_t reason = 0;
        if (len < 7 || !offband::isValidGpsMode(cmd_frame[2])) {
          reason = offband::OFFBAND_UI_ERR_MALFORMED;
        } else if (cmd_frame[2] == (uint8_t)offband::GpsMode::PowerSave &&
                   !gpsPowerSaveAvailable()) {
          // The screen does not offer a mode nothing drives; neither does the wire.
          reason = offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION;
        }
        if (reason != 0) {
          out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
          out_frame[1] = offband::OFFBAND_UI_ERR;
          out_frame[2] = reason;
          _serial->writeFrame(out_frame, 3);
          return;
        }
        uint32_t want_s;
        memcpy(&want_s, &cmd_frame[3], 4);
        _prefs.gps_ps_interval_s = offband::gpsPsIntervalForWrite(want_s);
        setGpsMode((offband::GpsMode)cmd_frame[2], "client app (0xC5)");   // saves both fields once
        MESH_DEBUG_PRINTLN("[0xC5] gps mode -> %d, ps interval %lu s via client",
                           (int)gpsMode(), (unsigned long)_prefs.gps_ps_interval_s);
      }
      // The resolved mode for display, and the stored byte beside it: picking Off leaves
      // the stored byte alone, so it is the only way a client can show what turning GPS
      // back on will return to. Activity and the wait left are what tell "backed off,
      // next try in 48 min" apart from a fault. 14 bytes: under the 20-byte BLE floor.
      const uint32_t wait_s = gpsWaitRemainingS();
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = (uint8_t)gpsMode();
      out_frame[3] = _prefs.gps_mode;
      out_frame[4] = gpsPowerSaveAvailable() ? 1 : 0;
      out_frame[5] = (uint8_t)gpsActivity();
      memcpy(&out_frame[6], &_prefs.gps_ps_interval_s, 4);
      memcpy(&out_frame[10], &wait_s, 4);
      _serial->writeFrame(out_frame, 14);
      return;
    }
#endif
    if (sub == offband::OFFBAND_UI_SCOPE_GET) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = _prefs.notify_scope;
      _serial->writeFrame(out_frame, 3);
      return;
    }
    if (sub == offband::OFFBAND_UI_SCOPE_SET && len >= 3) {
      uint8_t want = cmd_frame[2];
      if (want >= NOTIFY_SCOPE_COUNT) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_MALFORMED;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      // #2855: the SET's work is setNotifyScope(), shared with every other writer.
      // Reply the STORED state rather than echoing the request, so a rejected or
      // clamped value shows the client the truth instead of a silent lie.
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = setNotifyScope(want);
      _serial->writeFrame(out_frame, 3);
      return;
    }
    if (sub == offband::OFFBAND_UI_MATRIX_GET) {
      // mask: which actions this BOARD can do. #474 requires the client render the
      // device-reported set, never a hardcoded list.
#ifdef ENV_INCLUDE_GPS
      const bool has_gps = true;
#else
      const bool has_gps = false;
#endif
#ifdef PIN_BUZZER
      const bool has_sound = true;
#else
      const bool has_sound = false;
#endif
      // #2855: the rule is NodePrefs.h's buttonActionMask(), host-tested.
      const uint8_t mask = offband::buttonActionMask(has_gps, has_sound, hasAlertOutput());
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = mask;
      out_frame[3] = OFFBAND_UI_SEQ_COUNT;
      uint8_t k = 4;
      for (uint8_t s = 0; s < OFFBAND_UI_SEQ_COUNT; s++) {
        out_frame[k++] = s;
        out_frame[k++] = _prefs.button_actions[s];
      }
      _serial->writeFrame(out_frame, k);
      return;
    }
    if (sub == offband::OFFBAND_UI_MATRIX_SET && len >= 4) {
      uint8_t seq = cmd_frame[2];
      uint8_t action = cmd_frame[3];
      if (seq >= OFFBAND_UI_SEQ_COUNT) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_UNKNOWN_SEQUENCE;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      if (action >= OFFBAND_UI_ACTION_COUNT) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION;
        _serial->writeFrame(out_frame, 3);
        return;
      }
#ifndef ENV_INCLUDE_GPS
      if (action == OFFBAND_UI_ACTION_GPS_TOGGLE) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_NO_GPS;
        _serial->writeFrame(out_frame, 3);
        return;
      }
#endif
      // #2855: the cycle-alert action only where the alert output exists.
      if (action == OFFBAND_UI_ACTION_CYCLE_ALERT && !hasAlertOutput()) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_UNSUPPORTED_ACTION;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      if (_prefs.button_actions[seq] != action) {
        _prefs.button_actions[seq] = action;
        savePrefs();
      }
      // #509: a reassignment is a durable config change with no visible confirmation
      // on a screenless board -- log it.
      MESH_DEBUG_PRINTLN("[0xC5] button seq=%d -> action=%d", (int)seq, (int)action);
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = seq;
      out_frame[3] = _prefs.button_actions[seq];
      _serial->writeFrame(out_frame, 4);
      return;
    }
    // #542 B1: OLED mode (0 auto, 1 always-on, 2 always-off). Gated above on whether a
    // display actually came up (#2068), not on DISPLAY_CLASS -- a stub driver satisfies
    // that macro, and this path persists to flash and echoes the stored value, so a board
    // with no screen used to read a SET back as success.
    if (sub == offband::OFFBAND_UI_DISPLAY_GET) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = _prefs.ui_display_mode;
      _serial->writeFrame(out_frame, 3);
      return;
    }
    if (sub == offband::OFFBAND_UI_DISPLAY_SET && len >= 3) {
      uint8_t want = cmd_frame[2];
      if (want > 2) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_MALFORMED;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      // Persist only on a real change -- a client control bound to onChange can emit a
      // SET burst; an unconditional savePrefs() would put that burst on flash.
      if (_prefs.ui_display_mode != want) {
        _prefs.ui_display_mode = want;
        savePrefs();
      }
      if (_ui) _ui->setDisplayMode(want);   // apply live
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = _prefs.ui_display_mode;   // echo stored value
      _serial->writeFrame(out_frame, 3);
      return;
    }
    // #1990: display rotation, degrees 0/180. Both paths are only reached on a build
    // with a display whose live driver reports rotation support -- the gates above
    // have already answered reason 6 (no display) and reason 10 (cannot rotate).
    if (sub == offband::OFFBAND_UI_ROTATION_GET) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      // Report what the display is actually set to, not what was last asked for.
      out_frame[2] = _ui->displayRotation();
      _serial->writeFrame(out_frame, 3);
      return;
    }
    if (sub == offband::OFFBAND_UI_ROTATION_SET && len >= 3) {
      const uint8_t want = cmd_frame[2];
      if (!offband::isValidUiRotation(want)) {
        out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
        out_frame[1] = offband::OFFBAND_UI_ERR;
        out_frame[2] = offband::OFFBAND_UI_ERR_MALFORMED;
        _serial->writeFrame(out_frame, 3);
        return;
      }
      // Persist beside ui_display_mode in NodePrefs rather than through
      // DisplayConfigProvider (#370). The provider looked like the natural home --
      // it owns `display.rotation` for the observer and calls itself role-neutral --
      // but its persistence is `#ifdef ARDUINO` -> <Preferences.h>, which is ESP32
      // only. Calling it from here would be a LINK ERROR on every nRF52 companion
      // (RAK4631, T1000-E, the badge), all of which have screens. NodePrefs/DataStore
      // is already universal and is where this setting's sibling lives.
      //
      // Known consequence, recorded on #1990: on a companion-observer build the 0xC0
      // `display.rotation` key still writes the provider's own NVS, so the two stores
      // can disagree across a reboot. At RUNTIME there is one truth either way,
      // because every read below reports the live display -- which is what the
      // contract actually requires.
      if (_prefs.ui_display_rotation != want) {
        _prefs.ui_display_rotation = want;
        savePrefs();
      }
      _ui->requestRotation(want);            // apply live
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = _ui->displayRotation();  // echo APPLIED value, not the request
      _serial->writeFrame(out_frame, 3);
      return;
    }
    // #542 B1: status/traffic LED. Gated above on board.canControlLed().
    if (sub == offband::OFFBAND_UI_LED_GET) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = _prefs.ui_led_enabled ? 1 : 0;
      _serial->writeFrame(out_frame, 3);
      return;
    }
    if (sub == offband::OFFBAND_UI_LED_SET && len >= 3) {
      uint8_t want = cmd_frame[2] ? 1 : 0;
      if (_prefs.ui_led_enabled != want) {
        _prefs.ui_led_enabled = want;
        savePrefs();
      }
      board.setLedEnabled(want != 0);   // apply live
      out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
      out_frame[1] = sub;
      out_frame[2] = _prefs.ui_led_enabled ? 1 : 0;
      _serial->writeFrame(out_frame, 3);
      return;
    }
    // Unknown sub-code -> typed error, never a silent fall-through.
    out_frame[0] = offband::RESP_CODE_OFFBAND_DEVICE_UI;
    out_frame[1] = offband::OFFBAND_UI_ERR;
    out_frame[2] = offband::OFFBAND_UI_ERR_MALFORMED;
    _serial->writeFrame(out_frame, 3);
    return;
}
  }
  if (cmd_frame[0] == offband::CMD_OFFBAND_FEM_LNA && len >= 2) {
    uint8_t sub = cmd_frame[1];
    if (!board.canControlLoRaFemLna()) {
      writeErrFrame(ERR_CODE_UNSUPPORTED_CMD);
    } else if (sub == offband::OFFBAND_FEM_LNA_SET && len >= 3) {
      // Persist ONLY on an actual change: a client slider bound to onChange can emit
      // a burst of SETs, and an unconditional savePrefs() would put that burst
      // straight onto flash. The hardware apply stays unconditional so a pref that
      // already matches still re-asserts the FEM state (cheap, and self-healing).
      uint8_t new_val = cmd_frame[2] ? 1 : 0;           // normalise: any non-zero = on
      if (_prefs.radio_fem_rxgain != new_val) {
        _prefs.radio_fem_rxgain = new_val;
        savePrefs();                                    // survives reboot, like the CLI path
      }
      board.setLoRaFemLnaEnabled(_prefs.radio_fem_rxgain != 0);
      // Reply the POST-APPLY hardware state rather than echoing the request, so a set
      // the FEM refuses shows the client the truth instead of a silent lie.
      out_frame[0] = offband::RESP_CODE_OFFBAND_FEM_LNA; out_frame[1] = sub;
      out_frame[2] = board.isLoRaFemLnaEnabled() ? 1 : 0;
      _serial->writeFrame(out_frame, 3);
    } else if (sub == offband::OFFBAND_FEM_LNA_GET) {
      out_frame[0] = offband::RESP_CODE_OFFBAND_FEM_LNA; out_frame[1] = sub;
      out_frame[2] = board.isLoRaFemLnaEnabled() ? 1 : 0;
      _serial->writeFrame(out_frame, 3);
    } else {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    }
    return;
  }
  if (cmd_frame[0] == CMD_DEVICE_QUERY && len >= 2) { // sent when app establishes connection
    app_target_ver = cmd_frame[1];                    // which version of protocol does app understand

    int i = 0;
    out_frame[i++] = RESP_CODE_DEVICE_INFO;
    out_frame[i++] = FIRMWARE_VER_CODE;
    out_frame[i++] = MAX_CONTACTS / 2;   // v3+
    out_frame[i++] = MAX_GROUP_CHANNELS; // v3+
    memcpy(&out_frame[i], &_prefs.ble_pin, 4);
    i += 4;
    memset(&out_frame[i], 0, 12);
    strcpy((char *)&out_frame[i], FIRMWARE_BUILD_DATE);
    i += 12;
    StrHelper::strzcpy((char *)&out_frame[i], board.getManufacturerName(), 40);
    i += 40;
    // #154/#1391/#2383: the version the client shows in its "Firmware" row. The
    // macro IS the composed OB-first string ("1.7.1-1.17.0"), so this field, the
    // CLI (`ver`/`version`) and the observer's MQTT payload cannot disagree --
    // there is no helper any of them can be built without calling.
    //
    // The 20 here is load-bearing and known to the build: scripts/offband_version.py
    // fails the build if the composed string would not fit, rather than letting it
    // truncate into something that reads like a real version. Widen both together.
    StrHelper::strzcpy((char *)&out_frame[i], FIRMWARE_VERSION, 20);  // #154
    i += 20;
    out_frame[i++] = _prefs.isRepeatEn() ? 1 : 0;   // v9+
    out_frame[i++] = _prefs.path_hash_mode;  // v10+
    // F4 (#163): Offband capability byte. bit0 = WIFI_OBSERVER_SUPPORT -- the
    // config command's backend (wifi_observer) is compiled in. Additive: pre-v14
    // clients read a shorter frame and never see it; v14+ clients gate the Observer
    // config category on this bit (version code alone can't tell observer-in from
    // observer-out builds). 0 on non-observer node types -> no config at all.
    uint8_t offband_caps = 0;
#ifdef OFFBAND_OBSERVER
    offband_caps |= offband::OFFBAND_CAP_WIFI_OBSERVER;
#endif
    offband_caps |= offband::OFFBAND_CAP_BLOCK;  // #241: block list always present on the companion
    // #298: FEM LNA control is PER-UNIT, not per-model -- on Heltec V4 it depends on
    // which FEM chip the runtime probe found, so two V4s can legitimately differ.
    // Deriving the bit from the board keeps the client off model/version guessing.
    if (board.canControlLoRaFemLna()) offband_caps |= offband::OFFBAND_CAP_FEM_LNA;
    offband_caps |= offband::OFFBAND_CAP_CAPLOG;  // #427: caplog is always compiled into the companion
    out_frame[i++] = offband_caps;           // v14+
    // #298: current FEM LNA state (v16+), so the client renders the toggle on connect
    // without a 0xC3 GET round trip. Appended UNCONDITIONALLY -- the frame layout must
    // stay fixed for a given version code; the cap bit above, not this byte's presence,
    // is what tells the client whether to show the control. Reads 0 when not capable.
    out_frame[i++] = board.isLoRaFemLnaEnabled() ? 1 : 0;   // v16+
    // #508: SECOND capability byte. Byte 1 (offset 82) is exhausted -- see the
    // canonical allocation table in OffbandConfigProtocol.h.
    //
    // POSITION IS DELIBERATE: this goes at the END of the frame, NOT adjacent to
    // byte 1. The client reads both byte 1 and the FEM LNA state at FIXED absolute
    // offsets (meshcore-client meshcore_connector.dart parseOffbandCaps -> frame[82],
    // parseFemLnaState -> frame[83]). Inserting here-adjacent would shift the FEM
    // state to 84 and every shipped client would read a capability bitmask as the
    // LNA toggle state. Byte 1 stays at 82, FEM state stays at 83, byte 2 is 84.
    //
    // Appended UNCONDITIONALLY, same rule as the FEM byte above: the frame layout is
    // fixed for a given version code, and capability is signalled by BITS, never by a
    // byte's presence. Ships all-zero -- this change establishes the byte only; #509
    // and #510 allocate the first bits from it. Pre-v18 clients read a shorter frame
    // and never see it.
    uint8_t offband_caps2 = 0;
#ifdef PIN_BUZZER
    // #510: only advertise notification scope where the device can actually sound.
    // Gated on the hardware, same principle as OFFBAND_CAP_FEM_LNA above -- a client
    // must never render a control that cannot do anything on this board.
    offband_caps2 |= offband::OFFBAND_CAP2_NOTIFY_SCOPE;
    // #1788: tunes -- slots, event and channel tunes, auditions -- wherever the UI plays
    // through the tune engine. Asked of the UI rather than inferred from the pin: a buzzer
    // behind a UI that still plays fixed melodies must not be offered controls it ignores.
    if (_ui != NULL && _ui->toneEngine() != nullptr) offband_caps2 |= offband::OFFBAND_CAP2_TUNES;
#endif
    {
      // #1788: the screen settings, wherever the UI's screens honor them.
      AbstractUITask::ScreenSettings probe;
      if (_ui != NULL && _ui->clientScreenSettings(probe)) {
        offband_caps2 |= offband::OFFBAND_CAP2_SCREEN_SETTINGS;
      }
    }
#if ENV_INCLUDE_GPS == 1
    // #1791: GPS mode and the Power-save interval. Needs GPS and nothing else.
    offband_caps2 |= offband::OFFBAND_CAP2_GPS_MODE;
#endif
#ifdef PIN_USER_BTN
    // #509: button-action matrix. Gated on the BUTTON, not the buzzer -- reassigning
    // a press needs something to press. These are independent capabilities and a
    // board may have either without the other.
    offband_caps2 |= offband::OFFBAND_CAP2_BUTTON_MATRIX;
#endif
    // #542 B1: led/display indicator control. Independent of NOTIFY_SCOPE so a
    // buzzer-less display board still gets the control.
    //
    // #2068: this bit answers display control and LED control with ONE answer, which is
    // why it is now the COARSE answer and the 0x1C tags are the precise one. It was
    // `#ifdef DISPLAY_CLASS` -> always set, and the macro is defined on 15 variants whose
    // DISPLAY_CLASS is NullDisplayDriver, so boards with no screen and no controllable LED
    // claimed indicator control and refused every write (#2065).
    //
    // Kept rather than retired, deliberately -- contract section 4 would retire a migrated
    // bit, but radios on 1.7.0 and earlier answer the advert WITHOUT the new tags, so a
    // tags-only client would hide display control on a working Heltec V4. The bit is the
    // compatibility answer for firmware that predates this change; where the tags are
    // present they win. Same precedence shape as CHAN_NOTIFY.
    if (offband::indicatorsCapabilityBit(_has_display, board.canControlLed())) {
      offband_caps2 |= offband::OFFBAND_CAP2_INDICATORS;
    }
    // #611: on-air packet-hash query (0xC6). No hardware dependency -- it only needs
    // the channel-send path, which every companion build has -- so unlike the bits
    // above this is advertised unconditionally.
    offband_caps2 |= offband::OFFBAND_CAP2_PKT_HASH;
#ifdef PIN_BUZZER
    // #606: per-channel notification mode. Gated on the buzzer, like NOTIFY_SCOPE --
    // a board that cannot sound must not offer a per-channel notify control. The
    // storage is on the channel record, so this needs nothing of the UI.
    //
    // PIN_BUZZER IS A BUILD FLAG, NOT A PART THAT IS FITTED, AND THAT IS DELIBERATE.
    // One image serves both QCC badge kinds. On the pyramid badge BZ1, the MUTE switch,
    // the keyboard and the OLED are unpopulated positions on the same PCB, and the
    // buzzer is MEANT to be soldered on -- there are buzzers at Queen City Con for
    // exactly that. So an unfitted buzzer is a temporary state, and gating this bit on
    // it would mean a badge that stays silent after its owner solders one on.
    //
    // Do not "fix" this by compiling the capability out, adding a pyramid env, or
    // probing for the part. Owner's call, and it already settled once: on a
    // keyboard-less pyramid the per-channel mode is a CLIENT setting, and the firmware
    // advertises and honors it regardless of what is populated.
    offband_caps2 |= offband::OFFBAND_CAP2_CHAN_NOTIFY;
#endif
    out_frame[i++] = offband_caps2;          // v18+
    // #542 B1: current indicator state, so the client renders the toggles on connect
    // with no extra GET round-trip (the FEM-LNA precedent). Appended UNCONDITIONALLY.
    out_frame[i++] = _prefs.ui_led_enabled;   // v21+
    out_frame[i++] = _prefs.ui_display_mode;  // v21+
    //
    // THE FRAME ENDS HERE, AND NOTHING MAY BE APPENDED TO IT AGAIN (#1994, contract §2).
    //
    // An earlier version of this code added an offband_caps BYTE 3 at offset 87, reasoning
    // that byte 2's last bit was spent so the byte should be added now rather than leaving
    // the next feature to extend the frame under pressure. The reasoning was sound and the
    // conclusion was wrong: TWO other features were computing the same "next free byte" at
    // the same time -- #1001's outstanding-ACK capacity and display rotation's withdrawn
    // first contract -- each correct in isolation, because this frame is assembled by
    // out_frame[i++] with no declared layout, so "next free" is unanswerable from the
    // merged tree and gives a different answer per branch.
    //
    // Worse than the clash: byte 1 of this frame is UPSTREAM's FIRMWARE_VER_CODE, and
    // upstream uses it to discriminate upstream's own fields. Every Offband byte from 82
    // onward was announced by incrementing upstream's counter (ver codes 18..23). The day
    // upstream ships one field and bumps their code, one number means two things and every
    // Offband offset shifts under every deployed client at once -- and a client reading a
    // plausible wrong number at a fixed offset does not error.
    //
    // Capabilities now live in the 0xC5 0x1C advert, which is Offband's own namespace and
    // cannot collide on position; a value gets its own sub-code. Bytes 82-86 stay exactly
    // as they are so no shipped client changes behaviour, and migrating them off upstream's
    // frame is a separate, later effort. scripts/check_wire_allocations.py fails the build
    // if anything is appended here, scanning unmerged branches and worktrees because that
    // is where all three colliding claims lived.
    _serial->writeFrame(out_frame, i);
  } else if (cmd_frame[0] == CMD_APP_START &&
             len >= 8) { // sent when app establishes connection, respond with node ID
    //  cmd_frame[1..7]  reserved future
    char *app_name = (char *)&cmd_frame[8];
    cmd_frame[len] = 0; // make app_name null terminated
    MESH_DEBUG_PRINTLN("App %s connected", app_name);
    // #2330: the 0xC5 0x20/0x21 opt-in belongs to a connection. A new session starts with
    // it off, so a stock client connecting after an Offband one is never sent them.
    // #2924: only this client's. Another one that opted in keeps its notices.
    _intro_clients.set(_cmd_src, false);
    if (!_intro_clients.any()) _intro_inbound.setSignal(false);   // #2494: nothing queued for the last client is sent
    _intro_sync_reoffer.reset();      // #2493: this connection's first sync re-offers

    // #178: a reconnect (the client's connect-thrash) can land here mid-stream.
    // Emit the in-flight stream's terminator BEFORE clearing it, so the client's
    // contact / settings read completes instead of hanging forever on an END that
    // never comes. Guarded -> a normal first connect (no stream in flight) is a
    // no-op. Best-effort: if the BLE send queue is full the terminator may drop
    // (no worse than today). Terminator byte sequences mirror the stream's own EOF
    // paths (END_OF_CONTACTS line ~2593, VIEW_END/BROKERS_END in offbandStreamDrain).
    // #1917: only the connecting client's own streams. Another client connecting
    // must not cut off a sync that belongs to someone else.
    // #1891: a stream stopped when this client left moments ago is owed its end too.
    if (ownedByCaller(_iter_owner) && (_iter_started || _iter_cut.take(millis(), STREAM_STALL_ABORT_MS))) {
      uint8_t end[5];
      end[0] = RESP_CODE_END_OF_CONTACTS;
      memcpy(&end[1], &_most_recent_lastmod, 4);
      _serial->writeFrame(end, 5);
      MESH_DEBUG_PRINTLN("APP_START mid-stream: sent END_OF_CONTACTS terminator (#178)");
      _iter_started = false; // stop any left-over ContactsIterator
    }
    // #241: terminate an in-flight block-LIST for the (re)connecting client (#178 pattern)
    if (ownedByCaller(_blk_owner) && (_blk_listing || _blk_cut.take(millis(), STREAM_STALL_ABORT_MS))) {
      uint8_t h[3] = { offband::RESP_CODE_OFFBAND_BLOCK, offband::OFFBAND_BLOCK_LIST, 0xFE };
      _serial->writeFrame(h, 3);
      _blk_listing = false;
      MESH_DEBUG_PRINTLN("APP_START mid-stream: sent block-LIST END terminator (#241)");
    }
    // #396: terminate an in-flight caplog download for the (re)connecting client
    if (ownedByCaller(_caplog_owner) && (_caplog_streaming || _caplog_cut.take(millis(), STREAM_STALL_ABORT_MS))) {
      uint8_t h[2] = { RESP_CODE_OFFBAND_CAPLOG, CAPLOG_SUB_END };
      _serial->writeFrame(h, 2);
      if (_caplog_streaming) meshLogSetEnabled(_caplog_resume);   // resume capture if it was on
      _caplog_streaming = false;
      MESH_DEBUG_PRINTLN("APP_START mid-stream: sent caplog END terminator (#396)");
    }
#ifdef OFFBAND_OBSERVER
    if (ownedByCaller(_ob_owner)) {
      if (_ob_cut.take(millis(), STREAM_STALL_ABORT_MS)) _ob_stream = _ob_cut_stream;
      if (_ob_stream == OB_STREAM_VIEW) {
        uint8_t h[2] = { offband::RESP_CODE_OFFBAND_CONFIG, offband::OCFG_R_VIEW_END };
        _serial->writeFrame(h, 2);
        MESH_DEBUG_PRINTLN("APP_START mid-stream: sent VIEW_END terminator (#178)");
      } else if (_ob_stream == OB_STREAM_BROKERS) {
        uint8_t h[2] = { offband::RESP_CODE_OFFBAND_CONFIG, offband::OCFG_R_BROKERS_END };
        _serial->writeFrame(h, 2);
        MESH_DEBUG_PRINTLN("APP_START mid-stream: sent BROKERS_END terminator (#178)");
      }
      _ob_stream = OB_STREAM_NONE; // F8 (#169): drop any in-flight config-response stream
    }
#endif
    // #1891: a client that connects again has given up on what it was signing.
    if (sign_data && ownedByCaller(_sign_owner)) {
      free(sign_data);
      sign_data = NULL;
    }
    int i = 0;
    out_frame[i++] = RESP_CODE_SELF_INFO;
    out_frame[i++] = ADV_TYPE_CHAT; // what this node Advert identifies as (maybe node's pronouns too?? :-)
    out_frame[i++] = _prefs.tx_power_dbm;
    out_frame[i++] = MAX_LORA_TX_POWER;
    memcpy(&out_frame[i], self_id.pub_key, PUB_KEY_SIZE);
    i += PUB_KEY_SIZE;

    int32_t lat, lon;
    lat = (sensors.node_lat * 1000000.0);
    lon = (sensors.node_lon * 1000000.0);
    memcpy(&out_frame[i], &lat, 4);
    i += 4;
    memcpy(&out_frame[i], &lon, 4);
    i += 4;
    out_frame[i++] = _prefs.multi_acks; // new v7+
    out_frame[i++] = _prefs.advert_loc_policy;
    out_frame[i++] = (_prefs.telemetry_mode_env << 4) | (_prefs.telemetry_mode_loc << 2) |
                     (_prefs.telemetry_mode_base); // v5+
    out_frame[i++] = _prefs.manual_add_contacts;

    uint32_t freq = _prefs.freq * 1000;
    memcpy(&out_frame[i], &freq, 4);
    i += 4;
    uint32_t bw = _prefs.bw * 1000;
    memcpy(&out_frame[i], &bw, 4);
    i += 4;
    out_frame[i++] = _prefs.sf;
    out_frame[i++] = _prefs.cr;

    int tlen = strlen(_prefs.node_name); // revisit: UTF_8 ??
    memcpy(&out_frame[i], _prefs.node_name, tlen);
    i += tlen;
    _serial->writeFrame(out_frame, i);
  } else if (cmd_frame[0] == CMD_SEND_TXT_MSG && len >= 14) {
    int i = 1;
    uint8_t txt_type = cmd_frame[i++];
    uint8_t attempt = cmd_frame[i++];
    uint32_t msg_timestamp;
    memcpy(&msg_timestamp, &cmd_frame[i], 4);
    i += 4;
    uint8_t *pub_key_prefix = &cmd_frame[i];
    i += 6;
    ContactInfo *recipient = lookupContactByPubKey(pub_key_prefix, 6);
    if (recipient && (txt_type == TXT_TYPE_PLAIN || txt_type == TXT_TYPE_CLI_DATA)) {
      char *text = (char *)&cmd_frame[i];
      int tlen = len - i;
      text[tlen] = 0; // ensure null
      bool flood = false;
      uint32_t expected_ack = 0, est_timeout = 0;
      if (cmdSendDirect(*recipient, msg_timestamp, attempt, text, txt_type == TXT_TYPE_CLI_DATA, &flood,
                        &expected_ack, &est_timeout) != offband::gui::CmdResult::Ok) {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      } else {
        out_frame[0] = RESP_CODE_SENT;
        out_frame[1] = flood ? 1 : 0;
        memcpy(&out_frame[2], &expected_ack, 4);
        memcpy(&out_frame[6], &est_timeout, 4);
        _serial->writeFrame(out_frame, 10);
#ifdef OFFBAND_SENT_TONE_ON_CLIENT_SEND
        // #1958: a board with no screen that sends still confirms a send. A client's own
        // retries come back with attempt > 0 and stay quiet; CLI data is not a message.
        if (_ui && attempt == 0 && txt_type == TXT_TYPE_PLAIN) _ui->notify(UIEventType::sent);
#endif
      }
    } else {
      writeErrFrame(recipient == NULL
                        ? ERR_CODE_NOT_FOUND
                        : ERR_CODE_UNSUPPORTED_CMD); // unknown recipient, or unsupported TXT_TYPE_*
    }
  } else if (cmd_frame[0] == CMD_SEND_CHANNEL_TXT_MSG) { // send GroupChannel text msg
    int i = 1;
    uint8_t txt_type = cmd_frame[i++]; // should be TXT_TYPE_PLAIN
    uint8_t channel_idx = cmd_frame[i++];
    uint32_t msg_timestamp;
    memcpy(&msg_timestamp, &cmd_frame[i], 4);
    i += 4;
    const char *text = (char *)&cmd_frame[i];

#ifdef OFFBAND_OBSERVER_BLE_COMPANION
    // Plan 3 Task 10 intercept (Strycher/LoRa#272): slot 40 is
    // the system CLI channel. Route the message into the local
    // CLI passthrough instead of broadcasting it over LoRa.
    // Reply is enqueued and posted back on the same slot via
    // RESP_CODE_CHANNEL_MSG_RECV_V3 from systemChannelDrain().
    if (channel_idx == offband::kSystemChannelSlot &&
        txt_type == TXT_TYPE_PLAIN) {
      size_t text_len = (len > (size_t)i) ? (len - (size_t)i) : 0;
      if (offband::systemChannelInterceptMsg(text, text_len)) {
        writeOKFrame();
      } else {
        writeErrFrame(ERR_CODE_BAD_STATE);
      }
      return;
    }
#endif

    if (txt_type != TXT_TYPE_PLAIN) {
      writeErrFrame(ERR_CODE_UNSUPPORTED_CMD);
    } else {
      // The reply stays a bare writeOKFrame(), unchanged for stock/alternate clients.
      if (cmdSendChannel(channel_idx, msg_timestamp, text, len - i) == offband::gui::CmdResult::Ok) {
        writeOKFrame();
#ifdef OFFBAND_SENT_TONE_ON_CLIENT_SEND
        if (_ui) _ui->notify(UIEventType::sent);   // #1958
#endif
      } else {
        writeErrFrame(ERR_CODE_NOT_FOUND); // bad channel_idx
      }
    }
  } else if (cmd_frame[0] == CMD_SEND_CHANNEL_DATA) { // send GroupChannel datagram
    if (len < 4) {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
      return;
    }
    int i = 1;
    uint8_t channel_idx = cmd_frame[i++];
    uint8_t path_len = cmd_frame[i++];

    // validate path len, allowing 0xFF for flood
    if (!mesh::Packet::isValidPathLen(path_len) && path_len != OUT_PATH_UNKNOWN) {
      MESH_DEBUG_PRINTLN("CMD_SEND_CHANNEL_DATA invalid path size: %d", path_len);
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
      return;
    }

    // parse provided path if not flood
    uint8_t path[MAX_PATH_SIZE];
    if (path_len != OUT_PATH_UNKNOWN) {
      i += mesh::Packet::writePath(path, &cmd_frame[i], path_len);
    }

    uint16_t data_type = ((uint16_t)cmd_frame[i]) | (((uint16_t)cmd_frame[i + 1]) << 8);
    i += 2;
    const uint8_t *payload = &cmd_frame[i];
    int payload_len = (len > (size_t)i) ? (int)(len - i) : 0;

    ChannelDetails channel;
    if (!getChannel(channel_idx, channel)) {
      writeErrFrame(ERR_CODE_NOT_FOUND); // bad channel_idx
    } else if (data_type == DATA_TYPE_RESERVED) {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    } else if (payload_len > MAX_CHANNEL_DATA_LENGTH) {
      MESH_DEBUG_PRINTLN("CMD_SEND_CHANNEL_DATA payload too long: %d > %d",
                         (int)payload_len, (int)MAX_CHANNEL_DATA_LENGTH);
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    } else if (sendGroupData(channel.channel, path, path_len, data_type, payload, payload_len)) {
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_TABLE_FULL);
    }
  } else if (cmd_frame[0] == CMD_GET_CONTACTS) { // get Contact list
    if (_iter_started) {
      writeErrFrame(ERR_CODE_BAD_STATE); // iterator is currently busy
    } else {
      if (len >= 5) { // has optional 'since' param
        memcpy(&_iter_filter_since, &cmd_frame[1], 4);
      } else {
        _iter_filter_since = 0;
      }

      uint8_t reply[5];
      reply[0] = RESP_CODE_CONTACTS_START;
      uint32_t count = getNumContacts(); // total, NOT filtered count
      memcpy(&reply[1], &count, 4);
      _serial->writeFrame(reply, 5);

      // start iterator
      _iter = startContactsIterator();
      _iter_started = true;
      _iter_owner = _cmd_src;   // #1917: the drain replies to this client
      _iter_cut.clear();
      _most_recent_lastmod = 0;
      _has_pending_contact = false;          // #1283 (D1): no carry-over between syncs
      _contacts_last_progress = millis();    // the clock the stall abort measures from
      // #1316: always compiled, so an abandonment report on a STOCK build can say how
      // far the sync actually got. `count` is exactly what the START frame promised.
      _contacts_declared = count;
      _contacts_sent = 0;
      _contacts_filtered = 0;
#if defined(OFFBAND_CONTACT_STREAM_COUNTERS) && OFFBAND_CONTACT_STREAM_COUNTERS
      csReset(count);   // #1299: `count` is exactly what the START frame promised
#endif
    }
  } else if (cmd_frame[0] == CMD_SET_ADVERT_NAME && len >= 2) {
    int nlen = len - 1;
    if (nlen > sizeof(_prefs.node_name) - 1) nlen = sizeof(_prefs.node_name) - 1; // max len
    memcpy(_prefs.node_name, &cmd_frame[1], nlen);
    _prefs.node_name[nlen] = 0; // null terminator
    savePrefs();
    writeOKFrame();
  } else if (cmd_frame[0] == CMD_SET_ADVERT_LATLON && len >= 9) {
    int32_t lat, lon, alt = 0;
    memcpy(&lat, &cmd_frame[1], 4);
    memcpy(&lon, &cmd_frame[5], 4);
    if (len >= 13) {
      memcpy(&alt, &cmd_frame[9], 4); // for FUTURE support
    }
    if (lat <= 90 * 1E6 && lat >= -90 * 1E6 && lon <= 180 * 1E6 && lon >= -180 * 1E6) {
      sensors.node_lat = ((double)lat) / 1000000.0;
      sensors.node_lon = ((double)lon) / 1000000.0;
      savePrefs();
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG); // invalid geo coordinate
    }
  } else if (cmd_frame[0] == CMD_GET_DEVICE_TIME) {
    uint8_t reply[5];
    reply[0] = RESP_CODE_CURR_TIME;
    uint32_t now = getRTCClock()->getCurrentTime();
    memcpy(&reply[1], &now, 4);
    _serial->writeFrame(reply, 5);
  } else if (cmd_frame[0] == CMD_SET_DEVICE_TIME && len >= 5) {
    uint32_t secs;
    memcpy(&secs, &cmd_frame[1], 4);
    cmdSetTime(secs);
    writeOKFrame();
  } else if (cmd_frame[0] == CMD_SEND_SELF_ADVERT) {
    // optional param (1 = flood, 0 = zero hop)
    if (cmdSendAdvert(len >= 2 && cmd_frame[1] == 1) == offband::gui::CmdResult::Ok) {
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_TABLE_FULL);
    }
  } else if (cmd_frame[0] == CMD_RESET_PATH && len >= 1 + 32) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (recipient) {
      cmdResetPath(*recipient);
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // unknown contact
    }
  } else if (cmd_frame[0] == CMD_ADD_UPDATE_CONTACT && len >= 1 + 32 + 2 + 1) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    uint32_t last_mod = getRTCClock()->getCurrentTime();  // fallback value if not present in cmd_frame
    if (recipient) {
      updateContactFromFrame(*recipient, last_mod, cmd_frame, len);
      recipient->lastmod = last_mod;
      dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);
      writeOKFrame();
      releaseHeldIntros(*recipient);   // #2330: no-op unless something is held from them
    } else {
      ContactInfo contact;
      updateContactFromFrame(contact, last_mod, cmd_frame, len);
      contact.lastmod = last_mod;
      contact.sync_since = 0;
      // #2242: the client asked for THIS contact -- a typed public key, a pick from
      // discovered contacts, a scanned card. A full table gives up its oldest
      // non-favourite rather than refusing the operator, and an eviction is reported
      // to the client as PUSH_CODE_CONTACT_DELETED by onContactOverwrite().
      // #2327 B4 (owner ruling 2026-12-02): adding a held introduction's sender is the
      // accept, and on a full table it gives up the oldest non-favourite REPEATER, never
      // a chat contact, which may have a DM ACK in flight (#1492).
      const offband::contacts::AddIntent intent =
          _held_intros.countFrom(pub_key) > 0 ? offband::contacts::AddIntent::Introduction
                                              : offband::contacts::AddIntent::Operator;
      // Epic Z (#2633): the GUI's accept runs this same add. It answers OK itself, before
      // the held messages are released.
      if (!addContactAndRelease(contact, intent, AddReply::Ok)) writeErrFrame(ERR_CODE_TABLE_FULL);
    }
  } else if (cmd_frame[0] == CMD_REMOVE_CONTACT) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (recipient && removeContact(*recipient)) {
      _store->deleteBlobByKey(pub_key, PUB_KEY_SIZE);
#ifdef OFFBAND_GUI
      _gui_metrics.contacts.forget(pub_key);
      // The removal shifted every later record; an add in the same save
      // window would hide that from the count check (#1458).
      if (_contacts_save.active()) {
        _contacts_save_count = getTotalContactSlots();
        _store->beginContactsSave();
        _contacts_save.restart(_contacts_save_count);
      }
#endif
      dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // not found, or unable to remove
    }
  } else if (cmd_frame[0] == CMD_SHARE_CONTACT) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (recipient) {
      if (cmdShareContact(*recipient) == offband::gui::CmdResult::Ok) {
        writeOKFrame();
      } else {
        writeErrFrame(ERR_CODE_TABLE_FULL); // unable to send
      }
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND);
    }
  } else if (cmd_frame[0] == CMD_GET_CONTACT_BY_KEY) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *contact = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (contact) {
      writeContactRespFrame(RESP_CODE_CONTACT, *contact);
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // not found
    }
  } else if (cmd_frame[0] == CMD_EXPORT_CONTACT) {
    if (len < 1 + PUB_KEY_SIZE) {
      // export SELF
      mesh::Packet* pkt;
      if (_prefs.advert_loc_policy == ADVERT_LOC_NONE) {
        pkt = createSelfAdvert(_prefs.node_name);
      } else {
        pkt = createSelfAdvert(_prefs.node_name, sensors.node_lat, sensors.node_lon);
      }
      if (pkt) {
        pkt->header |= ROUTE_TYPE_FLOOD; // would normally be sent in this mode

        out_frame[0] = RESP_CODE_EXPORT_CONTACT;
        uint8_t out_len = pkt->writeTo(&out_frame[1]);
        releasePacket(pkt); // undo the obtainNewPacket()
        _serial->writeFrame(out_frame, out_len + 1);
      } else {
        writeErrFrame(ERR_CODE_TABLE_FULL); // Error
      }
    } else {
      uint8_t *pub_key = &cmd_frame[1];
      ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
      uint8_t out_len;
      if (recipient && (out_len = exportContact(*recipient, &out_frame[1])) > 0) {
        out_frame[0] = RESP_CODE_EXPORT_CONTACT;
        _serial->writeFrame(out_frame, out_len + 1);
      } else {
        writeErrFrame(ERR_CODE_NOT_FOUND); // not found
      }
    }
  } else if (cmd_frame[0] == CMD_IMPORT_CONTACT && len > 2 + 32 + 64) {
    if (importContact(&cmd_frame[1], len - 1)) {
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    }
  } else if (cmd_frame[0] == CMD_SYNC_NEXT_MESSAGE) {
    int out_len;
    if ((out_len = getFromOfflineQueue(out_frame)) > 0) {
      _serial->writeFrame(out_frame, out_len);
#ifdef DISPLAY_CLASS
      if (_ui) _ui->msgRead(offline_queue_len);
#endif
    } else {
      out_frame[0] = RESP_CODE_NO_MORE_MESSAGES;
      _serial->writeFrame(out_frame, 1);
    }
  } else if (cmd_frame[0] == CMD_SET_RADIO_PARAMS) {
    int i = 1;
    uint32_t freq;
    memcpy(&freq, &cmd_frame[i], 4);
    i += 4;
    uint32_t bw;
    memcpy(&bw, &cmd_frame[i], 4);
    i += 4;
    uint8_t sf = cmd_frame[i++];
    uint8_t cr = cmd_frame[i++];
    uint8_t repeat = 0;  // default - false
    if (len > i) {
      repeat = cmd_frame[i++];   // FIRMWARE_VER_CODE  9+
    }

    if (cmdSetRadio(freq, bw, sf, cr, repeat != 0) == offband::gui::CmdResult::Ok) {
      MESH_DEBUG_PRINTLN("OK: CMD_SET_RADIO_PARAMS: f=%d, bw=%d, sf=%d, cr=%d", freq, bw, (uint32_t)sf,
                         (uint32_t)cr);
      writeOKFrame();
    } else {
      MESH_DEBUG_PRINTLN("Error: CMD_SET_RADIO_PARAMS: f=%d, bw=%d, sf=%d, cr=%d", freq, bw, (uint32_t)sf,
                         (uint32_t)cr);
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    }
  } else if (cmd_frame[0] == CMD_SET_RADIO_TX_POWER) {
    if (cmdSetTxPower((int8_t)cmd_frame[1]) != offband::gui::CmdResult::Ok) {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    } else {
      writeOKFrame();
    }
  } else if (cmd_frame[0] == CMD_SET_TUNING_PARAMS) {
    int i = 1;
    uint32_t rx, af;
    memcpy(&rx, &cmd_frame[i], 4);
    i += 4;
    memcpy(&af, &cmd_frame[i], 4);
    i += 4;
    _prefs.rx_delay_base = ((float)rx) / 1000.0f;
    _prefs.airtime_factor = ((float)af) / 1000.0f;
    savePrefs();
    writeOKFrame();
  } else if (cmd_frame[0] == CMD_GET_TUNING_PARAMS) {
    uint32_t rx = _prefs.rx_delay_base * 1000, af = _prefs.airtime_factor * 1000;
    int i = 0;
    out_frame[i++] = RESP_CODE_TUNING_PARAMS;
    memcpy(&out_frame[i], &rx, 4); i += 4;
    memcpy(&out_frame[i], &af, 4); i += 4;
    _serial->writeFrame(out_frame, i);
  } else if (cmd_frame[0] == CMD_SET_OTHER_PARAMS) {
    _prefs.manual_add_contacts = cmd_frame[1];
    if (len >= 3) {
      _prefs.telemetry_mode_base = cmd_frame[2] & 0x03; // v5+
      _prefs.telemetry_mode_loc = (cmd_frame[2] >> 2) & 0x03;
      _prefs.telemetry_mode_env = (cmd_frame[2] >> 4) & 0x03;

      if (len >= 4) {
        _prefs.advert_loc_policy = cmd_frame[3];
        if (len >= 5) {
          _prefs.multi_acks = cmd_frame[4];
        }
      }
    }
    savePrefs();
    writeOKFrame();
  } else if (cmd_frame[0] == CMD_SET_PATH_HASH_MODE && cmd_frame[1] == 0 && len >= 3) {
    if (cmdSetPathHashMode(cmd_frame[2]) != offband::gui::CmdResult::Ok) {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    } else {
      writeOKFrame();
    }
  } else if (cmd_frame[0] == CMD_REBOOT && memcmp(&cmd_frame[1], "reboot", 6) == 0) {
    cmdReboot();
  } else if (cmd_frame[0] == CMD_GET_BATT_AND_STORAGE) {
    uint8_t reply[11];
    int i = 0;
    reply[i++] = RESP_CODE_BATT_AND_STORAGE;
    uint16_t battery_millivolts = board.getBattMilliVolts();
    uint32_t used = _store->getStorageUsedKb();
    uint32_t total = _store->getStorageTotalKb();
    memcpy(&reply[i], &battery_millivolts, 2); i += 2;
    memcpy(&reply[i], &used, 4); i += 4;
    memcpy(&reply[i], &total, 4); i += 4;
    _serial->writeFrame(reply, i);
  } else if (cmd_frame[0] == CMD_EXPORT_PRIVATE_KEY) {
#if ENABLE_PRIVATE_KEY_EXPORT
    uint8_t reply[65];
    reply[0] = RESP_CODE_PRIVATE_KEY;
    self_id.writeTo(&reply[1], 64);
    _serial->writeFrame(reply, 65);
#else
    writeDisabledFrame();
#endif
  } else if (cmd_frame[0] == CMD_IMPORT_PRIVATE_KEY && len >= 65) {
#if ENABLE_PRIVATE_KEY_IMPORT
    if (!mesh::LocalIdentity::validatePrivateKey(&cmd_frame[1])) {
        writeErrFrame(ERR_CODE_ILLEGAL_ARG); // invalid key
    } else {
        mesh::LocalIdentity identity;
        identity.readFrom(&cmd_frame[1], 64);
        if (_store->saveMainIdentity(identity)) {
          self_id = identity;
          writeOKFrame();
          // re-load contacts, to invalidate ecdh shared_secrets
          resetContacts();
          _store->loadContacts(this);
        } else {
          writeErrFrame(ERR_CODE_FILE_IO_ERROR);
        }
    }
#else
    writeDisabledFrame();
#endif
  } else if (cmd_frame[0] == CMD_SEND_RAW_DATA && len >= 6) {
    int i = 1;
    int8_t path_len = cmd_frame[i++];
    if (path_len >= 0 && i + path_len + 4 <= len) { // minimum 4 byte payload
      uint8_t *path = &cmd_frame[i];
      i += path_len;
      auto pkt = createRawData(&cmd_frame[i], len - i);
      if (pkt) {
        sendDirect(pkt, path, path_len);
        writeOKFrame();
      } else {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      }
    } else {
      writeErrFrame(ERR_CODE_UNSUPPORTED_CMD); // flood, not supported (yet)
    }
  } else if (cmd_frame[0] == CMD_SEND_LOGIN && len >= 1 + PUB_KEY_SIZE) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    char *password = (char *)&cmd_frame[1 + PUB_KEY_SIZE];
    cmd_frame[len] = 0; // ensure null terminator in password
    if (recipient) {
      bool flood = false;
      uint32_t tag = 0, est_timeout = 0;
      if (cmdLogin(*recipient, password, &flood, &tag, &est_timeout) != offband::gui::CmdResult::Ok) {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      } else {
        out_frame[0] = RESP_CODE_SENT;
        out_frame[1] = flood ? 1 : 0;
        memcpy(&out_frame[2], &tag, 4);
        memcpy(&out_frame[6], &est_timeout, 4);
        _serial->writeFrame(out_frame, 10);
      }
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // contact not found
    }
  } else if (cmd_frame[0] == CMD_SEND_ANON_REQ && len > 1 + PUB_KEY_SIZE) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    ContactInfo anon;
    if (recipient == NULL) { // FIRMWARE_VER_CODE 13+,  allow non-contact requests
      memset(&anon, 0, sizeof(anon));
      memcpy(anon.id.pub_key, pub_key, PUB_KEY_SIZE);
      anon.out_path_len = 0;   // default to zero-hop direct
      anon.type = ADV_TYPE_NONE;  // unknown
      anon.lastmod = getRTCClock()->getCurrentTime();

      if (addContact(anon)) recipient = &anon;
    }
    uint8_t *data = &cmd_frame[1 + PUB_KEY_SIZE];
    if (recipient) {
      uint32_t tag, est_timeout;
      int result = sendAnonReq(*recipient, data, len - (1 + PUB_KEY_SIZE), tag, est_timeout);
      if (result == MSG_SEND_FAILED) {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      } else {
        clearPendingReqs();
        pending_req = tag; // match this to onContactResponse()
        out_frame[0] = RESP_CODE_SENT;
        out_frame[1] = (result == MSG_SEND_SENT_FLOOD) ? 1 : 0;
        memcpy(&out_frame[2], &tag, 4);
        memcpy(&out_frame[6], &est_timeout, 4);
        _serial->writeFrame(out_frame, 10);
      }
    } else {
      writeErrFrame(ERR_CODE_TABLE_FULL); // contacts full
    }
  } else if (cmd_frame[0] == CMD_SEND_STATUS_REQ && len >= 1 + PUB_KEY_SIZE) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (recipient) {
      bool flood = false;
      uint32_t tag = 0, est_timeout = 0;
      if (cmdStatusReq(*recipient, &flood, &tag, &est_timeout) != offband::gui::CmdResult::Ok) {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      } else {
        out_frame[0] = RESP_CODE_SENT;
        out_frame[1] = flood ? 1 : 0;
        memcpy(&out_frame[2], &tag, 4);
        memcpy(&out_frame[6], &est_timeout, 4);
        _serial->writeFrame(out_frame, 10);
      }
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // contact not found
    }
  } else if (cmd_frame[0] == CMD_SEND_PATH_DISCOVERY_REQ && cmd_frame[1] == 0 && len >= 2 + PUB_KEY_SIZE) {
    uint8_t *pub_key = &cmd_frame[2];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (recipient) {
      bool flood = false;
      uint32_t tag = 0, est_timeout = 0;
      if (cmdPathDiscovery(*recipient, &flood, &tag, &est_timeout) != offband::gui::CmdResult::Ok) {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      } else {
        out_frame[0] = RESP_CODE_SENT;
        out_frame[1] = flood ? 1 : 0;
        memcpy(&out_frame[2], &tag, 4);
        memcpy(&out_frame[6], &est_timeout, 4);
        _serial->writeFrame(out_frame, 10);
      }
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // contact not found
    }
  } else if (cmd_frame[0] == CMD_SEND_TELEMETRY_REQ && len >= 4 + PUB_KEY_SIZE) {  // can deprecate, in favour of CMD_SEND_BINARY_REQ
    uint8_t *pub_key = &cmd_frame[4];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (recipient) {
      uint32_t tag, est_timeout;
      int result = sendRequest(*recipient, REQ_TYPE_GET_TELEMETRY_DATA, tag, est_timeout);
      if (result == MSG_SEND_FAILED) {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      } else {
        clearPendingReqs();
        pending_telemetry = tag; // match this in onContactResponse()
        out_frame[0] = RESP_CODE_SENT;
        out_frame[1] = (result == MSG_SEND_SENT_FLOOD) ? 1 : 0;
        memcpy(&out_frame[2], &tag, 4);
        memcpy(&out_frame[6], &est_timeout, 4);
        _serial->writeFrame(out_frame, 10);
      }
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // contact not found
    }
  } else if (cmd_frame[0] == CMD_SEND_TELEMETRY_REQ && len == 4) {  // 'self' telemetry request
    telemetry.reset();
    telemetry.addVoltage(TELEM_CHANNEL_SELF, (float)board.getBattMilliVolts() / 1000.0f);
    float temperature = board.getMCUTemperature();
    if(!isnan(temperature)) { // Supported boards with built-in temperature sensor. ESP32-C3 may return NAN
      telemetry.addTemperature(TELEM_CHANNEL_SELF, temperature); // Built-in MCU Temperature
    }

    // query other sensors -- target specific
    sensors.querySensors(0xFF, telemetry);

    int i = 0;
    out_frame[i++] = PUSH_CODE_TELEMETRY_RESPONSE;
    out_frame[i++] = 0; // reserved
    memcpy(&out_frame[i], self_id.pub_key, 6);
    i += 6; // pub_key_prefix
    uint8_t tlen = telemetry.getSize();
    memcpy(&out_frame[i], telemetry.getBuffer(), tlen);
    i += tlen;
    _serial->writeFrame(out_frame, i);
  } else if (cmd_frame[0] == CMD_SEND_BINARY_REQ && len >= 2 + PUB_KEY_SIZE) {
    uint8_t *pub_key = &cmd_frame[1];
    ContactInfo *recipient = lookupContactByPubKey(pub_key, PUB_KEY_SIZE);
    if (recipient) {
      uint8_t *req_data = &cmd_frame[1 + PUB_KEY_SIZE];
      uint32_t tag, est_timeout;
      int result = sendRequest(*recipient, req_data, len - (1 + PUB_KEY_SIZE), tag, est_timeout);
      if (result == MSG_SEND_FAILED) {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      } else {
        clearPendingReqs();
        pending_req = tag; // match this in onContactResponse()
        out_frame[0] = RESP_CODE_SENT;
        out_frame[1] = (result == MSG_SEND_SENT_FLOOD) ? 1 : 0;
        memcpy(&out_frame[2], &tag, 4);
        memcpy(&out_frame[6], &est_timeout, 4);
        _serial->writeFrame(out_frame, 10);
      }
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // contact not found
    }
  } else if (cmd_frame[0] == CMD_HAS_CONNECTION && len >= 1 + PUB_KEY_SIZE) {
    uint8_t *pub_key = &cmd_frame[1];
    if (hasConnectionTo(pub_key)) {
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND);
    }
  } else if (cmd_frame[0] == CMD_LOGOUT && len >= 1 + PUB_KEY_SIZE) {
    uint8_t *pub_key = &cmd_frame[1];
    stopConnection(pub_key);
    writeOKFrame();
  } else if (cmd_frame[0] == CMD_GET_CHANNEL && len >= 2) {
    uint8_t channel_idx = cmd_frame[1];
    ChannelDetails channel;
    if (getChannel(channel_idx, channel)) {
      int i = 0;
      out_frame[i++] = RESP_CODE_CHANNEL_INFO;
      out_frame[i++] = channel_idx;
      strcpy((char *)&out_frame[i], channel.name);
      i += 32;
      memcpy(&out_frame[i], channel.channel.secret, 16);
      i += 16; // NOTE: only 128-bit supported
      _serial->writeFrame(out_frame, i);
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND);
    }
  } else if (cmd_frame[0] == CMD_SET_CHANNEL && len >= 2 + 32 + 32) {
#ifdef OFFBAND_OBSERVER_BLE_COMPANION
    // Plan 3 Task 10 intercept: slot 40 is locked even for the
    // (currently unsupported) 256-bit-key variant.
    if (cmd_frame[1] == offband::kSystemChannelSlot &&
        !offband::systemChannelAllowSet()) {
      writeErrFrame(ERR_CODE_UNSUPPORTED_CMD);
      return;
    }
#endif
    writeErrFrame(ERR_CODE_UNSUPPORTED_CMD); // not supported (yet)
  } else if (cmd_frame[0] == CMD_SET_CHANNEL && len >= 2 + 32 + 16) {
    uint8_t channel_idx = cmd_frame[1];
#ifdef OFFBAND_OBSERVER_BLE_COMPANION
    // Plan 3 Task 10 intercept: slot 40 is the locked system
    // channel; refuse SET so the user cannot overwrite or
    // accidentally delete it from their MeshCore app.
    if (channel_idx == offband::kSystemChannelSlot &&
        !offband::systemChannelAllowSet()) {
      writeErrFrame(ERR_CODE_UNSUPPORTED_CMD);
      return;
    }
#endif
    // NOTE: only 128-bit secrets supported
    const offband::gui::CmdResult res =
        cmdSetChannel(channel_idx, (const char *)&cmd_frame[2], &cmd_frame[2 + 32]);
    if (res == offband::gui::CmdResult::Ok) {
      writeOKFrame();
    } else if (res == offband::gui::CmdResult::Occupied) {
      writeErrFrame(ERR_CODE_BAD_STATE); // #1865: another channel holds this slot; clear it first
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND); // bad channel_idx
    }
  } else if (cmd_frame[0] == CMD_SIGN_START && sign_data && !ownedByCaller(_sign_owner)
             && _serial->isSourceConnected(_sign_owner)
             && (uint32_t)(millis() - _sign_last_ms) < SIGN_IDLE_MS) {
    // #1917: another client is mid-signature. Taking over would sign a mix of
    // its data and this client's, so refuse until it finishes, disconnects or
    // goes quiet (#1891).
    writeErrFrame(ERR_CODE_BAD_STATE);
  } else if ((cmd_frame[0] == CMD_SIGN_DATA || cmd_frame[0] == CMD_SIGN_FINISH) && sign_data
             && !ownedByCaller(_sign_owner)) {
    writeErrFrame(ERR_CODE_BAD_STATE);   // #1917: not this client's session
  } else if (cmd_frame[0] == CMD_SIGN_START) {
    _sign_owner = _cmd_src;   // #1917: only this client may add to or finish it
    _sign_last_ms = millis();
    out_frame[0] = RESP_CODE_SIGN_START;
    out_frame[1] = 0; // reserved
    uint32_t len = MAX_SIGN_DATA_LEN;
    memcpy(&out_frame[2], &len, 4);
    _serial->writeFrame(out_frame, 6);

    if (sign_data) {
      free(sign_data);
    }
    sign_data = (uint8_t *)malloc(MAX_SIGN_DATA_LEN);
    sign_data_len = 0;
  } else if (cmd_frame[0] == CMD_SIGN_DATA && len > 1) {
    _sign_last_ms = millis();
    if (sign_data == NULL || sign_data_len + (len - 1) > MAX_SIGN_DATA_LEN) {
      writeErrFrame(sign_data == NULL ? ERR_CODE_BAD_STATE : ERR_CODE_TABLE_FULL); // error: too long
    } else {
      memcpy(&sign_data[sign_data_len], &cmd_frame[1], len - 1);
      sign_data_len += (len - 1);
      writeOKFrame();
    }
  } else if (cmd_frame[0] == CMD_SIGN_FINISH) {
    if (sign_data) {
      self_id.sign(&out_frame[1], sign_data, sign_data_len);

      free(sign_data); // don't need sign_data now
      sign_data = NULL;

      out_frame[0] = RESP_CODE_SIGNATURE;
      _serial->writeFrame(out_frame, 1 + SIGNATURE_SIZE);
    } else {
      writeErrFrame(ERR_CODE_BAD_STATE);
    }
  } else if (cmd_frame[0] == CMD_SEND_TRACE_PATH && len > 10 && len - 10 < MAX_PACKET_PAYLOAD-5) {
    uint8_t path_len = len - 10;
    uint8_t flags = cmd_frame[9];
    uint8_t path_sz = flags & 0x03;  // NEW v1.11+
    if ((path_len >> path_sz) > MAX_PATH_SIZE || (path_len % (1 << path_sz)) != 0) { // make sure is multiple of path_sz
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    } else {
      uint32_t tag, auth, est_timeout = 0;
      memcpy(&tag, &cmd_frame[1], 4);
      memcpy(&auth, &cmd_frame[5], 4);
      if (cmdTrace(tag, auth, flags, &cmd_frame[10], path_len, &est_timeout) == offband::gui::CmdResult::Ok) {
        out_frame[0] = RESP_CODE_SENT;
        out_frame[1] = 0;
        memcpy(&out_frame[2], &tag, 4);
        memcpy(&out_frame[6], &est_timeout, 4);
        _serial->writeFrame(out_frame, 10);
      } else {
        writeErrFrame(ERR_CODE_TABLE_FULL);
      }
    }
  } else if (cmd_frame[0] == CMD_SET_DEVICE_PIN && len >= 5) {

    // get pin from command frame
    uint32_t pin;
    memcpy(&pin, &cmd_frame[1], 4);

    // ensure pin is zero, or a valid 6 digit pin; used from the next pairing (#2222)
    if (setBlePin(pin)) {
      savePrefs();
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    }
  } else if (cmd_frame[0] == CMD_GET_CUSTOM_VARS) {
    out_frame[0] = RESP_CODE_CUSTOM_VARS;
    char *dp = (char *)&out_frame[1];
    for (int i = 0; i < sensors.getNumSettings() && dp - (char *)&out_frame[1] < 140; i++) {
      if (i > 0) {
        *dp++ = ',';
      }
      strcpy(dp, sensors.getSettingName(i));
      dp = strchr(dp, 0);
      *dp++ = ':';
      strcpy(dp, sensors.getSettingValue(i));
      dp = strchr(dp, 0);
    }
    _serial->writeFrame(out_frame, dp - (char *)out_frame);
  } else if (cmd_frame[0] == CMD_SET_CUSTOM_VAR && len >= 4) {
    cmd_frame[len] = 0;
    char *sp = (char *)&cmd_frame[1];
    char *np = strchr(sp, ':'); // look for separator char
    if (np) {
      *np++ = 0; // modify 'cmd_frame', replace ':' with null
      bool success = sensors.setSettingValue(sp, np);
      if (success) {
        #if ENV_INCLUDE_GPS == 1
        // Update node preferences for GPS settings
        if (strcmp(sp, "gps") == 0) {
          setGpsEnabled(np[0] == '1', "client app (custom var gps)");   // #2430: saves and applies
        } else if (strcmp(sp, "gps_interval") == 0) {
          uint32_t interval_seconds = atoi(np);
          _prefs.gps_interval = constrain(interval_seconds, 0, 86400);
          savePrefs();
        }
        #endif
        writeOKFrame();
      } else {
        writeErrFrame(ERR_CODE_ILLEGAL_ARG);
      }
    } else {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG);
    }
  } else if (cmd_frame[0] == CMD_GET_ADVERT_PATH && len >= PUB_KEY_SIZE+2) {
    // FUTURE use:  uint8_t reserved = cmd_frame[1];
    uint8_t *pub_key = &cmd_frame[2];
    AdvertPath* found = NULL;
    for (int i = 0; i < ADVERT_PATH_TABLE_SIZE; i++) {
      auto p = &advert_paths[i];
      if (memcmp(p->pubkey_prefix, pub_key, sizeof(p->pubkey_prefix)) == 0) {
        found = p;
        break;
      }
    }
    if (found) {
      int i = 0;
      out_frame[i++] = RESP_CODE_ADVERT_PATH;
      memcpy(&out_frame[i], &found->recv_timestamp, 4); i += 4;
      out_frame[i++] = found->path_len;
      i += mesh::Packet::writePath(&out_frame[i], found->path, found->path_len);
      _serial->writeFrame(out_frame, i);
    } else {
      writeErrFrame(ERR_CODE_NOT_FOUND);
    }
  } else if (cmd_frame[0] == CMD_GET_STATS && len >= 2) {
    uint8_t stats_type = cmd_frame[1];
    if (stats_type == STATS_TYPE_CORE) {
      int i = 0;
      out_frame[i++] = RESP_CODE_STATS;
      out_frame[i++] = STATS_TYPE_CORE;
      uint16_t battery_mv = board.getBattMilliVolts();
      uint32_t uptime_secs = _ms->getMillis() / 1000;
      uint8_t queue_len = (uint8_t)_mgr->getOutboundTotal();
      memcpy(&out_frame[i], &battery_mv, 2); i += 2;
      memcpy(&out_frame[i], &uptime_secs, 4); i += 4;
      memcpy(&out_frame[i], &_err_flags, 2); i += 2;
      out_frame[i++] = queue_len;
      _serial->writeFrame(out_frame, i);
    } else if (stats_type == STATS_TYPE_RADIO) {
      int i = 0;
      out_frame[i++] = RESP_CODE_STATS;
      out_frame[i++] = STATS_TYPE_RADIO;
      int16_t noise_floor = (int16_t)_radio->getNoiseFloor();
      int8_t last_rssi = (int8_t)radio_driver.getLastRSSI();
      int8_t last_snr = (int8_t)(radio_driver.getLastSNR() * 4); // scaled by 4 for 0.25 dB precision
      uint32_t tx_air_secs = getTotalAirTime() / 1000;
      uint32_t rx_air_secs = getReceiveAirTime() / 1000;
      memcpy(&out_frame[i], &noise_floor, 2); i += 2;
      out_frame[i++] = last_rssi;
      out_frame[i++] = last_snr;
      memcpy(&out_frame[i], &tx_air_secs, 4); i += 4;
      memcpy(&out_frame[i], &rx_air_secs, 4); i += 4;
      _serial->writeFrame(out_frame, i);
    } else if (stats_type == STATS_TYPE_PACKETS) {
      int i = 0;
      out_frame[i++] = RESP_CODE_STATS;
      out_frame[i++] = STATS_TYPE_PACKETS;
      uint32_t recv = radio_driver.getPacketsRecv();
      uint32_t sent = radio_driver.getPacketsSent();
      uint32_t n_sent_flood = getNumSentFlood();
      uint32_t n_sent_direct = getNumSentDirect();
      uint32_t n_recv_flood = getNumRecvFlood();
      uint32_t n_recv_direct = getNumRecvDirect();
      uint32_t n_recv_errors = radio_driver.getPacketsRecvErrors();
      memcpy(&out_frame[i], &recv, 4); i += 4;
      memcpy(&out_frame[i], &sent, 4); i += 4;
      memcpy(&out_frame[i], &n_sent_flood, 4); i += 4;
      memcpy(&out_frame[i], &n_sent_direct, 4); i += 4;
      memcpy(&out_frame[i], &n_recv_flood, 4); i += 4;
      memcpy(&out_frame[i], &n_recv_direct, 4); i += 4;
      memcpy(&out_frame[i], &n_recv_errors, 4); i += 4;
      _serial->writeFrame(out_frame, i);
    } else {
      writeErrFrame(ERR_CODE_ILLEGAL_ARG); // invalid stats sub-type
    }
  } else if (cmd_frame[0] == CMD_FACTORY_RESET && memcmp(&cmd_frame[1], "reset", 5) == 0) {
    if (_serial) {
      MESH_DEBUG_PRINTLN("Factory reset: disabling serial interface to prevent reconnects (BLE/WiFi)");
      _serial->disable(); // Phone app disconnects before we can send OK frame so it's safe here
    }
    bool success = _store->formatFileSystem();
    if (success) {
      writeOKFrame();
      delay(1000);
      board.reboot();  // doesn't return
    } else {
      writeErrFrame(ERR_CODE_FILE_IO_ERROR);
    }
  } else if (cmd_frame[0] == CMD_SET_FLOOD_SCOPE_KEY && len >= 2 && cmd_frame[1] == 0) {
    if (len >= 2 + 16) {
      memcpy(send_scope.key, &cmd_frame[2], sizeof(send_scope.key));  // set scope override TransportKey
    } else {
      memset(send_scope.key, 0, sizeof(send_scope.key));  // reset scope override
    }
    send_unscoped = false;
    writeOKFrame();
  } else if (cmd_frame[0] == CMD_SET_FLOOD_SCOPE_KEY && len >= 2 && cmd_frame[1] == 1) {  // ver 12+
    send_unscoped = true;
    writeOKFrame();
  } else if (cmd_frame[0] == CMD_SET_DEFAULT_FLOOD_SCOPE && len >= 1) {
    if (len >= 1+31+16) {
      int n = strlen((char *) &cmd_frame[1]);
      if (n > 0 && n < 31) {
        strcpy(_prefs.default_scope_name, (char *) &cmd_frame[1]);
        memcpy(_prefs.default_scope_key, &cmd_frame[1+31], 16);
        savePrefs();
        writeOKFrame();
      } else {
        writeErrFrame(ERR_CODE_ILLEGAL_ARG);
      }
    } else {
      memset(_prefs.default_scope_name, 0, sizeof(_prefs.default_scope_name));  // set default scope to null
      memset(_prefs.default_scope_key, 0, sizeof(_prefs.default_scope_key));
      savePrefs();
      writeOKFrame();
    }
  } else if (cmd_frame[0] == CMD_GET_DEFAULT_FLOOD_SCOPE) {
    out_frame[0] = RESP_CODE_DEFAULT_FLOOD_SCOPE;
    if (strlen(_prefs.default_scope_name) > 0) {
      memcpy(&out_frame[1], _prefs.default_scope_name, 31);
      memcpy(&out_frame[1+31], _prefs.default_scope_key, 16);
      _serial->writeFrame(out_frame, 1+31+16);
    } else {
      _serial->writeFrame(out_frame, 1);   // no name or key means null
    }
  } else if (cmd_frame[0] == CMD_SEND_CONTROL_DATA && len >= 2 && (cmd_frame[1] & 0x80) != 0) {
    auto resp = createControlData(&cmd_frame[1], len - 1);
    if (resp) {
      sendZeroHop(resp);
      writeOKFrame();
    } else {
      writeErrFrame(ERR_CODE_TABLE_FULL);
    }
  } else if (cmd_frame[0] == CMD_SET_AUTOADD_CONFIG) {
    _prefs.autoadd_config = cmd_frame[1];
    if (len >= 3) {
      _prefs.autoadd_max_hops = min(cmd_frame[2], (uint8_t)64);
    }
    savePrefs();
    writeOKFrame();
  } else if (cmd_frame[0] == CMD_GET_AUTOADD_CONFIG) {
    int i = 0;
    out_frame[i++] = RESP_CODE_AUTOADD_CONFIG;
    out_frame[i++] = _prefs.autoadd_config;
    out_frame[i++] = _prefs.autoadd_max_hops;
    _serial->writeFrame(out_frame, i);
  } else if (cmd_frame[0] == CMD_GET_ALLOWED_REPEAT_FREQ) {
    int i = 0;
    out_frame[i++] = RESP_ALLOWED_REPEAT_FREQ;
    size_t range_count = 0;
    const client_repeat::FreqRange* ranges = client_repeat::allowedRanges(&range_count);
    for (size_t k = 0; k < range_count && i + 8 < sizeof(out_frame); k++) {
      const client_repeat::FreqRange* r = &ranges[k];
      memcpy(&out_frame[i], &r->lower_freq, 4); i += 4;
      memcpy(&out_frame[i], &r->upper_freq, 4); i += 4;
    }
    _serial->writeFrame(out_frame, i);
  } else if (cmd_frame[0] == CMD_SEND_RAW_PACKET && len >= 4) {
    auto pkt = obtainNewPacket();
    if (pkt) {
      uint8_t priority = cmd_frame[1];
      if (tryParsePacket(pkt, &cmd_frame[2], len - 2)) {
        sendPacket(pkt, priority, 0);
        writeOKFrame();
      } else {
        releasePacket(pkt);
        writeErrFrame(ERR_CODE_ILLEGAL_ARG);
      }
    } else {
      writeErrFrame(ERR_CODE_TABLE_FULL);
    }
  } else {
    writeErrFrame(ERR_CODE_UNSUPPORTED_CMD);
    MESH_DEBUG_PRINTLN("ERROR: unknown command: %02X", cmd_frame[0]);
  }
}

static bool save_filter(const ContactInfo& c) {
  return c.type != ADV_TYPE_NONE;   // don't save the transient/anon entries
}

void MyMesh::saveContacts() {
#ifdef OFFBAND_GUI
  // A full save replaces any slice-by-slice one in progress.
  if (_contacts_save.active() || _store->contactsSaveOpen()) {
    _contacts_save.cancel();
    _store->finishContactsSave(false);
  }
#endif
#if defined(OFFBAND_MEM_TELEMETRY)
  // #1326: every save rewrites the whole contacts file, so the save rate and
  // its duration set both the flash wear and the stall a GUI would see.
  static uint32_t s_saves = 0;
  uint32_t t0 = millis();
#endif
  _store->saveContacts(this, save_filter);
#if defined(OFFBAND_MEM_TELEMETRY)
  mesh_log_line(MLOG_BOOT, "[mem] contacts_save n=%lu contacts=%d ms=%lu\n",
                (unsigned long)++s_saves, getNumContacts(),
                (unsigned long)(millis() - t0));
#endif
}

// #241: block-list persistence. Flat file "/blocks": [count:1][key:32]*count.
// Streamed (no large stack buffer) via the DataStore FS abstraction so the
// per-platform open flags (nRF52/RP2040/ESP32) are handled in one place and
// not duplicated here (mirrors saveContacts/savePrefs).
void MyMesh::saveBlocks() {
  auto f = _store->openWriteFile("/blocks");
  if (!f) return;
  uint8_t n = _blocks.count();
  f.write(&n, 1);
  for (uint8_t i = 0; i < n; i++) f.write(_blocks.keyAt(i), BLOCK_KEY_SIZE);
  f.close();
}

void MyMesh::loadBlocks() {
  auto f = _store->openRead("/blocks");
  if (!f) return;
  uint8_t n = 0;
  if (f.read(&n, 1) == 1) {
    uint8_t key[BLOCK_KEY_SIZE];
    for (uint8_t i = 0; i < n && i < MAX_BLOCKED_KEYS; i++) {
      if (f.read(key, BLOCK_KEY_SIZE) == (int)BLOCK_KEY_SIZE) _blocks.add(key);
    }
  }
  f.close();
}

// #241: emit ONE frame of an in-flight 0xC2 LIST, called once per idle main-loop
// pass while !isWriteBusy() (like the contacts iterator / config stream) so the
// send queue drains between frames instead of overflowing + dropping the tail.
// Uses the live count()/keyAt() each pass; a concurrent REMOVE mid-stream can only
// shift indices (eventually-consistent snapshot, never a read past the array since
// the index is re-checked against count() here) -- the app re-syncs if it matters.

// #2924: 0xC5 0x20/0x21/0x23 are sent by the radio on its own, but their code is in the reply
// range, so writeFrame() would hand them to whichever client sent the last command. These go
// to each client that opted in, and to no other.
bool MyMesh::introNoticeBusy() const {
  return _intro_clients.anyOf([this](int source) {
    return _serial->isSourceConnected(source) && _serial->isSourceWriteBusy(source);
  });
}

// False if a connected one refused it. A retry reaches the others twice, which is harmless:
// a notice states the current count, and a sweep the whole list.
bool MyMesh::writeIntroNotice(size_t len) {
  return _intro_clients.writeAll([this, len](int source) {
    return !_serial->isSourceConnected(source) || _serial->writeFrameTo(source, out_frame, len) != 0;
  });
}

// #2493 (Epic F, F1): write the queued and swept offers of held introductions, while the link
// accepts. A refusal leaves that sender where it is for the next idle pass, so a room of
// held senders can't overflow the BLE send queue and lose the overflow (IntroOffer.h).
void MyMesh::introOfferDrain() {
  using offband::intro_dm::Wrote;
  if (!_serial->isConnected()) {
    // Nobody to offer to. The next client's full contacts sync offers every held sender.
    _intro_offer_q.clear();
    _intro_offer_sweep.stop();
    _intro_pending_sweep.stop();
    return;
  }
  // One frame at most per pass, offers before notices: introDrainPass (IntroOffer.h), which
  // is where the pacing lives and is tested. These callbacks only write.
  auto frame = [this](size_t n) { return writeIntroNotice(n) ? Wrote::Sent : Wrote::Busy; };
  auto offer = [this](const uint8_t* key) -> Wrote {
    // Accepted, declined or blocked since it was queued: nothing left to offer.
    if (_pending_intros.get(key) == nullptr && _held_intros.countFrom(key) == 0) return Wrote::Skipped;
    if (lookupContactByPubKey(key, PUB_KEY_SIZE) != NULL) return Wrote::Skipped;
    if (_serial->isWriteBusy()) return Wrote::Busy;
    ContactInfo ci;
    const offband::intro_dm::PendingSender* p = _pending_intros.get(key);
    introContactFor(ci, key, p ? p->name : nullptr);   // the name they signed (K6)
    ci.lastmod = getRTCClock()->getCurrentTime();
    return writeContactRespFrame(PUSH_CODE_NEW_ADVERT, ci) ? Wrote::Sent : Wrote::Busy;
  };
  // #2494: INTRO_INBOUND, the count read now, after whatever changed it.
  auto head = [this, &frame]() -> Wrote {
    if (introNoticeBusy()) return Wrote::Busy;
    return frame(offband::intro_dm::encodeInboundStart(out_frame, sizeof(out_frame),
                                                       offband::RESP_CODE_OFFBAND_DEVICE_UI,
                                                       offband::OFFBAND_UI_INTRO_INBOUND));
  };
  auto notice = [this, &frame](const uint8_t* key) -> Wrote {
    if (introNoticeBusy()) return Wrote::Busy;
    const size_t held = _held_intros.countFrom(key);
    ContactInfo ci;
    const offband::intro_dm::PendingSender* p = _pending_intros.get(key);
    introContactFor(ci, key, p ? p->name : nullptr);   // the signed name, or intro-XXYYZZ
    const size_t n = offband::intro_dm::encodeInbound(out_frame, sizeof(out_frame),
                                                      offband::RESP_CODE_OFFBAND_DEVICE_UI,
                                                      offband::OFFBAND_UI_INTRO_INBOUND, key, held,
                                                      ci.name, strlen(ci.name));
    return n == 0 ? Wrote::Skipped : frame(n);   // unencodable: skip, never stall
  };
  auto end = [this, &frame]() -> Wrote {
    if (introNoticeBusy()) return Wrote::Busy;
    return frame(offband::intro_dm::encodeInboundEnd(out_frame, sizeof(out_frame),
                                                     offband::RESP_CODE_OFFBAND_DEVICE_UI,
                                                     offband::OFFBAND_UI_INTRO_INBOUND));
  };
  offband::intro_dm::introDrainPass(_intro_offer_q, _intro_offer_sweep, _intro_pending_sweep,
                                    _intro_inbound, _held_intros, _pending_intros, offer, head,
                                    notice, end);
}

void MyMesh::blockListDrain() {
  if (_blk_list_i >= _blocks.count()) {              // all keys emitted -> END
    out_frame[0] = offband::RESP_CODE_OFFBAND_BLOCK;
    out_frame[1] = offband::OFFBAND_BLOCK_LIST;
    out_frame[2] = 0xFE;                             // END
    // #1283 (D1): a refused terminator used to be dropped AND the stream closed,
    // leaving the client waiting for an END never re-sent. Retry it instead.
    if (_serial->writeFrame(out_frame, 3) == 0) {
      if (millis() - _blk_last_progress > STREAM_STALL_ABORT_MS) {
        _blk_listing = false;
        reportStreamAbandoned("blocklist", "terminator", STREAM_STALL_ABORT_MS,
                              _blk_list_i, " slot", 0);
      }
      return;
    }
    _blk_listing = false;
    return;
  }
  out_frame[0] = offband::RESP_CODE_OFFBAND_BLOCK;
  out_frame[1] = offband::OFFBAND_BLOCK_LIST;
  out_frame[2] = _blk_list_i;                        // 0..MAX_BLOCKED_KEYS-1 (never 0xFE/0xFF)
  memcpy(&out_frame[3], _blocks.keyAt(_blk_list_i), PUB_KEY_SIZE);
  // #1283 (D1): advance ONLY on a sent frame. Advancing on a refusal is how a key
  // vanished from a list the client was told the length of -- the contacts defect,
  // in a second stream. The index is the read cursor, so simply not advancing
  // re-offers the same key next pass.
  if (_serial->writeFrame(out_frame, 3 + PUB_KEY_SIZE) == 0) {
    if (millis() - _blk_last_progress > STREAM_STALL_ABORT_MS) {
      _blk_listing = false;
      reportStreamAbandoned("blocklist", "list", STREAM_STALL_ABORT_MS, _blk_list_i,
                            " slot", 0);
    }
    return;
  }
  _blk_last_progress = millis();
  _blk_list_i++;
}

// #396: emit ONE chunk frame of an in-flight caplog download. Called from
// checkSerialInterface once per idle main-loop pass while !isWriteBusy(), so the
// companion send queue (drops-when-full, #169) drains between frames instead of
// being flooded. The ring is frozen (capture auto-stopped at START), so the
// offset stream is stable. Snapshot returning 0 signals the buffer is exhausted.
void MyMesh::caplogDrain() {
  // #453: cap CHUNK data to what the transport can deliver atomically, minus the 2
  // header bytes ([0]=code, [1]=sub-code). maxFrameSize() is MAX_FRAME_SIZE on serial/
  // TCP and the negotiated ATT MTU-3 on BLE, so a chunk never overflows a BLE
  // notification regardless of the negotiated MTU. Retires #450's hardcoded 170, which
  // only fit MTU 176 and would still clip a lower-MTU link (e.g. 169-payload).
  const size_t cap = _serial->maxFramePayload(2);
  out_frame[0] = RESP_CODE_OFFBAND_CAPLOG;
  size_t n = meshLogSnapshot(&out_frame[2], cap, _caplog_off);
  if (n == 0) {                                    // buffer exhausted -> END
    out_frame[1] = CAPLOG_SUB_END;
    // #718: if the terminator cannot be sent, stay streaming and retry next pass.
    // Tearing the stream down on a refused END would leave the client waiting for a
    // terminator that is never re-sent, i.e. a hang instead of a clean finish.
    if (_serial->writeFrame(out_frame, 2) == 0) return;
    _caplog_streaming = false;
    meshLogSetEnabled(_caplog_resume);             // resume capture if it was on
    return;
  }
  out_frame[1] = CAPLOG_SUB_CHUNK;
  // #718: a transport may REFUSE a frame it cannot deliver whole -- BLE when the send
  // queue is full, serial when the non-blocking TX FIFO lacks room. Advancing the read
  // offset on a refusal silently skips those bytes forever, which is how a download
  // ends short of the total announced at START. The ring is frozen for the duration of
  // the download, so simply not advancing re-offers the SAME bytes on the next pass.
  if (_serial->writeFrame(out_frame, 2 + n) == 0) {
    // ...but a host that never drains would then refuse forever, leaving the stream
    // open and the caplog subsystem wedged (the handleCmdFrame guard rejects
    // ENABLE/DISABLE/ERASE/DOWNLOAD while _caplog_streaming). Abort on a STALL --
    // elapsed since the last ACCEPTED chunk, so a slow-but-advancing drain is safe.
    if (millis() - _caplog_last_progress > CAPLOG_STALL_ABORT_MS) {
      _caplog_streaming = false;
      meshLogSetEnabled(_caplog_resume);
      reportStreamAbandoned("caplog", "download", CAPLOG_STALL_ABORT_MS, _caplog_off,
                            " bytes", 0);
    }
    return;
  }
  _caplog_off += n;
  _caplog_last_progress = millis();
}

void MyMesh::enterCLIRescue() {
  _cli_rescue = true;
  cli_command[0] = 0;
  Serial.println("========= CLI Rescue =========");
}

void MyMesh::checkCLIRescueCmd() {
  int len = strlen(cli_command);
  while (Serial.available() && len < sizeof(cli_command)-1) {
    char c = Serial.read();
    if (c != '\n') {
      cli_command[len++] = c;
      cli_command[len] = 0;
    }
    Serial.print(c);  // echo
  }
  if (len == sizeof(cli_command)-1) {  // command buffer full
    cli_command[sizeof(cli_command)-1] = '\r';
  }

  if (len > 0 && cli_command[len - 1] == '\r') {  // received complete line
    cli_command[len - 1] = 0;  // replace newline with C string null terminator

    if (memcmp(cli_command, "set ", 4) == 0) {
      const char* config = &cli_command[4];
      if (memcmp(config, "pin ", 4) == 0) {
        if (setBlePin(uint32_t(atol(&config[4])))) {   // #2222: used from the next pairing
          if (savePrefs()) {
            Serial.printf("  > pin is now %06lu\n", (unsigned long)_prefs.ble_pin);
          } else {
            Serial.printf("  Error: the pin was not saved, so a restart will lose it\n");   // #2948
          }
        } else {
          Serial.printf("  Error: a pin is 0, or six digits\n");
        }
      } else {
        Serial.printf("  Error: unknown config: %s\n", config);
      }
    } else if (strcmp(cli_command, "rebuild") == 0) {
      bool success = _store->formatFileSystem();
      if (success && offband::identityStorageUnreadable()) {
        // #2949: nothing to rebuild from; the identity in use here is a temporary one. When
        // only the contacts were unreadable, the identity is real and is put back below.
        Serial.println("  > erase done, nothing to rebuild. Restart the board to start over");
      } else if (success) {
        _store->saveMainIdentity(self_id);
        savePrefs();
        saveContacts();
        saveChannels();
        Serial.println("  > erase and rebuild done");
      } else {
        Serial.println("  Error: erase failed");
      }
    } else if (strcmp(cli_command, "erase") == 0) {
      bool success = _store->formatFileSystem();
      if (success) {
        Serial.println("  > erase done");
      } else {
        Serial.println("  Error: erase failed");
      }
    } else if (memcmp(cli_command, "ls", 2) == 0) {

      // get path from command e.g: "ls /adafruit"
      const char *path = &cli_command[3];

      bool is_fs2 = false;
      if (memcmp(path, "UserData/", 9) == 0) {
        path += 8; // skip "UserData"
      } else if (memcmp(path, "ExtraFS/", 8) == 0) {
        path += 7; // skip "ExtraFS"
        is_fs2 = true;
      }
      Serial.printf("Listing files in %s\n", path);

      // log each file and directory
      File root = _store->openRead(path);
      if (is_fs2 == false) {
        if (root) {
          File file = root.openNextFile();
          while (file) {
            if (file.isDirectory()) {
              Serial.printf("[dir]  UserData%s/%s\n", path, file.name());
            } else {
              Serial.printf("[file] UserData%s/%s (%d bytes)\n", path, file.name(), file.size());
            }
            // move to next file
            file = root.openNextFile();
          }
          root.close();
        }
      }

      if (is_fs2 == true || strlen(path) == 0 || strcmp(path, "/") == 0) {
        if (_store->getSecondaryFS() != nullptr) {
          File root2 = _store->openRead(_store->getSecondaryFS(), path);
          File file = root2.openNextFile();
          while (file) {
            if (file.isDirectory()) {
              Serial.printf("[dir]  ExtraFS%s/%s\n", path, file.name());
            } else {
              Serial.printf("[file] ExtraFS%s/%s (%d bytes)\n", path, file.name(), file.size());
            }
            // move to next file
            file = root2.openNextFile();
          }
          root2.close();
        }
      }
    } else if (memcmp(cli_command, "cat", 3) == 0) {

      // get path from command e.g: "cat /contacts3"
      const char *path = &cli_command[4];

      bool is_fs2 = false;
      if (memcmp(path, "UserData/", 9) == 0) {
        path += 8; // skip "UserData"
      } else if (memcmp(path, "ExtraFS/", 8) == 0) {
        path += 7; // skip "ExtraFS"
        is_fs2 = true;
      } else {
        Serial.println("Invalid path provided, must start with UserData/ or ExtraFS/");
        cli_command[0] = 0;
        return;
      }

      // log file content as hex
      File file = _store->openRead(path);
      if (is_fs2 == true) {
        file = _store->openRead(_store->getSecondaryFS(), path);
      }
      if(file){

        // get file content
        int file_size = file.available();
        uint8_t buffer[file_size];
        file.read(buffer, file_size);

        // print hex
        mesh::Utils::printHex(Serial, buffer, file_size);
        Serial.print("\n");

        file.close();

      }

    } else if (memcmp(cli_command, "rm ", 3) == 0) {
      // get path from command e.g: "rm /adv_blobs"
      const char *path = &cli_command[3];
      MESH_DEBUG_PRINTLN("Removing file: %s", path);
      // ensure path is not empty, or root dir
      if(!path || strlen(path) == 0 || strcmp(path, "/") == 0){
        Serial.println("Invalid path provided");
      } else {
      bool is_fs2 = false;
      if (memcmp(path, "UserData/", 9) == 0) {
        path += 8; // skip "UserData"
      } else if (memcmp(path, "ExtraFS/", 8) == 0) {
        path += 7; // skip "ExtraFS"
        is_fs2 = true;
      }

        // remove file
        bool removed;
        if (is_fs2) {
          MESH_DEBUG_PRINTLN("Removing file from ExtraFS: %s", path);
          removed = _store->removeFile(_store->getSecondaryFS(), path);
        } else {
          MESH_DEBUG_PRINTLN("Removing file from UserData: %s", path);
          removed = _store->removeFile(path);
        }
        if(removed){
          Serial.println("File removed");
        } else {
          Serial.println("Failed to remove file");
        }

      }

    } else if (strcmp(cli_command, "reboot") == 0) {
      board.reboot();  // doesn't return
    } else {
      Serial.println("  Error: unknown command");
    }

    cli_command[0] = 0;  // reset command buffer
  }
}

void MyMesh::checkSerialInterface() {
  size_t len = _serial->checkRecvFrame(cmd_frame);
  // #1917: every reply below goes to one client: the command's sender, or the
  // client that started the stream being drained. Pushes still reach everyone.
  if (len > 0) {
    _cmd_src = _serial->lastSource();
    _serial->setReplyTarget(_cmd_src);
    handleCmdFrame(len);
#ifdef OFFBAND_OBSERVER
  // Each drain waits only on its own client's transport (isSourceWriteBusy), so a
  // slow client can't stall another client's stream.
  } else if (_ob_stream != OB_STREAM_NONE   // F8 (#169): drain an in-flight config
             && !_serial->isSourceWriteBusy(_ob_owner)) {  // response, one frame per idle pass
    _serial->setReplyTarget(_ob_owner);
    offbandStreamDrain();
#endif
  } else if (_blk_listing                 // #241: drain an in-flight 0xC2 block-LIST,
             && !_serial->isSourceWriteBusy(_blk_owner)) {  // one key frame per idle pass (queue-safe)
    _serial->setReplyTarget(_blk_owner);
    blockListDrain();
  } else if (_caplog_streaming            // #396: drain an in-flight 0xC4 caplog download,
             && !_serial->isSourceWriteBusy(_caplog_owner)) {  // one chunk frame per idle pass (queue-safe)
    _serial->setReplyTarget(_caplog_owner);
    caplogDrain();
  } else if (_iter_started              // check if our ContactsIterator is 'running'
             && !_serial->isSourceWriteBusy(_iter_owner) // don't spam the Serial Interface too quickly!
  ) {
    _serial->setReplyTarget(_iter_owner);
    // #1283 (D1): retry a held contact before pulling a new one. hasNext() advances
    // the iterator, so asking it again would skip the one that was refused.
    ContactInfo contact;
    bool have_contact;
    if (_has_pending_contact) {
      contact = _pending_contact;
      have_contact = true;
    } else {
      have_contact = _iter.hasNext(this, contact);
#if defined(OFFBAND_CONTACT_STREAM_COUNTERS) && OFFBAND_CONTACT_STREAM_COUNTERS
      if (have_contact) {                                   // #1299: count each contact once
        _cs_yielded++;
        if (!(contact.lastmod > _iter_filter_since)) _cs_filtered++;
      }
#endif
    }
    if (have_contact) {
      if (contact.lastmod > _iter_filter_since) { // apply the 'since' filter
        const bool sent_ok = writeContactRespFrame(RESP_CODE_CONTACT, contact);
#if defined(OFFBAND_CONTACT_STREAM_COUNTERS) && OFFBAND_CONTACT_STREAM_COUNTERS
        _cs_attempted++;                                    // #1299
        if (!sent_ok) _cs_refused++;
#endif
        if (!sent_ok) {
          // The transport had no room. Hold this contact and re-offer it next pass
          // rather than let the advanced iterator drop it -- the #1283 defect.
          _pending_contact = contact;
          _has_pending_contact = true;
          // ...but a host that never drains would otherwise hold the stream open
          // forever, and _iter_started rejects a fresh CMD_GET_CONTACTS with
          // ERR_CODE_BAD_STATE. Abort on a STALL, measured from the last ACCEPTED
          // frame, so a slow-but-advancing sync is safe. Mirrors caplogDrain (#718).
          if (millis() - _contacts_last_progress > STREAM_STALL_ABORT_MS) {
            _has_pending_contact = false;
            // Best effort: end the stream rather than abandon the client waiting for
            // a terminator that will never come. If this write is refused too the
            // transport is genuinely gone, and the client's own timeout is the
            // backstop -- but a silent abort would guarantee the hang.
            out_frame[0] = RESP_CODE_END_OF_CONTACTS;
            memcpy(&out_frame[1], &_most_recent_lastmod, 4);
            _serial->writeFrame(out_frame, 5);
            _iter_started = false;
            reportStreamAbandoned("contacts", "sync", STREAM_STALL_ABORT_MS,
                                  _contacts_sent, " contacts", contactsEligible());
          }
          return;   // nothing else this pass; the same contact is retried next one
        }
        _has_pending_contact = false;
        _contacts_last_progress = millis();
        _contacts_sent++;   // #1316: ACCEPTED by the transport, not merely attempted
        if (contact.lastmod > _most_recent_lastmod) {
          _most_recent_lastmod = contact.lastmod; // save for the RESP_CODE_END_OF_CONTACTS frame
        }
      } else {
        _has_pending_contact = false;   // filtered out: consumed, never sent, not held
        _contacts_filtered++;           // #1316: so `declared` can be reduced to eligible
      }
    } else { // EOF
      out_frame[0] = RESP_CODE_END_OF_CONTACTS;
      memcpy(&out_frame[1], &_most_recent_lastmod,
             4); // include the most recent lastmod, so app can update their 'since'
      // #1283 (D1): a refused terminator used to be dropped AND the stream closed,
      // leaving the client waiting for an END that would never be re-sent. Stay
      // streaming and retry it, exactly as caplogDrain does (#718).
      if (_serial->writeFrame(out_frame, 5) == 0) {
#if defined(OFFBAND_CONTACT_STREAM_COUNTERS) && OFFBAND_CONTACT_STREAM_COUNTERS
        _cs_end_refused++;                                  // #1299
#endif
        if (millis() - _contacts_last_progress > STREAM_STALL_ABORT_MS) {
          _iter_started = false;
          reportStreamAbandoned("contacts", "terminator", STREAM_STALL_ABORT_MS,
                                _contacts_sent, " contacts", contactsEligible());
        }
        return;   // retry the terminator next pass
      }
#if defined(OFFBAND_CONTACT_STREAM_COUNTERS) && OFFBAND_CONTACT_STREAM_COUNTERS
      csReport();                                           // #1299
#endif
      _iter_started = false;
      // #2330 / #2493: a held sender is offered when it first introduces, but only to a client
      // connected then. Offer every held sender again after a FULL sync, so a client that
      // connected later (or a stock user who refreshes) can still accept, and after the first
      // sync of a connection of any kind, so a client that reconnects with a since-filtered
      // sync hears of them too. Never after a later filtered sync: that is the Offband
      // client's reconcile, and re-offering after every one looped once a second
      // (meshcore-client#1399). The sweep is paced by introOfferDrain(). A stall abort or the
      // APP_START terminator never reaches here, so neither re-offers.
      if (_intro_sync_reoffer.onSyncEnd(_iter_filter_since, offband::intro_dm::SyncEnd::Normal)) {
        _intro_offer_sweep.start();
      }
    }
  } else if (introOfferPending()) {   // #2493: paced offers of held introductions, one
    introOfferDrain();                // write per idle pass, after any contacts sync. It asks
                                      // before each write whether the clients it's for are busy.
  //} else if (!_serial->isWriteBusy()) {
  //  checkConnections();    // TODO - deprecate the 'Connections' stuff
  }
}

#ifdef OFFBAND_OBSERVER
// Strycher/LoRa#325: USB-serial path to the observer config CLI.
// Accumulates a line from the USB Serial console and dispatches it
// through cliPassthroughExecute -- the SAME allowlist + dispatch the
// BLE _sys channel uses (offband::cliPassthroughExecute), so the
// command set, allowlist, and security are identical regardless of
// transport. The reply is echoed back to Serial. Non-blocking: reads
// only what is already buffered each call.
//
// Echo discipline: each typed char is echoed so the operator sees
// what they type, EXCEPT once the accumulated line is recognized as
// "set wifi.pwd " -- from that point the remaining chars (the PSK)
// are NOT echoed, so the secret never lands in the serial log. The
// reply path already redacts the PSK ("wifi.pwd set (N chars entered)").
//
// Strycher/LoRa#325 (Gemini review finding): the prefix match below
// MUST mirror both input tolerances that cliPassthroughExecute applies
// before it runs the command, or the PSK leaks to the echo on inputs
// the dispatcher still accepts:
//   1. leading whitespace -- dispatcher calls trimLeading() (CliPassthrough.cpp)
//   2. verb/field case     -- dispatcher lowercases the first two tokens via
//      normalizeVerbAndFieldToLower() (the Strycher/LoRa#313 phone
//      auto-capitalize fix). A bare case-sensitive index-0 strncmp would
//      execute "Set wifi.pwd hunter2" yet fail to redact, echoing the PSK.
// obsCliIsPwdSetPrefix() skips leading spaces/tabs then case-insensitively
// matches the lowercase literal prefix. (Internal-whitespace-collapsed or
// tab-separated forms are not matched here; the dispatcher's reply-side
// redaction is the authoritative second layer for those rare shapes.)
static bool obsCliIsPwdSetPrefix(const char* s) {
  while (*s == ' ' || *s == '\t') ++s;             // mirror trimLeading()
  static const char* kPrefix = "set wifi.pwd ";    // lowercase, single-spaced
  for (const char* p = kPrefix; *p != 0; ++p, ++s) {
    char a = *s;
    if (a == 0) return false;                       // buffer shorter than prefix
    if (a >= 'A' && a <= 'Z') a += ('a' - 'A');     // fold to lower (mirror #313)
    if (a != *p) return false;
  }
  return true;
}

void MyMesh::checkObserverSerialCli() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (_obs_cli_len == 0) continue;          // ignore blank lines / CRLF pair
      _obs_cli_buf[_obs_cli_len] = 0;
      Serial.println();                          // finish the echoed line
      char reply[256];
      offband::cliPassthroughExecute(_obs_cli_buf, reply, sizeof(reply));
      Serial.println(reply);
      flushSerialConsole();   // #1035: emit the USB-CDC terminator so a 64-multiple reply isn't held host-side
      _obs_cli_len = 0;
      _obs_cli_redact = false;
      continue;
    }
    if (_obs_cli_len < sizeof(_obs_cli_buf) - 1) {
      _obs_cli_buf[_obs_cli_len++] = c;
      _obs_cli_buf[_obs_cli_len] = 0;
      // Once the line is unambiguously "set wifi.pwd " (case- and
      // leading-whitespace-tolerant, matching the dispatcher), stop
      // echoing so the PSK that follows is not written to the serial log.
      if (!_obs_cli_redact && obsCliIsPwdSetPrefix(_obs_cli_buf)) {
        _obs_cli_redact = true;
      }
      if (!_obs_cli_redact) Serial.print(c);     // echo (suppressed after the pwd prefix)
    }
    // else: line overflow -- silently drop extra chars until a newline
    // resets the buffer. cliPassthrough bounds the meaningful surface.
  }
}
#endif

// #1891: a stream whose client has gone ends now. Left running, it would refuse the other
// client's own request until the stall abort. The client that left gets the end of its
// stream if it is back soon (CMD_APP_START).
void MyMesh::endStreamsOfClientsThatLeft() {
  const uint32_t now = millis();
  if (_iter_started && !_serial->isSourceConnected(_iter_owner)) {
    _iter_started = false;
    _has_pending_contact = false;
    _iter_cut.mark(now);
    reportStreamAbandoned("contacts", "client-left", now - _contacts_last_progress,
                          _contacts_sent, " contacts", contactsEligible());
  }
  if (_blk_listing && !_serial->isSourceConnected(_blk_owner)) {
    _blk_listing = false;
    _blk_cut.mark(now);
    reportStreamAbandoned("blocklist", "client-left", now - _blk_last_progress, _blk_list_i, " slot", 0);
  }
  if (_caplog_streaming && !_serial->isSourceConnected(_caplog_owner)) {
    _caplog_streaming = false;
    meshLogSetEnabled(_caplog_resume);   // first, so a resumed capture has the line below
    _caplog_cut.mark(now);
    reportStreamAbandoned("caplog", "client-left", now - _caplog_last_progress, _caplog_off, " bytes", 0);
  }
#ifdef OFFBAND_OBSERVER
  if (_ob_stream != OB_STREAM_NONE && !_serial->isSourceConnected(_ob_owner)) {
    _ob_cut_stream = _ob_stream;
    _ob_stream = OB_STREAM_NONE;
    _ob_cut.mark(now);
    reportStreamAbandoned("obconfig", "client-left", now - _ob_last_progress, _ob_off, " bytes", 0);
  }
#endif
}

void MyMesh::loop() {
  BaseChatMesh::loop();
  if (_serial != nullptr) endStreamsOfClientsThatLeft();
  // #2490: the 0xC5 0x1F opt-in belongs to a connection. Without this, a notice queued after
  // an Offband client dropped (an expiry, say) went to the next client before its APP_START,
  // and that client may be a stock one. USB never reports a disconnect, so there it ends at
  // the next APP_START, as before.
  // #2924: per client, so a phone's notices don't outlive it because a PC is connected.
  if (_serial != nullptr && _intro_clients.any())
    _intro_clients.prune([this](int source) { return _serial->isSourceConnected(source); });
  if (_intro_inbound.on() && !_intro_clients.any()) _intro_inbound.setSignal(false);
  if (_serial != nullptr && !_serial->isConnected()) _intro_sync_reoffer.reset();   // #2493
#if OFFBAND_SCREEN_UI
  badgeSendTick();   // #1227
#endif
  // #2330: end any held introduction that reached its hold time, and tell its sender.
  // Once a minute is plenty against a 24 h hold.
  if (millisHasNowPassed(_next_intro_expiry_check)) {
    _next_intro_expiry_check = futureMillis(60000);
    // Uptime, not the RTC: a companion that boots unset and then has its clock set by the
    // app would see years pass at once and expire everything it held.
    _held_intros.expire(_intro_clock.update((uint32_t)_ms->getMillis()), offband::intro_dm::kDefaultHoldSecs,
                        [&](const offband::intro_dm::HeldIntro& h) {
                          revokeHeld(h, offband::intro_dm::RevokeReason::Expired);
                          _intro_inbound.changed(h.pub_key);   // #2494: the new count, maybe 0
                        });
    // #2331: our own held sends. The recipient's hold ends by 24 h, so a pin older than
    // that can never be resolved by an ACK; free the slot for ordinary use.
    const unsigned long hold_ms = (unsigned long)offband::intro_dm::kDefaultHoldSecs * 1000UL;
    for (int i = 0; i < EXPECTED_ACK_TABLE_SIZE; i++) {
      AckTableEntry& e = expected_ack_table[i];
      if (e.pinned && (unsigned long)(_ms->getMillis() - e.pinned_at) >= hold_ms) e.pinned = false;
    }
  }
#if defined(OFFBAND_GUI) && ENV_INCLUDE_GPS == 1
  _gui_fix.update(_ms->getMillis(), sensors.gpsHasFix());
#endif
#if ENV_INCLUDE_GPS == 1
  gpsSelectionGuard();   // #2430: only a user selection changes the GPS setting
#endif

  if (_cli_rescue) {
    checkCLIRescueCmd();
  } else {
    checkSerialInterface();
#ifdef OFFBAND_OBSERVER
    // Strycher/LoRa#325: also accept observer config commands typed on
    // the USB serial console (independent of the compiled transport, so
    // a USB-cabled observer is configurable without a phone). Only runs
    // in normal mode; the _cli_rescue branch above owns Serial when active.
    checkObserverSerialCli();
#endif
  }
#if defined(OFFBAND_OBSERVER) && MAX_NEIGHBOURS
  scopeQueryTick();   // #1398: at most one regions request per pass, never blocks
  neighborsCycleTick();   // #1399: refresh -> query -> publish /neighbors
#endif

#ifdef OFFBAND_OBSERVER_BLE_COMPANION
  // Plan 3 Task 10 (Strycher/LoRa#272): drain any pending
  // system-channel status / CLI-reply messages enqueued by
  // SystemChannelCli (from WifiBootstrap, intercept dispatch,
  // etc.). Cheap when the queue is empty (single load + branch).
  offband::systemChannelDrain();
#endif

#ifdef OFFBAND_GUI
  contactsSaveTick();   // #1458: a slice per tick, so the GUI keeps drawing
  // #1463: the message store writes a slice per tick too, never in the same
  // tick as a contacts slice.
  _gui_store_flash.loop(_ms->getMillis(), _contacts_save.active(), _gui_screen_idle);
  #ifdef PIN_SD_CS
  _gui_sd.loop(_ms->getMillis(), _gui_store);   // #1433: the card catches up, a slice per tick
  #endif
#else
  // is there are pending dirty contacts write needed?
  if (dirty_contacts_expiry && millisHasNowPassed(dirty_contacts_expiry)) {
    saveContacts();
    dirty_contacts_expiry = 0;
  }
#endif

#ifdef DISPLAY_CLASS
  if (_ui) _ui->setHasConnection(_serial->isConnected());
#endif
}

bool MyMesh::advert() {
  mesh::Packet* pkt;
  if (_prefs.advert_loc_policy == ADVERT_LOC_NONE) {
    pkt = createSelfAdvert(_prefs.node_name);
  } else {
    pkt = createSelfAdvert(_prefs.node_name, sensors.node_lat, sensors.node_lon);
  }
  if (pkt) {
    sendZeroHop(pkt);
#ifdef OFFBAND_GUI
    _gui_metrics.advert.record(_ms->getMillis(), false);
#endif
    return true;
  } else {
    return false;
  }
}

// ---- Command API (#1453) ----------------------------------------------------
// Moved out of handleCmdFrame unchanged: the phone and the on-device GUI call
// the same code.

using offband::gui::CmdResult;

CmdResult MyMesh::cmdSendDirect(ContactInfo& to, uint32_t timestamp, uint8_t attempt, const char* text,
                                bool cli_data, bool* flood, uint32_t* expected_ack, uint32_t* est_timeout) {
  uint32_t ack = 0, timeout = 0;
  int result;
  if (cli_data) {
    // The node's RTC, not the caller's timestamp, so replay protection isn't tripped.
    timestamp = getRTCClock()->getCurrentTimeUnique();
    result = sendCommandData(to, timestamp, attempt, text, timeout);
  } else {
    // #2483 E3: a contact that may not hold our key gets a DMK1 before the attempt, then
    // the ordinary DM (K4, K11).
    result = sendDm(to, timestamp, attempt, text, ack, timeout);
  }
  if (result == MSG_SEND_FAILED) return CmdResult::Busy;
#ifdef OFFBAND_GUI
  // #1464: keep the sent DM. An app resend (attempt > 0) is the same message.
  uint32_t stored = 0;
  if (!cli_data) {
    const int t = guiThreadFor(to);
    if (t >= 0) {
      const size_t len = strlen(text);
      if (attempt > 0) stored = _gui_store.findOwn(t, text, len);
      if (stored) {
        _gui_store.setDelivery(stored, offband::gui::Delivery::Sending);
        guiStoreChanged(stored);
      } else {
        stored = _gui_store.addOwn(t, getRTCClock()->getCurrentTime(), text, len,
                                   ack ? offband::gui::Delivery::Sending : offband::gui::Delivery::None);
      }
      _gui_store_flash.ringChanged(_ms->getMillis());
    }
  }
#endif
  if (ack) {
    // #999: this table is circular and overwrite-oldest with NO free-slot search, so
    // wrapping onto a slot whose ACK has not arrived yet permanently destroys that
    // message's delivery confirmation: processAck() finds no match and pushes no
    // PUSH_CODE_SEND_CONFIRMED, so a message that really was delivered reads as
    // unconfirmed forever. On a GUI build the write below also overwrites
    // _gui_ack_seq[], orphaning that message's Delivery::Sending in the store.
    //
    // Today that happens silently, which is why it has never been diagnosed from a
    // capture. This makes it observable and nothing more -- DIAGNOSTIC ONLY, the
    // eviction still occurs. Reporting it to the client is #1000, and do NOT "fix" it
    // by expiring entries: late-ACK acceptance depends on them persisting (#994).
    //
    // The decision is in offband::ackEvictionOn so it can be host-tested; the rollover
    // and the free-slot age are the two ways a diagnostic like this lies. MESH_DEBUG_PRINTLN
    // is runtime-gated on g_meshLogEnabled and routes to the caplog sink, so this costs
    // one flag test when caplog is off. `contact` points into the fixed contacts[] array
    // and cannot dangle; after a reuse it may name a different contact, which is
    // acceptable in a diagnostic line.
    // #2331: a held receipt can pin the very slot next_ack_idx already points at, after
    // the skip at the end of the previous send. Step past it before writing.
    if (pinnedAckSlots() & (1u << next_ack_idx)) {
      next_ack_idx = offband::ackSlotAfterSkipping(next_ack_idx, EXPECTED_ACK_TABLE_SIZE, pinnedAckSlots());
    }
    const offband::AckEviction evict = offband::ackEvictionOn(
        expected_ack_table[next_ack_idx].ack,
        (uint32_t) expected_ack_table[next_ack_idx].msg_sent,
        (uint32_t) _ms->getMillis());
    if (evict.loses_confirmation) {
      MESH_DEBUG_PRINTLN("[ack-evict] pending ack=%08X age=%lums contact=%s",
                         (unsigned int) expected_ack_table[next_ack_idx].ack,
                         (unsigned long) evict.age_ms,
                         expected_ack_table[next_ack_idx].contact
                             ? expected_ack_table[next_ack_idx].contact->name : "?");
    }
#ifdef OFFBAND_GUI
    _gui_ack_seq[next_ack_idx] = stored;
#endif
    expected_ack_table[next_ack_idx].msg_sent = _ms->getMillis();  // add to circular table
    expected_ack_table[next_ack_idx].ack = ack;
    expected_ack_table[next_ack_idx].contact = &to;
    expected_ack_table[next_ack_idx].msg_ts = timestamp;   // #2483: names the message across attempts
    expected_ack_table[next_ack_idx].pinned = false;   // a fresh send is never held yet
    // #2331: skip slots pinned by held introductions, so their accept ACK still matches.
    next_ack_idx = offband::ackSlotAfterSkipping(next_ack_idx, EXPECTED_ACK_TABLE_SIZE, pinnedAckSlots());
  }
  if (flood) *flood = result == MSG_SEND_SENT_FLOOD;
  if (expected_ack) *expected_ack = ack;
  if (est_timeout) *est_timeout = timeout;
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdSendChannel(uint8_t idx, uint32_t timestamp, const char* text, size_t len) {
  ChannelDetails channel;
  if (!getChannel(idx, channel)) return CmdResult::NotFound;
  // #611: keep the on-air packet hash so a capable client can correlate this
  // send with an observer sighting via the 0xC6 query.
  uint8_t sent_hash[MAX_HASH_SIZE];
  if (!sendGroupMessage(timestamp, channel.channel, _prefs.node_name, text, len, sent_hash)) {
    return CmdResult::Failed;
  }
  recordSentPktHash(timestamp, idx, sent_hash);
#ifdef OFFBAND_GUI
  // #1464: keep the channel send, and watch for repeaters passing it on.
  const int t = guiThreadForChannel(idx);
  if (t >= 0) {
    const uint32_t seq =
        _gui_store.addOwn(t, getRTCClock()->getCurrentTime(), text, len, offband::gui::Delivery::None);
    if (seq) _gui_repeats.watch(sent_hash, seq, _ms->getMillis());
    _gui_store_flash.ringChanged(_ms->getMillis());
  }
#endif
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdSendAdvert(bool flood) {
  mesh::Packet* pkt;
  if (_prefs.advert_loc_policy == ADVERT_LOC_NONE) {
    pkt = createSelfAdvert(_prefs.node_name);
  } else {
    pkt = createSelfAdvert(_prefs.node_name, sensors.node_lat, sensors.node_lon);
  }
  if (!pkt) return CmdResult::Busy;
  if (flood) {
    TransportKey default_scope;
    memcpy(&default_scope.key, _prefs.default_scope_key, sizeof(default_scope.key));
    sendFloodScoped(default_scope, pkt, 0);
  } else {
    sendZeroHop(pkt);
  }
#ifdef OFFBAND_GUI
  _gui_metrics.advert.record(_ms->getMillis(), flood);
#endif
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdSetChannel(uint8_t idx, const char* name, const uint8_t secret[16]) {
#ifdef OFFBAND_GUI
  static_assert(MAX_GROUP_CHANNELS <= offband::gui::kGuiMaxChannels,
                "GuiPrefs::channel_notify must cover every channel slot");
#endif
  // Read before writing: the app's channel-set carries a name and a secret and nothing
  // else, so anything the badge keeps per channel has to be carried over here or it is
  // lost. setChannel() copies the struct whole (#1523).
  ChannelDetails before;
  const bool got = getChannel(idx, before);
  const bool was_empty = !got || before.name[0] == 0;

  // #1865: never put a different channel over one already in the slot. The
  // caller cannot know what a slot holds; changing a key is clear-then-add.
  // #1896: slot 0 is Public's: Public is never cleared, goes nowhere else, and
  // no other channel goes into slot 0.
  const offband::SlotWrite verdict =
      got ? offband::slotWriteDecision(idx, before.name, before.channel.secret, name, secret,
                                       offband::kPublicChannelKey)
          : offband::SlotWrite::Write;
  if (verdict != offband::SlotWrite::Write) {
    const char* what = verdict == offband::SlotWrite::RefusePublic       ? "clearing Public"
                       : verdict == offband::SlotWrite::RefusePublicSlot ? "Public outside its slot"
                       : verdict == offband::SlotWrite::RefuseReserved   ? "another channel in Public's slot"
                                                                          : "overwrite";
    mesh_log_line(MLOG_BOOT, "[chan] refused %s slot=%u\n", what, (unsigned)idx);
    return CmdResult::Occupied;
  }
  // #1896: Public into its slot moves whatever is there rather than wiping it.
  if (name[0] != 0 && idx == offband::kPublicSlot) {
    placePublicInSlot0(name, true);
    return CmdResult::Ok;
  }

  ChannelDetails channel;
  StrHelper::strncpy(channel.name, name, 32);
  memset(channel.channel.secret, 0, sizeof(channel.channel.secret));
  // #1865: a clear keeps no key, whatever the caller sent. Channels are matched on
  // the secret, so a nameless slot holding one would still take that channel's traffic.
  if (name[0] != 0) memcpy(channel.channel.secret, secret, 16);  // only 128-bit secrets are supported
  // #1523: keep the tune through a rename from the phone, but not across a REPLACEMENT.
  // The slot is what the app addresses, so "not empty" is also true when a different
  // channel is being dropped into it; the secret is what says whether this is still the
  // same channel. Only the first 16 bytes are compared because that is all CMD_SET_CHANNEL
  // carries -- the 256-bit variant is refused above.
  const bool same_channel = !was_empty &&
                            memcmp(before.channel.secret, secret, 16) == 0;
  channel.tune = offband::channelTuneAfterEdit(was_empty, same_channel, before.tune);
  // #606: the notification mode follows the tune's rule exactly -- kept through a
  // rename, dropped across a replacement. Without this, renaming a channel from the
  // phone would silently clear the mode set on the device; with occupancy alone, a
  // different channel dropped into the slot would inherit a mode chosen for the one
  // that is gone.
  channel.notify = offband::channelNotifyAfterEdit(was_empty, same_channel, before.notify);
  if (!setChannel(idx, channel)) return CmdResult::NotFound;
  saveChannels();
#ifdef OFFBAND_GUI
  // A channel the app adds is in Chats straight away, before its first
  // message (#1741).
  if (name[0] != 0) guiThreadForChannel(idx);
  // A newly joined channel takes the default notification mode (#1457); an
  // edit of an existing one keeps the mode it has.
  if (was_empty && name[0] != 0) {
    _prefs.gui.onChannelJoined(idx);
    savePrefs();
  }
#endif
  return CmdResult::Ok;
}

// #1896: Public into slot 0, and one Public on the radio (owner, 2026-10-28:
// slot 0 "should always remain public"; "move don't wipe"). The channel found
// in slot 0 moves to the slot Public leaves, or the first empty one; only a
// full table with no Public leaves it nowhere. A tune and a notification mode
// travel with their channel. `name` renames Public (nullptr keeps its name, or
// "Public"); `live` is false at boot, before the GUI's message store exists.
// Returns whether anything changed, so an already-correct boot writes nothing.
bool MyMesh::placePublicInSlot0(const char* name, bool live) {
  const uint8_t* key = offband::kPublicChannelKey;
  const int s0 = offband::kPublicSlot;
  ChannelDetails at0;
  const bool got0 = getChannel(s0, at0);
  const bool zero_used = got0 && at0.name[0] != 0;
  const bool zero_public = zero_used && offband::slotHoldsKey(at0.channel.secret, key);
  bool changed = false;
#ifdef OFFBAND_GUI
  const offband::gui::NotifyMode zero_mode = _prefs.gui.channelMode(uint8_t(s0));
#endif

  if (zero_public) {
    if (name && name[0] && strcmp(at0.name, name) != 0) {   // a rename; tune and mode stay
      StrHelper::strncpy(at0.name, name, sizeof(at0.name));
      setChannel(s0, at0);
      changed = true;
    }
  } else {
    ChannelDetails scratch;
    const int dest = offband::slotZeroDestination(
        MAX_GROUP_CHANNELS,
        // The rule reads each slot before asking for the next, so one buffer serves.
        [&](int i, const char** n, const uint8_t** s) {
          if (!getChannel(i, scratch)) return false;
          *n = scratch.name;
          *s = scratch.channel.secret;
          return true;
        },
        key);
    // Not zeroed, and does not need to be: the carry below reads only .tune and .notify
    // when `dest < 0` short-circuits before getChannel() fills this, and ChannelDetails
    // gives both of those in-struct initializers precisely so a site that does not write
    // them reads "unset" instead of a stack byte (see ChannelDetails.h). `name` is read
    // only on the public_was_at_dest path, where getChannel() has filled it.
    ChannelDetails old_public;
    const bool public_was_at_dest = dest >= 0 && getChannel(dest, old_public) && old_public.name[0] != 0 &&
                                    offband::slotHoldsKey(old_public.channel.secret, key);

    ChannelDetails pub;
    memset(&pub, 0, sizeof pub);
    const char* pub_name = name && name[0] ? name : (public_was_at_dest ? old_public.name : "Public");
    StrHelper::strncpy(pub.name, pub_name, sizeof(pub.name));
    memcpy(pub.channel.secret, key, 16);
    // #606: the tune AND the notify mode travel with Public. Through one helper that
    // writes both, because #1625 wrote the tune's carry as a bare line here and #606 then
    // added a second resident to the same spare field that this line did not copy -- so a
    // user who silenced Public had it sound again at the next boot that re-placed slot 0.
    offband::carryChannelPrefs(public_was_at_dest, old_public.tune, old_public.notify,
                               &pub.tune, &pub.notify);
#ifdef OFFBAND_GUI
    const offband::gui::NotifyMode public_mode =
        public_was_at_dest ? _prefs.gui.channelMode(uint8_t(dest)) : offband::gui::NotifyMode(_prefs.gui.notify_default);
#endif
    setChannel(s0, pub);

    if (zero_used) {
      if (dest >= 0) {
        setChannel(dest, at0);   // moved whole: name, key, tune
#ifdef OFFBAND_GUI
        _prefs.gui.setChannelMode(uint8_t(dest), zero_mode);
#endif
        mesh_log_line(MLOG_BOOT, "[chan] '%s' moved from slot 0 to slot %d for Public\n", at0.name, dest);
      } else {
        mesh_log_line(MLOG_BOOT, "[chan] '%s' in slot 0 lost: no empty slot to move it to\n", at0.name);
      }
    } else if (public_was_at_dest) {
      ChannelDetails empty;
      memset(&empty, 0, sizeof empty);
      setChannel(dest, empty);
    }
#ifdef OFFBAND_GUI
    _prefs.gui.setChannelMode(uint8_t(s0), public_mode);
#endif
    if (public_was_at_dest) mesh_log_line(MLOG_BOOT, "[chan] Public moved to slot 0 from slot %d\n", dest);
    else mesh_log_line(MLOG_BOOT, "[chan] Public placed in slot 0\n");
    changed = true;
  }

  // One Public: any other copy is cleared, past the guard (which refuses it).
  ChannelDetails other;
  for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
    if (i == s0 || !getChannel(i, other) || other.name[0] == 0) continue;
    if (!offband::slotHoldsKey(other.channel.secret, key)) continue;
    memset(&other, 0, sizeof other);
    setChannel(i, other);
    mesh_log_line(MLOG_BOOT, "[chan] duplicate Public cleared from slot %d\n", i);
    changed = true;
  }

  if (!changed) return false;
  saveChannels();
#ifdef OFFBAND_GUI
  savePrefs();
  if (live) {
    for (int i = 0; i < MAX_GROUP_CHANNELS; i++) {
      if (getChannel(i, other) && other.name[0] != 0) guiThreadForChannel(uint8_t(i));
    }
  }
#else
  (void)live;
#endif
  return true;
}

#if ENV_INCLUDE_GPS == 1
// #2430: the GPS setting changes only when the user selects a value. These are its only
// writers after boot, and every call leaves a line naming the control it came from.
void MyMesh::recordGpsSelection(const char* src) {
  _gps_selection = offband::gpsSelectionOf(_prefs.gps_mode, _prefs.gps_enabled);
  _gps_selection_set = true;
  mesh_log_line(MLOG_BOOT, "[gps] setting %s (stored=%u enabled=%u), from %s\n",
                offband::gpsModeName(gpsMode()), (unsigned)_prefs.gps_mode,
                (unsigned)_prefs.gps_enabled, src);
}

void MyMesh::setGpsMode(offband::GpsMode m, const char* src) {
  _prefs.gps_mode = offband::gpsStoredModeForPick(m, _prefs.gps_mode);   // gps-writer: user selection
  _prefs.gps_enabled = offband::gpsEnabledForMode(m);                    // gps-writer: user selection
  recordGpsSelection(src);
  savePrefs();
  applyGpsPrefs();   // pushes the hardware and bumps the generation, so the machine re-arms
}

void MyMesh::setGpsEnabled(bool on, const char* src) {
  _prefs.gps_enabled = on ? 1 : 0;   // gps-writer: user selection (the on/off switch)
  recordGpsSelection(src);
  savePrefs();
  applyGpsPrefs();
}

void MyMesh::gpsSelectionGuard() {
  if (!_gps_selection_set) return;   // before begin() has loaded the prefs
  // Nothing but setGpsMode()/setGpsEnabled() may write these, and both re-record the
  // selection, so a difference is a writer that bypassed them: a new code path, a stray
  // pointer, a corrupt reload. Put the selection back, and say so at ERROR with both values.
  const uint8_t was_mode = _prefs.gps_mode, was_en = _prefs.gps_enabled;
  if (!offband::gpsSelectionRestore(_gps_selection, _prefs.gps_mode, _prefs.gps_enabled)) return;   // gps-writer: the guard restoring the selection
  mesh_log_line(MLOG_ERROR,
                "[gps] ERROR: stored setting changed without a user selection: stored=%u enabled=%u, "
                "selected stored=%u enabled=%u. Restored the selection.\n",
                (unsigned)was_mode, (unsigned)was_en, (unsigned)_gps_selection.mode,
                (unsigned)_gps_selection.enabled);
  savePrefs();
  applyGpsPrefs();
}
#endif

#if defined(OFFBAND_GPS_POWER_SAVE)
// #1556: Power save's duty cycle.
//
// The rules are in helpers/GpsPowerMode.h and host-tested; this is only the part that
// touches the sensor manager. GPS is driven through setSettingValue("gps", ...), the lever
// the app and the CLI already use, so there is one way GPS gets switched.
//
// A board with no mode stored resolves to On or Off, never Power save, so this returns
// early on it and its behaviour is exactly what it is today.
void MyMesh::gpsPowerLoop() {
  const offband::GpsMode mode = gpsMode();
  const uint32_t gen = _gps_mode_gen;

  // Re-arm on a mode change OR on a bump of the generation. The generation is what makes
  // re-selecting the mode already in effect a real "try now" (#1557): a check for a
  // changed mode alone would make that gesture a silent no-op, and someone looking at a
  // four-hour wait would have no way out but a reboot.
  if (offband::gpsShouldRearm(_gps_primed, _gps_seen_mode, _gps_seen_gen, mode, gen)) {
    _gps_primed = true;
    _gps_seen_mode = mode;
    _gps_seen_gen = gen;
    _gps_applied = -1;   // unknown: the first tick applies unconditionally
    _gps_wait_ms = 0;
    _gps_machine.reset(offband::gpsConfigFromPrefs(_prefs.gps_ps_interval_s), mode, millis());
  }

  if (mode != offband::GpsMode::PowerSave) {
    _gps_activity = mode == offband::GpsMode::Off ? offband::GpsActivity::Off
                                                  : offband::GpsActivity::On;
    _gps_wait_ms = 0;
    return;
  }

  // ONE snapshot, for both the decision and the log. Reading the fix inside tick() and the
  // satellite count afterwards would let them disagree, and the log is the only view of
  // this a bench ever gets.
  const offband::GpsSnapshot snap = sensors.gpsSnapshot();
  // #2627: acquiring = the module has sent the time or reports satellites in use. The
  // provider clears both at power-off, so either one here came from this try.
  const bool acquiring = snap.epoch != 0 || snap.sats > 0;
  const offband::GpsPowerAction a = _gps_machine.tick(millis(), snap.fix, acquiring);

  _gps_activity = a.activity;
  if (a.next_wait_ms > 0) {
    _gps_wait_ms = a.next_wait_ms;
    _gps_wait_until = millis() + a.next_wait_ms;
  } else if (a.activity == offband::GpsActivity::Searching) {
    _gps_wait_ms = 0;
  }

  // #2359: logged BEFORE the power is applied. On a board whose GPS shares a pad with
  // the log line, switching it off darkens the log, and this line is the reason and
  // the planned wait for that gap.
  if (a.attempt_started || a.fix_acquired || a.attempt_failed) {
    mesh_log_line(MLOG_DEBUG, "[gps] %s fails=%u wait_s=%u sats=%d\n",
                  a.fix_acquired ? "fix" : (a.attempt_failed ? "nofix" : "searching"),
                  (unsigned)a.failures, (unsigned)(a.next_wait_ms / 1000U), (int)snap.sats);
  }
  if (a.attempt_extended) {
    mesh_log_line(MLOG_DEBUG, "[gps] extend: acquiring at window end, cap_s=%u sats=%d time=%ld\n",
                  (unsigned)(offband::kGpsProgressCapMs / 1000U), (int)snap.sats,
                  (long)snap.epoch);
  }

  const int8_t want = a.gps_on ? 1 : 0;
  if (want != _gps_applied) {
    _gps_applied = want;
    sensors.setSettingValue("gps", a.gps_on ? "1" : "0");
  } else if (snap.active != (want != 0)) {
    // The screen reads this machine's view, so if the hardware has drifted from it the
    // screen is lying -- showing "next try 4h" while the receiver burns 70 mA, or the
    // reverse. setSettingValue("gps", ...) returns true unconditionally and writes the
    // enable pin synchronously, so this is not reachable today; review was right that
    // nothing CONFIRMS it, and an unreachable fault that is silent stays unreachable
    // only until it isn't. `snap.active` is the hardware's own answer, so say so, rate
    // limited to once a minute because this runs every loop.
    const uint32_t now = millis();
    if (_gps_mismatch_ms == 0 || now - _gps_mismatch_ms > 60000) {
      _gps_mismatch_ms = now;
      mesh_log_line(MLOG_ERROR, "[gps] state drift: want=%d hardware=%d\n", (int)want,
                    snap.active ? 1 : 0);
    }
  }
}
#endif

// #1525: the one writer of a channel's tune.
bool MyMesh::setChannelTune(uint8_t idx, uint8_t stored) {
  ChannelDetails ch;
  if (!getChannel(idx, ch)) return false;
  if (ch.tune == stored) return true;   // no flash write for a no-op
  ch.tune = stored;
  if (!setChannel(idx, ch)) return false;
  saveChannels();
  return true;
}

// #606: the one writer for a channel's notification mode, mirroring setChannelTune.
// A no-op writes no flash -- a client control bound to onChange can emit a burst of
// SETs, and an unconditional saveChannels() would put that burst on the filesystem.
bool MyMesh::setChannelNotify(uint8_t idx, uint8_t stored) {
  if (!offband::channelNotifySettable(stored)) return false;
  ChannelDetails ch;
  if (!getChannel(idx, ch)) return false;
  if (ch.notify == stored) return true;
  ch.notify = stored;
  if (!setChannel(idx, ch)) return false;
  saveChannels();
  return true;
}

CmdResult MyMesh::cmdSetRadio(uint32_t freq_khz, uint32_t bw_hz, uint8_t sf, uint8_t cr, bool repeat) {
  if (repeat && !isValidClientRepeatFreq(freq_khz)) return CmdResult::BadArgs;
  if (offband::gui::checkRadioParams(freq_khz, bw_hz, sf, cr) != CmdResult::Ok) return CmdResult::BadArgs;
  _prefs.sf = sf;
  _prefs.cr = cr;
  _prefs.freq = (float)freq_khz / 1000.0;
  _prefs.bw = (float)bw_hz / 1000.0;
  _prefs.setRepeatEn(repeat);
  savePrefs();
  // Applied live; the radio doesn't restart.
  radio_driver.setParams(_prefs.freq, _prefs.bw, _prefs.sf, _prefs.cr);
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdSetTxPower(int8_t dbm) {
  // #2761: above the board's maximum (or below -9) is saved at the limit and
  // answered OK, never rejected (ruling 5 on #2592). The app reads the saved
  // value back through the device query, so it shows what the radio uses.
  _prefs.tx_power_dbm = offband::limitTxPower(dbm, MAX_LORA_TX_POWER).value;
  savePrefs();
  radio_driver.setTxPower(_prefs.tx_power_dbm);
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdSetPathHashMode(uint8_t mode) {
  if (mode >= 3) return CmdResult::BadArgs;   // 1-, 2- or 3-byte hashes
  _prefs.path_hash_mode = mode;
  savePrefs();
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdResetPath(ContactInfo& contact) {
  contact.out_path_len = OUT_PATH_UNKNOWN;
  dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdShareContact(ContactInfo& contact) {
  return shareContactZeroHop(contact) ? CmdResult::Ok : CmdResult::Busy;
}

void MyMesh::cmdSetTime(uint32_t secs) {
  // #607 OWNER DECISION: an authenticated owner path (PIN-paired BLE / USB
  // session, or the device's own GUI) -- accepted in BOTH directions, no
  // plausibility gate. The old `secs >= curr` refusal made a future-poisoned
  // clock permanently uncorrectable. Every set is logged for the audit trail
  // (caplog tees the serial stream).
  uint32_t curr = getRTCClock()->getCurrentTime();
  getRTCClock()->setCurrentTime(secs);
  offband::logClockSet("client-set-time", curr, secs);
#if OFFBAND_SCREEN_UI
  _badge_clock_set_by_phone = true;   // #1233: the badge can show clock times now
#endif
}

void MyMesh::cmdReboot() {
  flushPending();
  board.reboot();
}

// What a restart or a power-off would lose: contacts and messages not yet written.
void MyMesh::flushPending() {
  bool pending = dirty_contacts_expiry != 0;  // a contacts write is still pending
#ifdef OFFBAND_GUI
  pending = pending || _contacts_save.active();   // or one is half-written
#endif
  if (pending) saveContacts();
#ifdef OFFBAND_GUI
  _gui_store_flash.flushNow();   // #1463: messages not yet written
#endif
}

#ifdef OFFBAND_GUI
#ifndef GUI_CONTACTS_PER_SLICE
  // ~5 ms a record on the V4 (1.8 s for 350 in one pass, #1326), so a slice
  // stays near 20 ms. The B8 bench checks frame time during a save.
  #define GUI_CONTACTS_PER_SLICE 4
#endif

void MyMesh::contactsSaveTick() {
  // #1472: an internal-flash write stops both cores while it erases, so the
  // save waits for a dim or dark screen -- unless it has waited 5 minutes.
  if (_contacts_save.active() || (dirty_contacts_expiry && millisHasNowPassed(dirty_contacts_expiry))) {
    const uint32_t now = millis();
    if (_gui_screen_idle) {
      _contacts_wait_since = 0;
    } else {
      if (_contacts_wait_since == 0) _contacts_wait_since = now | 1;
      if (now - _contacts_wait_since < StoreFlash::kMaxHoldMs) return;
    }
  }
  if (!_contacts_save.active()) {
    if (!dirty_contacts_expiry || !millisHasNowPassed(dirty_contacts_expiry)) return;
    if (_gui_store_flash.busy()) return;   // #1463: let the store's write finish first
    dirty_contacts_expiry = 0;   // a change during the save arms the next one
    if (!_store->beginContactsSave()) {
      saveContacts();            // can't open the temp file: one pass, as before
      return;
    }
    // Every slot, as saveContacts() writes them: getContactForSave(idx)
    // counts from slot 0, the anonymous-request slots included, so
    // getNumContacts() stopped 8 short and the newest 8 were never saved (#1551).
    _contacts_save_count = getTotalContactSlots();
    _contacts_save.begin(_contacts_save_count, GUI_CONTACTS_PER_SLICE);
    _contacts_save_t0 = millis();
    _contacts_slice_max_ms = 0;
    return;                      // first slice next tick
  }

  // An add appends a record: start over so the file holds a single snapshot.
  // A delete restarts at the removal itself; an overwrite-oldest replaces a
  // record in place, and an edit re-arms the next save.
  if (getTotalContactSlots() != _contacts_save_count) {
    _contacts_save_count = getTotalContactSlots();
    _store->beginContactsSave();
    _contacts_save.restart(_contacts_save_count);
  }

  size_t from, to;
  if (_contacts_save.next(&from, &to)) {
    const uint32_t t = millis();
    if (!_store->saveContactsSlice(this, save_filter, from, to)) {
      _contacts_save.cancel();
      _store->finishContactsSave(false);
      dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);  // try again later
      return;
    }
    const uint32_t ms = millis() - t;
    if (ms > _contacts_slice_max_ms) _contacts_slice_max_ms = ms;
    return;
  }

  const bool ok = _store->finishContactsSave(true);
  if (!ok) dirty_contacts_expiry = futureMillis(LAZY_CONTACTS_WRITE_DELAY);
#if defined(OFFBAND_MEM_TELEMETRY)
  static uint32_t s_saves = 0;
  mesh_log_line(MLOG_BOOT, "[mem] contacts_save n=%lu contacts=%d ms=%lu slice_max_ms=%lu ok=%d\n",
                (unsigned long)++s_saves, getNumContacts(), (unsigned long)(millis() - _contacts_save_t0),
                (unsigned long)_contacts_slice_max_ms, ok ? 1 : 0);
#endif
}
#endif

CmdResult MyMesh::cmdLogin(ContactInfo& to, const char* password, bool* flood, uint32_t* tag,
                           uint32_t* est_timeout) {
  uint32_t timeout = 0;
  int result = sendLogin(to, password, timeout);
  if (result == MSG_SEND_FAILED) return CmdResult::Busy;
  clearPendingReqs();
  memcpy(&pending_login, to.id.pub_key, 4);  // matched in onContactResponse()
  if (flood) *flood = result == MSG_SEND_SENT_FLOOD;
  if (tag) *tag = pending_login;
  if (est_timeout) *est_timeout = timeout;
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdStatusReq(ContactInfo& to, bool* flood, uint32_t* tag, uint32_t* est_timeout) {
  uint32_t t = 0, timeout = 0;
  int result = sendRequest(to, REQ_TYPE_GET_STATUS, t, timeout);
  if (result == MSG_SEND_FAILED) return CmdResult::Busy;
  clearPendingReqs();
  // FUTURE:  pending_status = tag;  // match this in onContactResponse()
  memcpy(&pending_status, to.id.pub_key, 4);  // legacy matching scheme
  if (flood) *flood = result == MSG_SEND_SENT_FLOOD;
  if (tag) *tag = t;
  if (est_timeout) *est_timeout = timeout;
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdPathDiscovery(ContactInfo& to, bool* flood, uint32_t* tag, uint32_t* est_timeout) {
  uint32_t t = 0, timeout = 0;
  // 'Path Discovery' is just a special case of flood + Telemetry req
  uint8_t req_data[9];
  req_data[0] = REQ_TYPE_GET_TELEMETRY_DATA;
  req_data[1] = ~(TELEM_PERM_BASE);  // inverse permissions mask (ie. we only want BASE telemetry)
  memset(&req_data[2], 0, 3);  // reserved
  getRNG()->random(&req_data[5], 4);   // random blob to help make packet-hash unique
  auto save = to.out_path_len;    // temporarily force sendRequest() to flood
  to.out_path_len = OUT_PATH_UNKNOWN;
  int result = sendRequest(to, req_data, sizeof(req_data), t, timeout);
  to.out_path_len = save;
  if (result == MSG_SEND_FAILED) return CmdResult::Busy;
  clearPendingReqs();
  pending_discovery = t;  // matched in onContactPathRecv()
  if (flood) *flood = result == MSG_SEND_SENT_FLOOD;
  if (tag) *tag = t;
  if (est_timeout) *est_timeout = timeout;
  return CmdResult::Ok;
}

CmdResult MyMesh::cmdTrace(uint32_t tag, uint32_t auth, uint8_t flags, const uint8_t* path, uint8_t path_len,
                           uint32_t* est_timeout) {
  auto pkt = createTrace(tag, auth, flags);
  if (!pkt) return CmdResult::Busy;
  sendDirect(pkt, path, path_len);
  // After sendDirect, which sets the packet's path.
  uint32_t t = _radio->getEstAirtimeFor(pkt->payload_len + pkt->path_len + 2);
  if (est_timeout) *est_timeout = calcDirectTimeoutMillisFor(t, path_len >> (flags & 0x03));
  return CmdResult::Ok;
}

#ifdef OFFBAND_GUI
// The store's thread for a contact (a room server's is a Room) or a channel,
// made on first use; -1 if the thread table is full (#1464).
int MyMesh::guiThreadFor(const ContactInfo& contact) {
  using offband::gui::ThreadKind;
  const ThreadKind kind = contact.type == ADV_TYPE_ROOM ? ThreadKind::Room : ThreadKind::Direct;
  const int before = _gui_store.threadCount();
  const int t = _gui_store.thread(kind, contact.id.pub_key, PUB_KEY_SIZE, contact.name);
  if (_gui_store.threadCount() != before) _gui_store_flash.indexChanged(_ms->getMillis());
  return t;
}

int MyMesh::guiThreadForChannel(uint8_t idx) {
  ChannelDetails ch;
  if (!getChannel(idx, ch)) return -1;
  const int before = _gui_store.threadCount();
  const int t = _gui_store.thread(offband::gui::ThreadKind::Channel, ch.channel.secret,
                                  sizeof(ch.channel.secret), ch.name);
  if (_gui_store.threadCount() != before) _gui_store_flash.indexChanged(_ms->getMillis());
  return t;
}

offband::gui::FixType MyMesh::guiFixType() {
#if ENV_INCLUDE_GPS == 1
  LocationProvider* loc = sensors.getLocationProvider();
  return offband::gui::fixType(sensors.gpsHasFix(), loc != nullptr && loc->fixMode() == 3);
#else
  return offband::gui::FixType::None;
#endif
}
#endif

void MyMesh::postGuiReply(GuiReply kind, const uint8_t* pub_key, uint32_t tag, bool ok, const uint8_t* body,
                          size_t len) {
#ifdef OFFBAND_GUI
  using offband::gui::ReplyKind;
  static_assert(uint8_t(ReplyKind::Login) == GUI_REPLY_LOGIN && uint8_t(ReplyKind::Status) == GUI_REPLY_STATUS &&
                    uint8_t(ReplyKind::Trace) == GUI_REPLY_TRACE && uint8_t(ReplyKind::Path) == GUI_REPLY_PATH,
                "MyMesh::GuiReply must mirror offband::gui::ReplyKind");
  _gui_replies.post(ReplyKind(kind), pub_key, tag, _ms->getMillis(), ok, body, len);
#else
  (void)kind; (void)pub_key; (void)tag; (void)ok; (void)body; (void)len;
#endif
}

// To check if there is pending work
bool MyMesh::hasPendingWork() const {
#ifdef OFFBAND_GUI
  if (_contacts_save.active()) return true;   // #1458: a save is half-written
  if (_gui_store_flash.busy()) return true;   // #1463: so is a store write
#endif
  return _mgr->getOutboundTotal() > 0 || dirty_contacts_expiry != 0;
}
