#pragma once

#include "Mesh.h"
#include <helpers/IdentityStore.h>
#include <helpers/StorageState.h>      // #2949: storage that holds data but won't mount
#include <helpers/PathHashDefault.h>   // #1753: the shared default path-hash mode
#include <helpers/SensorManager.h>
#include <helpers/ClientACL.h>
#include <helpers/RegionMap.h>
#include <helpers/ConfigSerializer.h>
#include <helpers/prefs/PrefsLayout.h>   // #627

#if defined(WITH_RS232_BRIDGE) || defined(WITH_ESPNOW_BRIDGE)
#define WITH_BRIDGE
#endif

#define ADVERT_LOC_NONE       0
#define ADVERT_LOC_SHARE      1
#define ADVERT_LOC_PREFS      2

#define LOOP_DETECT_OFF       0
#define LOOP_DETECT_MINIMAL   1
#define LOOP_DETECT_MODERATE  2
#define LOOP_DETECT_STRICT    3

class NodePrefs : public ConfigSerializer {
public:
  // in-memory backing data
  float airtime_factor = 0;
  char node_name[32];
  double node_lat = 0, node_lon = 0;
  char password[16];
  float freq = 0;
  int8_t tx_power_dbm = 0;
  uint8_t disable_fwd = 0;
  uint8_t advert_interval = 0;       // minutes / 2
  uint8_t flood_advert_interval = 0; // hours
  float rx_delay_base = 0;
  float tx_delay_factor = 0;
  char guest_password[16];
  float direct_tx_delay_factor = 0;
  uint32_t guard;
  uint8_t sf = 0;
  uint8_t cr = 0;
  uint8_t allow_read_only = 0;
  uint8_t multi_acks = 0;
  float bw = 0;
  uint8_t flood_max = 0;
  uint8_t flood_max_unscoped = 0;
  uint8_t flood_max_advert = 0;
  uint8_t interference_threshold = 0;
  uint8_t agc_reset_interval = 0; // secs / 4
  // Bridge settings
  uint8_t bridge_enabled = 0; // boolean
  uint16_t bridge_delay = 0;  // milliseconds (default 500 ms)
  uint8_t bridge_pkt_src = 0; // 0 = logTx, 1 = logRx (default logTx)
  uint32_t bridge_baud = 0;   // 9600, 19200, 38400, 57600, 115200 (default 115200)
  uint8_t bridge_channel = 0; // 1-14 (ESP-NOW only)
  char bridge_secret[16]; // for XOR encryption of bridge packets (ESP-NOW only)
  // Power setting
  uint8_t powersaving_enabled = 0; // boolean
  // Gps settings
  uint8_t gps_enabled = 0;
  uint32_t gps_interval = 0; // in seconds
  uint8_t advert_loc_policy = 0;
  uint32_t discovery_mod_timestamp = 0;
  float adc_multiplier = 0;
  char owner_info[120];
  uint8_t rx_boosted_gain = 0; // power settings
  uint8_t radio_fem_rxgain = 0; // LoRa FEM RX gain setting
  // #1753: 2-byte path hashes by default. The reasoning, the accepted hop-ceiling cost
  // and the interop argument are all in helpers/PathHashDefault.h -- shared so this and
  // the companion's NodePrefs cannot drift apart.
  uint8_t path_hash_mode = offband::DEFAULT_PATH_HASH_MODE;   // which path mode to use when sending
  uint8_t loop_detect = 0;
  uint8_t cad_enabled = 0;      // hardware Channel Activity Detection before TX (boolean)
  uint8_t extra_sf[4];

  // ---- Offband-only prefs -------------------------------------------------
  // Appended after upstream's members. These have no upstream counterpart, so
  // they must be carried across every base update -- and they must appear in
  // structure() below or they will not survive the /prefs.json migration.
  // #542: status/traffic LED enable (1 = normal, 0 = suppressed). Default 1 (ON).
  // Only meaningful where MainBoard::canControlLed() is true.
  uint8_t ui_led_enabled = 1;
  // #542 A2: OLED mode. 0 = auto (on, blanks after timeout -- default/today),
  // 1 = always on (no blank), 2 = always off (dark). Only meaningful on builds
  // with a DISPLAY_CLASS.
  uint8_t ui_display_mode = 0;
  // #562: caplog (MeshLog capture) persistence -- common across all CommonCLI
  // roles (repeater / observer / room-server / sensor).
  uint8_t caplog_enabled = 0; // 0 = off (default), 1 = on
  uint8_t caplog_level = 0;   // MLOG_* level; capture lines with level <= this
  // #566: runtime caplog syslog-forward target (empty host = no sink / forward
  // off). Seeded from the WIFI_SYSLOG_HOST/PORT build flags; settable at runtime
  // via `set syslog.host` / `set syslog.port`.
  char     syslog_host[64];
  uint16_t syslog_port = 0;
  // #1060: 1 = `caplog forward on` (until off) is armed and re-arms at boot. A
  // bounded window never persists.
  uint8_t  caplog_fwd = 0;
  // #2251 (Feature #2246): flood delivery on repeaters. 1 = on (default).
  // flood_quiet: idle wait before forwarding a flood packet (#2250).
  // flood_retry: one retry when no downstream echo is heard (#2249).
  uint8_t  flood_quiet = 1;
  uint8_t  flood_retry = 1;
  // #20: WiFi + MQTT telemetry credentials, runtime-settable via `set
  // telemetry.*`, so a released image carries nobody's credentials. Before this
  // the only way to configure the telemetry repeater was to compile them in from
  // the per-host platformio.local.ini, which is why heltec_v4_repeater_telemetry
  // could never be released (#14's community release set).
  //
  // UNCONDITIONAL, and that is the point. The fields were briefly guarded by
  // ENABLE_WIFI_TELEMETRY to save .bss on builds that cannot use them. That is
  // a silent data-loss bug: savePrefs() rewrites /prefs.json from whatever
  // structure() declares and preserves nothing it does not know about
  // (ConfigSerializer::saveSerial), so flashing a plain or _diag repeater onto
  // a provisioned unit and changing ANY setting would erase all six
  // credentials -- on a mast-mounted node that is a site visit.
  //
  // The cost is 262 bytes of struct (33+65+64+2+33+65), plus any alignment
  // padding, on CommonCLI roles (repeater, sensor, room server) -- that figure
  // is the sum of the fields below, not a measured delta. Measured absolutes
  // after the change: heltec_v4_repeater 85,036 B RAM, Heltec_v3_repeater
  // 84,920 B. It is NOT charged to the companion role, which has its own
  // NodePrefs in examples/companion_radio/NodePrefs.h -- so the thin DRAM
  // margin #2557 measured on the Heltec V2 BLE *companion* is not affected by
  // this struct at all.
  //
  // Only the CLI surface is guarded: a build without the telemetry module
  // stores and round-trips these keys but does not offer `set telemetry.*`.
  char     tel_wifi_ssid[33];   // IEEE 802.11 SSID: 32 octets + NUL
  // 65, not 64: WPA2 accepts EITHER an 8..63-character passphrase OR a
  // 64-hex-digit raw PSK, and ESP32's WiFi.begin() takes both. A 64-byte buffer
  // silently made every raw PSK one character too long (owner ruling, #20).
  char     tel_wifi_pass[65];   // WPA2: 63-char passphrase or 64-hex PSK, + NUL
  char     tel_mqtt_host[64];
  uint16_t tel_mqtt_port = 0;   // 0 = unset; the call site applies the default
  char     tel_mqtt_user[33];
  char     tel_mqtt_pass[65];   // 64 + NUL
  // #20: the remote-command channel, formerly the OTA_TRIGGER_SECRET and
  // CMDRELAY_URL build macros -- the last two host secrets that kept
  // heltec_v4_repeater_telemetry out of every release.
  //
  // The secret authenticates INBOUND remote commands (wifi-on, OTA start,
  // reboot, arbitrary CLI) and is also the bearer token on the outbound relay,
  // so an empty value must refuse, never match. Enforced at three layers:
  // kTelCmdSecretMin at the CLI, authSecretUsable() before the comparison, and
  // constantTimeMatch's own exp_len == 0 guard.
  char     tel_cmd_secret[65];  // 64 + NUL
  char     tel_cmd_url[128];    // relay base URL; truncation = wrong endpoint

private:
  class RadioPrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("freq", _parent->freq);
      def("bw", _parent->bw);
      def("sf", _parent->sf);
      def("cr", _parent->cr);
      def("cad", _parent->cad_enabled);
      def("int_thr", _parent->interference_threshold);
      def("rxgain", _parent->rx_boosted_gain);
      // Upstream 1.17.0 ships this mapped to rx_boosted_gain -- a copy/paste bug
      // that leaves radio_fem_rxgain unpersisted and makes `fem_rxgain` clobber
      // `rxgain`. Fixed upstream in PR #3137; applied here so we converge.
      def("fem_rxgain", _parent->radio_fem_rxgain);
      def("tx", _parent->tx_power_dbm);
      def("af", _parent->airtime_factor);
      def("rxdelay", _parent->rx_delay_base);
      def("f_txdelay", _parent->tx_delay_factor);
      def("d_txdelay", _parent->direct_tx_delay_factor);
      def("agc_int", _parent->agc_reset_interval);
      def("hash_mode", _parent->path_hash_mode);
      def("multi_ack", _parent->multi_acks);
    }
  public:
    RadioPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  RadioPrefs radio;

  class BridgePrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("en", _parent->bridge_enabled); // boolean
      def("delay", _parent->bridge_delay);  // milliseconds (default 500 ms)
      def("src", _parent->bridge_pkt_src); // 0 = logTx, 1 = logRx (default logTx)
      def("baud", _parent->bridge_baud);   // 9600, 19200, 38400, 57600, 115200 (default 115200)
      def("ch", _parent->bridge_channel); // 1-14 (ESP-NOW only)
      def("secret", _parent->bridge_secret, sizeof(_parent->bridge_secret)); // for XOR encryption of bridge packets (ESP-NOW only)
    }
  public:
    BridgePrefs(NodePrefs* parent) : _parent(parent) { }
  };
  BridgePrefs bridge;

  class GPSPrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("en", _parent->gps_enabled); // boolean
      def("int", _parent->gps_interval);   // interval in seconds
      def("adv_loc", _parent->advert_loc_policy);
    }
  public:
    GPSPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  GPSPrefs gps;

  class PowerPrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("adc_mult", _parent->adc_multiplier);
      def("pwr_sav_en", _parent->powersaving_enabled);
    }
  public:
    PowerPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  PowerPrefs power;

  class RepeatPrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("disable", _parent->disable_fwd);
      def("f_max", _parent->flood_max);
      def("f_max_uns", _parent->flood_max_unscoped);
      def("f_max_adv", _parent->flood_max_advert);
      def("loop", _parent->loop_detect);
      def("f_quiet", _parent->flood_quiet);   // #2251, Offband-only
      def("f_retry", _parent->flood_retry);   // #2251, Offband-only
    }
  public:
    RepeatPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  RepeatPrefs repeat;

  class RoomPrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("rd_only", _parent->allow_read_only);
    }
  public:
    RoomPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  RoomPrefs room;

  // Offband-only groups. Same shape as upstream's sub-objects above so the
  // nesting convention stays uniform (#197) and future rebases stay cheap.
  class UIPrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("led", _parent->ui_led_enabled);      // #542
      def("disp", _parent->ui_display_mode);    // #542 A2
    }
  public:
    UIPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  UIPrefs ui;

  class LogPrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("caplog_en", _parent->caplog_enabled);   // #562
      def("caplog_lvl", _parent->caplog_level);    // #562
      def("sys_host", _parent->syslog_host, sizeof(_parent->syslog_host));  // #566
      def("sys_port", _parent->syslog_port);       // #566
      def("caplog_fwd", _parent->caplog_fwd);      // #1060
    }
  public:
    LogPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  LogPrefs log;

  // #20: the `telemetry` group in /prefs.json. Declared on EVERY CommonCLI
  // build, including ones with no telemetry module, so that a non-telemetry
  // image loads these keys and writes them back untouched instead of dropping
  // them the next time any setting is saved.
  class TelemetryPrefs : public ConfigSerializer {
    NodePrefs* _parent;
  protected:
    void structure() override {
      def("wifi_ssid", _parent->tel_wifi_ssid, sizeof(_parent->tel_wifi_ssid));
      def("wifi_pass", _parent->tel_wifi_pass, sizeof(_parent->tel_wifi_pass));
      def("mqtt_host", _parent->tel_mqtt_host, sizeof(_parent->tel_mqtt_host));
      def("mqtt_port", _parent->tel_mqtt_port);
      def("mqtt_user", _parent->tel_mqtt_user, sizeof(_parent->tel_mqtt_user));
      def("mqtt_pass", _parent->tel_mqtt_pass, sizeof(_parent->tel_mqtt_pass));
      def("cmd_secret", _parent->tel_cmd_secret, sizeof(_parent->tel_cmd_secret));
      def("cmd_url", _parent->tel_cmd_url, sizeof(_parent->tel_cmd_url));
    }
  public:
    TelemetryPrefs(NodePrefs* parent) : _parent(parent) { }
  };
  TelemetryPrefs telemetry;

protected:
  void structure() override {
    def("name", node_name, sizeof(node_name));
    def("pass", password, sizeof(password));
    def("guest", guest_password, sizeof(guest_password));
    def("owner", owner_info, sizeof(owner_info));
    def("adv_int", advert_interval);
    def("f_adv_int", flood_advert_interval);
    def("lat", node_lat);
    def("lon", node_lon);
    def("radio", radio);
    def("bridge", bridge);
    def("gps", gps);
    def("repeat", repeat);
    def("room", room);
    def("power", power);
    def("ui", ui);      // Offband #542
    def("log", log);    // Offband #562/#566
    def("telemetry", telemetry);   // Offband #20
  }

public:
  NodePrefs() : ConfigSerializer(), radio(this), bridge(this), gps(this), power(this), repeat(this), room(this), ui(this), log(this), telemetry(this) {  // order MUST match declaration order (-Wreorder)
    node_name[0] = 0;
    password[0] = 0;
    guest_password[0] = 0;
    bridge_secret[0] = 0;
    owner_info[0] = 0;
    syslog_host[0] = 0;
    // #20: empty is the only safe default -- an unprovisioned telemetry node
    // must not join a network or reach a broker, so publishing stays off until
    // the operator sets these. The call site treats an empty SSID as "off".
    tel_wifi_ssid[0] = 0;
    tel_wifi_pass[0] = 0;
    tel_mqtt_host[0] = 0;
    tel_mqtt_user[0] = 0;
    tel_mqtt_pass[0] = 0;
    tel_cmd_secret[0] = 0;   // empty = every remote command refused
    tel_cmd_url[0] = 0;
  }
};

// #542 A2: values for NodePrefs::ui_display_mode.
#define DISPLAY_MODE_AUTO        0
#define DISPLAY_MODE_ALWAYS_ON   1
#define DISPLAY_MODE_ALWAYS_OFF  2

class CommonCLICallbacks {
public:
  virtual void savePrefs() = 0;
  virtual const char* getFirmwareVer() = 0;
  virtual const char* getBuildDate() = 0;
  virtual const char* getRole() = 0;
  virtual bool formatFileSystem() = 0;
  virtual void sendSelfAdvertisement(int delay_millis, bool flood) = 0;
  virtual void updateAdvertTimer() = 0;
  virtual void updateFloodAdvertTimer() = 0;
  virtual void setLoggingOn(bool enable) = 0;
  virtual void eraseLogFile() = 0;
  virtual void dumpLogFile() = 0;
  virtual void setTxPower(int8_t power_dbm) = 0;
  virtual void formatNeighborsReply(char *reply) = 0;
  virtual void removeNeighbor(const uint8_t* pubkey, int key_len) {
    // no op by default
  };
  virtual void formatStatsReply(char *reply) = 0;
  virtual void formatRadioStatsReply(char *reply) = 0;
  virtual void formatPacketStatsReply(char *reply) = 0;
  virtual mesh::LocalIdentity& getSelfId() = 0;
  virtual void saveIdentity(const mesh::LocalIdentity& new_id) = 0;
  virtual void clearStats() = 0;
  virtual void applyTempRadioParams(float freq, float bw, uint8_t sf, uint8_t cr, int timeout_mins) = 0;

  virtual void startRegionsLoad() {
    // no op by default
  }
  virtual bool saveRegions() {
    return false;
  }
  virtual void onDefaultRegionChanged(const RegionEntry* r) {
    // no op by default
  }

  virtual void setBridgeState(bool enable) {
    // no op by default
  };

  virtual void restartBridge() {
    // no op by default
  };

  virtual bool setRxBoostedGain(bool enable) {
    return false; // CommonCLI reports unsupported if not overridden by wrapper
  };

  #if defined(USE_LR2021)
  virtual bool configSideDetectors(const uint8_t sideDetSFs[], uint8_t num, float bw) {
    return false; // Override in wrapper
  } 
  #endif
};

class CommonCLI {
  mesh::RTCClock* _rtc;
  NodePrefs* _prefs;
  CommonCLICallbacks* _callbacks;
  mesh::MainBoard* _board;
  SensorManager* _sensors;
  RegionMap* _region_map;
  ClientACL* _acl;
  char tmp[PRV_KEY_SIZE*2 + 4];
  bool _save_failed = false;   // #2948: settings didn't save during this command

  mesh::RTCClock* getRTCClock() { return _rtc; }
  void savePrefs();
  bool writePrefs(FILESYSTEM* fs);
  void runCommand(uint32_t sender_timestamp, char* command, char* reply);
  void loadPrefsInt(FILESYSTEM* _fs, const char* filename);
  // #627: stock-MeshCore variant of the legacy reader (differs only at 290-294),
  // and the evidence gatherer that decides which of the two to use.
  void loadPrefsUpstreamInt(FILESYSTEM* _fs, const char* filename);
  offband::PrefsLayoutEvidence gatherLegacyEvidence(FILESYSTEM* _fs, const char* filename);

  void handleRegionCmd(char* command, char* reply);
  void handleGetCmd(uint32_t sender_timestamp, char* command, char* reply);
  void handleSetCmd(uint32_t sender_timestamp, char* command, char* reply);

public:
  CommonCLI(mesh::MainBoard& board, mesh::RTCClock& rtc, SensorManager& sensors, RegionMap& region_map, ClientACL& acl, NodePrefs* prefs, CommonCLICallbacks* callbacks)
      : _board(&board), _rtc(&rtc), _sensors(&sensors), _region_map(&region_map), _acl(&acl), _prefs(prefs), _callbacks(callbacks) { }

  void loadPrefs(FILESYSTEM* _fs);
  bool savePrefs(FILESYSTEM* _fs);
  void handleCommand(uint32_t sender_timestamp, char* command, char* reply);
  uint8_t buildAdvertData(uint8_t node_type, uint8_t* app_data);
};
