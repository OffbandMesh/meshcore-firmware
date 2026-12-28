#pragma once

// Feature #2810: the channels a fresh COMPANION radio ships holding, beyond Public.
//
// A radio out of the box used to hold exactly one channel, Public (MyMesh.cpp, the
// addChannel("Public", ...) line). That gave a new user one place to talk -- the busiest
// channel in the mesh -- and nowhere to test against. These four fix that.
//
// FIRST BOOT ONLY, and that is correctness rather than caution. loadChannels() writes its
// slots through setChannel() and never advances num_channels, which counts only what
// addChannel() put there, so on a configured radio BOTH orderings corrupt the list: seed
// before the load and the seeds survive in the slots past the stored ones, giving a list
// that grows at every flash; seed after it and addChannel() appends at a stale
// num_channels of 1, landing on top of a channel the user chose. The caller reuses the
// existing `had_stored_channels` flag, taken before the load, for exactly this reason.
//
// ---------------------------------------------------------------------------------------
// Scope, ruled by the owner 2026-12-28 (#2810). Do not re-derive any of this:
//
//   - The set is #test, #echo, #offband, #bot. Nothing else.
//   - REGIONAL CHANNELS ARE EXCLUDED. #okimesh is regional; #queencitycon, #qcchhv and
//     #qcchams are Cincinnati-regional. They stay where they are -- the badge's preflash
//     table (variants/qcc_badge/QccChannels.h) and the Settings > Experimental switch --
//     and neither of those paths changes.
//   - COMPANION ROLE ONLY. Repeater, room server, sensor and terminal-chat builds keep
//     Public alone.
//   - OBSERVER BUILDS ARE NOT COMPANION NODES, even though they are built on the companion
//     source tree and inherit its build_src_filter. Build inheritance does not decide
//     product scope. They are excluded.
//   - The capacity threshold is MAX_GROUP_CHANNELS > 8, STRICTLY GREATER. Owner: "8 does
//     not get you default channels." A board with a 9-to-15-slot table is included,
//     deliberately, by that rule.
//
// Both scope rules live in defaultChannelsApply() below rather than only in a preprocessor
// condition, so a host test can walk them. The #if in the caller is written in terms of
// the same two terms, and test_default_channels pins the boundary at 8.
// ---------------------------------------------------------------------------------------
//
// ---------------------------------------------------------------------------------------
// The keys are DERIVED, not invented, and not secret.
//
// Every one of these is a hashtag channel, so its key follows from its name: the first 16
// bytes of SHA-256 over the name INCLUDING the leading '#'. The source of record is the
// client's derivePskFromHashtag (lib/models/channel.dart). Names are stored with the '#'.
//
// So anyone who knows the name has the key, and publishing it here discloses nothing the
// channel name does not. Regenerate and check any line below with:
//
//   python -c "import hashlib,base64,sys; \
//              print(base64.b64encode(hashlib.sha256(sys.argv[1].encode()).digest()[:16]).decode())" '#offband'
//
// test_default_channels re-derives every entry rather than trusting the literals, and
// test_channel_key does the same for the badge table.
// ---------------------------------------------------------------------------------------

#include <stdint.h>
#include <string.h>

// kTuneSilent, kChannelTuneUnset and encodeChannelTune, for the per-channel tune below.
// Header-only constexpr with an internal-linkage builtin table, and MyMesh.cpp -- the only
// caller -- already includes it, so this costs the image nothing. ChannelDetails.h
// deliberately does not include it, and this header is not included from there.
#include <helpers/ui/TuneSlots.h>

namespace offband {

// A channel key is 16 bytes. A stored secret is 32, zero-filled past 16 for a 128-bit key,
// which is what every hashtag channel and Public are.
constexpr size_t kDefaultChannelKeyLen = 16;
constexpr size_t kDefaultChannelSecretLen = 32;

struct DefaultChannel {
  const char* name;        // stored with the '#', as the client stores it
  const char* psk_base64;  // first 16 bytes of SHA-256 over `name`
  uint8_t tune;            // the tune AS STORED (id + 1; 0 inherits the global channel tune)
};

// No choice: this channel sounds with whatever the global channel tune is.
constexpr uint8_t kDefaultTuneInherit = kChannelTuneUnset;

// Silent: this channel arrives without a sound at all.
//
// #test and #echo ship quiet for the reason the badge already ships them quiet (#1625): a
// radio that chimes for every echo reply is a radio somebody switches off entirely, which
// costs them the channels that matter. tuneRtttl(kTuneSilent) returns nullptr and the
// caller plays nothing, so this is silence by construction rather than a missing entry.
constexpr uint8_t kDefaultTuneSilent = encodeChannelTune(kTuneSilent);

static_assert(kDefaultTuneSilent != kChannelTuneUnset,
              "silence must be a CHOICE, distinct from having made none");

// Order is the order they land in the table, after Public and after any variant preflash
// table the build carries.
static const DefaultChannel kDefaultChannels[] = {
  // Prove the radio transmits, without bothering a channel people are talking on.
  { "#test",    "nNj88ipHMztZHZaiuEi3Pw==", kDefaultTuneSilent  },
  // Automated round-trip check: it answers, so it chimes for every reply. Quiet.
  { "#echo",    "XSXPQLH1tKfrDPlwNjSpSA==", kDefaultTuneSilent  },
  // The project's own channel, and the reason a new radio can find anybody at all.
  { "#offband", "zai/JZlzNvmZzoQ41CAapw==", kDefaultTuneInherit },
  // Automated services.
  { "#bot",     "61ChvLPk5de/aaV8na2iEQ==", kDefaultTuneInherit },
};

static const int kDefaultChannelCount =
    (int)(sizeof(kDefaultChannels) / sizeof(kDefaultChannels[0]));

// Whether this build seeds the default channels at all.
//
// `table_size` is MAX_GROUP_CHANNELS; `is_observer` is whether OFFBAND_OBSERVER is defined.
// Both rules are the owner's, 2026-12-28, and the threshold is strictly greater than 8 --
// a table of exactly 8 seeds nothing. Kept constexpr so the host test asserts on the same
// expression the firmware compiles against, and the two cannot drift apart silently.
constexpr int kDefaultChannelMinTable = 9;   // i.e. MAX_GROUP_CHANNELS > 8

constexpr bool defaultChannelsApply(int table_size, bool is_observer) {
  return !is_observer && table_size >= kDefaultChannelMinTable;
}

// Whether a stored 32-byte channel secret IS this 16-byte key -- that is, whether a slot
// holding that secret is already on this channel.
//
// The KEY is what makes a channel the same channel. Names are local, so a renamed #offband
// is still #offband and must not be seeded a second time.
//
// This exists because addChannel() does NOT deduplicate: it appends at num_channels
// (BaseChatMesh.cpp). Without this check the QCC badge -- a companion build with a 40-slot
// table, so in scope by the rules above -- would end up holding #test, #echo and #offband
// TWICE, once from its own preflash table and once from here. Two slots with one key is
// exactly the failure src/helpers/gui/ConferenceJoin.h was written to prevent on the GUI
// join path, and every way to get it wrong is silent on screen.
//
// Per-slot rather than per-table ON PURPOSE. An earlier draft copied the whole table into a
// stack array first; at 33 bytes a slot and up to 41 slots that put ~1.5 KB on the boot
// stack of boards whose boot task has 2-4 KB in total, and it needed the caller to track
// which slot each new channel landed in, through a member the caller cannot even see. The
// caller now walks its own table with getChannel() and calls this once per slot, so a
// channel seeded earlier in the loop is visible to the next one for free, with one
// ChannelDetails on the stack and no bookkeeping to get wrong.
//
// It is deliberately NOT src/helpers/gui/ChannelAdd.h's findChannelByKey(): that is an
// out-of-line symbol in a gui/ translation unit, and the core companion seed path must not
// depend on one -- on a non-GUI companion build that is a layering inversion and a link
// dependency that would outlive the reason for it. This is a memcmp; that would be
// permanent.
inline bool secretIsChannelKey(const uint8_t secret[kDefaultChannelSecretLen],
                               const uint8_t key[kDefaultChannelKeyLen]) {
  if (!secret || !key) return false;
  if (memcmp(secret, key, kDefaultChannelKeyLen) != 0) return false;
  // A 128-bit key is stored zero-filled past 16 bytes, so the tail must be clear too: a
  // 256-bit private key that happens to share its first 16 bytes is NOT this channel. This
  // is the same test BaseChatMesh::setChannel() uses to tell a 128-bit key from a 256-bit
  // one, so it follows the repository's own convention rather than inventing a second one.
  for (size_t b = kDefaultChannelKeyLen; b < kDefaultChannelSecretLen; b++) {
    if (secret[b] != 0) return false;
  }
  return true;
}

// Whether one slot of the radio's channel table IS this channel: the caller hands over the
// slot exactly as getChannel() filled it in.
//
// The empty-name test lives HERE, not in the caller, so it is under test. An unused slot is
// one with no name -- that is this repository's own definition, not an assumption:
// MyMesh::leaveChannel() empties a slot by writing an empty name and a zero key through
// cmdSetChannel(), and UITask::channelSlots() reads a slot as used with the same
// `name[0] != 0`. A slot with a key but no name is therefore not a channel anyone holds, and
// its stale key must not block a seed.
inline bool slotIsChannel(const char* name, const uint8_t secret[kDefaultChannelSecretLen],
                          const uint8_t key[kDefaultChannelKeyLen]) {
  if (!name || name[0] == 0) return false;
  return secretIsChannelKey(secret, key);
}

}  // namespace offband
