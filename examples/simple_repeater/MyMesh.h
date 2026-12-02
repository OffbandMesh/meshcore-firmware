#pragma once

#include <Arduino.h>
#include <Mesh.h>
#include <RTClib.h>
#include <target.h>

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  #include <InternalFileSystem.h>
#elif defined(RP2040_PLATFORM)
  #include <LittleFS.h>
#elif defined(ESP32)
  #include <SPIFFS.h>
  using File = fs::File;
#endif

#ifdef WITH_RS232_BRIDGE
#include "helpers/bridges/RS232Bridge.h"
#define WITH_BRIDGE
#endif

#ifdef WITH_ESPNOW_BRIDGE
#include "helpers/bridges/ESPNowBridge.h"
#define WITH_BRIDGE
#endif

#include <helpers/AdvertDataHelpers.h>
#include <helpers/ArduinoHelpers.h>
#include <helpers/ClientACL.h>
#include <helpers/CommonCLI.h>
#include <helpers/IdentityStore.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>
#include <helpers/StatsFormatHelper.h>
#include <helpers/TxtDataHelpers.h>
#include <helpers/RegionMap.h>
#include "RateLimiter.h"
#include <helpers/FloodEchoTracker.h>   // #2249: one retry when no downstream echo
#include <helpers/FloodCli.h>           // #2251: get flood / set flood.*
#if defined(OFFBAND_NEIGHBORS_REPORT)
#include "helpers/wifi_observer/NeighborsSchedule.h"   // #1907: the /neighbors cycle
#include "helpers/wifi_observer/NeighborsCli.h"        // #1907: NeighborsScheduleStatus
#include "helpers/wifi_observer/ObserverNeighbors.h"   // #1910: ScopeQueryRun, ScopeReply
#endif

#ifdef WITH_BRIDGE
extern AbstractBridge* bridge;
#endif

struct RepeaterStats {
  uint16_t batt_milli_volts;
  uint16_t curr_tx_queue_len;
  int16_t  noise_floor;
  int16_t  last_rssi;
  uint32_t n_packets_recv;
  uint32_t n_packets_sent;
  uint32_t total_air_time_secs;
  uint32_t total_up_time_secs;
  uint32_t n_sent_flood, n_sent_direct;
  uint32_t n_recv_flood, n_recv_direct;
  uint16_t err_events;                // was 'n_full_events'
  int16_t  last_snr;   // x 4
  uint16_t n_direct_dups, n_flood_dups;
  uint32_t total_rx_air_time_secs;
  uint32_t n_recv_errors;
};

#ifndef MAX_CLIENTS
  #define MAX_CLIENTS           32
#endif

struct NeighbourInfo {
  mesh::Identity id;
  uint32_t advert_timestamp;
  uint32_t heard_timestamp;
  int8_t snr; // multiplied by 4, user should divide to get float value
};

#ifndef FIRMWARE_BUILD_DATE
  #define FIRMWARE_BUILD_DATE   "9 Aug 2026"
#endif

// The MeshCore base. Kept in step with the other three role headers; the
// companion one is what scripts/offband_version.py reads (#2383).
#ifndef MESHCORE_VERSION
  #define MESHCORE_VERSION   "v1.17.0"
#endif

// #2383: the COMPOSED Offband-first version, injected per build. The fallback
// is for host test builds only and is deliberately not a bare MeshCore number.
#ifndef FIRMWARE_VERSION
  #define FIRMWARE_VERSION   "host-" MESHCORE_VERSION
#endif

#define FIRMWARE_ROLE "repeater"

#define PACKET_LOG_FILE  "/packet_log"

class MyMesh : public mesh::Mesh, public CommonCLICallbacks {
  FILESYSTEM* _fs;
  uint32_t last_millis;
  uint64_t uptime_millis;
  unsigned long next_local_advert, next_flood_advert;
  bool _logging;
  NodePrefs _prefs;
  offband::FloodEchoTracker flood_echo;   // #2249
  uint32_t next_flood_status_ms;          // #2251: next [flood] MeshLog line
  ClientACL  acl;
  CommonCLI _cli;
  uint8_t reply_data[MAX_PACKET_PAYLOAD];
  uint8_t reply_path[MAX_PATH_SIZE];
  uint8_t reply_path_len;
  TransportKeyStore key_store;
  RegionMap region_map, temp_map;
  RegionEntry* load_stack[8];
  RegionEntry* recv_pkt_region;
  TransportKey default_scope;
  RateLimiter discover_limiter, anon_limiter;
  uint32_t pending_discover_tag;
  unsigned long pending_discover_until;
  bool region_load_active;
  unsigned long dirty_contacts_expiry;
#if MAX_NEIGHBOURS
  NeighbourInfo neighbours[MAX_NEIGHBOURS];
#endif
#if defined(OFFBAND_NEIGHBORS_REPORT)
  offband::NeighborsSchedule _nbr_schedule;   // #1907
  // #1909: the regions request in flight, to decrypt its reply with (#1910). The secret
  // is worked out once per request; the peer is not in the ACL and never becomes one.
  uint8_t _regions_peer_key[PUB_KEY_SIZE];
  uint8_t _regions_peer_secret[PUB_KEY_SIZE];
  bool _regions_peer_set;
  // #1910: the walk over the neighbor table, allocated on its first start (#1911).
  typedef offband::ScopeQueryRun<MAX_NEIGHBOURS> ScopeRun;
  ScopeRun* _scope_run;
#endif
  CayenneLPP telemetry;
  unsigned long set_radio_at, revert_radio_at;
  float pending_freq;
  float pending_bw;
  uint8_t pending_sf;
  uint8_t pending_cr;
#if defined(OFFBAND_NEIGHBORS_REPORT)
  int  matching_peer_indexes[MAX_CLIENTS + 1];   // #1910: the ACL, plus the regions peer
#else
  int  matching_peer_indexes[MAX_CLIENTS];
#endif
#if defined(WITH_RS232_BRIDGE)
  RS232Bridge bridge;
#elif defined(WITH_ESPNOW_BRIDGE)
  ESPNowBridge bridge;
#endif

  void putNeighbour(const mesh::Identity& id, uint32_t timestamp, float snr);
  uint8_t handleLoginReq(const mesh::Identity& sender, const uint8_t* secret, uint32_t sender_timestamp, const uint8_t* data, bool is_flood);
  uint8_t handleAnonRegionsReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data);
  uint8_t handleAnonOwnerReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data);
  uint8_t handleAnonClockReq(const mesh::Identity& sender, uint32_t sender_timestamp, const uint8_t* data);
  int handleRequest(ClientInfo* sender, uint32_t sender_timestamp, uint8_t* payload, size_t payload_len);
  mesh::Packet* createSelfAdvert();

  File openAppend(const char* fname);
  bool isLooped(const mesh::Packet* packet, const uint8_t max_counters[]);
#if defined(OFFBAND_NEIGHBORS_REPORT)
  void neighborsCycleTick();       // #1907: one step of the /neighbors cycle per loop()
  bool publishNeighborsReport();   // #1907: true when a broker took it
  // #1909: ask one neighbor, zero-hop, for its flood regions. tag is set only when the
  // request went out; false when no packet could be built.
  bool sendRegionsReq(const uint8_t* pub_key, uint32_t* tag);
  // #1910: what the walk makes of a response from from_key (its first 4 bytes are the
  // tag); None while no walk exists. onRegionsReply() takes one that is the walk's.
  offband::ScopeReply classifyRegionsReply(const uint8_t* from_key, const uint8_t* data, size_t len) const;
  void onRegionsReply(offband::ScopeReply reply, const uint8_t* data, size_t len);
  // #1911: the walk. startScopeQuery() snapshots the neighbor table (false when the
  // walk has no storage); scopeQueryTick() sends at most one request per loop() pass and
  // never waits; releaseScopePeer() forgets the in-flight peer once its request closes.
  bool startScopeQuery();
  void scopeQueryTick();
  void releaseScopePeer();
#endif

protected:
  float getAirtimeBudgetFactor() const override {
    return _prefs.airtime_factor;
  }

  bool allowPacketForward(const mesh::Packet* packet) override;
  const char* getLogDateTime() override;
  void logRxRaw(float snr, float rssi, const uint8_t raw[], int len) override;

  void logRx(mesh::Packet* pkt, int len, float score) override;
  void logTx(mesh::Packet* pkt, int len) override;
  void logTxFail(mesh::Packet* pkt, int len) override;
  int calcRxDelay(float score, uint32_t air_time) const override;

  uint32_t getRetransmitDelay(const mesh::Packet* packet) override;
  uint32_t getDirectRetransmitDelay(const mesh::Packet* packet) override;

  // #2246 flood delivery: idle wait (#2250) and echo-confirmed retry (#2249).
  uint32_t getFloodQuietMs(uint32_t rx_air_time) override;
  void onFloodHeard(const mesh::Packet* packet) override;
  void onPacketSent(const mesh::Packet* packet) override;
  void floodRetryTick();
  void floodStatusTick();
  bool floodQuietEnabled() const;
  bool floodRetryEnabled() const;
  offband::FloodStats floodStats() const;
  bool handleFloodCommand(const char* command, char* reply);

  int getInterferenceThreshold() const override {
    return _prefs.interference_threshold;
  }
  bool getCADEnabled() const override {
    return _prefs.cad_enabled;
  }
  int getAGCResetInterval() const override {
    return ((int)_prefs.agc_reset_interval) * 4000;   // milliseconds
  }
  uint8_t getExtraAckTransmitCount() const override {
    return _prefs.multi_acks;
  }

#if ENV_INCLUDE_GPS == 1
  void applyGpsPrefs() {
    sensors.setSettingValue("gps", _prefs.gps_enabled?"1":"0");
  }
#endif

  mesh::DispatcherAction onRecvPacket(mesh::Packet* pkt) override;

  void onAnonDataRecv(mesh::Packet* packet, const uint8_t* secret, const mesh::Identity& sender, uint8_t* data, size_t len) override;
  int searchPeersByHash(const uint8_t* hash) override;
  void getPeerSharedSecret(uint8_t* dest_secret, int peer_idx) override;
  void onAdvertRecv(mesh::Packet* packet, const mesh::Identity& id, uint32_t timestamp, const uint8_t* app_data, size_t app_data_len);
  void onPeerDataRecv(mesh::Packet* packet, uint8_t type, int sender_idx, const uint8_t* secret, uint8_t* data, size_t len) override;
  bool onPeerPathRecv(mesh::Packet* packet, int sender_idx, const uint8_t* secret, uint8_t* path, uint8_t path_len, uint8_t extra_type, uint8_t* extra, uint8_t extra_len) override;
  void onControlDataRecv(mesh::Packet* packet) override;

  void sendFloodReply(mesh::Packet* packet, unsigned long delay_millis, uint8_t path_hash_size);

public:
  MyMesh(mesh::MainBoard& board, mesh::Radio& radio, mesh::MillisecondClock& ms, mesh::RNG& rng, mesh::RTCClock& rtc, mesh::MeshTables& tables);

  void begin(FILESYSTEM* fs);
  void sendNodeDiscoverReq();
  const char* getFirmwareVer() override { return FIRMWARE_VERSION; }
  const char* getBuildDate() override { return FIRMWARE_BUILD_DATE; }
  const char* getRole() override { return FIRMWARE_ROLE; }
  const char* getNodeName() { return _prefs.node_name; }
  NodePrefs* getNodePrefs() {
    return &_prefs;
  }

  void savePrefs() override {
    _cli.savePrefs(_fs);
  }

  void sendFloodScoped(const TransportKey& scope, mesh::Packet* pkt, uint32_t delay_millis, uint8_t path_hash_size);

  // The flood-allowed region names this repeater answers a regions request with, into
  // dest (FLOOD_SCOPES_MAX bytes). Its /neighbors self report uses the same call at the
  // same size, so the two never differ (#1905).
  static constexpr int FLOOD_SCOPES_MAX = MAX_PACKET_PAYLOAD - 12;
  int exportFloodScopes(char* dest);
#if defined(OFFBAND_NEIGHBORS_REPORT)
  // #1905: the default region's name as the answer lists names; "" when there is none.
  // Reported as default_scope whatever its flood flag; the scope list itself comes only
  // from exportFloodScopes. Points into the region map: valid until the map next
  // changes, so copy it or use it at once.
  const char* getDefaultScopeName();

  // #1907 / #1912: the periodic CoreScope /neighbors report: this repeater's own scopes
  // and the regions each neighbor answered with.
  void configureNeighborsSchedule(bool enabled, uint16_t interval_hours);
  void neighborsScheduleStatus(offband::NeighborsScheduleStatus* out) const;
  int startNeighborsReportNow();    // discover.scopes: neighbors queried, or -1 (no memory)
  void scopeWalkSummary(offband::ScopeWalkSummary* out) const;   // #1911
#endif

  // CommonCLICallbacks
  void applyTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, int timeout_mins) override;
  bool formatFileSystem() override;
  void sendSelfAdvertisement(int delay_millis, bool flood) override;
  void updateAdvertTimer() override;
  void updateFloodAdvertTimer() override;

  void setLoggingOn(bool enable) override { _logging = enable; }

  void eraseLogFile() override {
    _fs->remove(PACKET_LOG_FILE);
  }

  void dumpLogFile() override;
  void setTxPower(int8_t power_dbm) override;
  void formatNeighborsReply(char *reply) override;
  void removeNeighbor(const uint8_t* pubkey, int key_len) override;
  void formatStatsReply(char *reply) override;
  void formatRadioStatsReply(char *reply) override;
  void formatPacketStatsReply(char *reply) override;
  void startRegionsLoad() override;
  bool saveRegions() override;
  void onDefaultRegionChanged(const RegionEntry* r) override;

  mesh::LocalIdentity& getSelfId() override { return self_id; }

  void saveIdentity(const mesh::LocalIdentity& new_id) override;
  void clearStats() override;

  void handleCommand(uint32_t sender_timestamp, char* command, char* reply);
  void loop();

#if MAX_NEIGHBOURS
  // Telemetry accessors. Filled entries are those with heard_timestamp != 0.
  // getNeighbours() copies up to max_out filled entries into out[] and returns
  // how many were copied. getNeighbourCount() returns the total filled count
  // regardless of max_out.
  int getNeighbourCount() const;
  int getNeighbours(NeighbourInfo* out, int max_out) const;
#endif

#if defined(WITH_BRIDGE)
  void setBridgeState(bool enable) override {
    if (enable == bridge.isRunning()) return;
    if (enable)
    {
      bridge.begin();
    }
    else 
    {
      bridge.end();
    }
  }

  void restartBridge() override {
    if (!bridge.isRunning()) return;
    bridge.end();
    bridge.begin();
  }
#endif

  // To check if there is pending work
  bool hasPendingWork() const;

  bool setRxBoostedGain(bool enable) override;

  #if defined(USE_LR2021)
  virtual bool configSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) override;
  #endif

};
