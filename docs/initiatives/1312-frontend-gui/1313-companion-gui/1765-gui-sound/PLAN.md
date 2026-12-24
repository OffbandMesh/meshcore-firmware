# Epic PLAN: the badge's sound system on the companion GUI

| | |
|---|---|
| **Epic** | [#1765](https://github.com/OffbandMesh/meshcore-firmware/issues/1765) · Citadel `Crosswire-h3z` |
| **Serves** | Feature #1313, the on-device companion GUI ([its plan](../PLAN.md)), under Initiative #1312. |
| **Plan task** | [#2612](https://github.com/OffbandMesh/meshcore-firmware/issues/2612) (this plan; outside the grant chain) |
| **Build chain** | S0 [#2613](https://github.com/OffbandMesh/meshcore-firmware/issues/2613) → S1 [#2614](https://github.com/OffbandMesh/meshcore-firmware/issues/2614) → S2 [#2615](https://github.com/OffbandMesh/meshcore-firmware/issues/2615) → S3 [#2616](https://github.com/OffbandMesh/meshcore-firmware/issues/2616) → S6 [#2617](https://github.com/OffbandMesh/meshcore-firmware/issues/2617) → S7 [#2618](https://github.com/OffbandMesh/meshcore-firmware/issues/2618) |
| **Status** | For the owner's approval by merge. The §9 rulings were given on 2026-12-24. |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-24 |

## At a glance

- **What:** the V4 TFT GUI and the R8 GUI play every sound through the shared tune engine the badge and the T1000-E use, and get a Settings → Sounds screen.
- **Why now:** the owner asked on 2026-12-13 whether the buzzer works on the GUI, and whether the client's sound settings reach it. Mostly they do not. The GUI was built with its own buzzer calls and never joined the engine.
- **How:** first a check that fails any UI family with a buzzer that does not play through the engine. Then the GUI moves onto the engine, with no screen change. Then the Settings → Sounds screen, designed first. Last, a bench on WR2 and WR8.
- **Done when:** on WR2 and WR8, tunes chosen in the client and on the device are heard, the mute crosses both ways, and the check guards it in CI.

## 1. Diagnosis

Tags: [read] means read in source; [verified] means observed on hardware.

| # | Finding | Evidence |
|---|---|---|
| 1 | The GUI hard-codes three melodies in `ui-gui/UITask::notify()`: DM, channel message and ack. | [read] `ui-gui/UITask.cpp` `notify()` |
| 2 | `ui-gui` does not hold a `ToneEngine`, so `toneEngine()` returns null. `MyMesh.cpp` advertises `OFFBAND_CAP2_TUNES` only when it is non-null, so the client hides tunes for the GUI boards. | [read] `MyMesh.cpp` capability writer; `AbstractUITask` default |
| 3 | `ui-gui` does not override `notifyChannel()`, so a channel's own tune (#1523) is dropped. | [read] `ui-gui/UITask.h` |
| 4 | Custom slots, auditions and pushed tunes reach only UIs that hold the engine. | [read] `ToneEngine.h` `feedSlot` / `preview` |
| 5 | Only the buzzer mute crosses today (`applyBuzzerMute`, #510). | [read] `ui-gui/UITask.cpp` |
| 8 | Whether a channel message alerts at all is decided in the mesh layer before `notifyChannel()` is called: on GUI builds it already requires notifications on, Channel messages on and the channel's own mode (All / Mentions / Off). Only the sound moves to the UI. | [read] `MyMesh.cpp` (`alert` before `notifyChannel`) |
| 9 | Today `notify()` ignores room messages, new contacts and sent. `toneEventFor()` maps all three, and their defaults are silent (`Tunes.h`). | [read] `ui-gui/UITask.cpp` `notify()`; `ToneEvents.h` |
| 6 | `ui-orig` (T1000-E, #1957) and `ui-new` (badge) show the wiring to follow: `_tones.begin(&buzzer, dataStore, prefs)`, `toneEventFor()` → `playEvent()`, `notifyChannel()` → `playChannel()`. | [read] `ui-orig/UITask.cpp` |
| 7 | Both GUI builds define `PIN_BUZZER`: GPIO6 on the V4 TFT (since #1451, taken from wadamesh's map) and GPIO4 on the R8. Sound on WR2 has never been heard on Offband. | [read] variant inis; [unverified] on hardware |

## 2. Scope

**In:** S0–S3 and S6–S7 below, for the `heltec_v4_tft_companion_radio_ble_gui` and `heltec_v4_r8_tft_companion_radio_ble_gui` builds and their diag variants.

**Ruled later by the owner, 2026-12-24** (§9). Each will be its own later Epic under #1313:

- custom tunes typed on the device (#1413)
- the T-Deck's I2S speaker (#1763)
- sound files from the SD card (#1763's tester ask)

**Out:** the GUI's client screen settings (`clientScreenSettings()`). It is the same kind of gap, but for screens, not sound, and will be filed as its own issue.

## 3. Tasks

**The rule this Epic enforces:** a UI that owns a buzzer plays every event through the one `ToneEngine`, and implements `toneEngine()` and `notifyChannel()`. A check enforces it, so a fifth UI family cannot repeat this.

| Task | Content | Diagnosis |
|---|---|---|
| **S0** [#2613](https://github.com/OffbandMesh/meshcore-firmware/issues/2613) | `scripts/check_tone_engine_wired.py` reads `platformio.ini` and the variant inis to find every env that builds a `ui-*` family with `PIN_BUZZER`, diag envs included. For each family found, it fails unless the family's `UITask.h` holds an `offband::ToneEngine`, `toneEngine()` is an `override` returning it, and `notifyChannel()` is an `override` whose body calls `playChannel`. A family with no buzzer env is not checked. It fails on today's `ui-gui` before S1, and positive and negative fixtures run in CI. A host test pins the event defaults to the GUI's three melodies today (Chime, Kerplop, Tick, each checked against the literal `notify()` plays now) and pins room, new-contact and sent to silent, so S1 changes no sound nobody chose. | 2, 3 |
| **S1** [#2614](https://github.com/OffbandMesh/meshcore-firmware/issues/2614) | `ui-gui` plays through the engine, wired as `ui-orig` is. `notify()` maps each event through `toneEventFor()`. `playTriggerTune()` returns `playId(kTuneTrigger, Trigger) == TonePlay::Played`. The GUI's gates are kept and applied first: notifications on gates every message event (DM, room, new contact), and Direct messages on also gates DMs. Ack and sent are feedback, not notifications, and are not gated, matching ack today. `notifyChannel()` adds no gate of its own, because the mesh layer has already decided (finding 8). **Behavior change, on purpose:** room, new-contact and sent stay silent by default but become settable from the client, as on the badge (finding 9). The boot, shutdown and node-found chirps are not tune events and stay as they are. No screen changes. | 1–6, 8, 9 |
| **S2** [#2615](https://github.com/OffbandMesh/meshcore-firmware/issues/2615) | Mockups of Settings → Sounds (a tune per event with a preview) and a channel's tune in its menu (#1523). Owner's yes before S3. | 3 |
| **S3** [#2616](https://github.com/OffbandMesh/meshcore-firmware/issues/2616) | Settings → Sounds, built to S2, writing through the same `setEventTone` / `listed()` path the client uses. | 2 |
| **S6** [#2617](https://github.com/OffbandMesh/meshcore-firmware/issues/2617) | Epic verification on WR2 and Strycher-WR8, with the owner. Starts with a boot chirp on WR2. The channel-tune check needs a second radio sending on a channel the board has a tune set for. This is the TEST task, and it stays open through the push. | 7 |
| **S7** [#2618](https://github.com/OffbandMesh/meshcore-firmware/issues/2618) | Push, the Epic PR, and merge. | — |

Each build task leaves host tests in CI and gets a Gemini review, recorded on its issue, before it closes.

## 4. Order and dependencies

S0 → S1 → S2 → S3 → S6 → S7. S2 (design) can run beside S1.

- **S1** edits `ui-gui/UITask.{h,cpp}`. SilverWaterfall's #2605 changes one line of `UITask.cpp`, so S1 starts after that lands or its reservation lapses (Agent Mail, 2026-12-24).
- **S3** edits `ui-gui/SetupScreens.cpp` and `ChannelScreens.cpp`. #2610 and #2605 both touch them, so S3 waits for both to merge.
- Files are reserved and announced on Agent Mail before each edit.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Running S0–S7 as written, in order, without a go per task | The autonomous chain after agreement |
| **Merges** | 1: the Epic PR (S7) | One branch, one PR. This plan's own PR merges as the approval and uses no budget. |
| **Epic verification** | The owner: his bench result in S6 | Sound is judged by ear on the device |
| **Owner steps during the run** | The S2 mockups' yes; the S6 bench | Design and hardware are his |
| **Stops** | At S2 for the mockups' yes; at S6 for the bench | Everything else runs back to back |
| **Flash** | Not in the grant: one go per flash, naming the device | The bench uses two devices, and a flash budget covers one device only (`grant.py`). WR2 and WR8 each get their own go. |

```grant-terms
{
  "epic_chain": [1765],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 1, "basis": "One PR for Epic S (#1765), carrying S0-S3 and closed out by S7 (#2618). This plan's own PR merges as the approval and uses no budget." },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

168 hours is the most a grant allows. The clock starts at the mint, not the merge. If S3 is still waiting on #2610 and #2605, mint once they have landed, so the week covers the run.

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| S1, an event with no tune mapping | `toneEventFor()` returns false (`none`) | Plays nothing, as `ui-orig` does. Room, new-contact and sent map but default to silent (`Tunes.h`), and S0 pins that. |
| S1, a channel with no stored tune | `kChannelTuneUnset` | `playChannel()` resolves to the channel event's effective tune (`resolveChannelTune`), as on the badge |
| S1, an engine tune refused as busy | `playId` returns `RefusedBusy` | Dropped, as on the badge: the higher-priority tune keeps playing |
| S6, WR2 silent at boot | Whether the pin, the part or the mute is the cause | Stop and report with the capture. No theory is tested on the owner's ear. |

## 7. Verification

- **Unit (CI):** S0's check with its fixtures, the default-tune test, and S1/S3 host tests. The native suite and config-lint stay green.
- **Build (CI):** the full `ci-green` matrix on the Epic PR.
- **Hardware (S6):** the checks listed on #2617, heard and recorded on both boards.

## 8. Done when

- [ ] S0's check guards every UI family with a buzzer, in CI.
- [ ] The client offers tunes for both GUI builds.
- [ ] On WR2 and WR8, an event tune and a channel tune set from the client are heard.
- [ ] The buzzer mute (`applyBuzzerMute`) set from the client silences the device, and the mute set on the device shows in the client. This crosses today, so it is a regression check.
- [ ] With "Direct messages" off, a DM makes no sound.
- [ ] Settings → Sounds matches the approved mockups, and its changes show in the client.
- [ ] The Epic PR is merged.

## 9. Your choices

| # | Choice | A | B | Recommended | Owner |
|---|---|---|---|---|---|
| 1 | Custom tunes typed on the device | In this Epic | A later Epic | ⭐ B | **Later** (2026-12-24) |
| 2 | The T-Deck's I2S speaker | In this Epic | A later Epic | ⭐ B | **Later** (2026-12-24) |
| 3 | Sound files from the SD card | In this Epic | Out; its own issue if wanted | ⭐ B | **Later**: a later Epic, not out (2026-12-24) |

## 10. Review

Gemini (`gemini-3.8-flash`, 2026-12-24) reviewed this plan against `ToneEngine.h`, `ToneEvents.h`, `Tunes.h` and both `UITask` files. It ran twice: the first run truncated at its output ceiling, and the second used `--thinking low`. Disposition:

| Finding | Disposition |
|---|---|
| Moving channel sound to `notifyChannel()` bypasses notifications-on and the channel's own mode | **Rejected**: the mesh layer checks all three before it calls `notifyChannel()` on GUI builds (finding 8) |
| Room, new-contact and sent become able to sound | **Accepted**: stated in S1 as an intended change, gated by notifications-on |
| A text-only guard can be satisfied by a stub | **Accepted**: S0 now scopes the check by env and names the exact overrides and call it requires, with negative fixtures |
| The mute criterion is ambiguous | **Accepted**: §8 names `applyBuzzerMute` and calls it a regression check |
| The channel-tune check needs a sender | **Accepted**: S6 names a second radio |
| `playTriggerTune()` must return whether it played | **Accepted**: S1 states the return |
| `RefusedBusy` is unhandled | **Accepted** as a §6 row: dropped, as on the badge |
| Null `DataStore` at boot | **Not adopted**: `ui-gui` passes the same `MyMesh::_store` that `ui-orig` and `ui-new` already pass, so this adds no new risk |
| The node-found chirp bypasses the engine | **Not adopted**: it is not a tune event, and it still goes through the same buzzer's priority rules |
| The grant clock runs while S3 waits | **Accepted**: §5 says to mint after #2610 and #2605 land |
