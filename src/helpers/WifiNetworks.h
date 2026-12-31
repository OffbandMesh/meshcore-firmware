#pragma once
// Choosing a Wi-Fi network on the radio (#2117, Epic W #1891; owner-approved mockups,
// epic-w-network-entry-mockups.html, 2026-12-31): what a scan found, as the list shows it,
// and what a password must look like. Pure, so it is host-tested; helpers/esp32/WifiLink.cpp
// fills it from the driver.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "WifiLifecycle.h"

namespace offband {

constexpr size_t kWifiSsidMax = 32;       // bytes, as the standard has it
constexpr size_t kWifiPasswordMax = 64;   // 63 characters, or a key as 64 hex digits
constexpr size_t kWifiPasswordMin = 8;

enum class WifiLock : uint8_t {
  Open,
  Password,
  Username,      // an enterprise network: it wants a name as well
  Unsupported,   // WEP and others this radio won't join
};

constexpr bool wifiJoinable(WifiLock l) { return l == WifiLock::Open || l == WifiLock::Password; }

struct WifiNetwork {
  char ssid[kWifiSsidMax + 1];
  int8_t rssi;   // dBm
  WifiLock lock;
};

constexpr size_t kWifiNetworksMax = 16;

// Strongest first, one entry per name. Networks past the sixteenth strongest are left out.
struct WifiNetworkList {
  WifiNetwork net[kWifiNetworksMax];
  uint8_t count;

  void clear() { count = 0; }

  // False if it isn't listed: a hidden network sends no name, a name over 32 bytes isn't one,
  // and a full list keeps only stronger ones.
  bool add(const char* ssid, int rssi, WifiLock lock) {
    const size_t len = ssid ? strlen(ssid) : 0;
    if (len == 0 || len > kWifiSsidMax) return false;
    const int8_t db = int8_t(rssi < -127 ? -127 : rssi > 0 ? 0 : rssi);
    // Several access points can send one name. The strongest stands for them all.
    for (uint8_t i = 0; i < count; i++) {
      if (strcmp(net[i].ssid, ssid) != 0) continue;
      if (db <= net[i].rssi) return true;
      remove(i);
      break;
    }
    uint8_t at = count;
    while (at > 0 && net[at - 1].rssi < db) at--;
    if (at >= kWifiNetworksMax) return false;
    if (count == kWifiNetworksMax) count--;
    memmove(&net[at + 1], &net[at], (count - at) * sizeof(WifiNetwork));
    memset(&net[at], 0, sizeof(WifiNetwork));
    memcpy(net[at].ssid, ssid, len);
    net[at].rssi = db;
    net[at].lock = lock;
    count++;
    return true;
  }

  const WifiNetwork* find(const char* ssid) const {
    for (uint8_t i = 0; i < count; i++) {
      if (ssid && strcmp(net[i].ssid, ssid) == 0) return &net[i];
    }
    return nullptr;
  }

private:
  void remove(uint8_t i) {
    memmove(&net[i], &net[i + 1], (count - i - 1) * sizeof(WifiNetwork));
    count--;
  }
};

// Bars out of four, for a listed network.
constexpr uint8_t wifiBars(int rssi) { return rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : 1; }

// What WPA2 and WPA3 accept: 8 to 63 characters, or the key itself as 64 hex digits.
// `may_be_open`: a typed name whose lock isn't known, where empty means it has none.
inline bool wifiPasswordOk(const char* pw, bool may_be_open) {
  const size_t len = pw ? strlen(pw) : 0;
  if (len == 0) return may_be_open;
  if (len < kWifiPasswordMin || len > kWifiPasswordMax) return false;
  if (len < kWifiPasswordMax) return true;
  for (size_t i = 0; i < len; i++) {
    const char ch = pw[i];
    if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return false;
  }
  return true;
}

// Why a picked network didn't work, or why a job (WifiJob.h) couldn't have Wi-Fi. The last
// two are a job's only: no network is saved, or Wi-Fi was turned off.
enum class WifiJoinFail : uint8_t { None, Password, NotFound, NoMemory, StartFailed, Other, NoNetwork, SwitchedOff };

// `off_reason` when Wi-Fi itself couldn't start; otherwise the driver's last disconnect code
// (WifiDisconnectReason.h), 0 if it gave none before the time ran out.
inline WifiJoinFail wifiJoinFail(WifiOffReason off_reason, uint8_t disconnect) {
  if (off_reason == WifiOffReason::NoMemory) return WifiJoinFail::NoMemory;
  if (off_reason == WifiOffReason::StartFailed) return WifiJoinFail::StartFailed;
  switch (disconnect) {
    case 2:     // AUTH_EXPIRE
    case 14:    // MIC_FAILURE
    case 15:    // 4WAY_HANDSHAKE_TIMEOUT: how a wrong password usually shows
    case 202:   // AUTH_FAIL
    case 204:   // HANDSHAKE_TIMEOUT
      return WifiJoinFail::Password;
    case 201:   // NO_AP_FOUND
      return WifiJoinFail::NotFound;
    default:
      return WifiJoinFail::Other;
  }
}

// Where the network list stands. Failed: the scan itself didn't work, which isn't the same
// as finding nothing.
enum class WifiLook : uint8_t { Closed, Looking, Done, NoMemory, StartFailed, Failed };

// Where a picked network stands.
enum class WifiPick : uint8_t { None, Joining, Joined, Failed };

}  // namespace offband
