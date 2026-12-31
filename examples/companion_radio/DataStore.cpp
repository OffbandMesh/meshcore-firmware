#include <Arduino.h>
#include "DataStore.h"
#include <helpers/prefs/PrefsLayout.h>   // #627
#include <helpers/ClockSanity.h>
#include <helpers/SaveCheck.h>           // #2948: did a save reach flash?
#include <helpers/StorageState.h>        // #2949
#include <MeshLog.h>                     // #631 diagnostics: OFFBAND_FORCE_CAPLOG
#include <helpers/ui/TuneSlots.h>        // #1523: the tune in the channel record's spare field
#include <helpers/ChannelNotify.h>       // #606: the notify mode beside it, and the one writer
#include <helpers/ChannelRecord.h>       // #2026: is a stored record a channel, or erased flash?
#include <helpers/diagnostics/ResetTrace.h>   // #2263: a reset during a flash write names the file

#if defined(EXTRAFS) || defined(QSPIFLASH)
  #define MAX_BLOBRECS 100
#else
  #define MAX_BLOBRECS 20
#endif

DataStore::DataStore(FILESYSTEM& fs, mesh::RTCClock& clock) : _fs(&fs), _fsExtra(nullptr), _clock(&clock),
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
    identity_store(fs, "")
#elif defined(RP2040_PLATFORM)
    identity_store(fs, "/identity")
#else
    identity_store(fs, "/identity")
#endif
{
}

#if defined(EXTRAFS) || defined(QSPIFLASH)
DataStore::DataStore(FILESYSTEM& fs, FILESYSTEM& fsExtra, mesh::RTCClock& clock) : _fs(&fs), _fsExtra(&fsExtra), _clock(&clock),
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
    identity_store(fs, "")
#elif defined(RP2040_PLATFORM)
    identity_store(fs, "/identity")
#else
    identity_store(fs, "/identity")
#endif
{
}
#endif

static File openWrite(FILESYSTEM* fs, const char* filename) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  fs->remove(filename);
  return fs->open(filename, FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  return fs->open(filename, "w");
#else
  return fs->open(filename, "w", true);
#endif
}

#ifdef OFFBAND_GUI
// #1458: the chunked contacts save writes here, then renames it over /contacts3.
static const char* const kContactsTmp = "/contacts3.tmp";
#endif

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  static uint32_t _ContactsChannelsTotalBlocks = 0;
#endif

void DataStore::begin() {
#if defined(RP2040_PLATFORM)
  identity_store.begin();
#endif

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  _ContactsChannelsTotalBlocks = _getContactsChannelsFS()->_getFS()->cfg->block_count;
  checkAdvBlobFile();
  #if defined(EXTRAFS) || defined(QSPIFLASH)
  migrateToSecondaryFS();
  #endif
#else
  // init 'blob store' support
  _fs->mkdir("/bl");
#endif
}

#if defined(ESP32)
  #include <SPIFFS.h>
  #include <nvs_flash.h>
#elif defined(RP2040_PLATFORM)
  #include <LittleFS.h>
#elif defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  #if defined(QSPIFLASH)
    #include <CustomLFS_QSPIFlash.h>
  #elif defined(EXTRAFS)
    #include <CustomLFS.h>
  #else 
    #include <InternalFileSystem.h>
  #endif
#endif

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
int _countLfsBlock(void *p, lfs_block_t block){
      if (block > _ContactsChannelsTotalBlocks) {
        MESH_DEBUG_PRINTLN("ERROR: Block %d exceeds filesystem bounds - CORRUPTION DETECTED!", block);
        return LFS_ERR_CORRUPT;  // return error to abort lfs_traverse() gracefully
    }
  lfs_size_t *size = (lfs_size_t*) p;
  *size += 1;
    return 0;
}

lfs_ssize_t _getLfsUsedBlockCount(FILESYSTEM* fs) {
  lfs_size_t size = 0;
  int err = lfs_traverse(fs->_getFS(), _countLfsBlock, &size);
  if (err) {
    MESH_DEBUG_PRINTLN("ERROR: lfs_traverse() error: %d", err);
    return 0;
  }
  return size;
}
#endif

uint32_t DataStore::getStorageUsedKb() const {
#if defined(ESP32)
  return SPIFFS.usedBytes() / 1024;
#elif defined(RP2040_PLATFORM)
  FSInfo info;
  info.usedBytes = 0;
  _fs->info(info);
  return info.usedBytes / 1024;
#elif defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  const lfs_config* config = _getContactsChannelsFS()->_getFS()->cfg;
  int usedBlockCount = _getLfsUsedBlockCount(_getContactsChannelsFS());
  int usedBytes = config->block_size * usedBlockCount;
  return usedBytes / 1024;
#else
  return 0;
#endif
}

uint32_t DataStore::getStorageTotalKb() const {
#if defined(ESP32)
  return SPIFFS.totalBytes() / 1024;
#elif defined(RP2040_PLATFORM)
  FSInfo info;
  info.totalBytes = 0;
  _fs->info(info);
  return info.totalBytes / 1024;
#elif defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  const lfs_config* config = _getContactsChannelsFS()->_getFS()->cfg;
  int totalBytes = config->block_size * config->block_count;
  return totalBytes / 1024;
#else
  return 0;
#endif
}

File DataStore::openRead(const char* filename) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  return _fs->open(filename, FILE_O_READ);
#elif defined(RP2040_PLATFORM)
  return _fs->open(filename, "r");
#else
  return _fs->open(filename, "r", false);
#endif
}

File DataStore::openRead(FILESYSTEM* fs, const char* filename) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  return fs->open(filename, FILE_O_READ);
#elif defined(RP2040_PLATFORM)
  return fs->open(filename, "r");
#else
  return fs->open(filename, "r", false);
#endif
}

// #241: truncating write-open on the primary FS, via the file-local openWrite()
// helper so the per-platform flags live in exactly one place. Named openWriteFile
// (not openWrite) so it does not hide the file-local static openWrite() that the
// existing savePrefs/saveContacts/saveChannels methods call.
File DataStore::openWriteFile(const char* filename) {
  return openWrite(_fs, filename);
}

// #1474: the same, on a named filesystem. openRead and removeFile both already have this
// overload; openWriteFile was the only one of the three without it, so a caller holding a
// FILESYSTEM* from getSecondaryFS() had no way to write through the store and would have
// had to duplicate openWrite()'s per-platform dance.
File DataStore::openWriteFile(FILESYSTEM* fs, const char* filename) {
  return openWrite(fs, filename);
}

bool DataStore::removeFile(const char* filename) {
  return _fs->remove(filename);
}

bool DataStore::removeFile(FILESYSTEM* fs, const char* filename) {
  return fs->remove(filename);
}

bool DataStore::formatFileSystem() {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  offband::allowStorageErase();   // #2949
  if (_fsExtra == nullptr) {
    return _fs->format();
  } else {
    return _fs->format() && _fsExtra->format();
  }
#elif defined(RP2040_PLATFORM)
  return LittleFS.format();
#elif defined(ESP32)
  bool fs_success = ((fs::SPIFFSFS *)_fs)->format();
  esp_err_t nvs_err = nvs_flash_erase(); // no need to reinit, will be done by reboot
  return fs_success && (nvs_err == ESP_OK);
#else
  #error "need to implement format()"
#endif
}

bool DataStore::loadMainIdentity(mesh::LocalIdentity &identity) {
  return identity_store.load("_main", identity);
}

bool DataStore::saveMainIdentity(const mesh::LocalIdentity &identity) {
  offband::ResetTraceScope rt(offband::Activity::FlashWrite, offband::kRtFileOther);   // #2263
  return identity_store.save("_main", identity);
}

void DataStore::loadPrefs(NodePrefs& prefs) {
#ifdef OFFBAND_FORCE_CAPLOG
  // DIAGNOSTIC BUILD ONLY -- never shipped. The companion does NOT call
  // CommonCLI::loadPrefs, so the force in that function never runs on this
  // role; the migration below logged into a disabled sink and a real
  // MIGRATION REFUSED went unrecorded on the owner's paired device (#631).
  meshLogSetLevel(MLOG_DEBUG);
  meshLogSetEnabled(true);
#endif
  if (_fs->exists("/prefs.json")) {
    File file = openRead(_fs, "/prefs.json");
    if (file) {
      prefs.loadSerial(file);   // new Serial prefs
      file.close();
      _prefs_load_raw = PrefsFromFile;
    }
  } else {
    // #627: same discipline as CommonCLI -- decide which writer produced the
    // legacy record before reading it. Path B is append-only (Offband appends
    // after upstream's end at 140), so a wrong read drops our appended fields
    // rather than mis-assigning them -- still a wrong read, and it still fails
    // closed rather than guessing.
    const char* legacy = _fs->exists("/new_prefs") ? "/new_prefs"
                       : (_fs->exists("/node_prefs") ? "/node_prefs" : NULL);
    if (legacy) {
      offband::PrefsLayoutEvidence ev;
      {
        File f = openRead(_fs, legacy);
        if (f) { ev.length = (size_t)f.size(); f.close(); }
        else {
          // #631: exists() said yes but the open failed. ev.length stays 0,
          // which matches no table entry, so the migration is REFUSED for a
          // reason that has nothing to do with the record's layout. Silence
          // here is indistinguishable from "unrecognised format".
          MESH_DEBUG_PRINTLN("[prefs] ERROR: %s exists but openRead FAILED "
                             "-- length unknown, migration will refuse.", legacy);
        }
      }
      offband::PrefsIdentity id = offband::identifyLegacyPrefs(ev);
      MESH_DEBUG_PRINTLN("[prefs] legacy %s len=%u -> layout=%s (%s)",
                         legacy, (unsigned)ev.length,
                         offband::toString(id.layout), offband::toString(id.reason));
      // #668-review: the FAMILY must match, not just the layout. A Path A record
      // left at /node_prefs -- the documented role-swap case, a node that ran as a
      // repeater and was re-flashed as a companion -- identifies as
      // family=Common layout=Offband. A layout-only check passed that and read a
      // 294-byte CommonCLI record with the COMPANION offset table. The existing
      // regression test guards detectCompanionPrefsLayout(), which is NOT the
      // function this caller uses, so it never caught it.
      if (id.family == offband::PrefsFamily::Companion &&
          id.layout != offband::PrefsLayout::Unknown) {
        // Both layouts are byte-identical up to upstream's end and Offband only
        // appends, so one reader serves both: on an upstream-written record it
        // short-reads to EOF and the appended fields keep their defaults.
        loadPrefsInt(legacy, prefs);
        _prefs_load_raw = PrefsMigrated;
        if (!savePrefs(prefs)) {
          MESH_DEBUG_PRINTLN("[prefs] ERROR: migrated %s but FAILED to write "
                             "/prefs.json -- will be retried next boot.", legacy);
        }
        // legacy file deliberately retained -- recovery path
      } else {
        MESH_DEBUG_PRINTLN("[prefs] ERROR: cannot determine legacy layout of %s "
                           "(len=%u) -- MIGRATION REFUSED, booting on defaults.",
                           legacy, (unsigned)ev.length);
      }
    }
  }
}

void DataStore::loadPrefsInt(const char *filename, NodePrefs& _prefs) {
  File file = openRead(_fs, filename);
  if (file) {
    uint8_t pad[8];

    file.read((uint8_t *)&_prefs.airtime_factor, sizeof(float));                           // 0
    file.read((uint8_t *)_prefs.node_name, sizeof(_prefs.node_name));                      // 4
    file.read(pad, 4);                                                                     // 36
    file.read((uint8_t *)&_prefs.node_lat, sizeof(_prefs.node_lat));                       // 40
    file.read((uint8_t *)&_prefs.node_lon, sizeof(_prefs.node_lon));                       // 48
    file.read((uint8_t *)&_prefs.freq, sizeof(_prefs.freq));                               // 56
    file.read((uint8_t *)&_prefs.sf, sizeof(_prefs.sf));                                   // 60
    file.read((uint8_t *)&_prefs.cr, sizeof(_prefs.cr));                                   // 61
    file.read((uint8_t *)&_prefs._client_repeat, sizeof(_prefs._client_repeat));             // 62
    file.read((uint8_t *)&_prefs.manual_add_contacts, sizeof(_prefs.manual_add_contacts)); // 63
    file.read((uint8_t *)&_prefs.bw, sizeof(_prefs.bw));                                   // 64
    file.read((uint8_t *)&_prefs.tx_power_dbm, sizeof(_prefs.tx_power_dbm));               // 68
    file.read((uint8_t *)&_prefs.telemetry_mode_base, sizeof(_prefs.telemetry_mode_base)); // 69
    file.read((uint8_t *)&_prefs.telemetry_mode_loc, sizeof(_prefs.telemetry_mode_loc));   // 70
    file.read((uint8_t *)&_prefs.telemetry_mode_env, sizeof(_prefs.telemetry_mode_env));   // 71
    file.read((uint8_t *)&_prefs.rx_delay_base, sizeof(_prefs.rx_delay_base));             // 72
    file.read((uint8_t *)&_prefs.advert_loc_policy, sizeof(_prefs.advert_loc_policy));     // 76
    file.read((uint8_t *)&_prefs.multi_acks, sizeof(_prefs.multi_acks));                   // 77
    file.read((uint8_t *)&_prefs.path_hash_mode, sizeof(_prefs.path_hash_mode));           // 78
    file.read(pad, 1);                                                                     // 79
    file.read((uint8_t *)&_prefs.ble_pin, sizeof(_prefs.ble_pin));                         // 80
    file.read((uint8_t *)&_prefs.buzzer_quiet, sizeof(_prefs.buzzer_quiet));               // 84
    file.read((uint8_t *)&_prefs.gps_enabled, sizeof(_prefs.gps_enabled));                 // 85  // gps-writer: legacy file load at boot
    file.read((uint8_t *)&_prefs.gps_interval, sizeof(_prefs.gps_interval));               // 86
    file.read((uint8_t *)&_prefs.autoadd_config, sizeof(_prefs.autoadd_config));           // 90
    file.read((uint8_t *)&_prefs.autoadd_max_hops, sizeof(_prefs.autoadd_max_hops));       // 91
    file.read((uint8_t *)&_prefs.rx_boosted_gain, sizeof(_prefs.rx_boosted_gain));         // 92
    file.read((uint8_t *)_prefs.default_scope_name, sizeof(_prefs.default_scope_name));    // 93
    file.read((uint8_t *)_prefs.default_scope_key, sizeof(_prefs.default_scope_key));     // 124
    // #298: APPEND-ONLY, must stay last. Prefs files written before this field ended at
    // 140, so on those this read short-reads to EOF and leaves the caller-set default
    // (LNA ON) intact. A uint8 append is all-or-nothing, so there is no partial-read
    // hazard. Never insert a new field mid-sequence.
    file.read((uint8_t *)&_prefs.radio_fem_rxgain, sizeof(_prefs.radio_fem_rxgain));      // 140
    // #428: caplog persistence, APPEND-ONLY after radio_fem_rxgain. Files written before
    // #435 end at 141, so these short-read to EOF and leave the caller-set defaults
    // (caplog OFF, DEBUG). Each is a uint8 all-or-nothing read. Keep these LAST; any new
    // field goes after caplog_level. (Offset map: ...140 fem, 141 enabled, 142 level.)
    file.read((uint8_t *)&_prefs.caplog_enabled, sizeof(_prefs.caplog_enabled));          // 141
    file.read((uint8_t *)&_prefs.caplog_level, sizeof(_prefs.caplog_level));              // 142
    // #510: notification scope, APPEND-ONLY after caplog_level. Files written before
    // #510 end at 143, so this short-reads to EOF and leaves the caller-set default
    // (NOTIFY_SCOPE_ALL = today's behaviour) intact -- an existing device is never
    // silently muted by upgrading. uint8 is all-or-nothing, so no partial-read hazard.
    // Keep this LAST; any new field goes after it.
    file.read((uint8_t *)&_prefs.notify_scope, sizeof(_prefs.notify_scope));             // 143
    // #509: button-action matrix, APPEND-ONLY after notify_scope (offsets 144..147).
    // Short-reads to EOF on pre-#509 files, leaving the caller-set defaults.
    file.read((uint8_t *)_prefs.button_actions, sizeof(_prefs.button_actions));           // 144
    // #542 B1: indicator prefs, APPEND-ONLY after button_actions. Short-read to EOF on
    // older files leaves the caller-set defaults (led on / display auto).
    file.read((uint8_t *)&_prefs.ui_led_enabled, sizeof(_prefs.ui_led_enabled));          // 148
    file.read((uint8_t *)&_prefs.ui_display_mode, sizeof(_prefs.ui_display_mode));         // 149

    // migrate old fields
    _prefs.setRepeatEn(_prefs._client_repeat != 0);

    file.close();
  }
}

bool DataStore::savePrefs(NodePrefs& _prefs) {
  offband::ResetTraceScope rt(offband::Activity::FlashWrite, offband::kRtFilePrefs);   // #2263
  offband::SaveCheck check;   // #2948
  File file = openWrite(_fs, "/prefs.json");
  if (file) {
    bool success = _prefs.saveSerial(file);
    file.close();
    return success && check.reachedFlash();
  }
  return false;
}

void DataStore::loadContacts(DataStoreHost* host) {
#ifdef OFFBAND_GUI
  // #1458: a chunked save cut off between removing the old file and renaming
  // the new one leaves only the complete temp file.
  {
    FILESYSTEM* fs = _getContactsChannelsFS();
    if (!fs->exists("/contacts3") && fs->exists(kContactsTmp)) fs->rename(kContactsTmp, "/contacts3");
  }
#endif
File file = openRead(_getContactsChannelsFS(), "/contacts3");
    if (file) {
      bool full = false;
      while (!full) {
        ContactInfo c;
        uint8_t pub_key[32];
        uint8_t unused;

        bool success = (file.read(pub_key, 32) == 32);
        success = success && (file.read((uint8_t *)&c.name, 32) == 32);
        success = success && (file.read(&c.type, 1) == 1);
        success = success && (file.read(&c.flags, 1) == 1);
        success = success && (file.read(&unused, 1) == 1);
        success = success && (file.read((uint8_t *)&c.sync_since, 4) == 4); // was 'reserved'
        success = success && (file.read((uint8_t *)&c.out_path_len, 1) == 1);
        success = success && (file.read((uint8_t *)&c.last_advert_timestamp, 4) == 4);
        success = success && (file.read(c.out_path, 64) == 64);
        success = success && (file.read((uint8_t *)&c.lastmod, 4) == 4);
        success = success && (file.read((uint8_t *)&c.gps_lat, 4) == 4);
        success = success && (file.read((uint8_t *)&c.gps_lon, 4) == 4);

        if (!success) break; // EOF

        // #607: heal lastmod values persisted under a poisoned clock BEFORE
        // they reach bootstrapRTCfromContacts -- otherwise a once-future
        // clock re-poisons the RTC on every boot (the unrecoverable car-node
        // case). Implausible values collapse to the firmware build date.
        c.lastmod = offband::clampLastmod(c.lastmod);

        c.id = mesh::Identity(pub_key);
        if (!host->onContactLoaded(c)) full = true;
      }
      file.close();
    }
}

// One /contacts3 record (152 bytes). False if the write failed.
static bool writeContactRecord(File& file, const ContactInfo& c) {
  uint8_t unused = 0;
  bool success = (file.write(c.id.pub_key, 32) == 32);
  success = success && (file.write((uint8_t *)&c.name, 32) == 32);
  success = success && (file.write(&c.type, 1) == 1);
  success = success && (file.write(&c.flags, 1) == 1);
  success = success && (file.write(&unused, 1) == 1);
  success = success && (file.write((uint8_t *)&c.sync_since, 4) == 4);
  success = success && (file.write((uint8_t *)&c.out_path_len, 1) == 1);
  success = success && (file.write((uint8_t *)&c.last_advert_timestamp, 4) == 4);
  success = success && (file.write(c.out_path, 64) == 64);
  success = success && (file.write((uint8_t *)&c.lastmod, 4) == 4);
  success = success && (file.write((uint8_t *)&c.gps_lat, 4) == 4);
  success = success && (file.write((uint8_t *)&c.gps_lon, 4) == 4);
  return success;
}

void DataStore::saveContacts(DataStoreHost* host, bool (*filter)(const ContactInfo& c)) {
  offband::ResetTraceScope rt(offband::Activity::FlashWrite, offband::kRtFileContacts);   // #2263
  File file = openWrite(_getContactsChannelsFS(), "/contacts3");
  if (file) {
    uint32_t idx = 0;
    ContactInfo c;

    while (host->getContactForSave(idx, c)) {
      if (filter && !filter(c)) {
        idx++;  // advance to next contact
        continue;
      }
      if (!writeContactRecord(file, c)) break; // write failed

      idx++;  // advance to next contact
    }
    file.close();
  }
}

#ifdef OFFBAND_GUI
bool DataStore::beginContactsSave() {
  offband::ResetTraceScope rt(offband::Activity::FlashWrite, offband::kRtFileContacts);   // #2263
  if (_contacts_tmp_open) _contacts_tmp.close();
  _contacts_tmp = openWrite(_getContactsChannelsFS(), kContactsTmp);  // truncates a stale one
  _contacts_tmp_open = (bool)_contacts_tmp;
  offband::resetTraceContactsSave(_contacts_tmp_open);   // #2263: open across loop passes
  return _contacts_tmp_open;
}

bool DataStore::saveContactsSlice(DataStoreHost* host, bool (*filter)(const ContactInfo& c), uint32_t from,
                                  uint32_t to) {
  if (!_contacts_tmp_open) return false;
  offband::ResetTraceScope rt(offband::Activity::FlashWrite, offband::kRtFileContacts);   // #2263
  ContactInfo c;
  for (uint32_t idx = from; idx < to && host->getContactForSave(idx, c); idx++) {
    if (filter && !filter(c)) continue;
    if (!writeContactRecord(_contacts_tmp, c)) return false;
  }
  return true;
}

bool DataStore::finishContactsSave(bool commit) {
  if (!_contacts_tmp_open) return false;
  offband::ResetTraceScope rt(offband::Activity::FlashWrite, offband::kRtFileContacts);   // #2263
  _contacts_tmp.close();
  _contacts_tmp_open = false;
  offband::resetTraceContactsSave(false);
  FILESYSTEM* fs = _getContactsChannelsFS();
  if (!commit) {
    fs->remove(kContactsTmp);
    return false;
  }
  // SPIFFS rename won't replace an existing file, so the old one goes first.
  // A power cut between the two leaves only the complete temp file, which
  // loadContacts() picks up.
  fs->remove("/contacts3");
  return fs->rename(kContactsTmp, "/contacts3");
}
#endif

// #1364: does this node have a stored channel set? Asked by a board that seeds channels
// on a fresh node only. Deliberately opens the same file loadChannels() reads, through
// the same accessor, rather than testing exists(): a file that is present but cannot be
// opened restores nothing, and for this question "nothing restored" is what matters.
bool DataStore::hasChannels() const {
    FILESYSTEM* fs = _getContactsChannelsFS();
    if (fs == NULL) return false;
#if defined(RP2040_PLATFORM)
    File file = fs->open("/channels2", "r");
#else
    File file = fs->open("/channels2");
#endif
    if (!file) return false;
    // "Has channels" has to mean "loadChannels() would restore at least one", not merely
    // "a file is there". A runt shorter than one record restores nothing -- the loader's
    // first read falls short and it breaks out -- so a non-empty check would answer yes
    // while the node came up with no channels and, for a board that seeds on a fresh
    // node, nothing to recover it (adversarial review, #1364). One record is the loader's
    // own three reads: 4 unused + 32 name + 32 secret.
    const size_t kChannelRecord = 4 + 32 + 32;
    const bool any = file.size() >= kChannelRecord;
    file.close();
    return any;
}

void DataStore::loadChannels(DataStoreHost* host) {
    File file = openRead(_getContactsChannelsFS(), "/channels2");
    // #2026: say what the channel store actually held. Until this existed there was no
    // way to tell "the file is gone", "the file is short" and "the file is full of 0xFF"
    // apart from the outside -- all three present identically as a radio with no
    // channels, and a session chasing lost channels had to guess between them.
    if (!file) {
      mesh_log_line(MLOG_BOOT, "[chan] load: /channels2 ABSENT -- no channels restored\n");
      return;
    }
    {
      const size_t sz = file.size();
      mesh_log_line(MLOG_BOOT, "[chan] load: /channels2 size=%u (%u whole records, %u trailing)\n",
                    (unsigned)sz, (unsigned)(sz / 68), (unsigned)(sz % 68));
    }
    if (file) {
      bool full = false;
      uint8_t channel_idx = 0;
      uint8_t erased_records = 0;   // #2026
      while (!full) {
        ChannelDetails ch;
        // #1523/#606: no longer unused -- byte 0 is the channel's tune and byte 1 its
        // notification mode. The other two stay spare, and the read is the same four
        // bytes it always was.
        uint8_t spare[offband::kChannelSpareBytes];

        bool success = (file.read(spare, sizeof(spare)) == sizeof(spare));
        success = success && (file.read((uint8_t *)ch.name, 32) == 32);
        success = success && (file.read((uint8_t *)ch.channel.secret, 32) == 32);

        if (!success) break; // EOF

        // #2026: an ERASED record is not a channel and must not become one.
        //
        // 0xFF is what erased flash reads as. Loading it installed 38 phantom channels on
        // a real device; the slot-0 heal then set `changed`, saveChannels() wrote the
        // whole table back, and the garbage was persisted into the store it came from --
        // permanent, self-sustaining, and re-made on every boot. Skipping the record here
        // is what stops a transient flash fault becoming unrecoverable data loss.
        //
        // The slot is still CONSUMED: records are positional, so skipping without
        // advancing would shift every later channel down a slot -- silently renumbering
        // the user's channels, which is its own kind of corruption.
        if (offband::channelRecordErased((const uint8_t *)ch.name)) {
          erased_records++;
          channel_idx++;
          continue;
        }

        // A file written before these existed has zeros here, which decode to "unset" and
        // leave the channel sounding exactly as it did.
        ch.tune = offband::channelTuneFromSpare(spare);
        ch.notify = offband::channelNotifyFromSpare(spare);

        // #2026: the first record's raw head, which is what distinguishes an erased store
        // from a written one. A name beginning 0xFF is erased flash, not a channel; a
        // name beginning 0x00 is an empty slot that was deliberately written.
        if (channel_idx == 0) {
          mesh_log_line(MLOG_BOOT,
                        "[chan] load: rec0 spare=%02X%02X%02X%02X name0=%02X%02X%02X%02X sec0=%02X%02X%02X%02X\n",
                        spare[0], spare[1], spare[2], spare[3],
                        (uint8_t)ch.name[0], (uint8_t)ch.name[1], (uint8_t)ch.name[2], (uint8_t)ch.name[3],
                        ch.channel.secret[0], ch.channel.secret[1],
                        ch.channel.secret[2], ch.channel.secret[3]);
        }

        if (host->onChannelLoaded(channel_idx, ch)) {
          channel_idx++;
        } else {
          full = true;
        }
      }
      // #2026: erased records are reported, not swallowed. A radio that quietly came up
      // with fewer channels than its owner had is how this went unnoticed; a count here
      // says the store is damaged and by how much.
      if (erased_records > 0) {
        mesh_log_line(MLOG_ERROR,
                      "[chan] load: %u ERASED record(s) skipped -- store damaged, those slots are empty\n",
                      (unsigned)erased_records);
      }
      mesh_log_line(MLOG_BOOT, "[chan] load: %u slot(s) read, %u erased\n",
                    (unsigned)channel_idx, (unsigned)erased_records);
      file.close();
    }
}

void DataStore::saveChannels(DataStoreHost* host) {
  offband::ResetTraceScope rt(offband::Activity::FlashWrite, offband::kRtFileChannels);   // #2263
  File file = openWrite(_getContactsChannelsFS(), "/channels2");
  if (file) {
    uint8_t channel_idx = 0;
    ChannelDetails ch;
    uint8_t spare[offband::kChannelSpareBytes];

    while (host->getChannelForSave(channel_idx, ch)) {
      // #1523/#606: built per record now rather than zeroed once -- byte 0 is this
      // channel's tune, written back byte-for-byte even if this build cannot resolve it,
      // and byte 1 its notification mode. ONE writer for the whole field: the tune's
      // writer zeroes all four bytes first, so a separate second call made before it
      // would be silently erased.
      offband::channelSpareToFile(ch.tune, ch.notify, spare);

      // #2026: NEVER write an erased record back. This is the step that turned a
      // transient flash fault into permanent loss -- the table was loaded full of 0xFF
      // and then saved, writing the damage into the store and recreating it every boot.
      //
      // Written as an EMPTY slot rather than skipped: records are positional and the file
      // has a fixed record per slot, so skipping would renumber every later channel.
      // Zeros say "no channel here", which is true and is recoverable by an import.
      if (!offband::channelRecordSavable((const uint8_t *)ch.name)) {
        memset(spare, 0, sizeof(spare));
        memset(ch.name, 0, 32);
        memset(ch.channel.secret, 0, 32);
      }

      bool success = (file.write(spare, sizeof(spare)) == sizeof(spare));
      success = success && (file.write((uint8_t *)ch.name, 32) == 32);
      success = success && (file.write((uint8_t *)ch.channel.secret, 32) == 32);

      if (!success) break; // write failed
      channel_idx++;
    }
    // #2026: saveChannels TRUNCATES and rewrites the whole store, so how many records it
    // wrote is the difference between a save and a wipe. Logged with the first name byte
    // because a run of records whose names start 0xFF is the store being destroyed, and
    // the only moment that is visible is while it happens.
    mesh_log_line(MLOG_BOOT, "[chan] save: %u record(s) written\n", (unsigned)channel_idx);
    file.close();
  }
}

#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)

#define MAX_ADVERT_PKT_LEN   (2 + 32 + PUB_KEY_SIZE + 4 + SIGNATURE_SIZE + MAX_ADVERT_DATA_SIZE)

struct BlobRec {
  uint32_t timestamp;
  uint8_t  key[7];
  uint8_t  len;
  uint8_t  data[MAX_ADVERT_PKT_LEN];
};

void DataStore::checkAdvBlobFile() {
  if (!_getContactsChannelsFS()->exists("/adv_blobs")) {
    File file = openWrite(_getContactsChannelsFS(), "/adv_blobs");
    if (file) {
      BlobRec zeroes;
      memset(&zeroes, 0, sizeof(zeroes));
      for (int i = 0; i < MAX_BLOBRECS; i++) {     // pre-allocate to fixed size
        file.write((uint8_t *) &zeroes, sizeof(zeroes));
      }
      file.close();
    }
  }
}

void DataStore::migrateToSecondaryFS() {
  // migrate old adv_blobs, contacts3 and channels2 files to secondary FS if they don't already exist
  if (!_fsExtra->exists("/adv_blobs")) {
    if (_fs->exists("/adv_blobs")) {
    File oldAdvBlobs = openRead(_fs, "/adv_blobs");
    File newAdvBlobs = openWrite(_fsExtra, "/adv_blobs");

    if (oldAdvBlobs && newAdvBlobs) {
      BlobRec rec;
      size_t count = 0;

      // Copy 20 BlobRecs from old to new
      while (count < 20 && oldAdvBlobs.read((uint8_t *)&rec, sizeof(rec)) == sizeof(rec)) {
        newAdvBlobs.seek(count * sizeof(BlobRec));
        newAdvBlobs.write((uint8_t *)&rec, sizeof(rec));
        count++;
      }
    }
    if (oldAdvBlobs) oldAdvBlobs.close();
    if (newAdvBlobs) newAdvBlobs.close();
    _fs->remove("/adv_blobs");
    }
  }
  if (!_fsExtra->exists("/contacts3")) {
    if (_fs->exists("/contacts3")) {
      File oldFile = openRead(_fs, "/contacts3");
      File newFile = openWrite(_fsExtra, "/contacts3");

      if (oldFile && newFile) {
        uint8_t buf[64];
        int n;
        while ((n = oldFile.read(buf, sizeof(buf))) > 0) {
          newFile.write(buf, n);
        }
      }
      if (oldFile) oldFile.close();
      if (newFile) newFile.close();
      _fs->remove("/contacts3");
    }
  }
  if (!_fsExtra->exists("/channels2")) {
    if (_fs->exists("/channels2")) {
      File oldFile = openRead(_fs, "/channels2");
      File newFile = openWrite(_fsExtra, "/channels2");

      if (oldFile && newFile) {
        uint8_t buf[64];
        int n;
        while ((n = oldFile.read(buf, sizeof(buf))) > 0) {
          newFile.write(buf, n);
        }
      }
      if (oldFile) oldFile.close();
      if (newFile) newFile.close();
      _fs->remove("/channels2");
    }
  }
  // cleanup nodes which have been testing the extra fs, copy _main.id and new_prefs back to primary
  if (_fsExtra->exists("/_main.id")) {
      if (_fs->exists("/_main.id")) {_fs->remove("/_main.id");}
      File oldFile = openRead(_fsExtra, "/_main.id");
      File newFile = openWrite(_fs, "/_main.id");

      if (oldFile && newFile) {
        uint8_t buf[64];
        int n;
        while ((n = oldFile.read(buf, sizeof(buf))) > 0) {
          newFile.write(buf, n);
        }
      }
      if (oldFile) oldFile.close();
      if (newFile) newFile.close();
      _fsExtra->remove("/_main.id");
  }
  if (_fsExtra->exists("/new_prefs")) {
    if (_fs->exists("/new_prefs")) {_fs->remove("/new_prefs");}
      File oldFile = openRead(_fsExtra, "/new_prefs");
      File newFile = openWrite(_fs, "/new_prefs");

      if (oldFile && newFile) {
        uint8_t buf[64];
        int n;
        while ((n = oldFile.read(buf, sizeof(buf))) > 0) {
          newFile.write(buf, n);
        }
      }
      if (oldFile) oldFile.close();
      if (newFile) newFile.close();
      _fsExtra->remove("/new_prefs");
  }
  // remove files from where they should not be anymore
  if (_fs->exists("/adv_blobs")) {
    _fs->remove("/adv_blobs");
  }
  if (_fs->exists("/contacts3")) {
    _fs->remove("/contacts3");
  }
  if (_fs->exists("/channels2")) {
    _fs->remove("/channels2");
  }
  if (_fsExtra->exists("/_main.id")) {
    _fsExtra->remove("/_main.id");
  }
  if (_fsExtra->exists("/new_prefs")) {
    _fsExtra->remove("/new_prefs");
  }
}

uint8_t DataStore::getBlobByKey(const uint8_t key[], int key_len, uint8_t dest_buf[]) {
  File file = openRead(_getContactsChannelsFS(), "/adv_blobs");
  uint8_t len = 0;  // 0 = not found
  if (file) {
    BlobRec tmp;
    while (file.read((uint8_t *) &tmp, sizeof(tmp)) == sizeof(tmp)) {
      if (memcmp(key, tmp.key, sizeof(tmp.key)) == 0) {  // only match by 7 byte prefix
        len = tmp.len;
        memcpy(dest_buf, tmp.data, len);
        break;
      }
    }
    file.close();
  }
  return len;
}

bool DataStore::putBlobByKey(const uint8_t key[], int key_len, const uint8_t src_buf[], uint8_t len) {
  if (len < PUB_KEY_SIZE+4+SIGNATURE_SIZE || len > MAX_ADVERT_PKT_LEN) return false;
  checkAdvBlobFile();
  File file = _getContactsChannelsFS()->open("/adv_blobs", FILE_O_WRITE);
  if (file) {
    uint32_t pos = 0, found_pos = 0;
    uint32_t min_timestamp = 0xFFFFFFFF;

    // search for matching key OR evict by oldest timestamp
    BlobRec tmp;
    file.seek(0);
    while (file.read((uint8_t *) &tmp, sizeof(tmp)) == sizeof(tmp)) {
      if (memcmp(key, tmp.key, sizeof(tmp.key)) == 0) {  // only match by 7 byte prefix
        found_pos = pos;
        break;
      }
      if (tmp.timestamp < min_timestamp) {
        min_timestamp = tmp.timestamp;
        found_pos = pos;
      }

      pos += sizeof(tmp);
    }

    memcpy(tmp.key, key, sizeof(tmp.key));  // just record 7 byte prefix of key
    memcpy(tmp.data, src_buf, len);
    tmp.len = len;
    tmp.timestamp = _clock->getCurrentTime();

    file.seek(found_pos);
    file.write((uint8_t *) &tmp, sizeof(tmp));

    file.close();
    return true;
  }
  return false; // error
}
bool DataStore::deleteBlobByKey(const uint8_t key[], int key_len) {
  return true; // this is just a stub on NRF52/STM32 platforms
}
#else
inline void makeBlobPath(const uint8_t key[], int key_len, char* path, size_t path_size) {
  char fname[18];
  if (key_len > 8) key_len = 8; // just use first 8 bytes (prefix)
  mesh::Utils::toHex(fname, key, key_len);
  sprintf(path, "/bl/%s", fname);
}

uint8_t DataStore::getBlobByKey(const uint8_t key[], int key_len, uint8_t dest_buf[]) {
  char path[64];
  makeBlobPath(key, key_len, path, sizeof(path));

  if (_fs->exists(path)) {
    File f = openRead(_fs, path);
    if (f) {
      int len = f.read(dest_buf, 255); // currently MAX 255 byte blob len supported!!
      f.close();
      return len;
    }
  }
  return 0; // not found
}

bool DataStore::putBlobByKey(const uint8_t key[], int key_len, const uint8_t src_buf[], uint8_t len) {
  char path[64];
  makeBlobPath(key, key_len, path, sizeof(path));

  File f = openWrite(_fs, path);
  if (f) {
    int n = f.write(src_buf, len);
    f.close();
    if (n == len) return true; // success!

    _fs->remove(path); // blob was only partially written!
  }
  return false; // error
}

bool DataStore::deleteBlobByKey(const uint8_t key[], int key_len) {
  char path[64];
  makeBlobPath(key, key_len, path, sizeof(path));

  _fs->remove(path);
  
  return true; // return true even if file did not exist
}
#endif
