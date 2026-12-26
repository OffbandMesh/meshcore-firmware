# Feature PLAN: Seeed Wio Tracker L1 Pro 1W support

| | |
|---|---|
| **Feature** | [#2592](https://github.com/OffbandMesh/meshcore-firmware/issues/2592) · Citadel `Crosswire-77n` |
| **Serves** | Standalone. Board support for a new radio that Offband-testers already hold. |
| **Status** | Draft. Approved when this PR merges. |
| **Owner** | Strycher |
| **Last updated** | 2026-12-26 |

## At a glance

- **What:** Offband companion, then repeater, room server and sensor firmware for the Seeed Wio Tracker L1 Pro 1W.
- **Why now:** units are in testers' hands. No Offband image is safe on the board. The regular L1 images never power the radio, and they request full chip drive into a 1 W amplifier.
- **How:** Epic A brings up the companion with a hard drive cap of 12. Epics B and C add the other roles. Epic D tests everything on tester units.
- **Done when:** every role boots and passes its verification on a tester's 1W, the envs are in CI and the release list, and the user guide covers the board.

The owner has no unit. Every on-device check in this plan runs on an Offband-tester's board, from a diagnostic build the tester flashes themselves.

## 1. Diagnosis

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | The SX1262 and its amplifier sit behind a power switch: `LORA_PWR_EN` on P0.14 (D33) turns on a TPS62A03 3.3 V regulator that feeds the radio module. | [verified] Seeed system block diagrams; upstream MeshCore `variants/wio-tracker-l1-1w/variant.h:83-85` (`SX126X_POWER_EN LORA_PWR_EN`); Meshtastic `seeed_wio_tracker_L1_Pro_1W` variant | Without driving it, the radio never powers up. The L1 images don't drive it. Needs its own variant (A1). |
| 2 | The radio module is an SX1262 plus a Skyworks SKY66122-11 front end, rated to 30 dBm. | [verified] Seeed Dev Kit datasheet (SKU 100098816), spec table | Chip drive is amplified. The board default of `LORA_TX_POWER=22` (`variants/wio-tracker-l1/platformio.ini:14`) would overdrive it. |
| 3 | Seeed warns: "do not configure the SX1262 chip's transmit power to 14 dBm", because it can saturate the amplifier or collapse the supply. Seeed also says the default output is 30 dBm, and that output falls to 22 dBm at about 3.512 V. | [verified] Seeed product guide, page 2 | 14 is a known-bad drive. Anything below it is unmeasured. |
| 4 | Nobody has published a measured drive-to-output figure for this board. Upstream caps drive at 2 with no measurement or stated reason (`f312df71`). Meshtastic's 10-11 dB gain table is marked "TODO: verify against measured output". | [verified] upstream commit message; Meshtastic `src/configuration.h` | The cap of 12 is inferred (§3, A2). A tester's RF sweep replaces it. |
| 5 | Our firmware passes the TX setting straight to the chip. Every path ends at `RadioLibWrapper::setTxPower()` → `setOutputPower()` (`src/helpers/radiolib/RadioLibWrappers.cpp:56-57`). The radio's `begin()` receives `LORA_TX_POWER` (`src/helpers/radiolib/CustomSX1262.h:56`, `:61`), and RadioLib's `SX1262::begin()` applies it by calling the virtual `setOutputPower()`. | [verified] code read; RadioLib `src/modules/SX126x/SX1262.cpp` (`begin()` → `setOutputPower(cfg.power)`) and `SX1262.h:161` (`virtual ... override`) | One clamp in a radio-class `setOutputPower()` override covers boot and every runtime path. |
| 6 | The TX setting has four entry points, and they disagree. The companion app's command rejects values above `MAX_LORA_TX_POWER` with `ERR_CODE_ILLEGAL_ARG` (`examples/companion_radio/MyMesh.cpp:4911-4916`, `:6589`). CLI `set tx` saves any integer unchecked, with no range at all (`src/helpers/CommonCLI.cpp:1522-1525`). Prefs loading limits it to −9..30 (`CommonCLI.cpp:390`, `:500`) or −9..`MAX_LORA_TX_POWER` (`MyMesh.cpp:2755`). `MAX_LORA_TX_POWER` defaults to `LORA_TX_POWER` (`examples/companion_radio/MyMesh.h:97-98`). | [verified] code read | The owner's rule, "accept, save at the cap, report the cap", needs changes on the app and CLI paths (A2). |
| 7 | Pin map: Seeed's wiki table disagrees with upstream and Meshtastic on LoRa CS, MOSI, MISO, VDET, BAT_ADC and charge STAT. Seeed's block diagrams, captioned "Based on schematic V1.2", side with upstream and Meshtastic on every one. | [verified] diagrams read 2026-12-24; table in #2592 | Use the diagram pins. The first tester boot confirms them (A6, A7). |
| 8 | The nRF52 core calls `initVariant()` before it starts the loop task that runs `setup()`. Upstream's 1W `initVariant()` drives `VBAT_ENABLE` HIGH. SafeBoot runs from `setup()` (`examples/companion_radio/main.cpp:460`). | [verified] Adafruit nRF52 core `cores/nRF5/main.cpp`; upstream `variant.cpp:66-68` | The battery divider is already on when SafeBoot reads it. The env must leave `SAFEBOOT_VBAT_ENABLE_PIN` undefined, as the L1 does (#602): SafeBoot releases that pin to its inactive level after sampling (`src/SafeBoot.cpp`, `readVbatMillivoltsLight()`), which would switch the divider off. A reading below 1000 mV is taken as "no battery" and boot continues (`src/SafeBoot.cpp:921-927`, `kSafeBootMinPlausibleMv` in `src/helpers/SafeBootWake.h:125`), so a dead or wrong battery pin reading near 0 mV boots. Only a reading between 1000 mV and the 3400 mV sleep threshold sends the board back to sleep. |
| 9 | D5 is the amplifier's VDET detector input, not an RF switch. The RF switch is DIO2. | [verified] Seeed diagrams; upstream variant | D5 stays undriven. |

## 2. Scope

**In:**
- A `variants/wio-tracker-l1-1w/` variant with the diagram pin map and `LORA_PWR_EN` sequencing.
- Drive cap of 12 on every path, per owner ruling 1.
- Companion BLE and USB envs with `_diag` twins (Epic A). Repeater (Epic B). Room server and sensor (Epic C).
- CI matrix and `.github/release-envs.txt` entries, a `docs/changes` record, and a user-guide page with a warning not to flash L1 images onto the 1W.
- Diagnostic builds to testers through `diag-build.yml`, per owner ruling 4.

**Out:**
- The #1955 tune feature on this board (owner ruling 2).
- Upstream's per-transmit OCP check and its opt-in battery TX guard (`WIO_L1_1W_TX_GUARD`). Neither has a measurement behind it either. The tester sweep and the low-battery behavior Seeed describes (finding 3) decide whether either is needed. If so, it gets its own Epic.
- A measured drive-to-output table. It depends on whether a tester has an analyzer. It is filed as its own task when one does (§10).
- Detecting an L1 image on 1W hardware at runtime. The image can't tell which board it's on without powering the radio. The user guide warning covers it.

## 3. Epics

Each Epic ends with a verification task and gets one PR. Epic A is filed (#2596). Epics B, C and D are filed after this plan merges.

### Epic A: companion bring-up ([#2596](https://github.com/OffbandMesh/meshcore-firmware/issues/2596))

| Task | Pts |
|---|---|
| **A1 · Variant directory, pin map and `LORA_PWR_EN` sequencing ([#2597](https://github.com/OffbandMesh/meshcore-firmware/issues/2597)):** copy the L1 variant as a base and apply the diagram pins (finding 7). `LORA_PWR_EN` stays LOW until radio init (so it is LOW during a SafeBoot sleep), goes HIGH before radio init, stays HIGH while the radio is in use, and goes LOW at power-off. `VBAT_ENABLE` HIGH in `initVariant()`. No `SAFEBOOT_VBAT_ENABLE_PIN` (finding 8). D5 undriven. Checked by a build of every 1W env and a pin-map unit test against the diagram table. | 4 |
| **A2 · Drive cap of 12 ([#2598](https://github.com/OffbandMesh/meshcore-firmware/issues/2598)):** see "Drive cap design" below. Positive and negative native tests in CI. | 4 |
| **A3 · Boot beacon and charge STAT on the diag builds ([#2599](https://github.com/OffbandMesh/meshcore-firmware/issues/2599)):** `OFFBAND_BOOT_BEACON` on the `_diag` twins. The first boot prints the SafeBoot battery reading, the `LORA_PWR_EN` state, radio init status and the applied drive. The `_diag` builds also log the drive the radio class actually applies on every change, so a tester can see the clamp work, not just the saved setting. Charge STAT on P1.15. | 3 |
| **A4 · Envs, CI matrix and release list ([#2600](https://github.com/OffbandMesh/meshcore-firmware/issues/2600)):** `WioTrackerL1_1W_companion_radio_ble`, `WioTrackerL1_1W_companion_radio_usb` and their `_diag` twins. Add the release envs to `ci.yml` and `.github/release-envs.txt`. config-lint passes. | 3 |
| **A5 · Changes record and user guide draft ([#2601](https://github.com/OffbandMesh/meshcore-firmware/issues/2601)):** `docs/changes` entry. A user-guide page covering the board, the drive cap (with "12 is the chip setting, not antenna dBm"), and the warning against L1 images. | 3 |
| **A6 · Diag build to testers ([#2602](https://github.com/OffbandMesh/meshcore-firmware/issues/2602)):** dispatch `diag-build.yml` for the BLE `_diag` env. Send the tester the link and the test sheet (below). | 3 |
| **A7 · Epic A verification on a tester's 1W ([#2603](https://github.com/OffbandMesh/meshcore-firmware/issues/2603)):** the tester sheet's steps, all passing. | 3 |
| **A8 · Push, PR and merge Epic A ([#2604](https://github.com/OffbandMesh/meshcore-firmware/issues/2604))** | 1 |

#### Drive cap design (A2)

Owner ruling 1 (2026-12-26), as recorded on #2592: *"cap SX1262 drive at 12. Interim, until a tester's RF sweep replaces it with a measured table. Requests above 12 (including 20-22) are accepted, saved as 12, and reported back as 12, so the app shows what the radio actually uses."*

- **The invariant lives at the radio.** A 1W radio class overrides `setOutputPower()` and clamps to 12 before the chip sees it. That covers `begin()` at boot (finding 5) and every runtime path, so no caller can get past it, including ones added later.
- **Saving and reporting the cap:**
  - The 1W base env sets `-D LORA_TX_POWER=12` and `-D MAX_LORA_TX_POWER=12`. The companion app already reads its maximum from `CMD_DEVICE_QUERY` (`MyMesh.cpp:4537`), and prefs loading already limits to it (`MyMesh.cpp:2755`).
  - **Companion app command:** on the 1W, a value above 12 is saved as 12 and answered with OK, not rejected (choice 1).
  - **CLI `set tx`:** limits the value to −9..`MAX_LORA_TX_POWER` before saving. Today this path has no limit. `MAX_LORA_TX_POWER` defaults to 30 in `CommonCLI` when a board doesn't set it, the same range prefs loading already applies, so on other boards `set tx` now saves what a reboot would have loaded anyway. `get tx` then reports the saved 12. When the value was capped, the reply is "OK - capped at 12" (choice 2); otherwise it stays "OK". The reply must always start with "OK", because clients read that as success.
  - **Prefs loading in `CommonCLI`:** uses the same −9..`MAX_LORA_TX_POWER` range, so a 22 saved by other firmware loads as 12.
- **Tests (native suite, CI):**
  - Positive: −9, 0 and 12 pass through unchanged at the radio and in saved prefs.
  - Negative: 13, 14, 20, 22 and 30 reach the chip as 12, are saved as 12 and read back as 12. The radio-class clamp is also tested with the save paths bypassed.
  - CLI reply: `set tx 22` on the 1W answers "OK - capped at 12", and `set tx 10` answers "OK".
  - Other boards: a non-1W build's CLI still accepts 22 and answers "OK".

## 4. Order and dependencies

- A1 first: everything builds on the variant. A2 and A3 can follow in either order. A4 needs A1-A3. A5 runs alongside. A6 and A7 need A4.
- A2 touches shared files (`src/helpers/CommonCLI.cpp`, `examples/companion_radio/MyMesh.cpp`) that other work also touches. Reserve them on Agent Mail, and rebase onto fresh `firmware-base` before the PR.
- Epics B and C reuse A1 and A2 unchanged. The repeater and room server read TX power through `CommonCLI`, so A2's CLI clamp already covers them. Epic D needs A, B and C merged.

### Tester sheet (A6, A7)

Sent with the diag build. The tester does every step on their own unit.

1. **Back up first.** In the app, note the current firmware version and export contacts and settings.
2. Fit an antenna or a 50 Ω load before powering the board. Never transmit into an open port.
3. Flash: double-tap reset, then copy the UF2 from the diag-builds release onto the drive that appears.
4. Capture the first boot over USB serial. The beacon lines must show:
   - a battery reading that matches the battery (not near 0 mV, which SafeBoot treats as "no battery" and boots past)
   - `LORA_PWR_EN` high
   - radio init OK
   - an applied drive of 12

   If the applied drive is anything other than 12, unplug the battery and USB before anything transmits, and send the capture.
5. Pair the app and send an advert. A second node at a known distance reports the 1W's RSSI and SNR, and the 1W reports the other node's.
6. Run `set tx 22` from the CLI, then `get tx`. It must answer 12, and the serial log must show the radio applying drive 12. In the app, the TX power shows 12.
7. Send the capture and the numbers back.

**If the board won't boot** (SafeBoot read a battery value between 1000 and 3400 mV and went back to sleep): double-tap reset still opens the UF2 drive, because the bootloader runs before SafeBoot. Reflash the previous firmware and send the capture.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Epic A (#2596): build, test, open its PR, and send diag builds to testers. | Epics B-D are filed after this merges and come back for approval. |
| **Merges** | 1: Epic A's PR, after owner approval. | One PR per Epic. |
| **Epic verification** | Owner. The owner approves Epic A's PR after the tester results are posted on #2603. | The pass/fail evidence comes from tester hardware, not a command the merge hook can run. |
| **Owner steps during the run** | None required. Forwarding the diag link to testers is optional. | Testers flash their own units. |
| **Stops** | Any failing tester step in A7. Any drive above 12 observed anywhere. A build or test failure on any matrix env. | Each one means the plan's assumption is wrong. Report and wait. |
| **Flash** | None. The session flashes nothing. | The owner has no unit. Testers flash their own boards. |

```grant-terms
{
  "epic_chain": [2596],
  "chain": false,
  "verification": { "mode": "owner" },
  "merge": { "budget": 1, "basis": "Epic A (#2596) is one PR; Epics B-D are not in this grant" },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

`expires_after_hours` is 168 (the maximum) because the verification step waits on a tester's turnaround, which is measured in days, not hours.

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| Radio class, any TX power request | Whether a requested drive above 12 is safe | **stop**: clamp to 12. The request is never applied. |
| Prefs load | Whether a saved value from other firmware (e.g. 22) is safe | **stop**: load as 12, save as 12. |
| Companion app command, value above 12 | Whether the user meant more than the board allows | **stop**: save 12, report 12. Choice 1 decides whether other boards also save their own maximum instead of rejecting. |
| SafeBoot battery read at power-on, 1000-3400 mV | Whether a low reading is a flat battery or a wrong pin | **stop**: back to sleep, as on every board (owner ruling 3, "normal"). Recovery is a double-tap reset. |
| SafeBoot battery read at power-on, below 1000 mV | Whether there is a battery at all | **existing fleet behavior, not introduced here**: taken as "no battery" (USB power) and boot continues (`src/SafeBoot.cpp:921-927`). Ruling 3 keeps SafeBoot as it is on every board. The tester capture (step 4) shows the reading, so a wrong pin is caught on the first boot. |
| Radio init after `LORA_PWR_EN` goes high | Why init failed (power, pins, module) | **stop**: radio init failure is reported on the boot beacon and over USB, as on other boards. No retry at higher drive. |
| L1 image on a 1W board | Which board it is running on | **out of scope**: not detectable without powering the radio. The user guide warns against it. |

No branch this plan adds proceeds on an unconfirmed condition, so no fail-open grant is needed. The one branch that proceeds, SafeBoot's below-1000 mV case, is existing code on every board, and this plan doesn't change it.

## 7. Verification

- **Named command:** `pio test -e native` (the native suite), plus a build of every new 1W env. Epic A's PR shows both outputs.
- **Acceptance bar:** A2's positive and negative tests pass. The tester sheet's steps 4-6 pass on a tester's 1W, with the capture posted on #2603.

## 8. Done when

- Companion BLE and USB images boot on a tester's 1W, and steps 4-6 of the tester sheet pass.
- No path transmits above drive 12, proven by tests and by `get tx` on the tester's unit.
- Repeater, room server and sensor images pass their Epic verifications (Epics B, C).
- Epic D's integration run passes on tester units, and `OUTCOMES.md` is approved.
- The 1W envs are in the CI matrix and `.github/release-envs.txt`.
- The user guide covers the board, including the warning against L1 images.

## 9. Your choices

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | An app request above the board's maximum. The cap of 12 is the 1W's maximum only; every other board keeps its own. | **1W only:** the 1W saves 12 and answers OK. Every other board keeps today's behavior and rejects a request above its own maximum. | **Every board:** each board saves its own maximum (12 on the 1W, unchanged on the others) and answers OK instead of rejecting. No board's maximum changes. | ⭐ A | |
| 2 | CLI reply to `set tx 22` on the 1W | Plain "OK". `get tx` shows 12, but the reply doesn't say the value changed. | **"OK - capped at 12".** It starts with "OK", which clients treat as success: the Offband client's repeater settings screen accepts any reply starting with "OK" (`lib/screens/repeater_settings_screen.dart`, `_classifySaveResponse`), and firmware already sends "OK - interval rounded to %d" (`src/helpers/CommonCLI.cpp:1288`) and upstream's "OK - Advert sent". Closed-source clients can't be checked [hypothesis: they accept these existing "OK - …" replies, so they accept this one]. | ⭐ B (owner, 2026-12-26) | |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| Owner rulings 1-4 (#2592) | §3 (ruling 1), §2 (rulings 2 and 4), §6 (ruling 3) |
| RF sweep, drive −9 to 22 into an analyzer through an attenuator, to replace 12 with a measured table | Its own task under Epic A or D, filed when a tester confirms an analyzer |
| #2598's body still recommends "upstream's raw 2" | Updated to the ruled cap of 12 when this plan merges |
| Repeater, room server and sensor | Epics B and C, filed after this merges |
| Integration testing and `OUTCOMES.md` | Epic D, filed after this merges |

When this plan merges, each new Epic and Task gets a GitHub issue and a Citadel task, per canon.

Agent: FuchsiaPuma (session 470679d4)
