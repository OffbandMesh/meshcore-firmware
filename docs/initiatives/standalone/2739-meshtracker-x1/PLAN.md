# Feature PLAN: Seeed SenseCAP MeshTracker X1 bring-up

| | |
|---|---|
| **Feature** | [#2739](https://github.com/OffbandMesh/meshcore-firmware/issues/2739) · Citadel `Crosswire-8b7` |
| **Serves** | Standalone. Board support for a new radio on the owner's bench. |
| **Status** | Draft for review. Merging this plan's PR (Epic #2752) is the owner's approval. |
| **Owner** | Strycher |
| **Last updated** | 2026-12-28 |

## At a glance

- **What you get:** your X1 runs an Offband BLE companion with boot-time low-voltage protection, a fixed LR2021 radio driver, and GPS power save. Every X1 image ships in releases.
- **Why now:** the X1 variant came with the MeshCore 1.17.0 base, but Offband has never built it in CI, shipped it, or run it. It has no boot-time battery protection, and its radio driver lacks fixes upstream has since made.
- **How:** one chain of three Epics under one plan grant. Epic A (#2753) backs the unit up in full, registers it, and brings up the companion with Offband's board features. Epic B (#2754) ports the LR2021 driver fixes. Epic C (#2755) tests the whole board, all roles, on your unit. All three merges wait until you have seen Epic C's results.
- **Your part:** two moments. At the start, mint the plan grant. At the end, review the evidence and verify the three PRs. Nothing in between, unless the chain stops (§5).
- **The constraint:** the case stays sealed. No step opens it, unplugs the battery, or measures current. Bench steps use USB, the button and firmware commands only.

## 1. Diagnosis

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | The X1 companion and repeater build green on today's tree. | [verified: test build of `MeshTracker_X1_companion_radio_ble` and `MeshTracker_X1_repeater` on `firmware-base` `76f030c3`, 2026-12-27. BLE companion: 58.7% flash, 71.0% RAM] | No port needed. The work is Offband's layer and the driver fixes. |
| 2 | No X1 env is in the CI matrix or the release list. | [verified: `.github/release-envs.txt`, `.github/workflows/ci.yml`] | X1 owners have to compile it themselves today. A6 adds them, per the 2026-12-27 ruling to ship boards that build green. |
| 3 | SafeBoot is compiled out on the X1. Its variant names the battery pin `BATTERY_PIN`, and SafeBoot compiles in only when `PIN_VBAT_READ` or `SAFEBOOT_PIN_VBAT_READ` is set. | [verified: `src/SafeBoot.cpp:90-106`; `variants/meshtracker_x1/variant.h`] | No boot-time low-voltage protection. The T1000-E has the same naming and solves it with `-D SAFEBOOT_PIN_VBAT_READ=BATTERY_PIN` (`variants/t1000-e/platformio.ini:38`). |
| 4 | The X1 reads its battery against the 3.0 V internal reference (`AR_INTERNAL_3_0`, `AREF_VOLTAGE 3.0`). SafeBoot on nRF52 uses `AR_INTERNAL` (3.6 V) unless `VBAT_AR_INTERNAL` is set, but does its math with `AREF_VOLTAGE`. | [verified: `MeshTrackerX1Board.h` `getBattMilliVolts()`; `src/SafeBoot.cpp` `readVbatMillivoltsLight()`] | Enabling SafeBoot without `VBAT_AR_INTERNAL=AR_INTERNAL_3_0` would read about 17% low [hypothesis: from the math, untested]. A charged 4.0 V cell would read about 3.33 V, below the 3400 mV sleep line, so the board would go back to sleep at every boot. A3 sets it, and the diag beacon checks the reading on the first boot. |
| 5 | The battery divider is switched on by `PIN_BAT_ADC_EN` in `initVariant()`, before `setup()` and SafeBoot run. | [verified: `variants/meshtracker_x1/variant.cpp` `initVariant()`] | A3 leaves `SAFEBOOT_VBAT_ENABLE_PIN` unset. SafeBoot releases that pin after reading (the Wio 1W lesson, #2592 finding 8), which would switch the divider off. |
| 6 | No runtime low-voltage cutoff is set on any X1 env. The fleet's usual pair is SafeBoot sleep 3400 / wake 3700 with `AUTO_SHUTDOWN_MILLIVOLTS=3400` (16 envs) or 3300 (11). | [verified: `variants/meshtracker_x1/platformio.ini`; `src/SafeBoot.cpp:125-129`; survey of `variants/`] | A3 sets both, as one policy, on every X1 role. |
| 7 | Upstream fixed the LR2021 wrapper after our base: (a) `setParams()` must put the radio in standby first. In continuous receive the LR2021 rejects the configuration silently (-706), so a frequency change from the app never takes effect until a reboot (`b0bacf8a`, PR #3692). (b) A receive-state timeout clears a preamble or header flag that never completes (`ce62c8b5`, `974f00de`). | [verified: `git diff firmware-base upstream/main -- src/helpers/radiolib/CustomLR2021*`; our `setParams()` calls no `standby()`; the companion applies app radio changes through `radio_driver.setParams()` at `examples/companion_radio/MyMesh.cpp:2951` and `:6730`] [hypothesis: the -706 failure on our tree, untested here] | Epic B ports both, and C1 proves (a) on your unit. Our wrapper has diverged (multi-SF side detectors, `696a82d7`), so this is a port, not a cherry-pick. |
| 8 | The X1 needs no RF switch table. Every RF-switch DIO is unconnected. | [verified: Meshtastic `variants/nrf52840/seeed_mesh_tracker_X1/rfswitch.h`, read for facts only] | Nothing to add. The pin maps agree with ours pin for pin. |
| 9 | No Offband board features are set on the X1: no GPS power mode, no `_diag` twins, no boot beacon. Its tune engine is also missing. | [verified: no `OFFBAND_*` flag in `variants/meshtracker_x1/platformio.ini`; #2622 lists the X1 companions] | A4 and A5 add GPS power save and the diag twins. The tune engine is #2622's job, not this plan's. |
| 10 | The unit as received: USB `239A:8029`. It answered neither a Meshtastic connect nor a MeshCore device query or `ver` over USB, which points to a BLE build. After a 1200-baud touch it came back as `2886:0057` "MeshTracker-X1" with a serial port and **no UF2 drive**. | [verified: PnP and serial probes, 2026-12-27 21:42-22:10 ET] | The UF2 drive's `CURRENT.UF2` can't serve as a backup, and the bootloader version isn't read yet. A2 backs up through the flash-dump image instead. Flashing goes by serial DFU, which `pio-flash` already supports. |
| 11 | A full nRF52 backup tool exists: a read-only dump image plus a host reader that checks the chip ID and reads every region twice (`78159a46`, #2734). It is a local commit on `task/2734-wio-1w-power-sweep`, not pushed and not on `firmware-base`. `pio-flash backup` is esptool-only and can't read an nRF52. | [verified: `git branch -a --contains 78159a46`; `scripts/pio-flash.py` `cmd_backup`] | A2 carries the tool's files byte-identical and adds an X1 env. The X1's QSPI chip (GD25Q64C, 8 MB) sits behind a power enable (`PIN_FLASH_EN`, P0.15), which the env drives high before the read. |
| 12 | When SafeBoot puts an nRF52 to sleep, the wake source decides the current. With an LPCOMP input it is SYSTEM_OFF with a wake on battery rise. With an idle, usable button it is SYSTEM_OFF with a wake on a press (`ButtonOnly`). With neither, it is a System ON loop drawing about 1.5-3 mA that resets and re-checks (`TimedRestart`). The X1 sets `PIN_USER_BTN=6`, which compiles in the button wake, and no `BATTERY_LPCOMP_INPUT`. | [verified: `src/SafeBoot.cpp:68-71`, `planSafeBootWake()`, the comment at `:1045-1058`; `variants/meshtracker_x1/platformio.ini:12`] [hypothesis: plugging in USB also wakes the chip from SYSTEM_OFF (nRF52840 VBUS detect), untested on the X1] | A low X1 sleeps in `ButtonOnly` and draws microamps. A press, or USB if the hypothesis holds, wakes it to re-check. It doesn't wake by itself when the cell recovers, which suits a handheld. LPCOMP isn't added: its trip point depends on the divider and VDD in SYSTEM_OFF, and a sealed unit can't be taken to a low voltage to prove it. C1 reads the wake mode from SafeBoot's own log line. |

## 2. Scope

**In:** the full backup and registration; SafeBoot and the runtime cutoff as one policy on every X1 role; GPS power save; `_diag` twins with the boot beacon; the LR2021 fixes in finding 7, with tests; every X1 env in CI and the release list; a user-guide page and a changes record.

**Out:**
- Dropping received packets whose LoRa header says no CRC (`c79500e6`). It changes every radio wrapper in the fleet, not just the LR2021. If wanted, it gets its own task.
- The tune engine (#2622).
- Any current or power measurement. The case is sealed.
- A recoverable low-voltage shutdown on nRF52. Today the cutoff is terminal until USB is plugged in (see §6).

## 3. Epics

The plan itself is Epic P (#2752), branch `epic/2752-x1-plan`, which you merge. The chain is Epics A, B and C. Each has one PR on a `feat/<Epic>-<slug>` branch: the merge hook reads the Epic from that branch name, and a branch that doesn't name an Epic in the chain can't merge under the grant.

### Epic A (#2753): intake and companion bring-up — branch `feat/2753-x1-bringup`

| Task | Pts |
|---|---|
| **A1 · Register the unit:** `pio-flash bootstrap meshtracker-x1-1`, which on an nRF52 takes the chip serial from USB enumeration and opens no port (`scripts/pio-flash.py` `cmd_bootstrap`, #501), plus an entry in `HARDWARE.local.md` covering identity, as-received firmware and the sealed-case rule. It comes first because `pio-flash` flashes only registered devices. | 1 |
| **A2 · Full backup of the unit as received:** carry the #2734 dump tool byte-identical (coordinated with its author on Agent Mail), add `MeshTracker_X1_flashdump` with `PIN_FLASH_EN` high before the QSPI read, then flash it app-only and read internal flash, FICR, UICR and the QSPI chip twice each. Record the bootloader identity it reports. Checked by matching passes and SHA-256s in the manifest. | 3 |
| **A3 · Low-voltage policy:** `SAFEBOOT_PIN_VBAT_READ=BATTERY_PIN`, `VBAT_AR_INTERNAL=AR_INTERNAL_3_0`, no `SAFEBOOT_VBAT_ENABLE_PIN`, SafeBoot sleep 3400 / wake 3700, `AUTO_SHUTDOWN_MILLIVOLTS=3400`, on every X1 role. A native test that SafeBoot and the board give the same millivolts for the same raw ADC value (positive), and a config-lint rule that fails an X1 env missing `VBAT_AR_INTERNAL` (negative). | 3 |
| **A4 · GPS power save:** `OFFBAND_GPS_POWER_SAVE`, Power save by default (the standard ruling). | 1 |
| **A5 · Diag twins:** `_diag` twins for the BLE and USB companions, with `OFFBAND_BOOT_BEACON` printing the SafeBoot reading, the board reading, radio init status and GPS state. | 2 |
| **A6 · Envs into CI and the release list:** every X1 env that builds green (companion BLE and USB, repeater, room server) into `ci.yml` and `.github/release-envs.txt`. config-lint passes. | 2 |
| **A7 · User guide and changes record:** an X1 page (flashing by serial DFU, no UF2 drive, the button, what the LEDs mean) and a `docs/changes` entry. | 2 |
| **A8 · Epic A verification:** all X1 envs build, the native suite passes, the PR's `ci-green` passes. The on-device check is C1. | 1 |

### Epic B (#2754): LR2021 driver fixes — branch `feat/2754-lr2021-fixes`

Shared with the Meshnology W12, the other LR2021 board, so every W12 env is built too.

| Task | Pts |
|---|---|
| **B1 · Standby before re-configuring:** `setParams()` calls `standby()` first, then applies the settings. Each step's failure is logged in every build, not only debug builds, and after the last step the wrapper reads the frequency back and logs any mismatch. Positive and negative native tests against a fake radio that rejects configuration outside standby. | 3 |
| **B2 · Receive-state timeout:** port the preamble and header timeout into `isReceiving()` (finding 7b), sized from the packet-time calculation our base already has (`calcMaxPacketMillis`). Native tests for a header that completes, one that stalls past its limit, and a header CRC error. | 3 |
| **B3 · Epic B verification:** native suite, builds of every X1 and W12 env, `ci-green`. The on-device check is C1. | 1 |

### Epic C (#2755): integration testing on your X1 — branch `feat/2755-x1-integration`

| Task | Pts |
|---|---|
| **C1 · Companion run:** build the diag BLE companion from a local test branch that merges the A and B heads, and flash it. The first boot shows a battery reading that matches the cell, SafeBoot's wake mode as `ButtonOnly` with the button armed, radio init OK, and GPS in Power save. Pair the app, advert to a second bench node, and exchange messages both ways. Change the frequency from the app and confirm it takes effect without a reboot (B1). | 3 |
| **C2 · Repeater and room server:** flash each in turn, check boot, the CLI and an advert seen by a bench node, then flash back to the diag BLE companion. | 3 |
| **C3 · OUTCOMES.md** beside this plan, naming the A and B head commits the bench ran, with the captures. This file is Epic C's whole PR. | 1 |

## 4. How the chain runs

1. **Before the plan PR:** Epics P, A, B and C are filed now, so the grant terms below name real issues. Tasks are filed when the plan merges, per canon.
2. **You merge the plan PR** (Epic P). Then you mint the grant once, on your machine:
   `dw-approve plan OffbandMesh/meshcore-firmware#2739 --session a0fe66ff-959c-4a26-bc93-ef2f9ef6bc91`
   It finds this plan by the `#2739` in its header, pins the grant to the merge commit, and shows the chain, budgets and expiry before you confirm.
3. **A and B are built in parallel lanes, not stacked.** They touch separate files (A: the X1 variant, CI, docs, the dump tool; B: the two LR2021 headers and their tests). Each PR branches from `firmware-base`. If they turn out to share a file, B stacks on A and this step changes.
4. **The bench order is fixed:** A1, then A2's backup with matching passes, then C1 and C2. Nothing replaces the as-received firmware until its backup is proven.
5. **C's PR holds only OUTCOMES.md**, branched from `firmware-base`. The bench image comes from a local merge of the A and B heads and is never pushed.
6. **The end, in one message to you:** the evidence on Epic C's issue, and three commands, `dw-approve verify OffbandMesh/meshcore-firmware#<PR>` for A, B and C. Each approves that PR at its exact head commit.
7. **Then I merge, in order A, B, C**, each pinned with `--match-head-commit`. Branch protection doesn't require a branch to be up to date (`strict: false`), so merging A doesn't move B's or C's head, and your three verifies stay valid. After the merges I check that `firmware-base` holds exactly the A and B files the bench ran.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Epics A, B and C: build, test, flash `meshtracker-x1-1` within the budget, open each Epic's PR, and merge each one after you verify it. | One unit, one chain. |
| **Merges** | 3, held to the end. | One PR per Epic. The plan PR is yours and outside the budget. |
| **Verification** | Owner: `dw-approve verify` on each PR, after the Epic C evidence is posted. | The proof is bench evidence, which no command the merge hook runs can reproduce. |
| **Flash budget** | 7, on `meshtracker-x1-1` only. | Every gated `pio-flash` call on the device counts, whether or not it writes: the flash hook gates `bootstrap` the same as `confirm`, so registration uses one although it writes nothing. bootstrap 1, dump image 1, diag companion 1, repeater 1, room server 1, back to diag companion 1, one retry 1. |
| **Owner steps** | The mint at the start and the three verifies at the end. Possibly one more: a double-tap of the button if serial-DFU entry fails. | Everything else runs over USB. |
| **Stops** | The backup's two passes disagree. The first boot's battery reading doesn't match the cell. Radio init fails. Any build or test fails. A budget runs out. | Each one means an assumption here is wrong. Report and wait. A spent budget pauses the chain until you re-mint from an updated plan. |
| **Expiry** | 168 hours, the maximum. | The bench run and your end review won't fit in a day. |

```grant-terms
{
  "epic_chain": [2753, 2754, 2755],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 3, "basis": "one PR per Epic, A, B and C; the plan PR is merged by the owner outside the grant" },
  "flash": { "device": "meshtracker-x1-1", "budget": 7, "basis": "bootstrap 1, dump image 1, diag companion 1, repeater 1, room server 1, back to diag companion 1, one retry" },
  "reset": null,
  "expires_after_hours": 168
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| Dump reader, chip ID | Whether it's the right board | **stop**: refuses before any read (existing #2734 behavior). |
| Dump reader, two passes differ | Which pass is right | **stop**: fails, writes nothing as the backup. |
| SafeBoot at power-on, 1000-3400 mV | Flat cell or a wrong reading | **stop**: back to sleep in `ButtonOnly` (finding 12). A press re-checks, and charging over USB recovers it. The diag beacon shows the reading on the first boot. |
| SafeBoot sleep, button reads pressed | Whether the press is real or stuck | **existing fleet behavior, not added here**: the button isn't armed, and the sleep is `TimedRestart` (about 1.5-3 mA, resets and re-checks) rather than a wake loop. SafeBoot logs the reads that decided it. |
| SafeBoot at power-on, below 1000 mV | Whether a cell is fitted | **existing fleet behavior, not added here**: treated as USB power, and boot continues. |
| Runtime cutoff at 3400 mV, any role | Whether the board will be recovered | **stop**: shuts down. On nRF52 that is terminal until USB is plugged in, so an X1 repeater on battery goes off-air at the cutoff instead of wrecking its cell. Your ruling that repeaters keep the cutoff (2026-08-26) applies. |
| LR2021 `setParams()`, any step fails | Whether the new settings took | **stop**: logged in every build, and the read-back logs a mismatch. The radio keeps receiving. |
| LR2021 receive, flag never completes | Whether a packet is still arriving | **stop**: cleared after the computed packet time. |

No branch this plan adds proceeds on an unconfirmed condition, so no fail-open grant is needed.

## 7. Verification

- **Named command:** `pio test -e native`, plus builds of every X1 and W12 env. Each Epic's PR shows both.
- **Acceptance bar:** A3, B1 and B2's tests pass, and C1-C2 pass on your unit with the captures posted on Epic C's issue.

## 8. Done when

- The as-received flash is backed up with matching passes, and the unit is registered and recorded.
- Your X1 runs the Offband diag BLE companion, which passed C1.
- SafeBoot reads the cell correctly on the X1, and SafeBoot and the cutoff agree.
- The LR2021 fixes are in and proven on the unit.
- Every X1 env is in CI and the release list, and the user guide covers the board.
- `OUTCOMES.md` is approved and all three Epic PRs report `MERGED`.

## 9. Your choices

None open. I decided these. Say so if you want any changed:

- **The image left on your unit** is the diag BLE companion, per the diag-builds-until-beta rule.
- **The backup tool** is carried from #2734 rather than waiting for it to merge. If #2734 lands first, A2 drops the copy.
- **The cutoff** is on every X1 role, per your 2026-08-26 ruling.

## 10. Carried-in work

| Item | Goes to |
|---|---|
| `c79500e6`, drop no-CRC packets fleet-wide | Its own task if wanted (§2 Out) |
| Tune engine on the X1 | #2622 |
| A recoverable nRF52 low-voltage shutdown | #882 / #1007, not this plan |

Agent: SilentWaterfall (session a0fe66ff)
