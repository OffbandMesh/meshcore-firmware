#pragma once
// The Wi-Fi network this radio remembers, in the "wifi" NVS namespace: `ssid`, `pwd` and
// `enabled`. One reader and writer for it, used by the `wifi.` settings commands
// (WifiConfigProvider.cpp) and by a GUI board's Settings (#2117, Epic W #1891), so a network
// set either way is the same network.
//
// Templated on the storage class so the host tests can make a write fail; they supply their
// own prefStr() for it. WifiStore, below, is the real one.
//
// The rules it keeps, each learned the hard way:
// - Every write is checked, or a network that was never saved reads as saved (#697).
// - A key is erased with remove(), never by storing "", which doesn't reliably clear it (#98).
// - remove() also reports false for a key that wasn't there, so isKey() is asked first (#696).
// - Strings are read with prefStr(), or an absent one logs an error every time (#899).

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef ARDUINO
#include <Preferences.h>

#include "../prefs/PrefsRead.h"
#endif

namespace offband {

enum class WifiStoreResult : uint8_t {
  Ok,
  NoStore,   // the namespace wouldn't open
  Failed,    // it opened, and the write or erase didn't take
};

struct WifiEraseResult {
  bool opened;
  bool pwd_kept;    // still stored: the erase failed
  bool ssid_kept;
  bool ok() const { return opened && !pwd_kept && !ssid_kept; }
};

template <class Prefs>
struct WifiStoreT {
  // `key` is "ssid" or "pwd"; `value` isn't empty.
  static WifiStoreResult putField(const char* key, const char* value) {
    Prefs p;
    if (!p.begin("wifi", false)) return WifiStoreResult::NoStore;
    const bool ok = p.putString(key, value) != 0;
    p.end();
    return ok ? WifiStoreResult::Ok : WifiStoreResult::Failed;
  }

  static WifiStoreResult putEnabled(bool on) {
    Prefs p;
    if (!p.begin("wifi", false)) return WifiStoreResult::NoStore;
    const bool ok = p.putBool("enabled", on) != 0;
    p.end();
    return ok ? WifiStoreResult::Ok : WifiStoreResult::Failed;
  }

  // `dflt` is what a radio that never stored it does: on for an observer, off for a GUI board.
  static bool enabled(bool dflt) {
    Prefs p;
    if (!p.begin("wifi", true)) return dflt;
    const bool on = p.getBool("enabled", dflt);
    p.end();
    return on;
  }

  static WifiEraseResult erase(bool ssid_too) {
    WifiEraseResult r{false, false, false};
    Prefs p;
    if (!p.begin("wifi", false)) return r;
    r.opened = true;
    // The name first, and the password only once it's gone: a network that is still saved
    // must still have the password it needs. A password with no name is no network.
    r.ssid_kept = ssid_too && p.isKey("ssid") && !p.remove("ssid");
    r.pwd_kept = p.isKey("pwd") && (r.ssid_kept || !p.remove("pwd"));
    p.end();
    return r;
  }

  // A whole network. An open one (no password) erases any password kept from before, which
  // would otherwise stop the radio joining it (#692). One that isn't stored leaves the old
  // network as it was. If even its password can't be put back, its name goes too: no network
  // is better than one with another network's password.
  static WifiStoreResult putNetwork(const char* ssid, const char* pwd) {
    Prefs p;
    if (!p.begin("wifi", false)) return WifiStoreResult::NoStore;
    const auto old = prefStr(p, "pwd");
    bool ok = putPassword(p, pwd);
    if (ok && p.putString("ssid", ssid) == 0) {
      ok = false;
      if (!putPassword(p, old.c_str()) && p.isKey("ssid")) p.remove("ssid");
    }
    p.end();
    return ok ? WifiStoreResult::Ok : WifiStoreResult::Failed;
  }

  // False with both empty when no network is stored.
  static bool network(char* ssid, size_t sn, char* pwd, size_t pn) {
    ssid[0] = pwd[0] = '\0';
    Prefs p;
    if (!p.begin("wifi", true)) return false;
    copyWhole(prefStr(p, "ssid").c_str(), ssid, sn);
    if (ssid[0]) copyWhole(prefStr(p, "pwd").c_str(), pwd, pn);
    p.end();
    return ssid[0] != '\0';
  }

private:
  // An empty one is stored as no key at all.
  static bool putPassword(Prefs& p, const char* pwd) {
    if (pwd && pwd[0]) return p.putString("pwd", pwd) != 0;
    return !p.isKey("pwd") || p.remove("pwd");
  }

  // All of it or nothing: a name cut short is another network's.
  static void copyWhole(const char* from, char* out, size_t n) {
    const size_t len = strlen(from);
    if (len < n) memcpy(out, from, len + 1);
  }
};

#ifdef ARDUINO
using WifiStore = WifiStoreT<Preferences>;
#endif

}  // namespace offband
