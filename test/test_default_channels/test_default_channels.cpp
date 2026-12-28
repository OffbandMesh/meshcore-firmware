// Feature #2810: the default channel set a fresh companion radio ships holding, beyond
// Public, and the two rules that decide which builds get it.
//
// Why these tests and not an eyeball: a wrong key here is a radio that "joins" #offband on
// a channel nobody else is on, with nothing on any screen to say so. A drifted scope rule
// is a board that silently fills a user's channel table, or silently seeds nothing.
//
// This env links the REAL sha256 (test/mocks_realcrypto + helpers/ChannelKeys.cpp), so
// every key below is re-derived rather than trusted.

#include <gtest/gtest.h>

#include <string.h>

#include <array>
#include <set>
#include <string>
#include <vector>

#include "helpers/ChannelKeys.h"
#include "helpers/DefaultChannels.h"
// The badge's own preflash table, by path, for the overlap test. Only the badge env puts
// variants/qcc_badge on the include path, and that is deliberate -- #2810's table is the
// one that is NOT variant-gated.
#include "../../variants/qcc_badge/QccChannels.h"

namespace {

int b64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

size_t b64Decode(const char* in, uint8_t* out, size_t cap) {
  uint32_t acc = 0;
  int bits = 0;
  size_t n = 0;
  for (; *in && *in != '='; in++) {
    const int v = b64Value(*in);
    if (v < 0) return 0;
    acc = (acc << 6) | uint32_t(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (n == cap) return 0;
      out[n++] = uint8_t(acc >> bits);
    }
  }
  return n;
}

// One stored channel secret: 32 bytes, zero-filled past 16 for a 128-bit key, which is what
// every hashtag channel and Public are.
using Secret = std::array<uint8_t, offband::kDefaultChannelSecretLen>;

Secret secretOf(const std::string& hashtag_name) {
  Secret s{};
  uint8_t key[offband::kDefaultChannelKeyLen] = {};
  offband::hashtagChannelKey(hashtag_name.c_str(), key);
  memcpy(s.data(), key, sizeof key);
  return s;
}

// One slot of the table, as getChannel() hands it over: a name and a 32-byte secret. An
// empty name is how this repository marks an unused slot.
struct Slot {
  std::string name;
  Secret secret;
};

// The production scan, mirrored. MyMesh.cpp runs exactly this loop over getChannel(),
// calling the same predicate with the same two fields, so the empty-name rule and the key
// comparison are both the ones under test rather than a parallel implementation of them.
bool tableHolds(const std::vector<Slot>& slots,
                const uint8_t key[offband::kDefaultChannelKeyLen]) {
  for (const auto& s : slots) {
    if (offband::slotIsChannel(s.name.c_str(), s.secret.data(), key)) return true;
  }
  return false;
}

std::vector<Slot> slotsHolding(const std::vector<std::string>& names) {
  std::vector<Slot> slots;
  for (const auto& n : names) slots.push_back(Slot{n, secretOf(n)});
  return slots;
}

}  // namespace

// --------------------------------------------------------------------- the keys

TEST(DefaultChannels, EveryStoredKeyIsTheKeyOfItsName) {
  ASSERT_GT(offband::kDefaultChannelCount, 0);
  for (int i = 0; i < offband::kDefaultChannelCount; i++) {
    const auto& c = offband::kDefaultChannels[i];
    uint8_t stored[16] = {}, derived[16] = {};
    ASSERT_EQ(b64Decode(c.psk_base64, stored, sizeof stored), 16u) << c.name;
    offband::hashtagChannelKey(c.name, derived);
    EXPECT_EQ(0, memcmp(stored, derived, 16)) << c.name;
  }
}

TEST(DefaultChannels, AWrongKeyWouldBeCaught) {
  // The check above is only worth something if it can fail.
  uint8_t stored[16] = {}, derived[16] = {};
  ASSERT_EQ(b64Decode(offband::kDefaultChannels[0].psk_base64, stored, sizeof stored), 16u);
  offband::hashtagChannelKey(offband::kDefaultChannels[1].name, derived);
  EXPECT_NE(0, memcmp(stored, derived, 16));
}

TEST(DefaultChannels, EveryNameCarriesItsHash) {
  // A name stored without the '#' keys a different channel entirely.
  for (int i = 0; i < offband::kDefaultChannelCount; i++) {
    ASSERT_EQ('#', offband::kDefaultChannels[i].name[0]) << offband::kDefaultChannels[i].name;
  }
}

// --------------------------------------------------------------------- the set

// Owner ruling, 2026-12-28. A silent addition to the table fails here, which is the point:
// the set is not a suggestion and growing it is a decision, not a commit.
TEST(DefaultChannels, TheSetIsExactlyTheFourRuled) {
  ASSERT_EQ(4, offband::kDefaultChannelCount);
  EXPECT_STREQ("#test", offband::kDefaultChannels[0].name);
  EXPECT_STREQ("#echo", offband::kDefaultChannels[1].name);
  EXPECT_STREQ("#offband", offband::kDefaultChannels[2].name);
  EXPECT_STREQ("#bot", offband::kDefaultChannels[3].name);
}

// Owner ruling, 2026-12-28: #okimesh is regional, the #qcc channels are Cincinnati-regional.
// They belong to the badge table and the Experimental switch, never to the fleet default.
TEST(DefaultChannels, NoRegionalChannelIsInTheSet) {
  const std::set<std::string> regional = {"#okimesh", "#queencitycon", "#qcchhv", "#qcchams"};
  for (int i = 0; i < offband::kDefaultChannelCount; i++) {
    EXPECT_EQ(0u, regional.count(offband::kDefaultChannels[i].name))
        << offband::kDefaultChannels[i].name << " is regional and must not be a default";
  }
}

TEST(DefaultChannels, SilenceIsAChoiceNotAnAbsence) {
  // #test and #echo answer traffic, so they ship quiet (#1625). "Quiet" must be a stored
  // choice, distinct from "no choice made", or it falls back to the global channel tune.
  EXPECT_EQ(offband::kDefaultTuneSilent, offband::kDefaultChannels[0].tune);  // #test
  EXPECT_EQ(offband::kDefaultTuneSilent, offband::kDefaultChannels[1].tune);  // #echo
  EXPECT_NE(offband::kChannelTuneUnset, offband::kDefaultTuneSilent);
  // The conversation channels sound like any other channel.
  EXPECT_EQ(offband::kChannelTuneUnset, offband::kDefaultChannels[2].tune);   // #offband
  EXPECT_EQ(offband::kChannelTuneUnset, offband::kDefaultChannels[3].tune);   // #bot
}

// --------------------------------------------------------------------- the scope rules

// Owner, 2026-12-28: "8 does not get you default channels." Strictly greater than 8.
TEST(ScopeRules, ATableOfEightSeedsNothing) {
  EXPECT_FALSE(offband::defaultChannelsApply(8, false));
}

TEST(ScopeRules, ATableOfNineSeeds) {
  EXPECT_TRUE(offband::defaultChannelsApply(9, false));
}

TEST(ScopeRules, TheBoundaryIsExactlyAtEight) {
  // Pinned on both sides so the threshold cannot drift to >= 8 without failing.
  for (int n = 0; n <= 8; n++) EXPECT_FALSE(offband::defaultChannelsApply(n, false)) << n;
  for (int n = 9; n <= 64; n++) EXPECT_TRUE(offband::defaultChannelsApply(n, false)) << n;
}

TEST(ScopeRules, TheFleetsRealTableSizesLandWhereRuled) {
  // The sizes that actually exist across variants/*/platformio.ini.
  EXPECT_FALSE(offband::defaultChannelsApply(1, false));    // terminal_chat
  EXPECT_FALSE(offband::defaultChannelsApply(5, false));    // observer, also excluded below
  EXPECT_FALSE(offband::defaultChannelsApply(8, false));    // the small companions
  EXPECT_TRUE(offband::defaultChannelsApply(40, false));    // the 178 in scope
  EXPECT_TRUE(offband::defaultChannelsApply(41, false));
}

// Owner, 2026-12-28: an observer is built on the companion source tree but is NOT a
// companion node. Build inheritance does not decide product scope.
TEST(ScopeRules, AnObserverSeedsNothingEvenWithARoomyTable) {
  EXPECT_FALSE(offband::defaultChannelsApply(40, true));
  EXPECT_FALSE(offband::defaultChannelsApply(41, true));
  EXPECT_FALSE(offband::defaultChannelsApply(9, true));
}

// --------------------------------------------------------------------- the held check

TEST(HeldCheck, AnEmptyTableHoldsNothing) {
  std::vector<Slot> none;
  for (int i = 0; i < offband::kDefaultChannelCount; i++) {
    uint8_t key[16] = {};
    offband::hashtagChannelKey(offband::kDefaultChannels[i].name, key);
    EXPECT_FALSE(tableHolds(none, key)) << offband::kDefaultChannels[i].name;
  }
}

TEST(HeldCheck, HeldKeysAreSkipped) {
  const auto slots = slotsHolding({"#offband"});
  uint8_t offband_key[16] = {}, bot_key[16] = {};
  offband::hashtagChannelKey("#offband", offband_key);
  offband::hashtagChannelKey("#bot", bot_key);
  EXPECT_TRUE(tableHolds(slots, offband_key));
  EXPECT_FALSE(tableHolds(slots, bot_key));
}

TEST(HeldCheck, A256BitSecretSharingItsFirstHalfIsNotTheSameChannel) {
  // A private 32-byte key whose first 16 bytes collide must not be mistaken for a hashtag
  // channel, or a user's private channel silently suppresses a default they should get.
  auto slots = slotsHolding({"#offband"});
  slots[0].secret[31] = 0x01;   // now a 256-bit secret, so no longer this channel
  uint8_t key[16] = {};
  offband::hashtagChannelKey("#offband", key);
  EXPECT_FALSE(tableHolds(slots, key));
}

TEST(HeldCheck, EveryByteOfTheTailIsChecked) {
  // The tail scan is only worth something if it reads all sixteen bytes, not just the last.
  uint8_t key[16] = {};
  offband::hashtagChannelKey("#offband", key);
  for (size_t b = offband::kDefaultChannelKeyLen; b < offband::kDefaultChannelSecretLen; b++) {
    auto slots = slotsHolding({"#offband"});
    slots[0].secret[b] = 0x01;
    EXPECT_FALSE(tableHolds(slots, key)) << "tail byte " << b << " was not checked";
  }
}

TEST(HeldCheck, ARenamedChannelIsStillHeldBecauseTheKeyDecides) {
  // Names are local, and this predicate never sees one. A user who renamed #offband still
  // holds it, and re-seeding would give them two slots on one channel.
  const auto slots = slotsHolding({"#test", "#offband", "#echo"});
  uint8_t key[16] = {};
  offband::hashtagChannelKey("#offband", key);
  EXPECT_TRUE(tableHolds(slots, key));
}

TEST(HeldCheck, ASlotWithNoNameIsNotHeldEvenWithTheKeyStillInIt) {
  // Leaving a channel writes an empty name. A stale key left in the slot must not read as
  // held, or a user who left #offband could never be given it back by a factory reset.
  auto slots = slotsHolding({"#offband"});
  slots[0].name.clear();
  uint8_t key[16] = {};
  offband::hashtagChannelKey("#offband", key);
  EXPECT_FALSE(tableHolds(slots, key));
  EXPECT_FALSE(offband::slotIsChannel("", slots[0].secret.data(), key));
  EXPECT_FALSE(offband::slotIsChannel(nullptr, slots[0].secret.data(), key));
  // And the same slot WITH its name is held, so the test above is about the name and not
  // about the key having been disturbed.
  EXPECT_TRUE(offband::slotIsChannel("#offband", slots[0].secret.data(), key));
}

TEST(HeldCheck, TheNameItselfDoesNotDecideAnythingBeyondEmptiness) {
  // Any non-empty name works: the key decides. A renamed channel is still the same channel.
  uint8_t key[16] = {};
  offband::hashtagChannelKey("#offband", key);
  const auto s = secretOf("#offband");
  EXPECT_TRUE(offband::slotIsChannel("#offband", s.data(), key));
  EXPECT_TRUE(offband::slotIsChannel("whatever the user renamed it to", s.data(), key));
  EXPECT_TRUE(offband::slotIsChannel("#test", s.data(), key));   // wrong name, right key
}

TEST(HeldCheck, ANullSecretOrKeyIsNotAMatch) {
  uint8_t key[16] = {};
  offband::hashtagChannelKey("#offband", key);
  const auto s = secretOf("#offband");
  EXPECT_FALSE(offband::secretIsChannelKey(nullptr, key));
  EXPECT_FALSE(offband::secretIsChannelKey(s.data(), nullptr));
  EXPECT_TRUE(offband::secretIsChannelKey(s.data(), key));
}

TEST(HeldCheck, PublicIsNotMistakenForADefault) {
  // Public holds slot 0 on every radio. Its key is fixed, not derived from a name, so it
  // must never read as one of these.
  Secret pub{};
  memcpy(pub.data(), offband::kPublicChannelKey, offband::kDefaultChannelKeyLen);
  const std::vector<Slot> slots{Slot{"Public", pub}};
  for (int i = 0; i < offband::kDefaultChannelCount; i++) {
    uint8_t key[16] = {};
    offband::hashtagChannelKey(offband::kDefaultChannels[i].name, key);
    EXPECT_FALSE(tableHolds(slots, key)) << offband::kDefaultChannels[i].name;
  }
}

// --------------------------------------------------------------------- badge overlap

// The QCC badge is a companion build with a 40-slot table and no OFFBAND_OBSERVER, so by
// the rules above it IS in scope -- and its own preflash table already carries #test, #echo
// and #offband. addChannel() does not deduplicate, so without the held check a fresh badge
// would hold three of these twice.
TEST(BadgeOverlap, ThreeOfTheFourAreAlreadyOnTheBadge) {
  std::set<std::string> badge;
  for (int i = 0; i < offband::kQccPreflashChannelCount; i++) {
    badge.insert(offband::kQccPreflashChannels[i].name);
  }
  EXPECT_EQ(1u, badge.count("#test"));
  EXPECT_EQ(1u, badge.count("#echo"));
  EXPECT_EQ(1u, badge.count("#offband"));
  EXPECT_EQ(0u, badge.count("#bot"));
}

TEST(BadgeOverlap, OnlyBotIsSeededOnTopOfTheBadgeTable) {
  std::vector<std::string> badge_names;
  for (int i = 0; i < offband::kQccPreflashChannelCount; i++) {
    badge_names.push_back(offband::kQccPreflashChannels[i].name);
  }
  auto slots = slotsHolding(badge_names);
  // Public holds slot 0 on a real radio; the badge table follows it.
  Secret pub{};
  memcpy(pub.data(), offband::kPublicChannelKey, offband::kDefaultChannelKeyLen);
  slots.insert(slots.begin(), Slot{"Public", pub});

  std::vector<std::string> would_seed;
  for (int i = 0; i < offband::kDefaultChannelCount; i++) {
    uint8_t key[16] = {};
    offband::hashtagChannelKey(offband::kDefaultChannels[i].name, key);
    if (!tableHolds(slots, key)) would_seed.push_back(offband::kDefaultChannels[i].name);
  }
  ASSERT_EQ(1u, would_seed.size()) << "a fresh badge must gain #bot and nothing else";
  EXPECT_EQ("#bot", would_seed[0]);
}

TEST(BadgeOverlap, WithoutTheHeldCheckThreeWouldDuplicate) {
  // The guard above is only worth something if the collision is real.
  std::vector<std::string> badge_names;
  for (int i = 0; i < offband::kQccPreflashChannelCount; i++) {
    badge_names.push_back(offband::kQccPreflashChannels[i].name);
  }
  const auto slots = slotsHolding(badge_names);
  int collisions = 0;
  for (int i = 0; i < offband::kDefaultChannelCount; i++) {
    uint8_t key[16] = {};
    offband::hashtagChannelKey(offband::kDefaultChannels[i].name, key);
    if (tableHolds(slots, key)) collisions++;
  }
  EXPECT_EQ(3, collisions);
}

// Each entry seeded earlier in the loop must be visible to the next, which is why the
// production loop reads the live table rather than a snapshot taken before it started.
TEST(BadgeOverlap, ASeededChannelIsVisibleToTheEntriesAfterIt) {
  std::vector<Slot> table;   // starts empty, as a radio with no stored channels would
  int seeded = 0;
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < offband::kDefaultChannelCount; i++) {
      uint8_t key[16] = {};
      offband::hashtagChannelKey(offband::kDefaultChannels[i].name, key);
      if (tableHolds(table, key)) continue;
      table.push_back(Slot{offband::kDefaultChannels[i].name,
                          secretOf(offband::kDefaultChannels[i].name)});
      seeded++;
    }
  }
  // Four on the first pass, none on the second: a re-run adds nothing.
  EXPECT_EQ(4, seeded);
  EXPECT_EQ(4u, table.size());
}

// The badge table and this one must agree on the key of any name they share, or a badge and
// a plain companion "join" the same channel name on different channels.
TEST(BadgeOverlap, SharedNamesCarryTheSameKey) {
  for (int i = 0; i < offband::kDefaultChannelCount; i++) {
    for (int j = 0; j < offband::kQccPreflashChannelCount; j++) {
      if (strcmp(offband::kDefaultChannels[i].name, offband::kQccPreflashChannels[j].name) != 0) {
        continue;
      }
      EXPECT_STREQ(offband::kDefaultChannels[i].psk_base64,
                   offband::kQccPreflashChannels[j].psk_base64)
          << offband::kDefaultChannels[i].name;
    }
  }
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
