# Feature PLAN: MeshTracker X1 alerts

| | |
|---|---|
| **Feature** | [#2854](https://github.com/OffbandMesh/meshcore-firmware/issues/2854) · Citadel `Crosswire-bbt` |
| **Epic** | [#2855](https://github.com/OffbandMesh/meshcore-firmware/issues/2855) · Citadel `Crosswire-qr8` · branch `epic/2855-x1-alerts` |
| **Serves** | Standalone. Follows the X1 bring-up, Feature [#2739](https://github.com/OffbandMesh/meshcore-firmware/issues/2739). |
| **Status** | Draft for review. Merging this plan's PR (task [#2856](https://github.com/OffbandMesh/meshcore-firmware/issues/2856)) is the owner's approval. |
| **Owner** | Strycher |
| **Last updated** | 2026-12-29 |

## At a glance

On the owner's X1, with the notify scope set to Self, the buzzer correctly stays quiet on channel traffic, but the vibration motor fires on every channel message. The motor is wired around the notify decision, it has no reachable off switch, and the X1's builds also lack the alert features the T1000-E has. The X1 is close kin to the T1000-E, so it should behave the same way.

This plan does four things:

- makes vibration follow the same notify decision as sound
- gives the X1 the T1000-E's tune engine and its tone for a send from the client
- adds one device-level **alert output** setting: tune + vibe, tune only, vibe only, or off
- adds a button action that cycles that setting (absorbs [#658](https://github.com/OffbandMesh/meshcore-firmware/issues/658))

There is one Epic and one PR. The code waits for SP0 ([#2800](https://github.com/OffbandMesh/meshcore-firmware/issues/2800)), which is rewriting the same "has sound" gates.

## 1. Diagnosis

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | Vibration ignores every notify setting. `UITask::newMsg()` calls `vibration.trigger()` unconditionally. `MyMesh` calls `newMsg()` for every channel message after the notify decision and regardless of it. | [verified: `examples/companion_radio/ui-orig/UITask.cpp:172-174`; `examples/companion_radio/MyMesh.cpp:2084-2095`, at `ff251e13`] [verified: owner on the bench, 2026-12-29: vibrates on every message with the scope set to Self, master and channels checked] | The defect. A1 and A2 fix it. |
| 2 | Sound already follows the decision. A channel alert goes through `channelMsgShouldNotify()` and then `notifyChannel()`. A DM sounds unless the scope is None. | [verified: `MyMesh.cpp:2084-2086`, `:1676-1678`, `:1543`] | Vibration should hang off the same calls, not get a parallel rule. |
| 3 | The motor's own mute, `vibe_quiet`, is a saved key with no writer: no 0xC5 sub-code, no CLI key, no button action. | [verified: `NodePrefs.h:59`, `:161` (`def("vibe_q", ...)`); the only reader is `ui-orig/UITask.cpp:64`; no writer anywhere in `examples/` or `src/`] | A3 replaces it with the alert-output setting, which a client can reach. |
| 4 | The X1 motor sits behind a DRV2605 haptic driver, not `PIN_VIBRATION`. `trigger()` honors only its quiet flag and a 5 s cooldown. | [verified: `src/helpers/ui/DRV2605Vibration.h`; `variants/meshtracker_x1/platformio.ini:86-87`, `:118-119`] | "Has a motor" means `HAS_DRV2605` (or `PIN_VIBRATION`). The cooldown stays, so a burst of messages vibrates once per 5 s. |
| 5 | The X1 companion envs lack `OFFBAND_UI_ORIG_TUNE_ENGINE` (#1957) and `OFFBAND_SENT_TONE_ON_CLIENT_SEND` (#1958). The T1000-E sets both. | [verified: `variants/meshtracker_x1/platformio.ini:72-132`; `variants/t1000-e/platformio.ini:109-111`, `:144-146`] | No tunes chosen from the client, no per-channel tune and no send tone on the X1. A5 sets both. |
| 6 | The two X1 envs are among eight ui-orig envs that #2622 lists as building the engine out. `check_tone_engine_wired.py` holds a family-level `ui-orig:compiled-out` exception for them. #2622 has no owner, and its parent Epic #1765 is closed. | [verified: #2622 body; `scripts/check_tone_engine_wired.py` `KNOWN_GAPS`; board Agent field empty] | A5 takes the two X1 envs. #2622 keeps the other six and the exception, which can't be removed until all eight are on the engine. Agreed on Agent Mail with the #2622 author (msg 2072). |
| 7 | The tune engine and send tone cost the X1 BLE companion 1,520 bytes of flash and 264 bytes of RAM: flash 424,104 → 425,624 of 708,608 (59.9% → 60.1%), RAM 176,916 → 177,180 of 248,832 (71.1% → 71.2%). | [verified: `pio run -e MeshTracker_X1_companion_radio_ble` without and then with `-D OFFBAND_UI_ORIG_TUNE_ENGINE -D OFFBAND_SENT_TONE_ON_CLIENT_SEND`, at `ff251e13`, 2026-12-29] The USB env was not measured. | Whatever #1957's opt-in reason was, flash and RAM aren't a reason on the X1. |
| 8 | Caps byte 2 is full. New capabilities are tags in the 0xC5 0x1C advert (#1994). Next free tag: 0x0B. Next free 0xC5 sub-code: 0x26. | [verified: `OffbandConfigProtocol.h:711-718`, `:444`, `:488`] [verified: `check_wire_allocations.py` on 542 refs and worktrees, 2026-12-29: no claim on either] | A3 uses tag 0x0B and sub-codes 0x26/0x27. Allocation is merge-ordered, so A3 renumbers at rebase if another effort lands first, and the wire check proves it. |
| 9 | The button-action mask is a `uint8_t` with five actions in use, so action 5 fits. The client decodes only the actions it knows: an unknown code returns null from `ButtonAction.fromCode()` and never appears in `availableActions`. | [verified: `MyMesh.cpp:4197-4219`; `NodePrefs.h:339-344`; OffbandMesh/meshcore-client `lib/connector/offband_device_ui.dart:183-200`, `:369-375`] | The new action and the new setting both stay invisible until the client is updated. Part of the bench step waits on the client counterpart (section 4). |
| 10 | On `firmware-base` the companion CLI is the rescue console only: `set pin`, `rebuild`, `erase`, `ls`, `cat`. Epic [#2186](https://github.com/OffbandMesh/meshcore-firmware/issues/2186) (BlackFinch, unpushed, 15 commits ahead) changes that. It gives the companion a real CLI, reachable from the client through `CMD_RUN_CLI_COMMAND` (66), and the CLI asks key providers on `ConfigDispatch` first. No provider on that branch claims a notify key, so after #2186 the companion CLI still can't reach the notify scope or this setting. | [verified: `MyMesh.cpp:5775-5900` on base; `epic/2186-cli-alignment` at `70effced`: `src/helpers/cli/`, `src/helpers/config/ConfigDispatch.h`, no `notify` in `src/helpers/cli/*.cpp`; Agent Mail msg 1600] | A9 adds `notify.scope` and `notify.output` as CLI keys, on one setter shared with the 0xC5 handlers, coordinated with BlackFinch (msg 2074). |
| 11 | Events: `sent` and `ack` go through `notify()` like arrivals. ui-new already excludes `sent` from vibration (#1419). | [verified: `ToneEvents.h:14-26`; `MyMesh.cpp:4762-4766`, `:4806-4808`; `ui-new/UITask.cpp:1234-1249`] | Vibration runs only for `contactMessage`, `channelMessage` and `roomMessage`. Not for `newContactMessage`, `ack` or `sent`. |
| 12 | SP0 ([#2800](https://github.com/OffbandMesh/meshcore-firmware/issues/2800), Epic Speaker #2720) replaces `PIN_BUZZER` with `OFFBAND_HAS_SOUND` as the "has sound" switch, in `MyMesh.cpp`, every `ui-*/UITask.*`, `OffbandConfigProtocol.h` and every variant ini, with a new `check_sound_switch.py`. | [verified: Agent Mail msg 2057 from FoggyCreek, 2026-12-29; #2800 open] | This Epic's code starts after SP0 lands and reads `OFFBAND_HAS_SOUND`. Sequencing agreed on Agent Mail (msg 2071). |

## 2. Scope

**In:**

- The alert path for ui-orig, the UI the X1 and T1000-E companions run.
- The alert-output setting and its protocol.
- The cycle-alert button action.
- The X1 companion envs' tune flags.
- Tests, checks and the user manual.

**Out:**

- The X1 green LED ([#2819](https://github.com/OffbandMesh/meshcore-firmware/issues/2819), waiting on an owner ruling).
- GPS power save on the X1.
- The GAT562 Mesh Watch13. It runs ui-new and keeps `PIN_VIBRATION` commented out; its bring-up is [#2826](https://github.com/OffbandMesh/meshcore-firmware/issues/2826). The rule in A1 is UI-agnostic, so ui-new can adopt it later without a new design.
- The other six #2622 envs.

**The setting, as ruled (owner, 2026-12-29):**

| Value | Name | An alert that the scope and channel modes allow |
|---|---|---|
| 0 | Tune + vibe (default) | sounds and vibrates |
| 1 | Tune only | sounds |
| 2 | Vibe only | vibrates |
| 3 | Off | nothing |

- **It is device-level, beside the master notification switch.** It is never per channel. Tunes and scope stay per channel.
- **It decides how an alert is delivered, never whether.** Off leaves the scope, the channel modes and the tunes unchanged, so switching back restores them.
- **On a board with only one output, the value maps to what exists.** The T1000-E has no motor: tune + vibe and tune only both sound, and vibe only and off are silent. Those boards don't advertise the setting at all (A3), so a client never offers them the choice. The mapping only matters for a value carried over in `prefs.json`.
- **A board with neither output doesn't advertise the setting either.**

## 3. Epic

### Epic (#2855): X1 alerts — branch `epic/2855-x1-alerts`

| Task | Pts |
|---|---|
| **A0 · Measure the tune engine on the X1:** done for the BLE companion before this PR (finding 7). The USB env is measured in A7. | 0 |
| **A1 · The rule:** a pure header, `src/helpers/ui/AlertOutput.h`: `offband::alertDelivery(output, event, has_sound, has_motor) -> {sound, vibrate}`. Vibration is false for every event except the three arrivals (finding 11). Out-of-range output reads as the default. Host tests (`test/test_alert_output/`): each value, each event, each hardware combination. Positive: an arrival under Vibe only vibrates and doesn't sound. Negative: `sent` and `ack` never vibrate under any value; Off delivers nothing; a board with no motor never vibrates. | 2 |
| **A2 · Vibration on the alert path:** remove `vibration.trigger()` from `UITask::newMsg()`; `newMsg()` keeps its display work.<br><br>ui-orig's `notify()` asks `alertDelivery()` on both branches: the tune-engine branch and the fixed-melody branch. It then calls the tone path and `vibration.trigger()` as the rule says. The tone path stays as it is today when sound is allowed. The vibration call sits outside the sound guard (`#if OFFBAND_HAS_SOUND` after SP0, `#if PIN_BUZZER` today), so a board with a motor and no buzzer still vibrates.<br><br>`notifyChannel()` is overridden only on the tune-engine branch (`ui-orig/UITask.h:87`). On the fixed-melody branch, channel alerts arrive through `AbstractUITask::notifyChannel()`, which forwards to `notify(channelMessage)` (`AbstractUITask.h:74`). So both branches reach the one decision in `notify()`, and the tune-engine override calls the same helper.<br><br>The result: a channel message on Self or None never reaches the motor, because no notify call happens (finding 2).<br><br>**Negative check:** a source check, in config-lint or its own script with a test, fails if any `ui-*/UITask.cpp` `newMsg()` body calls `vibration.trigger(`, or if a `vibration.trigger(` call is not preceded by an `alertDelivery(` result in the same function. The scope decision itself is already host-tested (`test/test_channel_notify`, `test/test_notify_scope`); this check guards the wiring that let the defect through. | 2 |
| **A3 · The setting:** a `NodePrefs` member `alert_output` (default 0) as serializer key `alert_out`. `vibe_quiet` and its key are removed; a `prefs.json` that still carries `vibe_q` loads without it. 0xC5 `ALERT_GET 0x26 -> [0xC5][0x26][value]` and `ALERT_SET 0x27 [value] -> [0xC5][0x27][stored value]`, with the stored value re-read rather than echoed. An out-of-range value returns `ERR_MALFORMED`. Persist on change, apply always: the same rule as the scope SET at `MyMesh.cpp:4152-4194`. **The setting never touches the drivers' own mute** (`buzzer.quiet()`, `vibration.quiet()`). It is applied only through `alertDelivery()` at `notify()`. Muting the buzzer driver for Off or Vibe only would also silence the power-off chime and the button confirmations (R1, R2), which must still play. The buzzer driver's mute stays owned by the scope, as today. Advert tag `OFFBAND_INFO_TAG_ALERT_OUTPUT 0x0B`, length 0, emitted only when the board has both sound and a motor. The tag is added through `src/helpers/OffbandInfoPlan.h`, the advert's single writer, not as a hand-written emit. The SET's work (validate, persist on change, apply always, return the stored value) is one function, `MyMesh::setAlertOutput()`, so A9's CLI key and the 0xC5 handler can't drift. The scope's SET logic moves into a matching `setNotifyScope()` for the same reason. On a board without it, GET and SET return `ERR_UNSUPPORTED_ACTION`. The contract doc (`docs/offband_info_frame_contract.md` §5) gets the tag. Host tests for the handler: GET and SET round-trip and survive a prefs reload; out-of-range rejected; unsupported on a sound-only build; the tag present and absent accordingly. | 3 |
| **A4 · Cycle-alert button action (#658):** `OFFBAND_UI_ACTION_CYCLE_ALERT 5`, `OFFBAND_UI_ACTION_COUNT 6`. It is in the matrix mask only where the A3 tag is, and a SET of it elsewhere returns `ERR_UNSUPPORTED_ACTION`. No default assignment changes; long press stays fixed. The cycle runs 0 → 1 → 2 → 3 → 0, saves, and confirms per ruling R1. A host test that the mask carries bit 5 only with both outputs, and a native test of the cycle order. | 2 |
| **A5 · Tune parity on the X1:** `OFFBAND_UI_ORIG_TUNE_ENGINE` and `OFFBAND_SENT_TONE_ON_CLIENT_SEND` on both X1 companion envs. `check_tone_engine_wired.py` already fails the family if the engine goes missing; A5 adds an X1 entry to its env scan, or a config-lint rule, so an X1 companion env without the engine fails CI even while the family-level `ui-orig:compiled-out` exception stands for #2622's six. Negative test: the check fails on a fixture env without the flag. | 2 |
| **A6 · User manual and changes record:** the alert-output setting, where it sits, and what the X1 does under each scope and output. The X1 page's alert section is updated, and there's a `docs/changes` entry. | 2 |
| **A7 · Epic verification:** the native suite; `check_wire_allocations.py`, `check_tone_engine_wired.py`, `check_client_reachable_settings.py` and `check_sound_switch.py`; builds of both X1 companion envs, both T1000-E companion envs and the full matrix; `ci-green` on the PR. | 1 |
| **A9 · CLI keys, coordinated with Epic #2186:** `notify.scope` (`all` / `self` / `none`) and `notify.output` (`tune+vibe` / `tune` / `vibe` / `off`). Values are words; the numbers are accepted too. Both call the A3 setters. **Whichever Epic merges second adds the provider:** if #2186 is on `firmware-base` first, this Epic registers a companion `notify.*` provider on its mechanism. If this Epic is first, it ships only the setters, and the provider follows on #2186 or a follow-up issue filed then. Key names and placement are settled with BlackFinch before code (Agent Mail msg 2074). Host tests: each word and number sets the stored value, an unknown word is an `ERROR:` reply that changes nothing, and `notify.output` on a board without the capability is declined. | 2 |
| **A8 · Bench run and OUTCOMES.md:** see section 4. The OUTCOMES.md beside this plan names the head commit the bench ran. | 3 |

**Client counterpart:** [OffbandMesh/meshcore-client#1479](https://github.com/OffbandMesh/meshcore-client/issues/1479):

- the alert-output control in the master notification settings, shown only when tag 0x0B is advertised
- `ButtonAction.cycleAlertOutput(0x05)`

The client's own agent builds it. The firmware needs nothing from it to merge.

## 4. Bench run on `meshtracker-x1-1` (A8)

The case is sealed, and the agent can't hear or feel the unit. So the diag build logs two things on every alert, and the agent checks the capture before asking the owner anything:

- the decision: event, scope, output, and whether sound and vibrate were chosen
- what the drivers did with it: `DRV2605Vibration::trigger()` logs fired, or suppressed with its reason (quiet, cooldown, driver not ready), and the tone path logs played or refused

The owner then confirms what he heard and felt against that record. A negative case such as "a channel message on Self is still" is proved first by the capture showing no trigger call, then by the owner.

**Part 1, needs only today's client:**

- Scope Self: a channel message is silent and still; a DM sounds and vibrates.
- Scope None: nothing.
- Scope All: a channel message does both.
- A send from the client plays the send tone and doesn't vibrate.
- A tune set from the client plays.

**Part 2, needs the client counterpart:**

- Each output value behaves as named.
- The value survives a reboot.
- The cycle-alert action, assigned to triple press, cycles and confirms.

If the client isn't ready when Part 1 passes, the owner chooses whether to merge on Part 1 and run Part 2 when the client ships, or to hold the PR.

## 5. Rulings for the owner to confirm

Each one has a default the plan builds with. Merging this plan accepts the defaults unless the PR review says otherwise.

| # | Question | Default |
|---|---|---|
| R1 | How do the button confirmations (scope cycle, alert cycle, battery beep) behave under Vibe only and Off? | They are not alerts. They sound under every value except Vibe only, where they become short vibration pulses: one, two or three by value, the way the scope cues use one, two or three notes. A headless board must confirm every state change (#509). |
| R2 | Does the boot tune follow the setting? | Yes. No boot tune under Vibe only or Off. The power-off chime still plays, because powering off outranks the setting, as it already outranks any tune (#2089). |
| R3 | Does a new contact (an advert from an unknown node) vibrate? | No. Only messages vibrate (finding 11). It still sounds if its tune is set. |
| R4 | `vibe_quiet` is removed rather than kept beside the new setting. | Removed. It has never been reachable, and two mutes for one motor is the drift this plan fixes. |

## 6. How the chain runs

1. The owner merges this plan PR, then mints the grant below.
2. Wait for SP0 (#2800) to merge, then branch `epic/2855-x1-alerts` from `firmware-base`. Settle the A9 key names and placement with BlackFinch before A9's commit. This Epic doesn't wait for #2186: A9's two branches cover either order.
3. A1 → A2 → A3 → A4 → A9 → A5 → A6, one commit per task (A9 is the provider or only the setters, by which Epic merged first), each with its tests. A Gemini review of the full diff, findings answered, cost reported.
4. A7. Push, open the Epic PR, CI monitor on.
5. A8 Part 1 on the bench. Part 2 when the client counterpart ships, or per the owner's choice in section 4.
6. OUTCOMES.md on the same PR. The owner verifies and merges.

## 7. Review record

Gemini (`gemini-3.8-flash`, thinking low) reviewed this plan against `ui-orig/UITask.cpp` and `.h`, `NodePrefs.h`, `ToneEvents.h`, `AbstractUITask.h` and the DRV2605 driver, 2026-12-29, for $0.0269.

| # | Finding | Disposition |
|---|---|---|
| 1 | The `def("vibe_q", ...)` citation should be line 189, not 161. | Rejected. It is line 161 in this tree (`grep -n vibe_q`, at `ff251e13`). |
| 2 | On the fixed-melody branch, `notifyChannel()` isn't overridden and `notify()` sits inside `#if PIN_BUZZER`, so the A2 wording could leave channel vibration unwired. | Accepted. A2 now says where the decision lives on each branch and that the vibration call sits outside the sound guard. |
| 3 | Removing `vibe_q` breaks no `prefs.json`. | No change needed. |
| 4 | If the setting muted the drivers, the power-off chime and button confirmations would go silent under Off. | Accepted. A3 now says the setting never touches the drivers' mute. |
| 5 | No test guards the path from a channel message to the motor. | Accepted. A2 adds a source check on the wiring; the scope decision already has host tests. |
| 6 | The agent can't verify a sealed unit by ear. | Accepted. Section 4 now logs what the drivers did, not just the decision. |

## 8. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | The Epic: build, test, flash `meshtracker-x1-1` within the budget, open the PR, and merge it after you verify it. | One Epic, one PR. |
| **Merges** | 1, held to the end. | The plan PR is yours and outside the budget. |
| **Verification** | Owner: `dw-approve verify` on the Epic PR, after the A8 evidence is posted. | Hearing and feeling the alerts is the proof, and only the owner can do it on a sealed unit. |
| **Flash budget** | 3, on `meshtracker-x1-1` only: the diag BLE companion at the Epic head (1), one retry or a fix (1), and Part 2 if a later commit is needed (1). | App flashes over serial DFU, companion to companion. `prefs.json` is kept, so this isn't a wipe or a role swap. |
| **Owner steps** | The mint; listening and feeling during A8; the verify. | Everything else runs over USB. |
| **Stops** | Any build or test fails. A decision in the capture disagrees with what the owner heard or felt. The X1 doesn't boot after a flash. A budget runs out. | Each means an assumption here is wrong. Report and wait. |
| **Expiry** | 168 hours. | The code waits on SP0, and Part 2 waits on the client. |
