# Default Channels on Companion Builds — Feature Plan (Offband `firmware-base`)

| | |
|---|---|
| **Date** | 2026-12-28 |
| **Author** | WhiteFalcon (claude-opus-5), session `cb12cdd2` |
| **Tracking** | Feature [#2810](https://github.com/OffbandMesh/meshcore-firmware/issues/2810) |
| **Precedent** | #1364 (badge preflash), #1860 (two more badge channels), #1625 (per-channel tune) |
| **Type** | Feature plan of record |

A fresh Offband radio holds exactly one channel, `Public`. This plan seeds four more
on companion builds that have room, so a new radio can be verified working and can
find the project's own channel without reading documentation first.

---

## 0. Locked decisions (owner, 2026-12-28)

Each of these is a ruling, not a proposal. They are not to be re-derived in a child
task.

1. **The set is `#test`, `#echo`, `#offband`, `#bot`.**
   > "We should probably ship with #test, #echo, and of course #offband. #okimesh is
   > regional. #qcc channels are Cinci-regional. #bot would be another good one to
   > default."
2. **Regional channels are excluded.** `#okimesh` is regional; `#queencitycon`,
   `#qcchhv` and `#qcchams` are Cincinnati-regional. They keep their existing homes —
   the badge's preflash table and the Settings › Experimental switch — and nothing
   about those two paths changes.
3. **Companion role only.** Repeater, room server, sensor and terminal-chat builds keep
   `Public` alone.
4. **Observer builds are NOT companion nodes**, even though they are built on the
   companion source tree and inherit its `build_src_filter`. They are excluded.
   Build inheritance does not decide product scope.
5. **The capacity threshold is `MAX_GROUP_CHANNELS > 8`**, strictly greater.
   > "8 does not get you default channels."
   A table of exactly 8 is excluded; 9 and above is included. A future board between 9
   and 15 slots is included, deliberately, by this rule.

### Decisions taken under stated assumption, not owner-ruled

Flagged here so they are visible rather than buried in a diff.

6. **`#test` and `#echo` ship silent**, as they do on the badge. The badge's stated
   reason (#1625) applies unchanged to every board: *"A badge that chimes for every
   echo reply is a badge somebody switches off entirely, which costs them the channels
   that matter."* `#offband` and `#bot` inherit the global channel tune, like any
   ordinary channel.
7. **First boot only, and this is not optional.** It is a correctness requirement, not
   a policy choice — see §2. Radios already in the field receive nothing. They can add
   any of these by name, because a hashtag key is derived from its name.

### Still open, and NOT blocking this work

- **Whether anything answers on `#bot`.** It appears nowhere in this repository. A
  default channel with no service behind it is worse than no default: a new user posts,
  gets nothing, and concludes the radio is broken. Raised on #2810; does not block the
  mechanism.

## 1. Verified facts

Measured on `78807796`, not inferred.

| Fact | Value | How |
|---|---|---|
| Channels a fresh radio holds today | 1 (`Public`) | `MyMesh.cpp:2846` |
| Boards shipping more today | 1, the QCC badge | `OFFBAND_PREFLASH_CHANNELS`, set only by `variants/qcc_badge/platformio.ini:156` |
| Envs with `companion` in the name | 253 | parsed from every `variants/*/platformio.ini` |
| …setting `MAX_GROUP_CHANNELS` with a literal `-D` | 205 | same |
| …inheriting it through a `${env:…build_flags}` reference | **48** | same — the diag, burndown and probe variants |
| Companion envs with a 40-slot table | 178 | same |
| Companion envs with an 8-slot table | 21, of which **2 are in the release set** | cross-checked against `.github/release-envs.txt` |
| Companion envs with a 5-slot table | 5, **all** `*_companion_observer_wifi` | same |
| Every observer env defines `OFFBAND_OBSERVER` | yes, all 6 | grep over the resolved env blocks |
| `addChannel()` deduplicates by key | **no** | `BaseChatMesh.cpp:942` |

The 48 inheriting envs are why this must not be implemented as a list of env names: a
hand-kept list cannot see them, and would be wrong the first time a board is added.
That is the same failure mode that left 164 released envs with no web-flasher entry
earlier the same day (#2790).

## 2. Why first-boot-only is correctness, not caution

`MyMesh.cpp:2900` already records this for the badge path, and it applies identically
here. `loadChannels()` writes its slots through `setChannel()` and never advances
`num_channels`, which counts only what `addChannel()` put there. So on a radio that
already holds channels, **both** orderings corrupt the list:

- Seed before the load, and the seeds survive in the slots past the stored ones — the
  list grows at every flash.
- Seed after it, and `addChannel()` appends at a stale `num_channels` of 1, landing on
  top of a channel the user chose.

The existing guard is `const bool had_stored_channels = _store->hasChannels()`, taken
**before** `loadChannels()`. The new seeding reuses that same flag. No new mechanism.

## 3. The defect this would introduce if written naively

`addChannel()` appends blindly at `num_channels` with no key check
(`BaseChatMesh.cpp:942-956`). The QCC badge is a companion build with a 40-slot table
and no `OFFBAND_OBSERVER`, so **by rule 5 it is in scope** — and its preflash table
already contains `#test`, `#echo` and `#offband`.

Seeding both tables without a key check therefore produces **two slots holding the same
key** for three of the four channels. That is precisely the failure
`src/helpers/gui/ConferenceJoin.h` was written to prevent on the GUI join path, and its
header says why it matters: every way to get it wrong is silent on screen — "an
overwritten channel, a second copy of one, a list that reorders."

### The rule that fixes it

**A channel whose key is already held is never added again.** Seeding order:

1. `Public` (unchanged, slot 0).
2. The variant preflash table, if the build has one (badge only) — unchanged, so the
   badge's documented order and slot positions are preserved exactly.
3. The default set, in table order, skipping any key already held.

On the badge that means `#test`, `#echo` and `#offband` are recognised as held and
skipped, and only `#bot` is added, after the badge's own seven. **A fresh badge gains
`#bot` and nothing else, and no existing slot moves.** That is a deliberate consequence
of rule 5, called out here rather than discovered later.

On every other in-scope board there is no preflash table, so the four land directly
after `Public` in their own order.

## 4. Design

### New file: `src/helpers/DefaultChannels.h`

Header-only, no Arduino, no crypto, so the native suite walks it.

- The table: name (with `#`), the base64 key, and the tune as stored.
- `kDefaultChannelCount`.
- `defaultChannelsApply(...)` — the capability predicate as a `constexpr`, so it is
  testable rather than only an `#if`.
- `defaultChannelSkip(...)` — pure: given the keys currently held, whether an entry is
  already present. Inline, so there is no `.cpp` and therefore no link dependency on
  any build.

**It does not reuse `src/helpers/gui/ChannelAdd.h`.** `findChannelByKey` is an
out-of-line symbol in `src/helpers/gui/ChannelAdd.cpp`, and the core companion seed
path must not depend on a `gui/` translation unit — on a non-GUI companion build that
is a layering inversion and a potential link failure. The duplicated logic is a few
lines of `memcmp`; the dependency would be permanent.

Keys are stored base64 because `addChannel()` takes base64, and re-derived from the
name for the held-check. A test proves the two agree, exactly as
`test_channel_key`'s `ConferenceTable` test already does for the badge table.

### Changed: `examples/companion_radio/MyMesh.cpp`

One new block after the existing `OFFBAND_PREFLASH_CHANNELS` block, guarded:

```c
#if defined(MAX_GROUP_CHANNELS) && MAX_GROUP_CHANNELS > 8 && !defined(OFFBAND_OBSERVER)
```

Inside, the same `if (!had_stored_channels)` guard, then the skip-if-held loop and
`saveChannels()`.

`MAX_GROUP_CHANNELS` is already `#ifdef`-guarded at `src/helpers/BaseChatMesh.h:85`, so
a build that does not define it has no channel array at all and the `defined()` term
handles it.

## 5. Test plan

Positive and negative, per the standing rule.

| Test | Asserts |
|---|---|
| `DefaultChannels, EveryStoredKeyIsTheKeyOfItsName` | each base64 key equals `hashtagChannelKey(name)` |
| `DefaultChannels, AWrongKeyWouldBeCaught` | the check above can fail |
| `DefaultChannels, TheSetIsExactlyTheFourRuled` | names and order, so a silent addition fails the build |
| `DefaultChannels, NoRegionalChannelIsInTheSet` | `#okimesh`, `#queencitycon`, `#qcchhv`, `#qcchams` absent — rule 2 pinned by test |
| `DefaultChannels, HeldKeysAreSkipped` | an entry already in the slot list is not re-added |
| `DefaultChannels, TheBadgeTableOverlapsAndIsSkipped` | against the real badge table: three skipped, `#bot` added |
| `DefaultChannels, SilenceIsAChoiceNotAnAbsence` | `#test`/`#echo` carry the silent tune, distinct from "unset" |
| `Threshold, ATableOfEightSeedsNothing` | the boundary at 8, pinned — rule 5 |
| `Threshold, ATableOfNineSeeds` | the other side of the boundary |
| `Threshold, AnObserverSeedsNothing` | rule 4 |

A host test cannot see a preprocessor `#if`, so `defaultChannelsApply(table_size,
is_observer)` carries the same condition as a `constexpr` and the `#if` is written in
terms of it being true. The two cannot drift without the test failing.

## 6. Out of scope

- Raising any board's `MAX_GROUP_CHANNELS`. The observer cap buys heap against
  `OFFBAND_TLS_HEAP_FLOOR_BYTES` and its own comment says not to raise it without
  re-measuring. Nothing here touches it.
- Any change to the badge preflash table, the Experimental switch, or the conference
  channel set.
- Migrating radios already in the field.
- The 2.0.0 release. This lands after it.
