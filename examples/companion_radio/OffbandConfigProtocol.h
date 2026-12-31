// examples/companion_radio/OffbandConfigProtocol.h
//
// Offband config command -- companion-API wire CONTRACT (Epic F / F1, #160).
//
// Design-of-record: OffbandMesh/meshcore-firmware#143 (Option 2 -- locked).
// Epic F: #159.  Client mirror: OffbandMesh/meshcore-client #64 (agent DarkBasin).
//
// ONE Offband-owned companion-API command (CMD_OFFBAND_CONFIG) lets the Offband
// client read/write observer + companion settings as key/value, plus a paginated
// read of the 10-slot MQTT broker pool. It is a THIN ADAPTER over
// dispatchObserverCli() -- the exact backend the `_sys` channel uses -- so it
// inherits ConfigSchema validation + secret redaction with zero new logic.
//
// This header is the contract BOTH repos implement; keep it byte-for-byte in sync
// with the client codec (#64).
//
// CODE OWNERSHIP --------------------------------------------------------------
// Offband-owned, deliberately high to stay clear of upstream MeshCore growth:
//   upstream CMD codes today: 1..65 (max 65); 44..49 reserved (WiFi); 40/41 are
//   custom-vars.  upstream RESP codes today: 0..28.
// We never reuse an upstream code and never define inside 44..49. Because the
// command is ours, we are NOT bound by the 140-byte GET_CUSTOM_VARS sub-cap --
// frames use the full MAX_FRAME_SIZE (176).

#pragma once
#include <stdint.h>

// ===========================================================================
// HARDENING GUARD (F7 #168) -- the config command must NOT ship on the
// UNAUTHENTICATED TCP companion.
// ===========================================================================
// main.cpp selects SerialWifiInterface (a WiFiServer on TCP port 5000 with NO
// connection auth) whenever WIFI_SSID is defined -- in preference to PIN-paired
// BLE. CMD_OFFBAND_CONFIG can rewrite WiFi/MQTT-broker credentials and repoint
// the MQTT uplink, so exposing it on that socket = an unauthenticated control
// channel reachable by any host on the device's LAN. Observer builds use runtime
// WiFi (WifiBootstrap) + BLE companion and deliberately omit WIFI_SSID; this
// guard makes that invariant load-bearing instead of a convention. Authenticating
// the TCP companion is the real fix -- tracked in #167 (P1).
#if defined(OFFBAND_OBSERVER) && defined(WIFI_SSID)
#error "Offband observer config command would be exposed on the unauthenticated TCP companion (WIFI_SSID selects SerialWifiInterface :5000, no auth). Build the observer with BLE_PIN_CODE + runtime WiFi (WifiBootstrap), not WIFI_SSID. See #167 / #168."
#endif

namespace offband {

// ---------------------------------------------------------------------------
// Command + response codes (companion-API frame byte [0])
// ---------------------------------------------------------------------------
// Offband extension space starts at 0xC0 -- far above upstream's current max
// (65); leaves 66..191 for upstream growth, 0xC0.. for Offband.
//
// 0xC-RANGE ALLOCATION MAP (frame byte[0]) -- keep this current when adding a
// code. NOTE: some codes are #defined in MyMesh.cpp (GPS, CAPLOG), not here, so
// grep the WHOLE 0xC range before claiming one (a partial grep missed FEM_LNA
// and collided CAPLOG onto 0xC3 -- #408). Next free: 0xC7.
//   0xC0 CMD_OFFBAND_CONFIG    (this file)
//   0xC1 CMD_OFFBAND_GPS       (MyMesh.cpp)
//   0xC2 CMD_OFFBAND_BLOCK     (this file)
//   0xC3 CMD_OFFBAND_FEM_LNA   (this file)
//   0xC4 CMD_OFFBAND_CAPLOG    (MyMesh.cpp, #396)
//   0xC5 CMD_OFFBAND_DEVICE_UI (this file, #509/#510)
//   0xC6 CMD_OFFBAND_PKT_HASH  (this file, #611)

// === 0xC5 DEVICE-UI COMMAND -- CANONICAL WIRE CONTRACT (#509/#510) ============
// Owner-directed 2026-08-01: FIRMWARE OWNS THIS CONTRACT. The client codes to what
// is written here; this file is the single source of truth for both repos. Do not
// negotiate a divergent shape in chat or in the client and back-fill it here.
//
// ONE command code, sub-typed -- deliberately not two codes. Both surfaces
// (notification scope, button-action matrix) are one settings channel, and the
// 0xC range is a contended resource that has already produced two collisions
// (#408 0xC3, #427-vs-#365 on the caps bits). One code, many sub-codes, scales.
//
//   REQUEST                          REPLY
//   [0xC5][0x01]                     [0xC5][0x01][scope]              scope GET
//   [0xC5][0x02][scope]              [0xC5][0x02][scope]              scope SET (echo)
//   [0xC5][0x03]                     [0xC5][0x03][mask][n]([seq][action])*n   matrix GET
//   [0xC5][0x04][seq][action]        [0xC5][0x04][seq][action]        matrix SET (echo)
//   (any, on failure)                [0xC5][0x7F][reason]             error
//
// scope   : NOTIFY_SCOPE_ALL 0 / SELF 1 / NONE 2 (see NodePrefs.h)
// seq     : 0 single, 1 double, 2 triple, 3 quadruple.
//           LONG PRESS IS NOT ASSIGNABLE -- it is the CLI-rescue / power-off escape
//           hatch and must never be user-remappable, or a board can be rendered
//           unrecoverable by a bad assignment.
// action  : 0 none, 1 send advert, 2 toggle GPS, 3 cycle notify scope,
//           4 battery/status beep, 5 cycle alert output (#2855: only where the
//           alert output exists, tag 0x0B; elsewhere a SET of it is reason 1)
// mask    : bit N set = action N is supported ON THIS BOARD. Required by #474 --
//           the client renders the DEVICE-reported action set, never a hardcoded
//           list. A buzzer-less board clears bit 3/4; a GPS-less board clears bit 2.
// reason  : 1 unsupported action on this board, 2 unknown sequence,
//           3 no buzzer, 4 no GPS, 5 malformed frame.
//           A distinct reason byte -- NOT the generic ERR_CODE_ILLEGAL_ARG -- because
//           both epics require the user be shown WHY an assignment was refused.
//
// Gated on OFFBAND_CAP2_NOTIFY_SCOPE (caps byte 2, bit 0). A client that does not
// see the bit must never emit 0xC5.
// ==============================================================================
constexpr uint8_t CMD_OFFBAND_DEVICE_UI       = 0xC5;
constexpr uint8_t RESP_CODE_OFFBAND_DEVICE_UI = 0xC5;
constexpr uint8_t OFFBAND_UI_SCOPE_GET  = 0x01;
constexpr uint8_t OFFBAND_UI_SCOPE_SET  = 0x02;
constexpr uint8_t OFFBAND_UI_MATRIX_GET = 0x03;
constexpr uint8_t OFFBAND_UI_MATRIX_SET = 0x04;
// #542 B1: indicator sub-codes. Gated on OFFBAND_CAP2_INDICATORS (NOT the buzzer) --
// a display/LED setting needs no buzzer. display mode: 0 auto, 1 always-on, 2 always-off.
constexpr uint8_t OFFBAND_UI_DISPLAY_GET = 0x05;  // -> [0xC5][0x05][mode]
constexpr uint8_t OFFBAND_UI_DISPLAY_SET = 0x06;  // [0xC5][0x06][mode] -> echo
constexpr uint8_t OFFBAND_UI_LED_GET     = 0x07;  // -> [0xC5][0x07][on]
constexpr uint8_t OFFBAND_UI_LED_SET     = 0x08;  // [0xC5][0x08][on]   -> echo

// #1990: display rotation, in DEGREES (0 or 180). Its own GET/SET pair rather than a
// trailing byte on 0x05/0x06 -- owner-ruled 2026-11-04. Every other setting on this
// command is a paired GET/SET, and overloading DISPLAY_SET with a variable-length
// payload would have been the first exception; the sub-code space is not scarce.
//
//   ROTATION_GET  [0xC5][0x1A]        -> [0xC5][0x1A][deg]
//   ROTATION_SET  [0xC5][0x1B][deg]   -> [0xC5][0x1B][deg]
//
// #1990: originally allocated 0x18/0x19. MOVED to 0x1A/0x1B on 2026-11-04 after a
// COLLISION: epic/606-channel-notify had already taken 0x18/0x19 for
// OFFBAND_UI_CHNOTIFY_GET/SET in commit b66a1cfa (2026-11-03), a local branch with
// seven unlanded commits. Nothing on `origin` claimed them, which is exactly why
// scanning the merged tree and the remote was not enough -- see the allocation note
// below, and scripts/check_subcode_uniqueness.py, which now scans unmerged work too.
//
// The SET echo carries the value as STORED AND APPLIED, not as requested, so a client
// can tell a refusal from a silent discard. Errors:
//   [0xC5][0x7F][5]   MALFORMED               deg is neither 0 nor 180
//   [0xC5][0x7F][10]  NO_ROTATION             display present, driver cannot rotate
//   [0xC5][0x7F][6]   UNSUPPORTED_INDICATOR   no controllable display at all
//
// Gated on OFFBAND_CAP2_INDICATORS only -- NO new capability bit, and explicitly
// **NO FIRMWARE_VER_CODE gate** (owner directive 2026-11-04). A client discovers
// support by sending ROTATION_GET once and treating any error as "hide the control";
// firmware predating this answers an unknown sub-code with [0xC5][0x7F][5], never
// silence, so the probe is always conclusive.
// SETTLED. This paragraph documents the wire shape; the VALUES live in the claim block
// below with every other number this work depends on, and are not redefined here.
//
// They were provisional when this was written, and the note said so: 0x1A/0x1B were the
// next free pair after #606's 0x18/0x19, but #606's registry lived on an unpushed branch
// and nothing could confirm them. They were claimed and merged in #1999, which is what
// made them real -- one definition, on the default branch, where another session reading
// the merged tree can see it. Two definitions of one number is how a registry stops being
// a registry, so the pair below is the only one.

// #1990: the only two legal rotations on the wire. Pure, so the native suite can pin
// it without standing up MyMesh. These are DEGREES, not sub-codes -- see
// scripts/check_subcode_uniqueness.py, which excludes them for that reason.
constexpr uint8_t OFFBAND_UI_ROTATION_0   = 0;
constexpr uint8_t OFFBAND_UI_ROTATION_180 = 180;
inline bool isValidUiRotation(uint8_t deg) {
  return deg == OFFBAND_UI_ROTATION_0 || deg == OFFBAND_UI_ROTATION_180;
}

// ---------------------------------------------------------------------------
// 0xC5 SUB-CODE ALLOCATION -- the constants are the authoritative list
// ---------------------------------------------------------------------------
// #1990: this note used to claim "0x01-0x08 were taken". It went stale as sub-codes
// were added and then MISLED a session into filing an epic against the wrong range.
// Do not restate the range in prose here -- grep the constants, or run the guard.
//
//   NEXT FREE: the "Next free sub-code" line at the end of the OFFBAND_UI_* constants.
//   0x7F is the error code, never reallocate.
//   (#2432: this note used to name a next-free value and an unmerged claim itself, and
//   both went stale -- it said 0x1C was next free long after 0x1C-0x1D had merged.)
//
// ALLOCATION IS MERGE-ORDERED, AND THAT IS NOT A FORMALITY. #1990 first took 0x18/0x19
// and collided head-on with #606. Both claims were invisible to every obvious check:
// nothing on `origin` referenced them, the merged tree did not, and a GitHub code
// search did not -- #606 lived on a LOCAL branch with seven unpushed commits, and the
// client half of #1990 lived in an unpushed worktree of another repo.
//
// So before taking a sub-code: scan local branches and every worktree, not just
// firmware-base and origin. `git for-each-ref refs/heads` plus `git worktree list`
// finds what `git ls-remote` cannot. scripts/check_subcode_uniqueness.py does this
// and fails on a cross-branch claim, because a collision compiles perfectly and only
// misbehaves against a real client.
//
// Treat any value as provisional until it merges.
//
// #1478: the eight custom tune slots. Gated on OFFBAND_CAP2_TUNES (#1788) -- a board
// whose UI does not play through the tune engine has no slots to fill.
//
// SLOT_GET  [0xC5][0x09][slot]
//   -> [0xC5][0x09][slot][len][name...]
//
//   `len` is the stored tune's LENGTH, `name` its derived display name (<= 12 chars,
//   taken from the RTTTL's own name field). An empty slot answers len 0 and no name.
//
//   It deliberately does NOT return the tune itself. A tune is up to 240 characters and
//   a frame carries at most MAX_FRAME_SIZE (176), or the negotiated ATT MTU minus 3 over
//   BLE -- 20 before negotiation. Returning the string would mean a second chunked
//   protocol in the read direction, for data the client is the one that sent. Length and
//   name are enough to show what is in a slot and to tell whether a push landed, and
//   they fit the 20-byte worst case: 4 header bytes plus at most 12 of name.
//
// SLOT_SET  [0xC5][0x0A][slot][offset][more][bytes...]
//   -> [0xC5][0x0A][slot][accepted_len]   on Accepted or Complete
//   -> [0xC5][0x7F][err]                  on anything refused
//
//   CHUNKED, because a tune does not fit a frame on any transport. The CLIENT picks each
//   chunk's size against maxFramePayload(5); the device takes whatever a frame carried.
//
//   `offset` must equal the number of bytes already accepted for this slot, and 0 starts
//   or restarts. Requiring it rather than trusting arrival order is what makes a dropped,
//   duplicated or reordered frame a reported error instead of a silently corrupted tune.
//   `more` = 1 means another chunk follows; 0 commits.
//
//   ONE push at a time, deliberately. An `offset` of 0 always restarts, so a second
//   client (or the same one changing its mind) takes over the assembly and the first gets
//   ERR_SLOT_OFFSET on its next chunk. A badge is paired with one app, so a transaction
//   id would be machinery for a case that does not arise -- but the refusal says where
//   the device is, so the loser can tell it was displaced rather than malformed.
//
//   A push in flight is also ABANDONED when the badge's own editor saves that slot, so a
//   stale commit cannot overwrite what the person just typed.
//
//   On commit the string is validated by the SAME validator a tune typed on the badge
//   gets, and refused the same way: divergent validation between the two routes is how
//   one of them becomes the trusted path and the other a trap. An empty commit (offset 0,
//   more 0, no bytes) CLEARS the slot, so deleting needs no third sub-code.
constexpr uint8_t OFFBAND_UI_SLOT_GET    = 0x09;
constexpr uint8_t OFFBAND_UI_SLOT_SET    = 0x0A;

// #1788: every setting a board's own screens can make, reachable from a client -- so a
// board with no keyboard, or no screen at all, can still be configured. Allocated
// 2026-10-23..25 after checking every live branch: 0x01-0x0A taken, 0x0B+ free.
//
// "The picker's rule", below, means: a builtin the picker names, or a custom slot that
// holds a tune. The picker skips the rest, so the wire refuses them.
//
// TUNES -- all gated on OFFBAND_CAP2_TUNES. SLOT_GET/SLOT_SET above are part of it too.
//
// CHTUNE_GET  [0xC5][0x0B][ch]          -> [0xC5][0x0B][ch][stored]
// CHTUNE_SET  [0xC5][0x0C][ch][stored]  -> [0xC5][0x0C][ch][stored]
//
//   One channel's own tune (#1789), in the byte as /channels2 stores it: 0 = Default
//   (inherit the global channel tune), otherwise tune id + 1. The SET accepts Default or
//   an id meeting the picker's rule, and refuses anything else with ERR_MALFORMED; the
//   device never stores some other tune in place of the one asked for. An empty or
//   out-of-range channel is ERR_MALFORMED too. The reply is re-read after the write.
//
// EVTONE_GET  [0xC5][0x0F][ev]          -> [0xC5][0x0F][ev][stored][effective]
// EVTONE_SET  [0xC5][0x10][ev][id]      -> [0xC5][0x10][ev][stored][effective]
//
//   One event's tune, as the Tones screen sets it. ev: 0 DM, 1 channel, 2 room, 3 new
//   contact, 4 ack, 5 sent (offband::ToneEvent). stored: the raw id, 0xFF = nothing chosen
//   (the board's compiled default plays). effective: the id that actually plays. The SET
//   takes a raw tune id -- NOT id + 1 -- meeting the picker's rule; the event picker has no
//   Default row, so 0xFF is refused like any other id it does not list.
//
// TUNE_PLAY   [0xC5][0x11][id]          -> [0xC5][0x11][id][result]
//
//   An audition, at preview priority so it never cuts off a notification. id must meet
//   the picker's rule. result: 0 played, 1 refused because something more important is
//   sounding, 2 refused because sound is off (offband::TonePlay).
//
// SLOT_READ   [0xC5][0x12][slot][offset]
//          -> [0xC5][0x12][slot][offset][more][bytes...]
//
//   A slot's whole tune, in chunks, so a client can edit it rather than only replace it.
//   Start at offset 0 and ask again at offset + bytes while more = 1. Chunk size follows
//   the transport (maxFramePayload). An empty slot answers more = 0 and no bytes; an
//   offset past the end is ERR_MALFORMED.
//
// SCREEN SETTINGS -- all gated on OFFBAND_CAP2_SCREEN_SETTINGS.
//
// SCREEN_GET  [0xC5][0x13]
// TEXT_SET    [0xC5][0x14][which][size]       which: 0 navigation, 1 messages
// SCROFF_SET  [0xC5][0x15][secs:2 LE]
// TZ_SET      [0xC5][0x16][tz]
// BATT_SET    [0xC5][0x17][action]            action: 0 back to auto, 1 set 100% here
//   all -> [0xC5][sub][nav][msg][scr_stored:2][scr_secs:2][tz]
//          [batt_stored:2][batt_full:2][batt_pinned]                      (14 bytes)
//
//   nav, msg: 0 large, 1 medium, 2 small. scr_stored: the Screen off pref in seconds, 0 =
//   the board's compiled timeout; scr_secs: what the display actually waits. A SET takes
//   only the steps the Screen off row offers (15, 30, 60, 120, 300). tz: an index into
//   src/helpers/TimeZones.h (append-only, 0 = not set, shows ages). batt_stored: the full
//   point in mV, 0 = nothing learned or pinned; batt_full: the mV the bar treats as 100%;
//   batt_pinned: 1 when set by hand, which auto-learn leaves alone. BATT_SET 1 pins the
//   CURRENT reading, as the Battery screen does, and is refused with ERR_BATT_TOO_HIGH or
//   ERR_BATT_NOT_CHARGED when that reading is not a plausible full cell. Every reply is
//   the whole set, re-read after the write; a refused value is ERR_MALFORMED.
//
// GPS_GET  [0xC5][0x0D]
// GPS_SET  [0xC5][0x0E][mode][interval_s:4 LE]
//   both -> [0xC5][sub][mode][stored][ps_ok][activity][interval_s:4 LE][wait_s:4 LE]
//
//   GPS mode (#1791). mode: 0 Off, 1 On, 2 Power save -- the mode in effect, resolved.
//   stored: the raw mode byte, 0xFF when never set. Picking Off leaves it unchanged, so
//   Off-then-On returns to it; it is how a client shows what On will come back as.
//   ps_ok = 1 when this build can run Power save, so the client offers the option only
//   where it does something. activity: 0 Off, 1 On, 2 searching, 3 sleeping between
//   fixes, 4 backed off after repeated failures (offband::GpsActivity). wait_s: seconds
//   until the next attempt while sleeping or backed off, else 0. The SET reply carries
//   the STORED values after the write, never an echo of the request.
//   interval_s is Power save's wait between attempts; 0 = the
//   compiled default. The SET clamps a non-zero interval into the range the device
//   accepts (offband::gpsPsIntervalForWrite) and replies with what it stored, so the
//   client shows the truth. A mode above 2 is ERR_MALFORMED; Power save on a build that
//   cannot run it is ERR_UNSUPPORTED_ACTION; no GPS at all is ERR_NO_GPS.
//   Gated on OFFBAND_CAP2_GPS_MODE.
constexpr uint8_t OFFBAND_UI_CHTUNE_GET  = 0x0B;
constexpr uint8_t OFFBAND_UI_CHTUNE_SET  = 0x0C;
constexpr uint8_t OFFBAND_UI_GPS_GET     = 0x0D;
constexpr uint8_t OFFBAND_UI_GPS_SET     = 0x0E;
constexpr uint8_t OFFBAND_UI_EVTONE_GET  = 0x0F;
constexpr uint8_t OFFBAND_UI_EVTONE_SET  = 0x10;
constexpr uint8_t OFFBAND_UI_TUNE_PLAY   = 0x11;
constexpr uint8_t OFFBAND_UI_SLOT_READ   = 0x12;
constexpr uint8_t OFFBAND_UI_SCREEN_GET  = 0x13;
constexpr uint8_t OFFBAND_UI_TEXT_SET    = 0x14;
constexpr uint8_t OFFBAND_UI_SCROFF_SET  = 0x15;
constexpr uint8_t OFFBAND_UI_TZ_SET      = 0x16;
constexpr uint8_t OFFBAND_UI_BATT_SET    = 0x17;
// #606: per-channel notification mode. Addressed by channel SLOT, exactly as CHTUNE
// (0x0B/0x0C) is, and stored on the same channel record -- one pref per channel, which
// the client and the device's own UI both write. There is no separate table.
//
//   [0xC5][0x18][chan_idx]          GET -> [0xC5][0x18][chan_idx][mode]
//   [0xC5][0x19][chan_idx][mode]    SET -> [0xC5][0x19][chan_idx][mode]
//
// The SET reply is the value RE-READ after the write, never an echo of the request, so a
// client always renders what the device holds. Gated on OFFBAND_CAP2_CHAN_NOTIFY.
//
// The two sub-code constants are NOT defined here. They live in the claim block below with
// every other number this epic depends on, because contract §2 makes the merged claim the
// registry and two definitions of one number is how a registry stops being one. This
// paragraph documents the wire shape; the claim owns the value.

// #606: the per-channel mode, AS STORED. 1-based, and 0 is NOT "all".
//
//   0  not set -> the device-wide notify_scope answers for this channel
//   1  all
//   2  mentions only  (the @[name] rule, same matcher as NOTIFY_SCOPE_SELF)
//   3  off
//
// 0 MUST mean "no choice made". The byte lives in the channel record's spare field,
// which is zero on every record written before this feature and on every fresh channel,
// so an encoding where 0 meant "all" would silently set every channel in the field to
// All. The tune byte in the same spare field is 1-based for the same reason.
//
// HOW A SET VALUE COMPOSES WITH THE DEVICE SCOPE -- the client needs this to render
// truthfully:
//   * A channel that HAS a mode decides for itself. There is no second switch to enable
//     first: write the mode and the radio obeys it.
//   * A channel with NO mode falls back to notify_scope, which is the default for
//     everything nobody has touched. That default is SELF.
//   * notify_scope NONE is ABSOLUTE and overrides a set channel. A user asking for
//     silence gets silence.
//
// There is NO "inherit" scope on the device, and firmware never grows one: inherit is a
// CLIENT concept -- a channel row in the app that follows the device setting instead of
// carrying its own. The firmware is the authority, so it has nothing to inherit from.
// A client's Inherit row maps to writing OFFBAND_CHNOTIFY_UNSET here.
constexpr uint8_t OFFBAND_CHNOTIFY_UNSET    = 0;
constexpr uint8_t OFFBAND_CHNOTIFY_ALL      = 1;
constexpr uint8_t OFFBAND_CHNOTIFY_MENTIONS = 2;
constexpr uint8_t OFFBAND_CHNOTIFY_OFF      = 3;
constexpr uint8_t OFFBAND_CHNOTIFY_COUNT    = 4;   // valid stored values are < this

// --- CLAIMED, NOT YET IMPLEMENTED (#1994) ------------------------------------
//
// These five are CLAIMS. They are merged ahead of their implementations on purpose:
// docs/offband_info_frame_contract.md §2 requires a number to be merged to
// firmware-base BEFORE a plan that uses it is approved and before any work begins.
//
// Why that order, in one sentence: an unmerged claim is INVISIBLE -- `git ls-remote`
// cannot see a branch nobody pushed, so two sessions reading the merged tree both
// correctly conclude the same number is free. That is how #606, #1001 and #1990 each
// independently took device-info offset 87, and how 0x18/0x19 came to be claimed twice.
//
// A constant here with no handler is therefore CORRECT, not dead code. The config-lint
// guard checks the reverse direction -- source using a number absent from this header.
constexpr uint8_t OFFBAND_UI_CHNOTIFY_GET = 0x18;   // #606: per-channel notify mode, read
constexpr uint8_t OFFBAND_UI_CHNOTIFY_SET = 0x19;   // #606: per-channel notify mode, write
constexpr uint8_t OFFBAND_UI_ROTATION_GET = 0x1A;   // #1990: display rotation, read
constexpr uint8_t OFFBAND_UI_ROTATION_SET = 0x1B;   // #1990: display rotation, write
constexpr uint8_t OFFBAND_UI_INFO_GET     = 0x1C;   // #1994: the capability advert
// #2215: RESERVED for multi-frame local CLI replies (Epic #2186). Radio to client only:
// continues a local CLI reply that a RESP_CODE_CLI_REPLY (29) frame started. A request
// carrying this sub-code is answered [0xC5][0x7F][0x05]. Not sent yet.
constexpr uint8_t OFFBAND_UI_CLI_REPLY_CONT = 0x1D; // #2215: RESERVED, not sent yet
// #2432: RESERVED for single-key DM introductions (Feature #2327, owner ruling option (b),
// 2026-12-02). Contract reconciled with the client (meshcore-client#1267) on #2327.
// Gated on OFFBAND_INFO_TAG_DM_INTRO (0x09). Implemented by Epics B, C and E (#2330,
// #2331, #2483); 0x23 by Epic F (#2490).
//
//   DMINTRO_GET    [0xC5][0x1E]                    -> [0xC5][0x1E][mode][signal]
//   DMINTRO_SET    [0xC5][0x1F][mode][signal]      -> [0xC5][0x1F][mode][signal]  (echo)
//     mode:   0 off, 1 ask (default), 2 auto      recipient: hold-and-ask, or add on arrival
//     signal: 0 off (default), 1 on               client opts in to 0x20/0x21 (sender side)
//             and 0x23 (recipient side, #2494). Resets to 0 on every new connection and
//             when the link drops, so a stock client is never sent them. Every set with
//             signal=1 starts a 0x23 sweep.
//   INTRO_HELD     [0xC5][0x20][ack:4 LE]          radio -> client, UNSOLICITED
//   INTRO_REVOKED  [0xC5][0x21][ack:4 LE][reason]  radio -> client, UNSOLICITED
//     reason: 1 queue full or per-sender cap, 2 expired, 3 declined, 4 blocked,
//             5 recipient has introductions off
//   INTRO_DECLINE  [0xC5][0x22][pubkey:32]         -> [0xC5][0x22][pubkey:32]  (echo)
//   INTRO_INBOUND  [0xC5][0x23][pubkey:32][held][name_len][name]  radio -> client, UNSOLICITED
//     #2494 (Epic F #2490, plan section 3c): `held` messages from that key wait for the
//     user to accept. held 0 clears the request and carries no name (name_len 0). name is
//     the name the sender signed, 1-31 bytes, not NUL-terminated, or the radio's own
//     `intro-XXYYZZ` when it no longer has one. A sweep opens with a start marker (all-zero
//     key, held 0xFF, name_len 0), sends one per held sender, then an end marker (all-zero
//     key, held 0, name_len 0). The client marks every request unconfirmed at the start
//     marker, confirms one per 0x23, and drops the rest at the end marker. A sweep follows
//     every 0x1F with signal=1, and also any notice the radio had to drop (queue overflow).
//     Frames go at most one per main-loop pass.
//
// `ack` is the same 4-byte expected ACK RESP_CODE_SENT carries for that send. Delivery
// needs no new frame: the ordinary PUSH_CODE_SEND_CONFIRMED for that ack resolves it.
// There is deliberately NO radio-side refusal of a held message's retry: a bare
// [0xC5][0x7F] names no sub-code, so the client would pin it on whatever settings write
// was outstanding (reconciliation on #2327).
constexpr uint8_t OFFBAND_UI_DMINTRO_GET    = 0x1E; // #2432
constexpr uint8_t OFFBAND_UI_DMINTRO_SET    = 0x1F; // #2432
constexpr uint8_t OFFBAND_UI_INTRO_HELD     = 0x20; // #2432: radio -> client only
constexpr uint8_t OFFBAND_UI_INTRO_REVOKED  = 0x21; // #2432: radio -> client only
constexpr uint8_t OFFBAND_UI_INTRO_DECLINE  = 0x22; // #2432
constexpr uint8_t OFFBAND_UI_INTRO_INBOUND  = 0x23; // #2494: radio -> client only
// #2642 (Epic Y #2632): the Queen City Con switch, Settings › Experimental on the GUI.
// Gated on OFFBAND_INFO_TAG_CONFERENCE (0x0A); a radio without the switch answers
// ERR_UNSUPPORTED_ACTION.
//
//   CONF_GET  [0xC5][0x24]        -> [0xC5][0x24][on]
//   CONF_SET  [0xC5][0x25][on]    -> [0xC5][0x25][on][joined][already][skipped]
//     on:      0 off (the default), 1 on. Anything else is ERR_MALFORMED.
//     joined:  conference channels this SET added to the radio
//     already: conference channels the radio already held, matched by key
//     skipped: conference channels that did not fit (no free slot, or the write failed)
//
// A SET to 1 adds the missing channels, as the radio's own switch does; a SET to 0
// removes nothing and reports 0 0 0. A SET to 1 while already on joins again, so it is
// also how a client re-adds a channel the user left. `on` in the SET reply is the value
// RE-READ after the write, never an echo of the request.
// These two start above INTRO_INBOUND (0x23, Epic F #2490 / #2494).
constexpr uint8_t OFFBAND_UI_CONF_GET       = 0x24; // #2642
constexpr uint8_t OFFBAND_UI_CONF_SET       = 0x25; // #2642
// #2855: the device-level alert output -- how an alert the notify scope allows is
// delivered. Gated on OFFBAND_INFO_TAG_ALERT_OUTPUT (0x0B), advertised only on a board with
// both sound and a motor; elsewhere both answer ERR_UNSUPPORTED_ACTION. Frames built in
// helpers/AlertOutputFrames.h.
//
//   ALERT_GET  [0xC5][0x26]          -> [0xC5][0x26][value]
//   ALERT_SET  [0xC5][0x27][value]   -> [0xC5][0x27][stored value]
//     value: 0 tune + vibe (the default), 1 tune only, 2 vibe only, 3 off. Anything else is
//     ERR_MALFORMED. The SET reply is the value RE-READ after the write, never an echo.
//
// Device-level, never per channel (owner, 2026-12-29). It decides how, never whether: Off
// leaves the scope, channel modes and tunes as they are, and never mutes the drivers, so
// the power-off chime and the button confirmations still play.
constexpr uint8_t OFFBAND_UI_ALERT_GET      = 0x26; // #2855
constexpr uint8_t OFFBAND_UI_ALERT_SET      = 0x27; // #2855
// Next free sub-code: 0x28. 0x7F is OFFBAND_UI_ERR and is not available.

// === 0xC5 0x1C CAPABILITY ADVERT TAGS (#1994) ================================
//
// Contract: docs/offband_info_frame_contract.md. THIS HEADER IS THE REGISTRY; the
// table in §5 of that document is a convenience copy and this file wins.
//
// A TAG'S PRESENCE IS THE CAPABILITY. There is no capability bitmap in this frame --
// the tags already answer "is this supported", and a bitmap beside them would be a
// second source of truth for one question. len 0 is the normal case and means "I have
// this feature, nothing to report"; a value is carried only where it is one or two
// bytes, fixed for the build, and has no sub-code of its own. An ABSENT tag means the
// board does not have the feature -- not an error, and not a zero value.
constexpr uint8_t OFFBAND_INFO_TAG_CHAN_NOTIFY      = 0x01;  // #606,  len 0; value via 0x18/0x19
constexpr uint8_t OFFBAND_INFO_TAG_DISPLAY_ROTATION = 0x02;  // #1990, len 0; value via 0x1A/0x1B
constexpr uint8_t OFFBAND_INFO_TAG_ACK_CAPACITY     = 0x03;  // #1001, len 1; no sub-code of its own
// #2067: display control and LED control are SEPARATE capabilities, because they are
// separate hardware and a board can have one without the other. OFFBAND_CAP2_INDICATORS
// below answers both with one bit, which is why a Heltec T096 -- real display, no
// controllable LED -- advertised LED control and then refused the write with
// [0xC5][0x7F][0x06]. Owner-verified on a T096, a SenseCAP T1000-E and a QCC badge.
//
// There is no room to fix this with bits: caps byte 2 is full (bits 0-7 all allocated)
// and byte 3 does not exist and will not (see the BYTE 3 block below). So the per-
// indicator answer lives here, as tags.
constexpr uint8_t OFFBAND_INFO_TAG_DISPLAY_CONTROL  = 0x04;  // #2067, len 0; value via 0x05/0x06
constexpr uint8_t OFFBAND_INFO_TAG_LED_CONTROL      = 0x05;  // #2067, len 0; value via 0x07/0x08
// #2211: RESERVED for the companion CLI (Epic #2186). Two surfaces, two tags: a radio
// with one and not the other must not be offered the other. Not emitted yet.
//   0x06 CLI_LOCAL:  CMD_RUN_CLI_COMMAND (66) -> RESP_CODE_CLI_REPLY (29) from the
//                    companion's own client.
//   0x07 CLI_REMOTE: TXT_TYPE_CLI_COMMAND (3) -- sent for the client, and run when it
//                    arrives from a contact granted remote CLI (ContactInfo flag 0x10).
constexpr uint8_t OFFBAND_INFO_TAG_CLI_LOCAL        = 0x06;  // #2211, len 0; RESERVED, not emitted yet
constexpr uint8_t OFFBAND_INFO_TAG_CLI_REMOTE       = 0x07;  // #2211, len 0; RESERVED, not emitted yet
// #2215: RESERVED. This radio continues a long local CLI reply in 0xC5 0x1D frames, on a
// connection whose client requested this advert. Not emitted yet.
constexpr uint8_t OFFBAND_INFO_TAG_CLI_REPLY_CONT   = 0x08;  // #2215, len 0; RESERVED, not emitted yet
// #2432: RESERVED. This radio sends and accepts single-key DM introductions and, once the
// client opts in with 0xC5 0x1F, emits 0xC5 0x20/0x21 (Feature #2327). Not emitted yet.
constexpr uint8_t OFFBAND_INFO_TAG_DM_INTRO         = 0x09;  // #2432, len 0; value via 0x1E/0x1F
// #2642: this radio has the Queen City Con switch (Settings › Experimental). GUI boards.
constexpr uint8_t OFFBAND_INFO_TAG_CONFERENCE       = 0x0A;  // #2642, len 0; value via 0x24/0x25
// #2855: this radio has the device-level alert output (both sound and a motor).
constexpr uint8_t OFFBAND_INFO_TAG_ALERT_OUTPUT     = 0x0B;  // #2855, len 0; value via 0x26/0x27
constexpr uint8_t OFFBAND_INFO_TAG_CONTINUE         = 0xFF;  // #1994, len 1; resume cursor
// Next free tag: 0x0C. 0x00 is not a valid tag.
//
// EMITTING 0x04 AND 0x05 (#2068, not implemented by this change):
//   0x04 only when the LIVE DISPLAY DRIVER reports a usable display. NOT #ifdef
//        DISPLAY_CLASS -- NullDisplayDriver::begin() returns false and is marked "not
//        present", yet satisfies that macro on 15 variants. Ask the driver, the way
//        displaySupportsRotation() asks _display->supportsRotation().
//   0x05 only when board.canControlLed() is true AND the write is actually honored. A
//        board that reports the capability and ignores the setting is the #1992 defect.
//
// PRECEDENCE, for the client (#2069). Same shape as the merged CHAN_NOTIFY rule: the
// advert wins when it speaks, the bit answers when it does not.
//   advert carries 0x04 and/or 0x05 -> tags are authoritative, caps2 bit 0x04 IGNORED,
//                                      each control gated on its own tag
//   advert answered, neither tag    -> pre-#2068 firmware; caps2 bit 0x04 answers and
//                                      both controls show, as today
//   [0xC5][0x7F][0x05] to a zero-payload 0x1C -> predates the advert; the bit answers
// A client must NEVER discover support by sending 0x07 and reading the refusal (§3).

// === 0xC6 PACKET-HASH QUERY -- CANONICAL WIRE CONTRACT (#611) =================
// FIRMWARE OWNS THIS CONTRACT (same discipline as 0xC5). Agreed with the client
// (QuietSnow) 2026-08-10; owner-approved. The client codes to what is written here.
//
// PURPOSE: let the client correlate its OWN outgoing channel message with an
// observer's sighting of the same on-air packet (CoreScope observer_count). The
// client cannot reproduce this hash itself -- for outgoing channel messages it
// stamps a plaintext content hash, and the on-air hash is over the ENCRYPTED
// payload, needing byte-exact parity on the "<sender>: " prefix, the timestamp and
// the channel encryption.
//
//   REQUEST                          REPLY
//   [0xC6][0x01][ts:4][chan:1]       [0xC6][0x01][ts:4][chan:1][hash:8]   hash GET
//   (any, on failure)                [0xC6][0x7F][reason]                 error
//
// ts     : uint32 LE -- the msg_timestamp the client sent in CMD_SEND_CHANNEL_TXT_MSG
// chan   : uint8    -- the channel_idx from that same command
// hash   : MAX_HASH_SIZE (8) bytes -- Packet::calculatePacketHash of the sent packet
// reason : 1 unknown key (never sent this session, or evicted from the ring)
//          2 malformed frame (bad length)
//
// The reply ECHOES the key so the client can match reply->request without relying on
// ordering (same precedent as the 0xC5 SET echoes). Request 7 B, reply 15 B -- far
// under the ATT MTU-3 floor, so never chunked.
//
// WHY A CLIENT-ISSUED QUERY, NOT AN EXTENDED OK: capability bits advertise
// firmware->client, so the firmware cannot know whether the CONNECTED client is
// hash-capable. Gating an extended reply on a cap bit is therefore impossible --
// firmware would have to mutate the channel-send OK for everyone or no one. A
// client-initiated query inverts it: only a capable client ever emits 0xC6, so
// writeOKFrame() on the channel-send path is untouched. Zero stock-client surface.
//
// KEY UNIQUENESS IS THE CLIENT'S RESPONSIBILITY. (ts, chan) is not inherently
// unique -- msg_timestamp is Unix SECONDS. Utils::encrypt is AES-128 ECB with no IV,
// so it is deterministic: two sends with the SAME text/ts/chan produce an identical
// hash (harmless -- either ring entry is correct). Only DIFFERENT text under the same
// (ts, chan) is ambiguous, and it would silently return the wrong hash. The client
// supplies msg_timestamp, so it must never reuse a (ts, chan) pair for two different
// message texts (bump ts by 1 s on collision). A firmware-side correlation tag was
// rejected: it would mean changing CMD_SEND_CHANNEL_TXT_MSG, i.e. the stock-client
// surface this design exists to avoid touching.
//
// Gated on OFFBAND_CAP2_PKT_HASH (caps byte 2, bit 3).
//
// #1990: this line used to read "+ FIRMWARE_VER_CODE >= 22". Owner directive
// 2026-11-04: NO GATING ON FIRMWARE_VER_CODE -- capability-bit recognition only. The
// version code is reported in device-info as a merge-ordered contract number
// (MyMesh.h:20) and is NOT a feature gate. The code here never compared it; only this
// comment claimed so, which is how a version floor gets reintroduced in good faith by
// someone trusting the header over the source.
// ==============================================================================
constexpr uint8_t CMD_OFFBAND_PKT_HASH       = 0xC6;
constexpr uint8_t RESP_CODE_OFFBAND_PKT_HASH = 0xC6;
constexpr uint8_t OFFBAND_PKTHASH_GET        = 0x01;  // [0xC6][0x01][ts:4][chan:1]
constexpr uint8_t OFFBAND_PKTHASH_ERR        = 0x7F;  // [0xC6][0x7F][reason]
constexpr uint8_t OFFBAND_PKTHASH_ERR_UNKNOWN_KEY = 1;
constexpr uint8_t OFFBAND_PKTHASH_ERR_MALFORMED   = 2;
// Outstanding sends retained for correlation. 8 entries x 13 B = 104 B. FIFO;
// duplicate-key insert overwrites (most-recent-wins).
constexpr uint8_t OFFBAND_PKTHASH_RING_SLOTS = 8;
constexpr uint8_t OFFBAND_UI_ERR        = 0x7F;
// error reason bytes
constexpr uint8_t OFFBAND_UI_ERR_UNSUPPORTED_ACTION = 1;
constexpr uint8_t OFFBAND_UI_ERR_UNKNOWN_SEQUENCE   = 2;
constexpr uint8_t OFFBAND_UI_ERR_NO_BUZZER          = 3;
constexpr uint8_t OFFBAND_UI_ERR_NO_GPS             = 4;
constexpr uint8_t OFFBAND_UI_ERR_MALFORMED          = 5;
constexpr uint8_t OFFBAND_UI_ERR_UNSUPPORTED_INDICATOR = 6;  // #542 B1: no controllable LED/display
// #1478: a SLOT_SET chunk arrived out of step -- dropped, duplicated, reordered, or for a
// slot that is not the one being assembled. Carries a FOURTH byte, the offset the device
// expects next: [0xC5][0x7F][7][expected]. Without it a client that lost a frame cannot
// tell a protocol error from a lost one, cannot resume, and cannot even learn where the
// device got to -- which review was right to call out as leaving it stuck with no remedy
// but a blind restart.
constexpr uint8_t OFFBAND_UI_ERR_SLOT_OFFSET           = 7;
// #1788: BATT_SET's "set 100% here" refused, the two ways the Battery screen refuses it.
constexpr uint8_t OFFBAND_UI_ERR_BATT_TOO_HIGH         = 8;   // reading above a full cell
constexpr uint8_t OFFBAND_UI_ERR_BATT_NOT_CHARGED      = 9;   // reading below a full cell
// #1990: display present, driver cannot rotate. DISTINCT from reason 6
// (UNSUPPORTED_INDICATOR = no controllable display at all) on purpose -- a client must be
// able to tell "there is no screen" from "the screen works but its orientation is fixed".
// Reusing 6 was proposed and rejected for exactly that reason.
//
// Claimed in #1999 ahead of this implementation, per contract §2. Worth keeping the reason
// the NUMBER is 10: two sessions independently read the allocated range as 1-7, because 8
// and 9 arrived with #1788 and were easy to miss, and both computed "next free" as 8 --
// which would have collided with a shipped battery error on the default branch, the one
// place a clash bites immediately rather than latently. Next free after this is 11.
constexpr uint8_t OFFBAND_UI_ERR_NO_ROTATION           = 10;
constexpr uint8_t CMD_OFFBAND_CONFIG       = 0xC0;  // request:  cmd_frame[0]
constexpr uint8_t RESP_CODE_OFFBAND_CONFIG = 0xC0;  // response: out_frame[0]

// Capability negotiation for CMD_OFFBAND_CONFIG (0xC0) is the WIFI_OBSERVER_SUPPORT
// capability bit. Stock clients never send it, so it is purely additive.
//
// #1990 / owner directive 2026-11-04: NO GATING ON FIRMWARE_VER_CODE -- capability-bit
// recognition only. This constant is retained because the existing client contract
// references it, but it must NOT gate anything new, and nothing added from here on may
// key off a version floor. Capability bits and behavioural probes are the only gates.
constexpr uint8_t OFFBAND_CONFIG_MIN_VER = 14;

// ---------------------------------------------------------------------------
// Request sub-type -- cmd_frame[1]
// ---------------------------------------------------------------------------
enum OffbandConfigOp : uint8_t {
    OCFG_SET     = 0x00,  // cmd[2..] = "<key> <value>"  (see WIRE ENCODING RULES)
    OCFG_GET     = 0x01,  // cmd[2..] = "<key>"          -> one OCFG_R_VALUE frame
    OCFG_VIEW    = 0x02,  // cmd[2..] = read-only selector ("mqtt status", "mqtt view 0")
    OCFG_BROKERS = 0x03,  // (no payload)                -> paginated broker-pool dump
};

// ---------------------------------------------------------------------------
// Response sub-type -- out_frame[1]
// ---------------------------------------------------------------------------
enum OffbandConfigResp : uint8_t {
    // scalar replies (single frame; out[2..] = NUL-terminated text)
    OCFG_R_ACK   = 0x00,  // SET ok; out[2..] = optional confirmation text
    OCFG_R_ERR   = 0x01,  // any op failed; out[2..] = error text
    OCFG_R_VALUE = 0x02,  // GET ok;  out[2..] = value text (one field, fits one frame)

    // broker-pool dump -- modeled on the contacts START -> ITEM -> END stream.
    // FIELD-granular because one populated slot's non-secret fields total ~513 B,
    // far over MAX_FRAME_SIZE (176): a slot cannot fit in one frame.
    // Empty pool: START(count=0) is sent, immediately followed by END.
    OCFG_R_BROKERS_START = 0x10,  // out[2] = count of populated slots to follow
    OCFG_R_BROKER_KV     = 0x11,  // out[2] = slot index (0..9), out[3..] = "key=value"
    OCFG_R_BROKERS_END   = 0x12,

    // VIEW text dump -- chunked, because `mqtt view`/`status` text can exceed one frame.
    OCFG_R_VIEW_START = 0x20,
    OCFG_R_VIEW_CHUNK = 0x21,  // out[2..] = NUL-terminated text chunk
    OCFG_R_VIEW_END   = 0x22,
};

// ---------------------------------------------------------------------------
// Broker enum values (shared so neither side hard-codes magic numbers)
// ---------------------------------------------------------------------------
// NVS-internal ordinals (the stored enum). On the WIRE, transport/auth_type are
// transmitted as the STRING NAME the firmware CLI parses + returns -- "tcp"/"tls"/
// "wss" and "none"/"basic"/"jwt" -- NOT these numbers.
enum MqttTransport : uint8_t { MQTT_TCP = 0, MQTT_TLS = 1, MQTT_WSS = 2 };
enum MqttAuthType  : uint8_t { MQTT_AUTH_NONE = 0, MQTT_AUTH_BASIC = 1, MQTT_AUTH_JWT = 2 };

// ---------------------------------------------------------------------------
// Device capability bit -- appended to RESP_CODE_DEVICE_INFO (CMD_DEVICE_QUERY)
// ---------------------------------------------------------------------------
// F4 appends ONE `offband_caps` byte to the device-info reply, after the existing
// path_hash_mode byte (additive -- pre-v14 clients read a shorter frame and ignore
// it). The ENTIRE config command is observer-only: its backend (ConfigSchema +
// dispatchObserverCli) compiles only under OFFBAND_OBSERVER, so on a non-observer
// node type there is no config at all. The client therefore gates the WHOLE 0xC0
// command on WIFI_OBSERVER_SUPPORT.
//
// #1990: the last sentence here used to read "There is NO display-without-observer
// path", and the parenthetical claimed display prefs persist via ConfigSchema. BOTH
// WERE STALE, and a later issue cited them as current:
//   * #370 relocated the display-preference accessors out of ConfigSchema into
//     src/helpers/config/DisplayConfigProvider.
//   * #542 B1 gave display MODE its own non-observer transport on 0xC5 (0x05/0x06)
//     gated on OFFBAND_CAP2_INDICATORS, and #1990 added ROTATION on 0x18/0x19 the
//     same way, persisting in NodePrefs.
// So there IS a display-without-observer path and it is the 0xC5 one. What remains
// observer-only is the 0xC0 flat-key surface, which is what this paragraph describes.
// The "FIRMWARE_VER_CODE >= 14" clause is also struck -- see the directive above.
// === CANONICAL offband_caps BIT ALLOCATION -- SINGLE SOURCE OF TRUTH ===========
// Firmware OWNS this byte (the client mirrors it, gated per #304). Before claiming
// a bit, CHECK THIS TABLE -- not just the constants defined below. In-flight bits
// live on UNMERGED branches, so grepping firmware-base shows fewer bits than are
// actually reserved. That gap caused the #427-vs-#365 0x08 double-claim; this table
// closes it. When you reserve a bit, record it HERE (with its issue) in the SAME PR
// and Agent-Mail the reservation so parallel sessions see it.
//
//   bit  value  symbol                        state       issue
//   ---  -----  ----------------------------  ----------  --------------------------
//    0   0x01   OFFBAND_CAP_WIFI_OBSERVER     merged      (F4)
//    1   0x02   OFFBAND_CAP_BLOCK             merged      #241
//    2   0x04   OFFBAND_CAP_FEM_LNA           merged      #298
//    3   0x08   OFFBAND_CAP_WIFI_COMPANION    RESERVED    #365 (in-flight, unmerged) -- DO NOT REUSE
//    4   0x10   (display-config)              RESERVED    owner, in-flight -- DO NOT REUSE
//    5   0x20   OFFBAND_CAP_CAPLOG            this change  #427 (#396/#417)
//    6   0x40   -- free --  (RESERVE for GPS, see note)
//    7   0x80   -- free --  (last byte-1 bit: HEADROOM, do not spend casually)
//   (GPS has NO bit: client uses a loose "any Offband v14+ radio speaks 0xC1"
//    presence-gate until firmware defines one. If added, take 0x40.)
//
// === offband_caps BYTE 2 (#508) -- frame offset 84 =============================
// Byte 1 above is effectively exhausted: one genuinely free bit (0x80) with two
// reservations (0x08, 0x10) still unmerged. Rather than spend the last bit and force
// the NEXT feature to extend the frame under pressure -- the condition that produced
// the #427-vs-#365 0x08 double-claim -- byte 2 was added while nothing was blocked.
//
// ⚠ POSITION: byte 2 is at the END of the device-info frame (offset 84), NOT adjacent
// to byte 1 (offset 82). The FEM LNA state byte sits at 83 and the client reads all of
// these at FIXED ABSOLUTE OFFSETS (meshcore_connector.dart: parseOffbandCaps ->
// frame[82], parseFemLnaState -> frame[83]). Inserting byte 2 adjacent to byte 1 would
// shift the FEM state and every shipped client would misread a bitmask as the LNA
// toggle. Client reads byte 2 as: frame.length >= 85 ? frame[84] : null.
//
// Same reservation discipline as byte 1 -- record the bit HERE with its issue in the
// SAME PR, and Agent-Mail the reservation so parallel sessions see it. Grepping
// firmware-base shows only MERGED bits; in-flight claims live on unmerged branches.
//
//   bit  value  symbol                        state       issue
//   ---  -----  ----------------------------  ----------  --------------------------
//    0   0x01   OFFBAND_CAP2_NOTIFY_SCOPE     this change  #510
//    1   0x02   OFFBAND_CAP2_BUTTON_MATRIX    this change  #509
//    2   0x04   OFFBAND_CAP2_INDICATORS      this change  #542
//    3   0x08   OFFBAND_CAP2_PKT_HASH         this change  #611
//    4   0x10   OFFBAND_CAP2_TUNES            this change  #1788 / #1789
//    5   0x20   OFFBAND_CAP2_GPS_MODE         this change  #1791
//    6   0x40   OFFBAND_CAP2_SCREEN_SETTINGS  this change  #1788
//    7   0x80   OFFBAND_CAP2_CHAN_NOTIFY      this change  #606
// ===============================================================================
//
// === offband_caps BYTE 3 -- DOES NOT EXIST, AND WILL NOT (#1994) ===============
// Bit 7 of byte 2 is the last capability bit, and nothing follows it.
//
// An earlier version of this header reserved a byte 3 at device-info frame offset 87 and
// listed free bits for the next feature to take. Three features then took that offset
// independently -- #606, #1001 and #1990 -- each correct against this header and each
// invisible to the others, because an unmerged claim is invisible. #1994 deleted the
// write; this note replaces the reservation that invited it.
//
// A new capability is a TAG in the 0xC5 0x1C advert, never a byte in upstream's frame.
// The reasoning is at bit 7 below, the contract is docs/offband_info_frame_contract.md,
// and scripts/check_wire_allocations.py fails the build on any append to that frame.
// ===============================================================================
// bit 0 (0x01): device notification scope ALL/SELF/NONE is supported and settable.
// Set only where the device can actually make a sound -- gated on PIN_BUZZER, exactly
// as OFFBAND_CAP_FEM_LNA is gated on canControlLoRaFemLna(). A board with no buzzer
// must not advertise it, or the client renders a control that does nothing.
constexpr uint8_t OFFBAND_CAP2_NOTIFY_SCOPE = 0x01;
// bit 1 (0x02): the button-action matrix is supported and settable.
// Gated on PIN_USER_BTN, NOT PIN_BUZZER -- reassigning a press needs a button, not a
// speaker. A board with a button and no buzzer can still map "send advert" to double
// press, so gating this on the buzzer would refuse a feature the hardware can do.
constexpr uint8_t OFFBAND_CAP2_BUTTON_MATRIX = 0x02;
// bit 2 (0x04): led/display indicator control is supported and settable. Independent of
// NOTIFY_SCOPE -- a buzzer-less display board (e.g. Heltec V4) advertises THIS but not
// scope. #542 B1.
//
// #2067: THIS BIT ANSWERS TWO QUESTIONS WITH ONE ANSWER, and that is the #2065 defect.
// It was gated on `canControlLed() || DISPLAY_CLASS`, so a board with a working display
// and no controllable LED set it, the client offered both controls, and the LED write was
// refused. Per-indicator capability now lives in the 0x1C advert as TAG_DISPLAY_CONTROL
// and TAG_LED_CONTROL.
//
// The bit is KEPT rather than retired, deliberately. Retiring it is what §4 of the
// contract says to do when a capability migrates to tags, but radios running 1.7.0 and
// earlier answer the advert WITHOUT the new tags, so a tags-only client would hide
// display control on a Heltec V4 that is working fine. The bit is the compatibility
// answer for firmware that predates #2068, and the precedence rule at the tag registry
// says the tags win wherever they are present.
//
// #2068 regates it: set when AT LEAST ONE of the two capabilities is present, decided at
// runtime. It must not be gated on `#ifdef DISPLAY_CLASS` -- NullDisplayDriver satisfies
// that macro on 15 variants while reporting no display.
constexpr uint8_t OFFBAND_CAP2_INDICATORS = 0x04;
// bit 3 (0x08): the device can report the on-air packet hash of an outgoing channel
// message, queried via 0xC6 (#611). Unconditional on Offband companion builds -- it
// needs no hardware, only the send path. A client that does not see this bit (or sees
// FIRMWARE_VER_CODE < 22) must never emit 0xC6.
constexpr uint8_t OFFBAND_CAP2_PKT_HASH = 0x08;
// bit 4 (0x10): tunes -- SLOT_GET/SET/READ, CHTUNE, EVTONE, TUNE_PLAY (#1788). Set where
// the UI plays every sound through the tune engine (AbstractUITask::toneEngine()), which needs
// a buzzer but is not implied by one: a UI still playing fixed melodies does not set it.
constexpr uint8_t OFFBAND_CAP2_TUNES = 0x10;
// bit 5 (0x20): GPS mode and the Power-save interval are readable and settable over 0xC5
// GPS (#1791). Gated on GPS being built in (ENV_INCLUDE_GPS == 1). Whether Power save
// itself is available is the GET's ps_ok byte, not a second bit.
constexpr uint8_t OFFBAND_CAP2_GPS_MODE = 0x20;
// bit 6 (0x40): screen settings -- SCREEN_GET, TEXT_SET, SCROFF_SET, TZ_SET, BATT_SET
// (#1788). Set where the UI's screens honor them (AbstractUITask::clientScreenSettings()).
constexpr uint8_t OFFBAND_CAP2_SCREEN_SETTINGS = 0x40;
// bit 7 (0x80): per-channel notification mode, readable and settable over 0xC5 CHNOTIFY
// (#606). Gated on PIN_BUZZER, like NOTIFY_SCOPE above -- a board that cannot sound must
// not offer a per-channel notify control.
//
// The bit says the per-channel layer EXISTS. It does not say the device-wide scope
// outranks it: a channel with a mode set decides for itself, an unset channel falls back
// to the scope, and scope NONE is the one absolute (#1975 removed the master-switch
// reading). An earlier version of this comment called the scope a master switch and was
// wrong; see offband::resolveChannelNotify for the rule that actually runs.
//
// THIS IS THE LAST BIT IN BYTE 2. There is no byte 3 and there will not be one: a further
// capability byte would have to be appended to UPSTREAM's device-info frame, which no
// session may do (contract §2). Capabilities after this one are TAGS in the 0xC5 0x1C
// advert, which has no scarcity to run out of.
constexpr uint8_t OFFBAND_CAP2_CHAN_NOTIFY = 0x80;
constexpr uint8_t OFFBAND_CAP_WIFI_OBSERVER = 0x01;  // bit 0: config backend (wifi_observer) compiled in
constexpr uint8_t OFFBAND_CAP_BLOCK         = 0x02;  // bit 1: user-block list (BlockStore) compiled in (#241)
constexpr uint8_t OFFBAND_CAP_FEM_LNA       = 0x04;  // bit 2: FEM LNA runtime control available (#298)
// bit 3 (0x08) RESERVED for OFFBAND_CAP_WIFI_COMPANION (#365, unmerged) -- not defined here to avoid a stub collision
// bit 4 (0x10) RESERVED for display-config (owner, in-flight)
constexpr uint8_t OFFBAND_CAP_CAPLOG        = 0x20;  // bit 5: serial-capture (caplog) available (#427; #396/#417). Moved off 0x08 -- collided with #365 WIFI_COMPANION.

// Block-list sync (fork command 0xC2; companion-API only, NEVER on the mesh -- the
// block list is receive-side only and changes no forwarding/relay/advert path,
// contract §11). Request sub-code in cmd_frame[1]; replies echo it in out_frame[1].
constexpr uint8_t CMD_OFFBAND_BLOCK       = 0xC2;  // request:  cmd_frame[0]
constexpr uint8_t RESP_CODE_OFFBAND_BLOCK = 0xC2;  // response: out_frame[0]
constexpr uint8_t OFFBAND_BLOCK_ADD    = 0x01;
constexpr uint8_t OFFBAND_BLOCK_REMOVE = 0x02;
constexpr uint8_t OFFBAND_BLOCK_LIST   = 0x03;
constexpr uint8_t OFFBAND_BLOCK_CLEAR  = 0x04;

// External FEM LNA control (fork command 0xC3; companion-API only, NEVER on the
// mesh -- it changes only this node's own receive front-end, touching no
// forwarding/relay/advert path). Sub-typed like 0xC2; replies echo the sub-code.
//
// The client emits 0xC3 ONLY when OFFBAND_CAP_FEM_LNA is set in the device-info
// caps byte, so stock/unsupported radios never see this command. The capability is
// PER-UNIT, not per-model: on Heltec V4 it derives from the auto-detected FEM chip
// (KCT8103L vs GC1109), so two V4s can legitimately disagree -- never gate on model
// or version code. Boards whose FEM cannot bypass the LNA independently keep the
// bit clear (e.g. rak3401's SKY66122, where one line gates the LNA and the PA path
// together, so a toggle would kill TX).
//
// Malformed requests reply with the generic [RESP_CODE_ERR][ERR_CODE_ILLEGAL_ARG]
// 2-byte error, so the client needs no command-specific error handling.
//   SET: [0xC3][0x01][value]  ->  [0xC3][0x01][value]    value: 0 = bypass, 1 = on
//   GET: [0xC3][0x02]         ->  [0xC3][0x02][value]
// The current value is ALSO appended to the device-info reply (v16+) so the client
// renders the toggle on connect with no extra round trip; GET is the fallback.
constexpr uint8_t CMD_OFFBAND_FEM_LNA       = 0xC3;  // request:  cmd_frame[0]
constexpr uint8_t RESP_CODE_OFFBAND_FEM_LNA = 0xC3;  // response: out_frame[0]
constexpr uint8_t OFFBAND_FEM_LNA_SET = 0x01;
constexpr uint8_t OFFBAND_FEM_LNA_GET = 0x02;

// ---------------------------------------------------------------------------
// Key schema -- the firmware<->client contract surface
// ---------------------------------------------------------------------------
// Flat keys (OCFG_SET / OCFG_GET):
//   wifi.ssid   wifi.pwd(WO)   wifi.enabled
//   mqtt.iata   mqtt.status_interval
//   display.always_on   display.rotation (0|180)
// Broker pool (OCFG_SET per-field; read via OCFG_BROKERS):
//   mqtt.broker.<0-9>.{ enabled, url, port, transport(tcp|tls|wss),
//     auth_type(none|basic|jwt), username, password(WO), topic_prefix,
//     iata_override, jwt_audience, jwt_refresh, jwt_owner, jwt_email, ca_cert }
//   (jwt_token is NOT a config key -- it is live-minted at connect, never set/read.)
//   ACTIONS (F6 #166, OCFG_SET only -- routed to activation/wipe handlers, not stored
//   as plain fields):
//     mqtt.broker.<N>.enabled <0|1> -- activate/deactivate the slot (write LAST; see
//       the recovery handshake below). Read back via OCFG_BROKERS + OCFG_GET.
//     mqtt.broker.<N>.clear <any>   -- wipe the slot (clearBrokerConfig). Value is
//       ignored; write-only (no GET).
// The secret `password` is WRITE-ONLY: never returned by GET/BROKERS; rendered as
// "(set)" / "(unset)" only (existing ConfigSchema redaction).

// ---------------------------------------------------------------------------
// WIRE ENCODING RULES (resolve every parsing ambiguity -- both sides MUST follow)
// ---------------------------------------------------------------------------
// 1. ALL values are ASCII TEXT. Numerics (port, jwt_refresh, enabled,
//    status_interval, rotation) are sent and returned as DECIMAL ASCII strings
//    ("8883", not a binary u16). transport/auth_type are the STRING enum NAMES
//    (tcp|tls|wss ; none|basic|jwt), matching the firmware CLI. No binary anywhere.
// 2. OCFG_SET payload = "<key> <value>" split on the FIRST space ONLY. <value>
//    is the verbatim remainder and MAY contain spaces (e.g. wifi.ssid "My Net");
//    it is NOT quoted and MUST NOT be re-tokenized past the first space.
// 3. OCFG_R_BROKER_KV payload = "<key>=<value>" split on the FIRST '=' ONLY.
//    <value> MAY contain '=' (e.g. a URL query string) -- never split again.
// 4. NUL-TERMINATION: every string payload (OCFG_R_VALUE, OCFG_R_BROKER_KV,
//    OCFG_R_VIEW_CHUNK) is NUL-terminated; payload bytes incl. the NUL never
//    exceed the frame's remaining space (MAX_FRAME_SIZE minus the [0]/[1] header
//    bytes, and minus the [2] slot byte for OCFG_R_BROKER_KV).
// 5. SINGLE-FRAME SCALARS: every flat OCFG_GET value (wifi.ssid<=32, mqtt.iata<=8,
//    status_interval, display.*) and every broker OCFG_R_BROKER_KV "key=value"
//    (largest field url<=128 -> "url=" + 128 + NUL < 176) fits ONE frame by
//    construction. Multi-frame applies ONLY to OCFG_BROKERS and OCFG_VIEW.

// ---------------------------------------------------------------------------
// BROKER-SET RECOVERY HANDSHAKE (decided on #143; field-at-a-time, no
// transactional setBroker -- stays upstream-consistent)
// ---------------------------------------------------------------------------
//   * `enabled` is written LAST = the activation guard. A broker only goes live
//     when enabled=true, so a partial SET leaves the slot DISABLED (never
//     live-corrupt).
//       - Configure: write all fields, then enabled=true only after every field ACKs.
//       - Edit a live broker: enabled=false first -> update fields -> enabled=true last.
//   * Each field SET returns OCFG_R_ACK / OCFG_R_ERR for THAT field, so the client
//     knows exactly which field failed.
//   * On any ERR/timeout the client re-reads true state (OCFG_BROKERS), shows a
//     "partial save" error, and offers retry or discard via the
//     `mqtt.broker.<N>.clear` action (F6 #166 -> clearBrokerConfig) definitive wipe.

}  // namespace offband
