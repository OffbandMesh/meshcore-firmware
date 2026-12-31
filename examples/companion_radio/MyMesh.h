#pragma once

#include <Arduino.h>
#include <Mesh.h>
#include <helpers/gui/GuiCommands.h>
#ifdef OFFBAND_GUI
  #include <helpers/gui/hw/StoreFlash.h>
  #include <helpers/gui/hw/GuiSd.h>
  #include <helpers/gui/MsgStore.h>
  #include <helpers/gui/Mention.h>
  #include <helpers/gui/ChunkedSave.h>
  #include <helpers/gui/GuiGps.h>
  #include <helpers/gui/GuiMetrics.h>
  #include <helpers/gui/GuiReplies.h>
  #include <helpers/gui/GuiViews.h>
#endif
#include "AbstractUITask.h"
#include <helpers/StreamAbandonReport.h>   // #1316: AbandonLimiter, held as a member below

/*------------ Frame Protocol --------------*/
// FIRMWARE_VER_CODE is a MERGE-ORDERED monotonic contract number, not per-feature:
// each in-flight branch that changes the device-info caps byte claims the NEXT code
// AT MERGE, not at branch time. Do not assume a code from an unmerged branch is yours
// -- check what has actually merged (same split-allocation trap as the cap bits; see
// the canonical table in OffbandConfigProtocol.h). In-flight claimants after 17:
// #508 (caps byte 2) MERGED and took 18. Still in flight and NOT yet allocated:
// #365 WIFI_COMPANION (0x08) and display-config (0x10) -- they take 20 and beyond in
// merge order, NOT 19, which this branch is claiming. The value below is PROVISIONAL
// for this branch -- reconcile it against firmware-base at merge.
//
// Why a bump at all when byte 2 already exists: precedent is that ADDING A CAP BIT
// bumps the code even without a frame-layout change -- 17 was "+ caplog cap bit
// (0x20)", 16 was "FEM LNA cap 0x04 / 0xC3". This change sets caps2 bit 0x01 and adds
// the 0xC5 command, so it follows the same rule.
#define FIRMWARE_VER_CODE 22   // #611: + caps2 bit 0x08 PKT_HASH + 0xC6 packet-hash query. Prior 21 (#542): caps2 0x04 INDICATORS + 0xC5 led/display sub-codes + led/display state in device-info. Prior 20 (#509): caps2 0x02 BUTTON_MATRIX. Prior 19 (#510): caps2 0x01 NOTIFY_SCOPE + 0xC5. Prior 18 (#508): second caps byte at offset 84

#ifndef FIRMWARE_BUILD_DATE
#define FIRMWARE_BUILD_DATE "9 Aug 2026"
#endif

// The MeshCore base this tree is forked from, and the SINGLE SOURCE of it:
// scripts/offband_version.py reads THIS line to compose FIRMWARE_VERSION at
// build time. Keep the "vX.Y.Z" form, and keep all four role headers in step.
#ifndef MESHCORE_VERSION
#define MESHCORE_VERSION "v1.17.0"
#endif

// #2383: FIRMWARE_VERSION is the COMPOSED version the device reports --
// Offband first, MeshCore second ("1.7.1-1.17.0", owner's #1391 ruling) --
// and scripts/inject_offband_version.py injects it on every device build.
//
// Host test builds run no extra_script, so they land on this fallback. It must
// NOT be a bare MeshCore version: that is exactly the silent failure #2383
// removed, where a surface reported "v1.17.0" and read as stock MeshCore.
#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "host-" MESHCORE_VERSION
#endif

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
#include <InternalFileSystem.h>
#elif defined(RP2040_PLATFORM)
#include <LittleFS.h>
#elif defined(ESP32)
#include <SPIFFS.h>
#endif

#include "DataStore.h"
#include "NodePrefs.h"

#include <RTClib.h>
#include <helpers/ArduinoHelpers.h>
#include <helpers/BaseSerialInterface.h>
#include <helpers/IdentityStore.h>
#include <helpers/StorageState.h>  // #2949: storage that holds data but won't mount
#include <helpers/BlockStore.h>   // #241: portable pubkey block list (receive-side)
#include <helpers/ClientSet.h>    // #2924: which clients opted in to introduction notices
#include <helpers/CutStream.h>    // #1891: a stream stopped because its client left
#include <helpers/IntroHold.h>    // #2330: held single-key DM introductions
#include <helpers/IntroOffer.h>   // #2493: when and how a held sender is offered to the client
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>
#include <target.h>

/* ---------------------------------- CONFIGURATION ------------------------------------- */

#ifndef LORA_FREQ
#define LORA_FREQ 915.0
#endif
#ifndef LORA_BW
#define LORA_BW 250
#endif
#ifndef LORA_SF
#define LORA_SF 10
#endif
#ifndef LORA_CR
#define LORA_CR 5
#endif
#ifndef LORA_TX_POWER
#define LORA_TX_POWER 20
#endif
#ifndef MAX_LORA_TX_POWER
#define MAX_LORA_TX_POWER LORA_TX_POWER
#endif
// #1236: whether the GPS starts on when no settings are saved yet (a first boot).
#ifndef DEFAULT_GPS_ENABLED
#define DEFAULT_GPS_ENABLED 0
#endif

#ifndef MAX_CONTACTS
#define MAX_CONTACTS 100
#endif

#ifndef OFFLINE_QUEUE_SIZE
#define OFFLINE_QUEUE_SIZE 16
#endif

#ifndef BLE_NAME_PREFIX
#define BLE_NAME_PREFIX "Offband-MC-"   // #154: clean-flash BLE name (was "MeshCore-")
#endif

#include <helpers/BaseChatMesh.h>
#include <helpers/TransportKeyStore.h>
// #611: the packet-hash ring is sized from the canonical wire contract
// (OFFBAND_PKTHASH_RING_SLOTS) rather than a duplicated literal. Safe to include
// here -- this header pulls only <stdint.h> and defines no types of its own.
#include "OffbandConfigProtocol.h"

// The companion's packet pool. Named so RxRssiStamps below can be sized to match it.
#define COMPANION_PACKET_POOL_SIZE   16

#ifdef OFFBAND_OBSERVER
#include <helpers/wifi_observer/ObserverNeighbors.h>   // #1386: /neighbors zero-hop table
#include <helpers/wifi_observer/NeighborsCli.h>        // #1398: ScopeWalkSummary
#include <helpers/wifi_observer/NeighborsSchedule.h>   // #1399: refresh -> query -> publish
// #1386: rows in the zero-hop neighbor table that feeds the CoreScope /neighbors
// report. Plan decision 2: 50 where the board has PSRAM, 20 otherwise. 0 compiles
// the table out, as MAX_NEIGHBOURS does on the repeater.
#ifndef MAX_NEIGHBOURS
  #ifdef BOARD_HAS_PSRAM
    #define MAX_NEIGHBOURS  50
  #else
    #define MAX_NEIGHBOURS  20
  #endif
#endif
#endif
#if OFFBAND_SCREEN_UI
#include <helpers/BadgeSendTracker.h>   // #1227: DMs typed on the badge
#include <helpers/BadgeStore.h>         // #1229: the badge's inbox and threads
#include <helpers/HeardRepeats.h>       // #1232: a tick when a repeater passes ours on
#include <helpers/ClockJump.h>          // #1233: the clock set under stored messages
#endif
#if defined(OFFBAND_GUI) && !OFFBAND_SCREEN_UI
#include <helpers/HeardRepeats.h>       // #1464: "heard xN" on the GUI's own channel sends
#include <helpers/BadgeStore.h>         // #1465: splitSender, for the store's channel messages
#endif

/* -------------------------------------------------------------------------------------- */

#define REQ_TYPE_GET_STATUS             0x01 // same as _GET_STATS
#define REQ_TYPE_KEEP_ALIVE             0x02
#define REQ_TYPE_GET_TELEMETRY_DATA     0x03

struct AdvertPath {
  uint8_t pubkey_prefix[7];
  uint8_t path_len;
  char    name[32];
  uint32_t recv_timestamp;
  uint8_t path[MAX_PATH_SIZE];
};

// #611: one retained on-air packet hash for an outgoing channel message, so the
// client can correlate its own send with an observer's sighting (0xC6 query).
// Keyed by (msg_timestamp, channel_idx) -- both already arrive in
// CMD_SEND_CHANNEL_TXT_MSG, so no change to that (stock-client) frame.
// 13 bytes per entry; OFFBAND_PKTHASH_RING_SLOTS of them = 104 bytes.
struct SentPktHash {
  uint32_t msg_timestamp;
  uint8_t  channel_idx;
  uint8_t  hash[MAX_HASH_SIZE];
  bool     used;               // false = empty slot (a hash of all-zero is legal)
};

class MyMesh : public BaseChatMesh, public DataStoreHost {
public:
  MyMesh(mesh::Radio &radio, mesh::RNG &rng, mesh::RTCClock &rtc, SimpleMeshTables &tables, DataStore& store, AbstractUITask* ui=NULL);

  void begin(bool has_display);
  void startInterface(BaseSerialInterface &serial);

  const char *getNodeName();
  NodePrefs *getNodePrefs();
  // #1194: capture on (at level) or off, persisted -- the app's caplog enable/
  // disable and the observer CLI's caplog start/stop. During a download it sets
  // the state the download restores at its end instead of unfreezing mid-stream.
  // Returns false when the setting could not be saved (it still holds until reboot).
  bool setCaplogCapture(bool on, uint8_t level);
  uint32_t getBLEPin();
  // #2222: 0 (new each boot) or six digits; the next pairing uses it, no reboot.
  // False, and nothing changed, for anything else. The caller saves the prefs.
  bool setBlePin(uint32_t pin);

  void loop();
  void handleCmdFrame(size_t len);
  bool advert();
  void enterCLIRescue();

  // Command API (#1453): the actions behind the phone's command frames, so
  // the on-device GUI and the phone do exactly the same thing. The phone
  // handlers turn each result into the reply code they have always sent.
  offband::gui::CmdResult cmdSendDirect(ContactInfo& to, uint32_t timestamp, uint8_t attempt,
                                        const char* text, bool cli_data, bool* flood,
                                        uint32_t* expected_ack, uint32_t* est_timeout);
  offband::gui::CmdResult cmdSendChannel(uint8_t idx, uint32_t timestamp, const char* text, size_t len);
  offband::gui::CmdResult cmdSendAdvert(bool flood);
  offband::gui::CmdResult cmdSetChannel(uint8_t idx, const char* name, const uint8_t secret[16]);
  // #1896: Public into slot 0, moving (not wiping) what's there; one Public.
  bool placePublicInSlot0(const char* name, bool live);
  offband::gui::CmdResult cmdSetRadio(uint32_t freq_khz, uint32_t bw_hz, uint8_t sf, uint8_t cr, bool repeat);
  offband::gui::CmdResult cmdSetTxPower(int8_t dbm);          // -9..MAX_LORA_TX_POWER
  offband::gui::CmdResult cmdSetPathHashMode(uint8_t mode);   // 0..2: 1- to 3-byte hashes
  offband::gui::CmdResult cmdResetPath(ContactInfo& contact);
  offband::gui::CmdResult cmdShareContact(ContactInfo& contact);
  void cmdSetTime(uint32_t secs);
  void cmdReboot();
  void flushPending();   // pending contacts and messages to flash (reboot, power-off)

  // Requests (#1454). There is one request slot, shared with the phone: a new
  // request replaces whatever was outstanding, from either side.
  offband::gui::CmdResult cmdLogin(ContactInfo& to, const char* password, bool* flood, uint32_t* tag,
                                   uint32_t* est_timeout);
  offband::gui::CmdResult cmdStatusReq(ContactInfo& to, bool* flood, uint32_t* tag, uint32_t* est_timeout);
  offband::gui::CmdResult cmdPathDiscovery(ContactInfo& to, bool* flood, uint32_t* tag, uint32_t* est_timeout);
  offband::gui::CmdResult cmdTrace(uint32_t tag, uint32_t auth, uint8_t flags, const uint8_t* path,
                                   uint8_t path_len, uint32_t* est_timeout);
#ifdef OFFBAND_GUI
  // Every login, status, trace and path reply, phone connected or not.
  offband::gui::ReplyBox& guiReplies() { return _gui_replies; }
  // Radio and contact metrics (#1455); the GUI calls contacts.markRead().
  offband::gui::MetricsHub& guiMetrics() { return _gui_metrics; }
  // GPS fix: None, 2D or 3D, and how long ago it was lost (#1456).
  offband::gui::FixType guiFixType();
  const offband::gui::FixTracker& guiFix() const { return _gui_fix; }
  // The on-device message store (#1427) and its flash backend (#1463).
  offband::gui::MsgStore& guiStore() { return _gui_store; }
  StoreFlash& guiStoreFlash() { return _gui_store_flash; }
  // Channel senders by full name, for Compose's mentions (#2234).
  const offband::gui::RecentSenders& guiSenders() const { return _gui_senders; }
  // Epic Z (#2633) Z4: message requests on the radio's own screen. The list is the set the
  // client's 0xC5 0x23 sweep reports; accept is the client's add of the sender, and false
  // when the contact table can't take them (the request stays); decline is the client's 0x22.
  size_t introRequestList(offband::intro_dm::IntroRequest* out, size_t max) const {
    return offband::intro_dm::introRequests(_held_intros, _pending_intros, out, max);
  }
  bool acceptIntro(const uint8_t* pub_key);
#ifdef PIN_SD_CS
  // The SD card and its archive of the store (Epic I #1433).
  GuiSd& guiSd() { return _gui_sd; }
#endif
  // A stored message's delivery or echo count changed: the card's copy too.
  void guiStoreChanged(uint32_t seq) {
#ifdef PIN_SD_CS
    _gui_sd.noteChanged(seq);
#else
    (void)seq;
#endif
  }
  // The UI says whether anyone is looking: internal-flash writes (the store,
  // the contacts save) wait for a dim or dark screen (#1472).
  void setGuiScreenIdle(bool idle) { _gui_screen_idle = idle; }
  // A contact's conversation, made on first use (Nodes DM, #1533); -1 if the
  // thread table is full.
  int guiThreadForContact(const ContactInfo& contact) { return guiThreadFor(contact); }
  int guiThreadForChannelSlot(uint8_t idx) { return guiThreadForChannel(idx); }   // Epic R
  // The store, for the GUI's own small files (its node passwords, #1533).
  DataStore* guiDataStore() { return _store; }
#endif

  // #1474: the store, for UI code that owns its own small files -- the custom tune slots.
  // #1788: on every board now, because the slots belong to the buzzer, not to the badge.
  DataStore* dataStore() { return _store; }

#if OFFBAND_SCREEN_UI
  // #1227: messages typed on the badge, sent with the same mesh calls as the phone path.
  // A DM gets up to kBadgeDmAttempts attempts; uiSendStatus() reports how it ended.
  static constexpr int kBadgeDmSlots = 4;
  static constexpr int kBadgeDmAttempts = 3;
  static constexpr uint32_t kBadgeRepeatWaitSecs = 30;   // #1232: a channel send's wait for a repeat
  bool uiSendChannel(int channel_idx, const char* text);
  uint16_t uiSendDirect(const ContactInfo& contact, const char* text);
  offband::BadgeSend uiSendStatus(uint16_t handle) const { return _badge_dms.status(handle); }

  // #1229: the badge's own copy of recent messages, for its inbox and threads. Filled
  // on receive and on every badge send.
  static constexpr int kBadgeConvos = 24;
  static constexpr int kBadgeMsgs = 32;
  using BadgeMsgStore = offband::BadgeStore<kBadgeConvos, kBadgeMsgs, MAX_TEXT_LEN, PUB_KEY_SIZE>;
  BadgeMsgStore& badgeStore() { return _badge_store; }

  // #1233: whether the phone or the GPS has set the clock since boot. Until then it runs
  // from the newest contact's last-heard time (bootstrapRTCfromContacts), which can be
  // hours or days behind, so the badge shows ages rather than clock times.
  bool badgeClockTrusted() const;

  // #1230: sends to conversation c of the badge store. Its channel is found by its
  // secret and its contact by its whole key, so the send goes where the thread says.
  enum class UiSend : uint8_t { Sent, Gone, NotSent, Busy };
  UiSend uiSendTo(int convo, const char* text);
  // #1230: a failed DM, sent again. The new one replaces it in the thread.
  bool uiResend(uint32_t seq);
  // #1233: the badge's own advert, zero-hop or flood, as the phone's command sends it.
  bool uiAdvert(bool flood);
  // #1234: each node in the advert table (the last few heard, contacts or not), in
  // place. Sized by sizeof: the table's macro is defined further down.
  template <class Visit>
  void uiEachHeard(Visit visit) const {
    for (size_t i = 0; i < sizeof(advert_paths) / sizeof(advert_paths[0]); i++) {
      if (advert_paths[i].recv_timestamp != 0) visit(advert_paths[i]);
    }
  }
#endif

  int  getRecentlyHeard(AdvertPath dest[], int max_num);

#if defined(OFFBAND_OBSERVER) && MAX_NEIGHBOURS
  // #1386: the zero-hop neighbor table, read by the /neighbors scope query and report.
  // Accessor names are the repeater's (simple_repeater MyMesh), kept for #197.
  int getNeighbourCount() const { return _neighbours.count(); }
  int getNeighbours(offband::NeighbourInfo* out, int max_out) const { return _neighbours.copyTo(out, max_out); }
  // #1398: ask one neighbor for its flood regions (anon-regions request, zero-hop
  // direct). False when no packet could be built; tag identifies the reply.
  bool sendRegionsReq(const uint8_t* pub_key, uint32_t& tag);
  // #1398: query every neighbor's regions, one at a time from loop(); a walk already
  // running starts over. Results stay until the next start. False when the walk has
  // no storage (see _scope_run).
  typedef offband::ScopeQueryRun<MAX_NEIGHBOURS> ScopeRun;
  bool startScopeQuery();
  // #1399: discover.scopes -- a walk started by hand, published to /neighbors when it ends.
  bool startScopeQueryManual();
  const ScopeRun* scopeQuery() const { return _scope_run; }   // nullptr until first used
  void scopeWalkSummary(offband::ScopeWalkSummary* out) const;
  // #1399: mqtt.neighbors[.interval], applied live; and the "nbr:" status line's facts.
  void configureNeighborsSchedule(bool enabled, uint16_t interval_hours);
  void neighborsScheduleStatus(offband::NeighborsScheduleStatus* out) const;
  // #1398: discover.neighbors -- ask repeaters in range to identify themselves now.
  offband::DiscoverResult sendNodeDiscoverReq(int* seconds_left);
#endif

#if defined(OFFBAND_OBSERVER) || defined(OFFBAND_POWER_TELEMETRY)
  // #31 Task C: live Dispatcher stats for the /status snapshot, and (#1071)
  // the [radio] telemetry line. Guarded to the builds that call them, to keep
  // this shared-lineage header's diff minimal against upstream MeshCore.
  // _err_flags and _mgr are protected on Dispatcher; MyMesh can read them
  // directly as a subclass. _mgr is initialised from a reference in the
  // Dispatcher constructor and is guaranteed non-null for the lifetime of
  // the mesh object.
  uint16_t getErrFlags()         const { return _err_flags; }
  int      getOutboundQueueLen() const { return _mgr->getOutboundTotal(); }
#endif

#ifdef OFFBAND_OBSERVER
  // Epic F (#161): Offband config command handler (CMD_OFFBAND_CONFIG). Observer-
  // only -- the backend (configSet/configGet, ConfigSchema) compiles only under
  // OFFBAND_OBSERVER. Wire contract: OffbandConfigProtocol.h.
  void handleOffbandConfigCmd(size_t len);
  void writeOffbandConfigScalar(uint8_t sub, const char* text);
  // F8 (#169): multi-frame config responses (OCFG_BROKERS / OCFG_VIEW) STREAM one
  // frame per idle main-loop pass via offbandStreamDrain() -- mirroring
  // ContactsIterator -- instead of flooding the 4-deep BLE send queue synchronously,
  // which dropped frames including the *_END terminator (F5 device test, mc #79).
  void offbandStreamDrain();
#endif

#ifdef OFFBAND_OBSERVER_BLE_COMPANION
  // Plan 3 Task 10 (Strycher/LoRa#272): post a status message
  // onto the locked system channel slot. Builds a
  // RESP_CODE_CHANNEL_MSG_RECV_V3 frame (or the pre-v3
  // RESP_CODE_CHANNEL_MSG_RECV variant if the connected app is
  // older), enqueues it into the offline queue, and tickles the
  // BLE client with PUSH_CODE_MSG_WAITING if currently
  // connected. Called by SystemChannelCli::systemChannelDrain()
  // via a registered function pointer. Public so the wifi_observer
  // helper can reach it without #include'ing MyMesh.h (the
  // function pointer hides the class type from the caller).
  void postSystemChannelText(const char* text, size_t text_len);
#endif

protected:
  float getAirtimeBudgetFactor() const override;
  int getInterferenceThreshold() const override;
  bool getCADEnabled() const override;
  int calcRxDelay(float score, uint32_t air_time) const override;
  uint32_t getRetransmitDelay(const mesh::Packet *packet) override;
  uint32_t getDirectRetransmitDelay(const mesh::Packet *packet) override;
  uint8_t getExtraAckTransmitCount() const override;
  bool filterRecvFloodPacket(mesh::Packet* packet) override;
  bool allowPacketForward(const mesh::Packet* packet) override;

  // #510: notification-scope helpers. textMentionsSelf() implements the `@[name]`
  // bracketed, case-insensitive rule that is a CONTRACT with the client -- see the
  // definition in MyMesh.cpp before changing it.
  bool textMentionsSelf(const char* text) const;
  // #606: takes the channel index -- a channel with its own mode set answers for itself,
  // so the decision needs to know which channel this is. Not const: it reads the channel
  // store through getChannel().
  bool channelMsgShouldNotify(const char* text, uint8_t channel_idx);

  void sendFloodScoped(const TransportKey& scope, mesh::Packet* pkt, uint32_t delay_millis);
  void sendFloodScoped(const ContactInfo& recipient, mesh::Packet* pkt, uint32_t delay_millis=0) override;
  void sendFloodScoped(const mesh::GroupChannel& channel, mesh::Packet* pkt, uint32_t delay_millis=0) override;

  void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) override;
#ifdef OFFBAND_GUI
  void logTx(mesh::Packet* packet, int len) override;  // TX airtime for the GUI (#1455)
#endif
#if defined(OFFBAND_OBSERVER) || OFFBAND_SCREEN_UI || defined(OFFBAND_GUI)
  // Strycher/LoRa#335: the observer's /packets path. #1232: the badge's heard repeats.
  // #1455: the GUI's heard counts by type.
  void logRx(mesh::Packet* pkt, int len, float score) override;
#endif
#if defined(OFFBAND_OBSERVER) && MAX_NEIGHBOURS
  // #1386: chains to BaseChatMesh, then records zero-hop repeater adverts as neighbors.
  void onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id, uint32_t timestamp,
                    const uint8_t* app_data, size_t app_data_len) override;
#endif
  bool isAutoAddEnabled() const override;
  bool shouldAutoAddContactType(uint8_t type) const override;
  bool shouldOverwriteWhenFull() const override;
  uint8_t getAutoAddMaxHops() const override;
  void onContactsFull() override;
  void onContactOverwrite(const uint8_t* pub_key) override;
  bool onContactPathRecv(ContactInfo& from, uint8_t* in_path, uint8_t in_path_len, uint8_t* out_path, uint8_t out_path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) override;
  void onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t* path) override;
  void onContactPathUpdated(const ContactInfo &contact) override;
  ContactInfo* processAck(const uint8_t *data) override;
  // #2330 (Feature #2327): a single-key DM introduction arrives as an ANON_REQ.
  void onAnonDataRecv(mesh::Packet* packet, const uint8_t* secret, const mesh::Identity& sender,
                      uint8_t* data, size_t len) override;
  // #2483 E2: a TXT_MSG from no contact may be from a verified pending sender.
  bool onUnknownPeerDataRecv(mesh::Packet* packet, uint8_t src_hash, const uint8_t* mac_and_data,
                             int mac_and_data_len) override;
  void queueMessage(const ContactInfo &from, uint8_t txt_type, mesh::Packet *pkt, uint32_t sender_timestamp,
                    const uint8_t *extra, int extra_len, const char *text);

  void onMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                     const char *text) override;
  void onCommandDataRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                         const char *text) override;
  void onSignedMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                           const uint8_t *sender_prefix, const char *text) override;
  void onChannelMessageRecv(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint32_t timestamp,
                            const char *text) override;
  void onChannelDataRecv(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint16_t data_type,
                         const uint8_t *data, size_t data_len) override;

  uint8_t onContactRequest(const ContactInfo &contact, uint32_t sender_timestamp, const uint8_t *data,
                           uint8_t len, uint8_t *reply) override;
  void onContactResponse(const ContactInfo &contact, const uint8_t *data, uint8_t len) override;
  void onControlDataRecv(mesh::Packet *packet) override;
  void onRawDataRecv(mesh::Packet *packet) override;
  void onTraceRecv(mesh::Packet *packet, uint32_t tag, uint32_t auth_code, uint8_t flags,
                   const uint8_t *path_snrs, const uint8_t *path_hashes, uint8_t path_len) override;

  uint32_t calcFloodTimeoutMillisFor(uint32_t pkt_airtime_millis) const override;
  uint32_t calcDirectTimeoutMillisFor(uint32_t pkt_airtime_millis, uint8_t path_len) const override;
  void onSendTimeout() override;

  // DataStoreHost methods
  bool onContactLoaded(const ContactInfo& contact) override { return addContact(contact); }
  bool getContactForSave(uint32_t idx, ContactInfo& contact) override { return getContactByIdx(idx, contact); }
  bool onChannelLoaded(uint8_t channel_idx, const ChannelDetails& ch) override { return setChannel(channel_idx, ch); }
  bool getChannelForSave(uint8_t channel_idx, ChannelDetails& ch) override { return getChannel(channel_idx, ch); }

  bool _cmd_save_failed = false;   // #2948: settings didn't save during this client command

  void clearPendingReqs() {
    pending_login = pending_status = pending_telemetry = pending_discovery = pending_req = 0;
  }

public:
  // #2855 (plan A3/A9): the notify scope's and the alert output's SET, each as ONE function,
  // so the 0xC5 handler, a button action and a later CLI key (Epic #2186) cannot drift.
  // Each validates, persists only on a real change, applies always, and returns the value as
  // stored. An invalid value changes nothing and returns the stored value.
  uint8_t setNotifyScope(uint8_t want);
  uint8_t setAlertOutput(uint8_t want);
  // Whether this board offers the alert output: the UI's answer, because only a UI that
  // reads the setting at notify() may advertise it (today ui-orig on a board with sound and
  // a motor).
  bool hasAlertOutput() const { return _ui != NULL && _ui->hasAlertOutput(); }

  // #1525: set the tune one channel plays, and persist it. `stored` is the ENCODED byte
  // from offband::encodeChannelTune, so kChannelTuneUnset clears the choice.
  //
  // Here rather than in the screen because saveChannels() is private -- the mesh decides
  // when the channel file is written -- and because the read-modify-write matters:
  // setChannel() copies the record whole, so the name and the secret have to come back
  // out of the existing one. That is the #1523 lesson, and it only has to be learned once
  // if there is one place that does it. False when the slot holds no channel.
  bool setChannelTune(uint8_t idx, uint8_t stored);
  // #606: per-channel notification mode. One writer, like setChannelTune.
  bool setChannelNotify(uint8_t idx, uint8_t stored);

  bool savePrefs() {   // #1194: false when the store could not write them
    _prefs.node_lat = sensors.node_lat;
    _prefs.node_lon = sensors.node_lon;
    const bool saved = _store->savePrefs(_prefs);
    if (!saved) _cmd_save_failed = true;   // #2948: writeOKFrame() then reports it
    return saved;
  }

#if ENV_INCLUDE_GPS == 1
  void applyGpsPrefs() {
    sensors.setSettingValue("gps", _prefs.gps_enabled ? "1" : "0");
    if (_prefs.gps_interval > 0) {
      char interval_str[12];  // uint32_t gps_interval: up to 10 digits + null
      snprintf(interval_str, sizeof(interval_str), "%u", _prefs.gps_interval);
      sensors.setSettingValue("gps_interval", interval_str);
    }
    gpsModeTouched();   // #1556: the power machine re-reads and restarts from this
  }

  // #1557: the mode in effect, for the GPS screen and the Settings row. Available
  // wherever GPS is, since it needs only the prefs and a pure rule.
  offband::GpsMode gpsMode() const {
    return offband::gpsModeFromPrefs(_prefs.gps_mode, _prefs.gps_enabled);
  }

  // Can this build actually run Power save? The screen must not offer a mode nothing
  // drives -- GPS would simply stay on while the screen claimed otherwise.
  static bool gpsPowerSaveAvailable() {
#if defined(OFFBAND_GPS_POWER_SAVE)
    return true;
#else
    return false;
#endif
  }

  // #1557: what GPS is doing right now, and how long the current wait has left.
  //
  // Without the duty cycle compiled there are only two answers, derived from the mode, so
  // the screen has one code path either way.
  offband::GpsActivity gpsActivity() const {
#if defined(OFFBAND_GPS_POWER_SAVE)
    if (gpsMode() == offband::GpsMode::PowerSave) return _gps_activity;
#endif
    return gpsMode() == offband::GpsMode::Off ? offband::GpsActivity::Off
                                              : offband::GpsActivity::On;
  }

  uint32_t gpsWaitRemainingS() const {
#if defined(OFFBAND_GPS_POWER_SAVE)
    if (gpsMode() == offband::GpsMode::PowerSave && _gps_wait_ms > 0) {
      const int32_t left = (int32_t)(_gps_wait_until - millis());
      return left <= 0 ? 0 : (uint32_t)left / 1000U;
    }
#endif
    return 0;
  }

  // #1557: store a mode the user has chosen, and apply it.
  //
  // Writes BOTH fields: gps_enabled keeps meaning on-or-off for every reader that knows
  // nothing about modes, and the mode byte records how it runs while on. Picking Off
  // leaves that byte alone so Off-then-On returns to Power save (#1555).
  //
  // #2430: this and setGpsEnabled() are the ONLY writers of the GPS setting after boot,
  // and only for a value the user selected. `src` names the control the selection came
  // from; every selection leaves a log line saying so. scripts/check_gps_mode_writers.py
  // fails a build that writes gps_enabled or gps_mode anywhere else.
  void setGpsMode(offband::GpsMode m, const char* src);

  // #2430: the on/off switch -- the client app's `gps` custom var, the badge's and
  // ui-tiny's GPS toggle. Writes the boolean only, so off-then-on keeps Power save (#1555).
  void setGpsEnabled(bool on, const char* src);

  // #2430: called every loop. If the stored GPS setting is no longer the user's last
  // selection, something other than a selection wrote it: logged as an error, and the
  // selection put back and saved.
  void gpsSelectionGuard();

#if defined(OFFBAND_GPS_POWER_SAVE)
  // #1556: the duty cycle's tick. Called every loop; does nothing outside Power save.
  void gpsPowerLoop();
#endif

  // #1556: tell the GPS power machine to pick the mode up again and start fresh.
  //
  // A counter rather than a flag, because it has to fire even when the resolved mode has
  // NOT changed. That is #1557's force-retry: someone looking at "backed off, waiting 4h"
  // selects Power save again, and the machine must clear the failure count and attempt now.
  // A loop that only watched for a mode change would make that gesture a silent no-op and
  // leave the user with no way out but a reboot.
  //
  // Every writer of the GPS prefs calls this -- applyGpsPrefs covers the app's toggle, the
  // CLI and boot; the badge's GPS screen calls it directly.
  void gpsModeTouched() { _gps_mode_gen++; }
  uint32_t gpsModeGeneration() const { return _gps_mode_gen; }
#endif

  // To check if there is pending work
  bool hasPendingWork() const;

private:
  // #2068: whether a display actually came up, as main.cpp decided it -- `disp != NULL`,
  // and `disp` is assigned only inside `if (display_begin_ok)`. NOT `#ifdef DISPLAY_CLASS`:
  // NullDisplayDriver satisfies that macro on 15 variants while reporting no screen, which
  // is how a display SET came to be accepted and persisted on boards with nothing to show
  // it. Unconditional on purpose -- every indicator decision reads it, GUI build or not.
  bool _has_display = false;
#if ENV_INCLUDE_GPS == 1
  // #1556: bumped by every writer of the GPS prefs, including a re-selection of the mode
  // already in effect. The power machine watches it.
  uint32_t _gps_mode_gen = 0;
  // #2430: the stored pair as the user's last selection left it (or the boot's load).
  offband::GpsSelection _gps_selection;
  bool _gps_selection_set = false;   // false until begin() has loaded the prefs
  void recordGpsSelection(const char* src);
#endif
#if defined(OFFBAND_GPS_POWER_SAVE)
  // #1556/#1557: the duty cycle, here rather than as a static in the main loop so the GPS
  // screen can say what it is doing.
  offband::GpsPowerMachine _gps_machine;
  offband::GpsActivity _gps_activity = offband::GpsActivity::On;
  uint32_t _gps_wait_until = 0;      // millis() the current wait ends
  uint32_t _gps_wait_ms = 0;         // its length; 0 when not waiting
  uint32_t _gps_seen_gen = 0xFFFFFFFFu;
  offband::GpsMode _gps_seen_mode = offband::GpsMode::On;
  int8_t _gps_applied = -1;          // -1 = not yet applied, so the first tick applies
  uint32_t _gps_mismatch_ms = 0;     // rate limit on the hardware-drift complaint
  bool _gps_primed = false;
#endif

  // Hands a reply to the GUI (#1454); `body` is the phone frame after its
  // code and reserved bytes. A no-op without the GUI. The kinds mirror
  // offband::gui::ReplyKind, which non-GUI builds don't include.
  enum GuiReply : uint8_t { GUI_REPLY_LOGIN, GUI_REPLY_STATUS, GUI_REPLY_TRACE, GUI_REPLY_PATH };
  void postGuiReply(GuiReply kind, const uint8_t* pub_key, uint32_t tag, bool ok, const uint8_t* body,
                    size_t len);
#ifdef OFFBAND_GUI
  offband::gui::ReplyBox _gui_replies;
  offband::gui::MetricsHub _gui_metrics;
  offband::gui::FixTracker _gui_fix;

  offband::gui::MsgStore _gui_store;
  offband::gui::RecentSenders _gui_senders;   // the store cuts a sender to 13 bytes; a mention needs it whole
  StoreFlash _gui_store_flash;
#ifdef PIN_SD_CS
  GuiSd _gui_sd;
#endif
  bool _gui_screen_idle = false;
  uint32_t _contacts_wait_since = 0;   // a due contacts save held for the screen; 0: none

  // #1458: the contact list is saved a slice per loop tick, not in one pass.
  void contactsSaveTick();
  offband::gui::ChunkedSave _contacts_save;
  int _contacts_save_count = 0;      // contact slots when the save began (anon slots included)
  uint32_t _contacts_save_t0 = 0;
  uint32_t _contacts_slice_max_ms = 0;
#endif

  // #611: retained hashes of recent outgoing channel messages, for the 0xC6 query.
  // FIFO by _pkthash_next; a duplicate (timestamp, channel) overwrites in place so a
  // repeat key never yields a stale hash. Not persisted -- correlation is only useful
  // for the current session, and CoreScope sightings are queried promptly.
  SentPktHash _pkthash_ring[offband::OFFBAND_PKTHASH_RING_SLOTS];
  uint8_t     _pkthash_next = 0;
  void recordSentPktHash(uint32_t msg_timestamp, uint8_t channel_idx, const uint8_t* hash);
  const uint8_t* lookupSentPktHash(uint32_t msg_timestamp, uint8_t channel_idx) const;

  void writeOKFrame();
  void writeErrFrame(uint8_t err_code);
  void writeDisabledFrame();
  // Returns whether the whole frame reached the transport. Behavior-neutral today --
  // every caller ignores it (see the definition; acting on it is the #1283 fix).
  bool writeContactRespFrame(uint8_t code, const ContactInfo &contact);
  void updateContactFromFrame(ContactInfo &contact, uint32_t& last_mod, const uint8_t *frame, int len);
  void addToOfflineQueue(const uint8_t frame[], int len);
  int getFromOfflineQueue(uint8_t frame[]);
  int getBlobByKey(const uint8_t key[], int key_len, uint8_t dest_buf[]) override { 
    return _store->getBlobByKey(key, key_len, dest_buf);
  }
  bool putBlobByKey(const uint8_t key[], int key_len, const uint8_t src_buf[], int len) override {
    return _store->putBlobByKey(key, key_len, src_buf, len);
  }

  void checkCLIRescueCmd();
  void checkSerialInterface();
#ifdef OFFBAND_OBSERVER
  void checkObserverSerialCli();   // Strycher/LoRa#325: USB-serial -> observer CLI
#endif
  bool isValidClientRepeatFreq(uint32_t f) const;

  // helpers, short-cuts
  void saveChannels() { _store->saveChannels(this); }
  void saveContacts();

  // #241: block-list persistence (flat /blocks file: [count][key0..keyN-1]).
  void loadBlocks();
  void saveBlocks();
  void blockListDrain();   // emit one key frame of an in-flight 0xC2 LIST
  void caplogDrain();      // #396: emit one chunk frame of an in-flight 0xC4 caplog download

  DataStore* _store;
  BlockStore _blocks;   // #241: blocked pubkeys (in-memory; persisted via load/saveBlocks)

  // #2330 (Feature #2327): introductions held until the user adds their sender. RAM only;
  // a reboot loses them, and the sender's own 24 h timer ends its "awaiting acceptance".
  offband::intro_dm::HeldIntros<> _held_intros;
  unsigned long _next_intro_expiry_check = 0;
  offband::intro_dm::UptimeSecs _intro_clock;   // wrap-safe hold timing (IntroHold.h)
  // The clients that opted in to 0xC5 0x20/0x21/0x23 (0xC5 0x1F signal). Per connection: a
  // client's CMD_APP_START, or its leaving, takes out that client only (#2924), so a stock
  // client after an Offband one is never sent them.
  offband::ClientSet _intro_clients;
  bool introNoticeBusy() const;
  bool writeIntroNotice(size_t len);   // out_frame, to each of them
  void sendIntroReceipt(const mesh::Identity& to, const uint8_t* path, uint8_t path_len,
                        uint32_t value, int reason);
  void revokeHeld(const offband::intro_dm::HeldIntro& h, offband::intro_dm::RevokeReason why);
  void deliverHeld(const ContactInfo& from, const offband::intro_dm::HeldIntro& h);
  size_t releaseHeldIntros(const ContactInfo& from);
  // A new contact the operator asked for (the client's add, or the GUI's accept), then what
  // was held from them released. `reply` goes out before the released messages: OK to the
  // client's add, or the new contact pushed to a connected client for an add made on the
  // radio (Epic Z, #2633). False if the table refused it. The order is
  // offband::intro_dm::addAndRelease, host-tested (#2870).
  using AddReply = offband::intro_dm::AddReply;
  bool addContactAndRelease(ContactInfo& contact, offband::contacts::AddIntent intent, AddReply reply);
public:
  // Decline `pub_key` (Epic Z, #2633): the one body the client's 0x22 and the GUI both run.
  // Returns how many held messages were dropped, each answered Declined.
  size_t declineIntro(const uint8_t* pub_key);
private:
  // #2483 E2: senders whose DMK1 verified under `ask`, whose TXT_MSGs we decrypt and hold.
  offband::intro_dm::PendingSenders<> _pending_intros;
  // #2493 (Epic F): senders waiting to be offered to the client as PUSH_CODE_NEW_ADVERT,
  // written by a paced drain (IntroOffer.h). The queue takes new introductions; the sweep
  // walks every held sender after a full contacts sync. The pending sweep walks every
  // pending sender when the queue overflowed, held or not.
  offband::intro_dm::KeyQueue<8> _intro_offer_q;
  offband::intro_dm::SenderSweep _intro_offer_sweep;
  offband::intro_dm::SenderSweep _intro_pending_sweep;
  // #2493: which contacts syncs re-offer held senders; reset at each new connection.
  offband::intro_dm::SyncReoffer _intro_sync_reoffer;
  // #2494: 0xC5 0x23 INTRO_INBOUND notices for an opted-in (signal=1) recipient client.
  offband::intro_dm::InboundNotices<8> _intro_inbound;
  bool introOfferPending() const {
    return !_intro_offer_q.empty() || _intro_offer_sweep.active() || _intro_pending_sweep.active() ||
           _intro_inbound.pending();
  }
  void introOfferDrain();
  void holdFromPending(mesh::Packet* packet, const mesh::Identity& sender, const uint8_t* data, size_t len);
  // #2331 (sending side): contacts known to hold our key, and the introduced first attempt.
  offband::intro_dm::ProvenSet<> _proven;
  bool introEligible(const ContactInfo& to, uint8_t attempt, const char* text) const;
  int sendIntroduction(const ContactInfo& to, uint32_t timestamp, uint8_t attempt, const char* text,
                       uint32_t& expected_ack, uint32_t& est_timeout);
  bool handleIntroReceipt(uint32_t value, uint8_t reason);
  int sendDm(const ContactInfo& to, uint32_t timestamp, uint8_t attempt, const char* text,
             uint32_t& expected_ack, uint32_t& est_timeout);
  // #2483 E3: our DMK1s and the DMR1s that answer them (K8, K11).
  offband::intro_dm::IntroducedSet<> _introduced;
  uint32_t sendDmk1(const ContactInfo& to);
  bool handleDmr1(const ContactInfo& from, const uint8_t* data, uint8_t len);
  NodePrefs _prefs;
  uint32_t pending_login;
  uint32_t pending_status;
  uint32_t pending_telemetry, pending_discovery;   // pending _TELEMETRY_REQ
  uint32_t pending_req;   // pending _BINARY_REQ
  BaseSerialInterface *_serial;
  AbstractUITask* _ui;

  // #1917: with several clients connected, which client sent the command being
  // handled, and which client owns each multi-frame exchange. A drain replies to
  // its owner; a connecting client ends only the streams it owns. kAllSources
  // (a build with one transport) matches every client, as before.
  int _cmd_src = BaseSerialInterface::kAllSources;
  int _iter_owner = BaseSerialInterface::kAllSources;
  int _blk_owner = BaseSerialInterface::kAllSources;
  int _caplog_owner = BaseSerialInterface::kAllSources;
  int _ob_owner = BaseSerialInterface::kAllSources;
  int _sign_owner = BaseSerialInterface::kAllSources;
  bool ownedByCaller(int owner) const {
    return owner == _cmd_src || owner == BaseSerialInterface::kAllSources ||
           _cmd_src == BaseSerialInterface::kAllSources;
  }

  // #1891: streams stopped because their client left. See CutStream.h.
  offband::CutStream _iter_cut, _blk_cut, _caplog_cut;
  void endStreamsOfClientsThatLeft();
  uint32_t _sign_last_ms = 0;   // the signing owner's last command

  ContactsIterator _iter;
  uint32_t _iter_filter_since;
  uint32_t _most_recent_lastmod;
  uint32_t _active_ble_pin;
  uint32_t unsetBlePin();
  bool _iter_started;

  // #1283 (D1): a refused contact must be re-offered, not skipped. The iterator
  // cannot rewind -- hasNext() has already advanced by the time the write fails --
  // so the contact is held here and retried on the next idle pass. caplogDrain()
  // solves the same problem by not advancing its read offset (#718); an iterator
  // needs this instead.
  //
  // #1299 measured why it works: the refusal clears in under a millisecond
  // (avail=146-149 against need=151, since_ok=0-1ms, consec=1), so the very next
  // pass succeeds. The data was never gone -- it was being thrown away.
  // The held copy can be one pass (~1 ms) stale if a CMD_ that edits the contact
  // store lands in between. That is the SAME eventual-consistency the streams
  // already document and accept -- blockListDrain's comment says a concurrent
  // REMOVE mid-stream shifts indices and "the app re-syncs if it matters", and
  // hasNext() hands out a by-value snapshot regardless. This extends that window by
  // one pass; it does not introduce it.
  ContactInfo _pending_contact;
  bool _has_pending_contact;          // a held contact has ALREADY passed the filter
  uint32_t _contacts_last_progress;   // millis() of the last ACCEPTED contact frame

  // #1316: ALWAYS compiled, unlike the #1299 counters below. An abandonment report that
  // says only "stalled 15000ms" cannot tell us whether the client died one contact in or
  // three hundred, which is the difference between a client bug and a transport bug. The
  // diag counters answer that but are compiled out of every shipping image, and this
  // report has to work on a STOCK build -- that is the whole point of the task. Eight
  // bytes to make the one line we get from a tester's device actually diagnostic.
  // Initialized here, not only at CONTACTS_START: an abort can only fire inside a stream
  // that started, so reaching the report with these unset should be impossible -- and
  // "should be impossible" is not a reason to let a diagnostic print uninitialized memory.
  uint32_t _contacts_sent = 0;        // contact frames ACCEPTED by the transport this stream
  uint32_t _contacts_declared = 0;    // the count promised in the CONTACTS_START frame
  // ...and the ones deliberately skipped. Without this, a `since`-filtered sync that
  // succeeded COMPLETELY reports delivered=330/350 and reads as a partial failure, because
  // `declared` is getNumContacts() -- the total -- while a filtered sync only ever sends the
  // changed ones. Adversarial review found that false-failure pair. The three numbers now
  // reconcile: delivered + filtered should equal declared on a healthy stream.
  uint32_t _contacts_filtered = 0;

  // The denominator an abandonment report should use: what this sync was ever going to
  // send. `_contacts_declared` is getNumContacts(), the whole address book, which is what
  // the START frame promises the client -- but a `since`-filtered sync only sends the
  // changed ones, so comparing against it makes a COMPLETE sync look like a partial one.
  uint32_t contactsEligible() const {
    return _contacts_declared >= _contacts_filtered ? _contacts_declared - _contacts_filtered
                                                    : 0;
  }

  // #1316: rate-limit state for the abandonment report. A MEMBER, not a function-local
  // static: a static is one shared instance across every MyMesh that might ever exist, so
  // two instances would silence each other's reports. Nothing creates two today; that is a
  // reason to make it cheap to keep correct, not a reason to rely on it.
  offband::AbandonLimiter _abandon_limiter;

#if defined(OFFBAND_CONTACT_STREAM_COUNTERS) && OFFBAND_CONTACT_STREAM_COUNTERS
  // #1299 DIAGNOSE instrumentation. COUNTERS ONLY -- this changes no behavior, and
  // must not: the run exists to characterize the SHIPPED defect in #1283, so a build
  // that also fixes something measures nothing. Compiled out of every other image.
  //
  // The point is to DISCRIMINATE, not to confirm the refusal theory. yielded vs
  // declared isolates the iterator; filtered isolates the `since` path; refused
  // isolates the write. If all of them balance and the client still sees fewer
  // contacts, the cause is below writeFrame() or in the client, and the reading on
  // #1299 is the wrong tree.
  uint32_t _cs_declared;      // the count promised at CONTACTS_START
  uint32_t _cs_yielded;       // _iter.hasNext() returned true
  uint32_t _cs_filtered;      // yielded, but lastmod <= _iter_filter_since
  // NOTE, since D1: `attempted` counts send ATTEMPTS, so a retried contact counts
  // more than once and `attempted >= yielded`. Before D1 they were equal and
  // `declared - sent == refused` held exactly; now `refused` is a retry count, not
  // a loss count, and a healthy stream should end with sent == declared.
  uint32_t _cs_attempted;     // writeContactRespFrame called for the stream
  uint32_t _cs_refused;       // ...and writeFrame() returned 0
  uint32_t _cs_end_refused;   // the END_OF_CONTACTS frame was refused
  void csReset(uint32_t declared);
  void csReport();
#endif

  // #1316: the single report for "a stream gave up and data was lost". ALWAYS compiled.
  //
  // Every stall-abort used to report through MESH_DEBUG_PRINTLN, which tests
  // g_meshLogEnabled first -- and capture is OFF by default on a shipping build (#428).
  // So on every image a tester actually runs, abandoning a stream was SILENT. That
  // silence is why #1283 survived six observed occurrences across two diagnosis rounds:
  // the firmware dropped contacts and said nothing, and the owner found it by counting
  // what arrived on the host.
  //
  // Goes to crashLogf, which reaches the retained ring (survives a reset, present on a
  // stock build) and the UART mirror where one is built -- and which, since #1087,
  // suppresses its own Serial echo when the console carries the framed protocol, so it
  // cannot corrupt the stream it is reporting on.
  //
  // `unit` names what `progress` counts (" items", " bytes", " slot"); the four streams
  // measure different things and a bare number sends the reader back to the source.
  // `total` of 0 means "no meaningful total for this stream"; it is then omitted rather
  // than printed as a guess.
  void reportStreamAbandoned(const char* stream, const char* phase, uint32_t stalled_ms,
                             uint32_t progress, const char* unit, uint32_t total);
  bool _cli_rescue;
  bool send_unscoped;   // force un-scoped flood (instead of using send_scope)
  char cli_command[80];
#ifdef OFFBAND_OBSERVER
  // Strycher/LoRa#325: USB-serial observer-CLI line accumulator.
  // Initialized in the MyMesh constructor body (matching the convention
  // of the other members here), NOT via in-class initializers.
  char _obs_cli_buf[128];
  uint8_t _obs_cli_len;
  bool _obs_cli_redact;   // true once "set wifi.pwd " seen -> stop echoing the PSK
  // F8 (#169): streaming state for multi-frame config responses (OCFG_BROKERS /
  // OCFG_VIEW). offbandStreamDrain() emits ONE frame per idle main-loop pass
  // (mirroring ContactsIterator) so it never floods the 4-deep BLE send queue.
  enum : uint8_t { OB_STREAM_NONE = 0, OB_STREAM_BROKERS, OB_STREAM_VIEW };
  uint8_t _ob_stream;     // OB_STREAM_* ; constructor-init to NONE
  offband::CutStream _ob_cut;                  // #1891: as _iter_cut, for the stream named next
  uint8_t _ob_cut_stream = OB_STREAM_NONE;
  int     _ob_slot;       // BROKERS: slot whose rendered lines are in _ob_buf
  size_t  _ob_off;        // next line (BROKERS) / chunk (VIEW) offset into _ob_buf
  uint32_t _ob_last_progress;  // #1283 (D1): last ACCEPTED frame, for the stall abort
  char    _ob_buf[1024];  // current slot's "key=value\n" lines, or the VIEW text
#if MAX_NEIGHBOURS
  // #1386: the zero-hop neighbor table, and each received advert's RSSI held from
  // logRx() until onAdvertRecv() (see ObserverNeighbors.h for why it is not read
  // from the radio at advert time).
  offband::NeighborTable<MAX_NEIGHBOURS> _neighbours;
  offband::RxRssiStamps<COMPANION_PACKET_POOL_SIZE> _advert_rssi;
  // #1398: the walk over the neighbor table, one regions request in flight at a time.
  // Driven only from loop() and the receive path, both on the main loop. Its results
  // (about 145 bytes a neighbor) must not come out of the internal RAM the observer
  // envs freed for TLS (#701): on a PSRAM board the walk is allocated in PSRAM the
  // first time it is used, and stays unavailable if that fails; elsewhere (20 rows)
  // it is static.
  ScopeRun* _scope_run;
#ifndef BOARD_HAS_PSRAM
  ScopeRun _scope_run_static;
#endif
  // The transient contact this code added for the request in flight, the only one
  // whose lastmod it may stamp and reset.
  uint8_t _scope_added_key[PUB_KEY_SIZE];
  bool    _scope_added;
  // discover.neighbors: the tag our request carried, and until when answers count.
  uint32_t _discover_tag;
  unsigned long _discover_until;
  bool onRegionsReply(const ContactInfo& contact, const uint8_t* data, uint8_t len);
  bool onNodeDiscoverResponse(mesh::Packet* packet);
  void releaseScopeTransient();
  void scopeQueryTick();
  // #1399: refresh -> query -> publish, one step per loop() pass.
  offband::NeighborsSchedule _nbr_schedule;
  void neighborsCycleTick();
  bool publishNeighborsReport();   // false: nothing went out (logged by the pool)
#endif
#endif
  // #241: in-flight block-LIST streaming (ALWAYS compiled, unlike the observer
  // config stream above). blockListDrain() emits one key frame per idle main-loop
  // pass so the LIST never bursts the companion send queue (which drops when full,
  // #169). Framing: START=[..,0xFF,count] -> [..,idx,key]* -> END=[..,0xFE].
  bool    _blk_listing;
  uint8_t _blk_list_i;
  uint32_t _blk_last_progress;   // #1283 (D1): last ACCEPTED frame, for the stall abort
  // #396: in-flight serial-capture (caplog) download. Capture is frozen (auto-
  // stopped) at START so the ring is stable; caplogDrain() streams one CHUNK
  // frame per idle pass from _caplog_off until the buffer is exhausted.
  bool    _caplog_streaming;
  size_t  _caplog_off;
  bool    _caplog_resume;   // capture-enabled state to restore when the download ends
  // #718: millis() of the last CHUNK the transport actually accepted. A transport may
  // now REFUSE a frame it cannot deliver whole, and the drain re-offers the same bytes
  // rather than skipping them -- so a host that stops draining would otherwise leave
  // _caplog_streaming true forever, which also blocks ENABLE/DISABLE/ERASE (the guard
  // in handleCmdFrame). Timed on PROGRESS, not total duration, so a legitimately slow
  // but advancing download is never cut off.
  uint32_t _caplog_last_progress;
  uint8_t app_target_ver;
  uint8_t *sign_data;
  uint32_t sign_data_len;
  unsigned long dirty_contacts_expiry;

  TransportKey send_scope;

  uint8_t cmd_frame[MAX_FRAME_SIZE + 1];
  uint8_t out_frame[MAX_FRAME_SIZE + 1];
  CayenneLPP telemetry;

  struct Frame {
    uint8_t len;
    uint8_t buf[MAX_FRAME_SIZE];

    bool isChannelMsg() const;
  };
  int offline_queue_len;
  // #2665: PSRAM on boards that have it (TableStorage.h); read as an array.
  offband::TableStorage<Frame, OFFLINE_QUEUE_SIZE> offline_queue;

  struct AckTableEntry {
    unsigned long msg_sent;
    uint32_t ack;
    ContactInfo* contact;
    // #2331: held by a recipient awaiting acceptance. A pinned slot isn't reused by later
    // sends, so the accept ACK hours later still matches. Cleared by the delivery ACK, a
    // revoke, or the 24 h hold time.
    bool pinned = false;
    unsigned long pinned_at = 0;
    uint32_t msg_ts = 0;   // #2483: the message's timestamp, the same on every attempt
  };
  uint32_t pinnedAckSlots() const;
  #define EXPECTED_ACK_TABLE_SIZE 8
  AckTableEntry expected_ack_table[EXPECTED_ACK_TABLE_SIZE]; // circular table
  int next_ack_idx;
#ifdef OFFBAND_GUI
  // #1464: the stored own message each expected ACK belongs to, slot for slot.
  uint32_t _gui_ack_seq[EXPECTED_ACK_TABLE_SIZE] = {};
  // #1464: own channel sends, watched for repeats ("heard xN").
  offband::HeardRepeats<16, MAX_HASH_SIZE> _gui_repeats;
  int guiThreadFor(const ContactInfo& contact);
  int guiThreadForChannel(uint8_t idx);
#endif

#if OFFBAND_SCREEN_UI
  // #1227: DMs typed on the badge. Their ACKs are kept apart from expected_ack_table so
  // the phone is never told about a message it didn't send.
  offband::BadgeSendTracker<kBadgeDmSlots, kBadgeDmAttempts, MAX_TEXT_LEN, PUB_KEY_SIZE> _badge_dms;
  void badgeSendTick();
  BadgeMsgStore _badge_store;   // #1229
  offband::HeardRepeats<16, MAX_HASH_SIZE> _badge_repeats;   // #1232: recent channel sends
  // #1233: notices the clock being set under this run's stamps (messages, contacts heard,
  // the advert table), and moves them with it.
  void badgeClockCheck();
  offband::ClockJump _badge_clock;
  bool _badge_clock_set_by_phone = false;
#endif

  #define ADVERT_PATH_TABLE_SIZE   16
  AdvertPath advert_paths[ADVERT_PATH_TABLE_SIZE]; // circular table
};

extern MyMesh the_mesh;
