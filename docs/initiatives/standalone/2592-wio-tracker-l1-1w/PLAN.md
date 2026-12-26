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
- **How:** Epic A brings up the companion with a hard drive cap of 12. It also makes every board that sets a TX maximum enforce it on every role and path, which fixes Station G2 and Meshnology W12 builds that ignore theirs today. Epics B and C add the other roles. Epic D tests everything on tester units.
- **Done when:** every role boots and passes its verification on a tester's 1W, the envs are in CI and the release list, and the user guide covers the board.

The owner has no unit. Every on-device check in this plan runs on an Offband-tester's board, from a diagnostic build the tester flashes themselves.

## 1. Diagnosis

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | The SX1262 and its amplifier sit behind a power switch: `LORA_PWR_EN` on P0.14 (D33) turns on a TPS62A03 3.3 V regulator that feeds the radio module. | [verified] Seeed system block diagrams; upstream MeshCore `variants/wio-tracker-l1-1w/variant.h:83-85` (`SX126X_POWER_EN LORA_PWR_EN`); Meshtastic `seeed_wio_tracker_L1_Pro_1W` variant | Without driving it, the radio never powers up. The L1 images don't drive it. Needs its own variant (A1). |
| 2 | The radio module is an SX1262 plus a Skyworks SKY66122-11 front end, rated to 30 dBm. | [verified] Seeed Dev Kit datasheet (SKU 100098816), spec table | Chip drive is amplified. The board default of `LORA_TX_POWER=22` (`variants/wio-tracker-l1/platformio.ini:14`) would overdrive it. |
| 3 | Seeed warns: "do not configure the SX1262 chip's transmit power to 14 dBm", because it can saturate the amplifier or collapse the supply. Seeed also says the default output is 30 dBm, and that output falls to 22 dBm at about 3.512 V. | [verified] Seeed product guide, page 2 | 14 is a known-bad drive. Anything below it is unmeasured. |
| 4 | Nobody has published a measured drive-to-output figure for this board. Upstream caps drive at 2 with no measurement or stated reason (`f312df71`). Meshtastic's 10-11 dB gain table is marked "TODO: verify against measured output". | [verified] upstream commit message; Meshtastic `src/configuration.h` | The cap of 12 is inferred (§3, A2). A tester's RF sweep replaces it. |
| 5 | Our firmware passes the TX setting straight to the chip. Every path ends at `RadioLibWrapper::setTxPower()` → `setOutputPower()` (`src/helpers/radiolib/RadioLibWrappers.cpp:56-57`). The radio's `begin()` receives `LORA_TX_POWER` (`src/helpers/radiolib/CustomSX1262.h:56`, `:61`), and RadioLib's `SX1262::begin()` applies it by calling the virtual `setOutputPower()`. | [verified] code read; RadioLib `src/modules/SX126x/SX1262.cpp` (`begin()` → `setOutputPower(cfg.power)`) and `SX1262.h:161` (`virtual ... override`) | On the 1W, one clamp in a radio-class `setOutputPower()` override covers boot and every runtime path (A2). Fleet-wide, the clamp sits in `RadioLibWrapper::setTxPower()`, with a build check covering boot (A9). |
| 6 | The TX setting has four entry points, and they disagree. The companion app's command rejects values above `MAX_LORA_TX_POWER` with `ERR_CODE_ILLEGAL_ARG` (`examples/companion_radio/MyMesh.cpp:4911-4916`, `:6589`). CLI `set tx` saves any integer unchecked, with no range at all (`src/helpers/CommonCLI.cpp:1522-1525`). Prefs loading limits it to −9..30 (`CommonCLI.cpp:390`, `:500`) or −9..`MAX_LORA_TX_POWER` (`MyMesh.cpp:2755`). `MAX_LORA_TX_POWER` defaults to `LORA_TX_POWER` (`examples/companion_radio/MyMesh.h:97-98`). | [verified] code read | The owner's rule, "accept, save at the cap, report the cap", needs changes on the app and CLI paths (A2). |
| 7 | Pin map: Seeed's wiki table disagrees with upstream and Meshtastic on LoRa CS, MOSI, MISO, VDET, BAT_ADC and charge STAT. Seeed's block diagrams, captioned "Based on schematic V1.2", side with upstream and Meshtastic on every one. | [verified] diagrams read 2026-12-24; table in #2592 | Use the diagram pins. The first tester boot confirms them (A6, A7). |
| 8 | The nRF52 core calls `initVariant()` before it starts the loop task that runs `setup()`. Upstream's 1W `initVariant()` drives `VBAT_ENABLE` HIGH. SafeBoot runs from `setup()` (`examples/companion_radio/main.cpp:460`). | [verified] Adafruit nRF52 core `cores/nRF5/main.cpp`; upstream `variant.cpp:66-68` | The battery divider is already on when SafeBoot reads it. The env must leave `SAFEBOOT_VBAT_ENABLE_PIN` undefined, as the L1 does (#602): SafeBoot releases that pin to its inactive level after sampling (`src/SafeBoot.cpp`, `readVbatMillivoltsLight()`), which would switch the divider off. A reading below 1000 mV is taken as "no battery" and boot continues (`src/SafeBoot.cpp:921-927`, `kSafeBootMinPlausibleMv` in `src/helpers/SafeBootWake.h:125`), so a dead or wrong battery pin reading near 0 mV boots. Only a reading between 1000 mV and the 3400 mV sleep threshold sends the board back to sleep. |
| 9 | D5 is the amplifier's VDET detector input, not an RF switch. The RF switch is DIO2. | [verified] Seeed diagrams; upstream variant | D5 stays undriven. |
| 10 | Two boards set a hardware TX limit that their repeater and room server builds ignore. Station G2 sets `MAX_LORA_TX_POWER=19` ("max output without burning out the PA") and Meshnology W12 sets `MAX_LORA_TX_POWER=4` (GC1109 front end, saturates at about 3-4 dBm). Both set it in the base section that their repeater and room server envs inherit. Only the companion reads `MAX_LORA_TX_POWER`. `CommonCLI` saves `set tx` unchecked and reloads with a flat −9..30 (finding 6), so `set tx 22` on a Station G2 or W12 repeater is saved and applied. Both boards also build a KISS modem, whose `HW_CMD_SET_TX_POWER` saves and applies the value unchecked (`examples/kiss_modem/KissModem.cpp:593-604`), and W12 builds a terminal chat, whose `set tx` does the same (`examples/simple_secure_chat/main.cpp:496`). | [verified] code read: `variants/station_g2/platformio.ini:21`, `variants/meshnology_w12/platformio.ini:31`, `src/helpers/CommonCLI.cpp:390`, `:500`, `:1522-1525`; every role's runtime power change ends at `radio_driver.setTxPower()` (companion `MyMesh.cpp:2906`, `:6592`; repeater `MyMesh.cpp:1355`, `:1461`; room server `:730`, `:841`; sensor `SensorMesh.cpp:775`, `:858`; KISS `main.cpp:67`; terminal chat `main.cpp:591`). [hypothesis] the PA damage itself; not observed on hardware. Present since upstream. | Every board's maximum has to apply on every path, not only in the companion (A9). |
| 11 | Most boards' "maximum" is their default TX setting, not a hardware limit. 10 of 94 variant files set `MAX_LORA_TX_POWER`; in the companion the other 84 fall back to `LORA_TX_POWER` (`examples/companion_radio/MyMesh.h:97-98`). The repeater, room server and sensor have no per-board maximum at all. | [verified] survey of `variants/*/platformio.ini`, 2026-12-26 | A9 keeps each board's current effective range: companion maximum unchanged, CLI maximum 30 wherever a board sets none. On a board that sets no maximum, the companion and the repeater keep different ranges, as they do today. Unifying those would change ranges on 84 variant files, so it is not part of this plan. |

## 2. Scope

**In:**
- A `variants/wio-tracker-l1-1w/` variant with the diagram pin map and `LORA_PWR_EN` sequencing.
- Drive cap of 12 on every path, per owner ruling 1.
- Every board handles a request above its own maximum the same way: save the maximum and answer OK, on the app command and the CLI (owner ruling, 2026-12-26). This fixes the Station G2 and W12 repeaters (finding 10).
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
| **A2 · Drive cap of 12 ([#2598](https://github.com/OffbandMesh/meshcore-firmware/issues/2598)):** the 1W radio-class clamp and the 1W env values. See "Drive cap design" below. Positive and negative native tests in CI. | 3 |
| **A9 · Every board enforces and saves its own maximum (filed when this plan merges):** `RadioLibWrapper::setTxPower()` clamps to `MAX_LORA_TX_POWER` whenever the build defines it, so no role or caller can exceed it. The app command and `CommonCLI` save the maximum and answer OK instead of rejecting or saving unchecked. Fixes the Station G2 and W12 repeaters and room servers (finding 10). See "Drive cap design" below. Native tests, plus builds of every Station G2 and W12 env. | 4 |
| **A10 · KISS modem and terminal chat save the maximum (filed when this plan merges):** `KissModem::handleSetTxPower()` and the terminal chat's `set tx` save and report the clamped value, so their reported setting matches what the radio uses. Native tests in `test_kiss_modem`. | 3 |
| **A3 · Boot beacon and charge STAT on the diag builds ([#2599](https://github.com/OffbandMesh/meshcore-firmware/issues/2599)):** `OFFBAND_BOOT_BEACON` on the `_diag` twins. The first boot prints the SafeBoot battery reading, the `LORA_PWR_EN` state, radio init status and the applied drive. The `_diag` builds also log the drive the radio class actually applies on every change, so a tester can see the clamp work, not just the saved setting. Charge STAT on P1.15. | 3 |
| **A4 · Envs, CI matrix and release list ([#2600](https://github.com/OffbandMesh/meshcore-firmware/issues/2600)):** `WioTrackerL1_1W_companion_radio_ble`, `WioTrackerL1_1W_companion_radio_usb` and their `_diag` twins. Add the release envs to `ci.yml` and `.github/release-envs.txt`. config-lint passes. | 3 |
| **A5 · Changes record and user guide draft ([#2601](https://github.com/OffbandMesh/meshcore-firmware/issues/2601)):** `docs/changes` entry. A user-guide page covering the board, the drive cap (with "12 is the chip setting, not antenna dBm"), and the warning against L1 images. The CLI reference documents the fleet-wide change: `set tx` above a board's maximum saves the maximum and replies "OK - capped at N". | 3 |
| **A6 · Diag build to testers ([#2602](https://github.com/OffbandMesh/meshcore-firmware/issues/2602)):** dispatch `diag-build.yml` for the BLE `_diag` env. Send the tester the link and the test sheet (below). | 3 |
| **A7 · Epic A verification on a tester's 1W ([#2603](https://github.com/OffbandMesh/meshcore-firmware/issues/2603)):** the tester sheet's steps, all passing. | 3 |
| **A8 · Push, PR and merge Epic A ([#2604](https://github.com/OffbandMesh/meshcore-firmware/issues/2604))** | 1 |

#### Drive cap design (A2)

Owner ruling 1 (2026-12-26), as recorded on #2592: *"cap SX1262 drive at 12. Interim, until a tester's RF sweep replaces it with a measured table. Requests above 12 (including 20-22) are accepted, saved as 12, and reported back as 12, so the app shows what the radio actually uses."*

- **The invariant lives at the radio.** A 1W radio class overrides `setOutputPower()` and clamps to 12 before the chip sees it. That covers `begin()` at boot (finding 5) and every runtime path, so no caller can get past it, including ones added later.
- **1W values (A2):** the 1W base env sets `-D LORA_TX_POWER=12` and `-D MAX_LORA_TX_POWER=12`. The companion app already reads its maximum from `CMD_DEVICE_QUERY` (`MyMesh.cpp:4537`).
- **Every board enforces and saves its own maximum (A9 and A10, choice 1 ruled "every board"):**
  - **Radio wrapper, every role:** `RadioLibWrapper::setTxPower()` clamps to `MAX_LORA_TX_POWER` when the build defines it (by build flag, so a companion's `MyMesh.h` default never reaches this file). Every runtime power change on every role goes through it (finding 10). Boards that set no maximum are unchanged.
  - **Boot:** `begin()` applies `LORA_TX_POWER` without passing the wrapper. A build-time check (a `static_assert` in the wrapper plus a config-lint rule) fails any build where `LORA_TX_POWER` exceeds `MAX_LORA_TX_POWER`, so boot can never start above the maximum. Every board passes today (Station G2 7 of 19, W12 4 of 4) [verified: `variants/station_g2/platformio.ini:20-21`, `variants/meshnology_w12/platformio.ini:30-31`]. The 1W radio-class override (A2) clamps boot as well.
  - **Companion app command and GUI** (`cmdSetTxPower`, `MyMesh.cpp:6589`): a value above the board's `MAX_LORA_TX_POWER` is saved at that maximum and answered with OK, instead of `ERR_CODE_ILLEGAL_ARG`. A value below −9 is saved as −9 the same way. Each board's companion maximum is unchanged (finding 11).
  - **CLI `set tx`:** limits the value to −9..`MAX_LORA_TX_POWER` before saving. Today this path has no limit. `CommonCLI` uses 30 when a board sets no `MAX_LORA_TX_POWER`, the same range prefs loading already applies, so those boards keep the range they have today. On Station G2 and W12, the repeater and room server now stop at 19 and 4 (finding 10).
  - **CLI reply (choice 2, ruled):** when the value was capped, the reply is "OK - capped at N", with N the limit applied: the board's maximum, or −9 at the low end. Otherwise it stays "OK". The reply always starts with "OK", because clients read that as success.
  - **Prefs loading in `CommonCLI`:** uses the same −9..`MAX_LORA_TX_POWER` range, so a value saved by other firmware loads at the board's maximum.
  - **KISS modem and terminal chat (A10):** each clamps the requested value itself, before saving it, because the KISS power callback returns nothing (`void (*)(uint8_t)`). The terminal chat's existing reply "OK - reboot to apply" becomes "OK - capped at N, reboot to apply" when capped.
  - `get tx` and the app report the saved value.
  - No other path sets TX power. `cmdSetRadio` and the temporary radio parameters don't touch it [verified: every `setTxPower(` caller listed in finding 10].
- **Tests (native suite, CI):**
  - 1W radio class: −9, 0 and 12 reach the chip unchanged. 13, 14, 20, 22 and 30 reach the chip as 12, with the save paths bypassed.
  - Saving, for a maximum of 12, 19 and 4 (the 1W, Station G2, W12), and with none set (30): a value at or under the maximum is saved unchanged, and a value over it is saved and read back at the maximum.
  - Reply: a capped `set tx` answers "OK - capped at N", and an uncapped one answers "OK".
  - App command: a value above the maximum returns OK and saves the maximum, never `ERR_CODE_ILLEGAL_ARG`.
  - Radio wrapper: with a maximum of 19, a request of 22 reaches the radio as 19. With none defined, 22 passes through as today.
  - KISS modem: `HW_CMD_SET_TX_POWER` above the maximum saves the maximum, `HW_CMD_GET_TX_POWER` reports it, and the callback receives it.
  - Build check: a test config with `LORA_TX_POWER` above `MAX_LORA_TX_POWER` fails config-lint.
  - 1W radio class: the test drives the override's `setOutputPower()` directly against a mock module, which is the path `begin()` takes, not only the wrapper.

## 4. Order and dependencies

- A1 first: everything builds on the variant. A2 and A3 can follow in either order. A4 needs A1-A3. A5 runs alongside. A6 and A7 need A4.
- A9 and A10 touch files other work also touches (`src/helpers/CommonCLI.cpp`, `src/helpers/radiolib/RadioLibWrappers.cpp`, `examples/companion_radio/MyMesh.cpp`, `examples/kiss_modem/KissModem.cpp`, `examples/simple_secure_chat/main.cpp`), and they change behavior on every board that sets a maximum. Reserve them on Agent Mail, build at least one env per role and platform family, and rebase onto fresh `firmware-base` before the PR.
- Epics B and C reuse A1, A2, A9 and A10 unchanged. The repeater and room server read TX power through `CommonCLI`, so A9 already covers them. Epic D needs A, B and C merged.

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
6. Run `set tx 22` from the CLI. The reply must be "OK - capped at 12": that comes from the CLI path, separately from the radio clamp. Then `get tx` must answer 12, and the serial log must show the radio applying drive 12. In the app, the TX power shows 12.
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
| Radio wrapper, any role, request above `MAX_LORA_TX_POWER` | Whether a caller that skipped the save-path clamp is safe | **stop**: clamp to the board's maximum at the radio. |
| Build, `LORA_TX_POWER` above `MAX_LORA_TX_POWER` | Whether boot would start above the maximum | **stop**: the build fails. |
| Prefs load | Whether a saved value from other firmware (e.g. 22) is safe | **stop**: load as 12, save as 12. |
| App command or CLI, value above the board's maximum | Whether the user meant more than the board allows | **stop**: save the board's maximum and report it ("OK - capped at N" on the CLI). Same on every board (choice 1). |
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
| 1 | An app request above the board's maximum. The cap of 12 is the 1W's maximum only; every other board keeps its own. | 1W only: the 1W saves 12 and answers OK, and every other board keeps rejecting. | **Every board:** each board saves its own maximum (12 on the 1W, unchanged on the others) and answers OK instead of rejecting. No board's maximum changes. | B | **B (owner, 2026-12-26): every board, for uniformity.** |
| 2 | CLI reply when `set tx` is capped | Plain "OK". `get tx` shows 12, but the reply doesn't say the value changed. | **"OK - capped at N"** (N is the board's maximum, 12 on the 1W). It starts with "OK", which clients treat as success: the Offband client's repeater settings screen accepts any reply starting with "OK" (`lib/screens/repeater_settings_screen.dart`, `_classifySaveResponse`), and firmware already sends "OK - interval rounded to %d" (`src/helpers/CommonCLI.cpp:1288`) and upstream's "OK - Advert sent". Closed-source clients can't be checked [hypothesis: they accept these existing "OK - …" replies, so they accept this one]. | B | **B (owner, 2026-12-26).** |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| Owner rulings 1-4 (#2592) and §9 choices 1-2 (2026-12-26) | §3 (ruling 1, choices), §2 (rulings 2 and 4), §6 (ruling 3) |
| RF sweep, drive −9 to 22 into an analyzer through an attenuator, to replace 12 with a measured table | Its own task under Epic A or D, filed when a tester confirms an analyzer |
| #2598's body still recommends "upstream's raw 2" | Updated to the ruled cap of 12 when this plan merges. The every-board part moves to A9. |
| A9, every board enforces and saves its own maximum, with the Station G2 and W12 fix (finding 10) | New task under Epic A, filed when this plan merges |
| A10, KISS modem and terminal chat save the maximum | New task under Epic A, filed when this plan merges |
| Repeater, room server and sensor | Epics B and C, filed after this merges |
| Integration testing and `OUTCOMES.md` | Epic D, filed after this merges |

When this plan merges, each new Epic and Task gets a GitHub issue and a Citadel task, per canon.

Agent: FuchsiaPuma (session 470679d4)
