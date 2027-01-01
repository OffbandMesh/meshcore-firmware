// #2117 (Epic W #1891): the network list a GUI board shows, what a password must look like,
// why a join failed, and the one place the network is stored. The storage tests run the
// real WifiStoreT over a fake that can be made to fail.
#include <gtest/gtest.h>

#include <map>
#include <string>

#include "helpers/WifiNetworks.h"

namespace {

// ---------------------------------------------------------------- a fake "wifi" namespace

struct Nvs {
  std::map<std::string, std::string> str;
  std::map<std::string, bool> flag;
  bool opens = true, writes = true, erases = true;
  std::string bad_key;        // writing or erasing this one fails
  int writes_left = -1;       // then none works; -1 is no limit
  int open_handles = 0;
  bool mayWrite(const char* k) {
    if (!writes || bad_key == k || writes_left == 0) return false;
    if (writes_left > 0) writes_left--;
    return true;
  }
} nvs;

struct FakePrefs {
  bool begin(const char* ns, bool) {
    EXPECT_STREQ(ns, "wifi");
    if (nvs.opens) nvs.open_handles++;
    return nvs.opens;
  }
  void end() { nvs.open_handles--; }
  size_t putString(const char* k, const char* v) {
    if (!nvs.mayWrite(k)) return 0;
    nvs.str[k] = v;
    return strlen(v);
  }
  size_t putBool(const char* k, bool v) {
    if (!nvs.writes) return 0;
    nvs.flag[k] = v;
    return 1;
  }
  bool getBool(const char* k, bool d) { return nvs.flag.count(k) ? nvs.flag[k] : d; }
  bool isKey(const char* k) { return nvs.str.count(k) != 0; }
  bool remove(const char* k) { return nvs.erases && nvs.bad_key != k && nvs.str.erase(k) != 0; }
};

std::string prefStr(FakePrefs&, const char* k) { return nvs.str.count(k) ? nvs.str[k] : std::string(); }

}  // namespace

#include "helpers/config/WifiStore.h"

namespace {

using namespace offband;
using Store = WifiStoreT<FakePrefs>;

struct WifiStoreTest : ::testing::Test {
  void SetUp() override { nvs = Nvs(); }
  void TearDown() override { EXPECT_EQ(nvs.open_handles, 0) << "a namespace was left open"; }
  char ssid[33] = "x", pwd[65] = "x";
  bool load() { return Store::network(ssid, sizeof ssid, pwd, sizeof pwd); }
};

TEST_F(WifiStoreTest, ANetworkComesBackAsItWasStored) {
  EXPECT_EQ(Store::putNetwork("Home", "correct horse"), WifiStoreResult::Ok);
  EXPECT_TRUE(load());
  EXPECT_STREQ(ssid, "Home");
  EXPECT_STREQ(pwd, "correct horse");
}

TEST_F(WifiStoreTest, NothingStoredIsNoNetwork) {
  EXPECT_FALSE(load());
  EXPECT_STREQ(ssid, "");
  EXPECT_STREQ(pwd, "");
}

TEST_F(WifiStoreTest, APasswordWithNoNameIsNoNetworkAndIsNotReturned) {
  nvs.str["pwd"] = "leftover1";
  EXPECT_FALSE(load());
  EXPECT_STREQ(pwd, "");
}

TEST_F(WifiStoreTest, AnOpenNetworkErasesThePasswordBeforeIt) {
  Store::putNetwork("Home", "correct horse");
  EXPECT_EQ(Store::putNetwork("Cafe", ""), WifiStoreResult::Ok);
  EXPECT_TRUE(load());
  EXPECT_STREQ(ssid, "Cafe");
  EXPECT_STREQ(pwd, "");
  EXPECT_EQ(nvs.str.count("pwd"), 0u);
}

TEST_F(WifiStoreTest, AnOpenNetworkWithNoPasswordBeforeItIsNotAFailure) {
  EXPECT_EQ(Store::putNetwork("Cafe", ""), WifiStoreResult::Ok);
  EXPECT_EQ(Store::putNetwork("Cafe", nullptr), WifiStoreResult::Ok);
}

TEST_F(WifiStoreTest, AFailedWriteIsReported) {
  nvs.writes = false;
  EXPECT_EQ(Store::putNetwork("Home", "correct horse"), WifiStoreResult::Failed);
  EXPECT_EQ(Store::putField("ssid", "Home"), WifiStoreResult::Failed);
  EXPECT_EQ(Store::putEnabled(true), WifiStoreResult::Failed);
}

TEST_F(WifiStoreTest, AnOldPasswordThatWontEraseFailsAnOpenNetworkAndKeepsTheOldName) {
  Store::putNetwork("Home", "correct horse");
  nvs.erases = false;
  EXPECT_EQ(Store::putNetwork("Cafe", ""), WifiStoreResult::Failed);
  EXPECT_TRUE(load());
  EXPECT_STREQ(ssid, "Home");
  EXPECT_STREQ(pwd, "correct horse");
}

// #1891: the password is written before the name, so a name that won't write must not leave
// the old network with the new password.
TEST_F(WifiStoreTest, ANameThatWontWriteLeavesTheOldNetworkWhole) {
  Store::putNetwork("Home", "correct horse");
  nvs.bad_key = "ssid";
  EXPECT_EQ(Store::putNetwork("Cafe", "other password"), WifiStoreResult::Failed);
  EXPECT_TRUE(load());
  EXPECT_STREQ(ssid, "Home");
  EXPECT_STREQ(pwd, "correct horse");
  EXPECT_EQ(Store::putNetwork("Cafe", ""), WifiStoreResult::Failed);   // and an open one the same
  EXPECT_TRUE(load());
  EXPECT_STREQ(ssid, "Home");
  EXPECT_STREQ(pwd, "correct horse");
}

TEST_F(WifiStoreTest, ANameThatWontWriteLeavesAnOldOpenNetworkOpen) {
  Store::putNetwork("Cafe", "");
  nvs.bad_key = "ssid";
  EXPECT_EQ(Store::putNetwork("Home", "correct horse"), WifiStoreResult::Failed);
  EXPECT_TRUE(load());
  EXPECT_STREQ(ssid, "Cafe");
  EXPECT_STREQ(pwd, "");
}

TEST_F(WifiStoreTest, NegativeAPasswordThatCantBePutBackLeavesNoNetwork) {
  Store::putNetwork("Home", "correct horse");
  nvs.writes_left = 1;   // the new password, and nothing after it
  EXPECT_EQ(Store::putNetwork("Cafe", "other password"), WifiStoreResult::Failed);
  EXPECT_FALSE(load()) << "Home was left with Cafe's password";
}

TEST_F(WifiStoreTest, AStoreThatWontOpenIsReported) {
  nvs.opens = false;
  EXPECT_EQ(Store::putNetwork("Home", "correct horse"), WifiStoreResult::NoStore);
  EXPECT_EQ(Store::putField("pwd", "correct horse"), WifiStoreResult::NoStore);
  EXPECT_EQ(Store::putEnabled(true), WifiStoreResult::NoStore);
  EXPECT_FALSE(Store::erase(true).ok());
  EXPECT_FALSE(load());
  EXPECT_TRUE(Store::enabled(true));
  EXPECT_FALSE(Store::enabled(false));
}

TEST_F(WifiStoreTest, TheSwitchIsWhatWasStoredAndOnlyThenTheDefault) {
  EXPECT_FALSE(Store::enabled(false));   // a GUI board that never set it
  EXPECT_TRUE(Store::enabled(true));     // an observer that never set it
  Store::putEnabled(true);
  EXPECT_TRUE(Store::enabled(false));
  Store::putEnabled(false);
  EXPECT_FALSE(Store::enabled(true));
}

TEST_F(WifiStoreTest, ForgettingErasesTheNameAndThePassword) {
  Store::putNetwork("Home", "correct horse");
  EXPECT_TRUE(Store::erase(true).ok());
  EXPECT_TRUE(nvs.str.empty());
  EXPECT_TRUE(Store::erase(true).ok());   // nothing there isn't a failure
}

TEST_F(WifiStoreTest, ErasingOnlyThePasswordKeepsTheName) {
  Store::putNetwork("Home", "correct horse");
  EXPECT_TRUE(Store::erase(false).ok());
  EXPECT_EQ(nvs.str.count("ssid"), 1u);
  EXPECT_EQ(nvs.str.count("pwd"), 0u);
}

TEST_F(WifiStoreTest, AFailedEraseSaysWhatIsStillStored) {
  Store::putNetwork("Home", "correct horse");
  nvs.erases = false;
  const WifiEraseResult r = Store::erase(true);
  EXPECT_FALSE(r.ok());
  EXPECT_TRUE(r.opened);
  EXPECT_TRUE(r.pwd_kept);
  EXPECT_TRUE(r.ssid_kept);
  EXPECT_FALSE(Store::erase(false).ssid_kept);   // not asked for
}

// #1891: a network that is still saved still has the password it needs.
TEST_F(WifiStoreTest, AForgetThatCantEraseTheNameKeepsThePassword) {
  Store::putNetwork("Home", "correct horse");
  nvs.bad_key = "ssid";
  const WifiEraseResult r = Store::erase(true);
  EXPECT_TRUE(r.ssid_kept);
  EXPECT_TRUE(r.pwd_kept);
  EXPECT_TRUE(load());
  EXPECT_STREQ(ssid, "Home");
  EXPECT_STREQ(pwd, "correct horse");
}

TEST_F(WifiStoreTest, NegativeAForgetThatCantEraseThePasswordSaysSo) {
  Store::putNetwork("Home", "correct horse");
  nvs.bad_key = "pwd";
  const WifiEraseResult r = Store::erase(true);
  EXPECT_FALSE(r.ok());
  EXPECT_FALSE(r.ssid_kept);
  EXPECT_TRUE(r.pwd_kept);
  EXPECT_FALSE(load());
}

TEST_F(WifiStoreTest, ANameTooLongForTheRadioIsNotCutShort) {
  nvs.str["ssid"] = std::string(33, 'a');
  EXPECT_FALSE(load());
  EXPECT_STREQ(ssid, "");
}

// ---------------------------------------------------------------- the list

struct List : ::testing::Test {
  WifiNetworkList l{};
};

TEST_F(List, StrongestFirst) {
  l.add("weak", -80, WifiLock::Password);
  l.add("strong", -40, WifiLock::Password);
  l.add("middle", -60, WifiLock::Open);
  ASSERT_EQ(l.count, 3);
  EXPECT_STREQ(l.net[0].ssid, "strong");
  EXPECT_STREQ(l.net[1].ssid, "middle");
  EXPECT_STREQ(l.net[2].ssid, "weak");
  EXPECT_EQ(l.net[1].lock, WifiLock::Open);
}

TEST_F(List, OneRowPerNameWithItsStrongestAccessPoint) {
  l.add("Home", -80, WifiLock::Password);
  l.add("Other", -60, WifiLock::Password);
  EXPECT_TRUE(l.add("Home", -40, WifiLock::Open));
  EXPECT_TRUE(l.add("Home", -70, WifiLock::Password));
  ASSERT_EQ(l.count, 2);
  EXPECT_STREQ(l.net[0].ssid, "Home");
  EXPECT_EQ(l.net[0].rssi, -40);
  EXPECT_EQ(l.net[0].lock, WifiLock::Open);
}

TEST_F(List, HiddenAndMalformedNamesAreLeftOut) {
  EXPECT_FALSE(l.add("", -40, WifiLock::Password));
  EXPECT_FALSE(l.add(nullptr, -40, WifiLock::Password));
  EXPECT_FALSE(l.add(std::string(33, 'a').c_str(), -40, WifiLock::Password));
  EXPECT_EQ(l.count, 0);
  EXPECT_TRUE(l.add(std::string(32, 'a').c_str(), -40, WifiLock::Password));
}

TEST_F(List, NamesDifferingOnlyInCapitalsAreDifferentNetworks) {
  l.add("home", -50, WifiLock::Password);
  l.add("Home", -60, WifiLock::Password);
  EXPECT_EQ(l.count, 2);
}

TEST_F(List, AFullListKeepsTheStrongest) {
  for (int i = 0; i < int(kWifiNetworksMax); i++) {
    EXPECT_TRUE(l.add(("n" + std::to_string(i)).c_str(), -50 - i, WifiLock::Password));
  }
  EXPECT_FALSE(l.add("weaker", -90, WifiLock::Password));
  EXPECT_TRUE(l.add("stronger", -30, WifiLock::Password));
  EXPECT_EQ(l.count, kWifiNetworksMax);
  EXPECT_STREQ(l.net[0].ssid, "stronger");
  EXPECT_EQ(l.find("n15"), nullptr);
  EXPECT_NE(l.find("n14"), nullptr);
}

TEST_F(List, AFullListStillMovesANameItHas) {
  for (int i = 0; i < int(kWifiNetworksMax); i++) l.add(("n" + std::to_string(i)).c_str(), -50 - i, WifiLock::Password);
  EXPECT_TRUE(l.add("n15", -30, WifiLock::Password));
  EXPECT_EQ(l.count, kWifiNetworksMax);
  EXPECT_STREQ(l.net[0].ssid, "n15");
  EXPECT_NE(l.find("n14"), nullptr);
}

TEST_F(List, FindIsExact) {
  l.add("Home", -50, WifiLock::Password);
  EXPECT_NE(l.find("Home"), nullptr);
  EXPECT_EQ(l.find("Hom"), nullptr);
  EXPECT_EQ(l.find(nullptr), nullptr);
}

TEST(WifiNetworks, Bars) {
  EXPECT_EQ(wifiBars(-30), 4);
  EXPECT_EQ(wifiBars(-55), 4);
  EXPECT_EQ(wifiBars(-56), 3);
  EXPECT_EQ(wifiBars(-68), 2);
  EXPECT_EQ(wifiBars(-79), 1);
}

TEST(WifiNetworks, OnlyOpenAndPasswordNetworksCanBeJoined) {
  EXPECT_TRUE(wifiJoinable(WifiLock::Open));
  EXPECT_TRUE(wifiJoinable(WifiLock::Password));
  EXPECT_FALSE(wifiJoinable(WifiLock::Username));
  EXPECT_FALSE(wifiJoinable(WifiLock::Unsupported));
}

TEST(WifiNetworks, PasswordLength) {
  EXPECT_FALSE(wifiPasswordOk("1234567", false));
  EXPECT_TRUE(wifiPasswordOk("12345678", false));
  EXPECT_TRUE(wifiPasswordOk(std::string(63, 'z').c_str(), false));
  EXPECT_FALSE(wifiPasswordOk(std::string(64, 'z').c_str(), false));
  EXPECT_TRUE(wifiPasswordOk(std::string(64, 'a').c_str(), false));   // a key, in hex
  EXPECT_FALSE(wifiPasswordOk(std::string(65, 'a').c_str(), false));
}

TEST(WifiNetworks, AnEmptyPasswordIsOnlyForANetworkThatMayBeOpen) {
  EXPECT_FALSE(wifiPasswordOk("", false));
  EXPECT_FALSE(wifiPasswordOk(nullptr, false));
  EXPECT_TRUE(wifiPasswordOk("", true));
  EXPECT_FALSE(wifiPasswordOk("short", true));
}

TEST(WifiNetworks, WhyAJoinFailed) {
  EXPECT_EQ(wifiJoinFail(WifiOffReason::None, 15), WifiJoinFail::Password);
  EXPECT_EQ(wifiJoinFail(WifiOffReason::None, 202), WifiJoinFail::Password);
  EXPECT_EQ(wifiJoinFail(WifiOffReason::None, 201), WifiJoinFail::NotFound);
  // Nothing from the driver, or a full access point: the password isn't blamed.
  EXPECT_EQ(wifiJoinFail(WifiOffReason::None, 0), WifiJoinFail::Other);
  EXPECT_EQ(wifiJoinFail(WifiOffReason::None, 5), WifiJoinFail::Other);
  EXPECT_EQ(wifiJoinFail(WifiOffReason::NoMemory, 15), WifiJoinFail::NoMemory);
  EXPECT_EQ(wifiJoinFail(WifiOffReason::StartFailed, 0), WifiJoinFail::StartFailed);
}

}  // namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
