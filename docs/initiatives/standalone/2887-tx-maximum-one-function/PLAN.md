# Feature PLAN: one function decides the TX maximum, and the duplicates go

| | |
|---|---|
| **Feature** | [#2887](https://github.com/OffbandMesh/meshcore-firmware/issues/2887) · Citadel `Crosswire-emm` |
| **Serves** | Standalone. Owner ruling, 2026-12-30. |
| **Status** | Draft. §9 choices ruled by the owner 2026-12-30 (A, B, A). Approved when this PR merges. |
| **Owner** | Strycher |
| **Last updated** | 2026-12-30 |

## At a glance

- **What:** one function decides whether a TX power setting is in range, for every role and every way a setting arrives. It is called where the value is set and where it is read, so nothing can get around it. Every copy of the check that exists today because there was no single intercept is deleted.
- **Why now:** the owner ruled it, in his words: *"it shouldn't be the same test in 5M different places, it should be intercepted and evaluated where it's being set so that it's completely unavoidable."* He also asked for the duplication and bloat to be cleaned out in the same change.
- **How:** two Epics. Epic B gives every board with an external amplifier its own maximum, from evidence. Epic A builds the one function, puts the saved TX value behind it, adds a build check so an amplifier board can never be left unlimited, and deletes the duplicates.
- **Done when:** a TX setting above a board's limit, from any source, is saved and shown as what the radio actually applies, the reply says `capped at N`, every amplifier board sets its own maximum, and the per-path checks are gone.

## 1. Diagnosis

Checked on `firmware-base` at `6fd88a01` unless a line says otherwise. "#2186 branch" means BlackFinch's unpushed `epic/2186-cli-alignment` at `f7e450d2`.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | Every runtime change reaches the radio through one place, `RadioLibWrapper::setTxPower()`, which limits it with `offband::radioTxPower()` before the TX power map. But that limit is `kBoardTxPowerMax`, which is 30 on any board without a maximum of its own, so it passes 23–30 to a chip that can't take them. | [verified] `src/helpers/radiolib/RadioLibWrappers.cpp:99-118`; `src/helpers/TxPowerLimit.h:27-31,50` | The radio side has the right shape, a single intercept, but the wrong number. A3 makes it call the same function as the setter. |
| 2 | The saved value has its own check at seven places, and two of them use different rules: `limitTxPower()` at five, `constrain()` at one, and the companion load at another. | [verified] `src/helpers/CommonCLI.cpp:459,569,1735`; `examples/companion_radio/MyMesh.cpp:2807,6832`; `examples/kiss_modem/KissModem.cpp:607`; `examples/simple_secure_chat/main.cpp:498` | These are what the ruling replaces (A3, A4). |
| 3 | The #2186 branch adds an eighth: `RadioCliOverrides` intercepts the 1.18 `set tx` and checks it again. | [verified] #2186 branch, `src/helpers/cli/RadioCliOverrides.cpp:22-32`; Agent Mail 2054 | The 1.18 path must go through the same setter. Epic A lands first, and #2186 rebuilds onto it (§4). |
| 4 | **Two different maximums for the same board.** `kBoardTxPowerMax` falls back to 30. The companion's `MAX_LORA_TX_POWER` falls back to `LORA_TX_POWER`. Only 13 of 95 variant `platformio.ini` files set `MAX_LORA_TX_POWER`. | [verified] `src/helpers/TxPowerLimit.h:27-31`; `examples/companion_radio/MyMesh.h:98-99`; `git grep -l MAX_LORA_TX_POWER -- variants` | On 82 boards a companion and a repeater have different limits. One function means one number (A2). |
| 5 | **No chip goes above 22 dBm, and 30 has no hardware behind it.** RadioLib accepts −9..22 on SX1262, SX1268 and LR1110 (high-power), and on LR2021 below 1 GHz. SX1276 boards accept only 2..17 and 20 on PA_BOOST. STM32WLx accepts −9..22 or −17..14, depending on the PA path. | [verified] RadioLib 7.7.1: `SX1262.cpp:208-213`, `SX1268.cpp:210-212`, `LR1110.cpp:131-136`, `LR2021_config.cpp:182-194`, `SX1278.cpp:394-414`, `STM32WLx.cpp:98-116` | The chip's range is the only honest fallback, and it isn't one number per chip family (A2, choice 1). |
| 6 | **An out-of-range setting fails silently.** RadioLib refuses it, the wrapper logs the error only on the debug log, and the radio keeps its old power. Meanwhile the saved value, `get tx` and the app all show the refused number. | [verified] `RadioLibWrappers.cpp:108-117`; `SX1262::setOutputPower` returns from `checkOutputPower` before touching the chip (`SX1262.cpp:196-199`) | A `set tx 30` on an unlimited repeater replies `OK` and changes nothing. A `set tx 18` on an SX1276 board does the same. The new setter saves what the radio will apply (A2). |
| 7 | Every RadioLib radio reports its own range: `PhysicalLayer::checkOutputPower(power, &clipped)` is virtual and gives the nearest value the chip accepts. | [verified] RadioLib 7.7.1 `PhysicalLayer.h:647` | The firmware can ask the radio instead of keeping its own table of chips (choice 1). |
| 8 | **The repeater, room server and sensor never check TX on their normal prefs load.** `CommonCLI::loadPrefs` reads `/prefs.json` through `loadSerial` with no TX check. Only the two legacy loaders check it. | [verified] `CommonCLI.cpp:294-312` (no check); `:459`, `:569` (the legacy loaders); `src/helpers/CommonCLI.h:168` `def("tx", _parent->tx_power_dbm)` | A saved 30 loads as 30. Checking at the field fixes it with no new code (A3). |
| 9 | Each role's TX default is written straight into the field in its constructor, which runs before `setup()` and before the radio exists. The radio also starts at `LORA_TX_POWER` in its own `begin()`, mapped through the TX power table but not limited by the board's maximum. | [verified] companion `MyMesh.cpp:2659` (in `MyMesh::MyMesh`), repeater `:1271`, room server `:662`, sensor `SensorMesh.cpp:726`, terminal chat `main.cpp:290`; boot drive `src/helpers/radiolib/CustomSX1262.h:60-61` | A default can't be checked against a radio that isn't up yet. The build checks it against `MAX_LORA_TX_POWER` instead, and A3 runs it through the setter once the radio has reported its range. No board today starts above its own maximum (W12 4/4, Station G2 7/19), and the build check keeps it that way. |
| 10 | The radio comes up before prefs load on every role. | [verified] `radio_init()` before `the_mesh.begin()`: companion `main.cpp:560,581`, repeater `main.cpp:1412,1456`, room server `main.cpp:88,128`, sensor `main.cpp:111,149`, terminal chat `main.cpp:577,583`; KISS `main.cpp:91` before its TX callback | Loading from flash happens after the radio is up, so the radio can report its range before any loaded value is set (A2). Constructor defaults still come first (finding 9), so A3 puts the stored value through the setter once the range is known. A1 keeps the order with a test. |
| 11 | The radio-prefs setter is unsigned in both copies, and on the #2186 branch the getter is too. A −20 would be stored as 236. | [verified] #2186 branch: `src/helpers/CommonRadioPrefs.h:38-39`, `src/helpers/CommonCLI.h:204`, `examples/companion_radio/NodePrefs.h:153` | The one setter is signed all the way (A3). |
| 12 | The companion keeps its own copies of three prefs classes, marked `COPIED from CommonCLI (for now)`. | [verified] `examples/companion_radio/NodePrefs.h:92,121,138` | `RadioPrefs` holds the TX field, so it's in scope. `GPSPrefs` and `RepeatPrefs` aren't about TX, so they're out (§2). |
| 13 | Six boards still define a `radio_set_tx_power()`, and four of them write the chip directly, skipping the wrapper. Nothing calls any of them: 1.16.0 removed the callers. | [verified] `variants/{heltec_rcc6,lilygo_teth_elite,rak11310}/target.cpp`, `variants/xiao_c6/XiaoC6Board.cpp`, `variants/meshsmith_photon_{esp32c6,nrf52}/target.cpp`; `git grep radio_set_tx_power` finds no call; `docs/plans/2026-06-14-meshcore-1.16.0-merge-plan.md:82` | Dead code, and a bypass if anyone calls it. Deleted (A4). |
| 14 | The three CLI roles each have a `setTxPower(int8_t)` callback, and each is the same single line, `radio_driver.setTxPower(power_dbm)`. | [verified] `simple_repeater/MyMesh.cpp:1460-1462`, `simple_room_server/MyMesh.cpp:840-842`, `simple_sensor/SensorMesh.cpp:857-859` | One shared implementation (A4). |
| 15 | The companion reports its maximum to the app, and the GUI reads its own copy of the maximum. The GUI also has its own minimum, 0 rather than −9. The GUI saves through `cmdSetTxPower`, the same path as the app. | [verified] `MyMesh.cpp:4706-4707` (the app frame); `ui-gui/UITask.cpp:1995` `txMax()`; `ui-gui/SetupScreens.cpp:444,1587` (`StepSpec{0, txMax(), 1}`), `:1613`, `:2206`; `ui-gui/UITask.cpp:2010` | The app's and the GUI's range come from the same function (A4). The app frame keeps its byte, so stock clients are unaffected (§2). Whether the GUI keeps 0 as its lowest step is a screen choice, so A4 keeps it, but the number comes from the function. |
| 16 | The ESP-NOW radio's setter is unsigned and multiplies by 4 for `esp_wifi_set_max_tx_power()`. | [verified] `src/helpers/esp32/ESPNOWRadio.cpp:75-77` | A negative setting wraps. The two ESP-NOW envs report their range through the same mechanism (A2). [hypothesis] the range is 2..20 dBm; A2 checks it against the ESP-IDF documentation. |
| 17 | Amplifier boards already show that the chip's maximum isn't a safe limit: the Station G2 sets 19, and the W12 sets 4, its amplifier's input limit. Two boards carry measured TX power tables (Photon-1W, L1 Pro 1W). The L1 Pro 1W also has a hardware drive ceiling in its radio class. | [verified] `variants/station_g2/platformio.ini:21`; `variants/meshnology_w12/platformio.ini:31`; `src/helpers/radiolib/TxPowerMaps.h`; `variants/wio-tracker-l1-1w/target.h:13-21` | An amplifier board with no maximum of its own must fail the build (A5, Epic B). |
| 18 | **Candidate amplifier boards that set no maximum**, from their own build files: T-Beam 1W, generic E22, EoRa-S3, GAT562 30S Mesh Kit, the Ikoka `_e22_30dbm` envs, RAK3401 (SKY66122 FEM), and T-ETH Elite (default 8 dBm). | [hypothesis] names, comments and defaults in each `variants/*/platformio.ini`; not confirmed against a schematic | Epic B confirms the list from schematics and datasheets before setting anything. The Ikoka boards differ by env, not by variant. |

## 2. Scope

**In:**
- Every role that saves a TX setting: companion, repeater, room server, sensor, KISS modem and terminal chat. Every way a setting arrives: CLI `set tx` (both the 1.17 and the 1.18 CLI), the companion app frame, the GUI, prefs load (current and legacy), and constructor defaults.
- Every RadioLib radio class, and the ESP-NOW radio.
- Deleting every duplicate the single intercept replaces (findings 2, 3, 4, 11, 13, 14, 15).
- A build check for amplifier boards, and a maximum from evidence for each one.

**Out:**
- The companion's `GPSPrefs` and `RepeatPrefs` copies (finding 12). That's real duplication, but it isn't about TX. Say so if you want it in.
- Any protocol or client change. The app frame keeps its one-byte maximum. On boards with no maximum today, the companion's reported maximum is still the chip's top, which is 22 on almost all of them, so a stock client sees the same number. Where it does change, it's because the old number couldn't be applied.
- The TX power tables' values (#1021). Epic B adds a table only for a board with a measured curve.

## 3. Epics

Each Epic ends with a verification task and gets one PR. The tasks are filed once this plan merges.

### Epic B: every amplifier board gets its own maximum ([#2894](https://github.com/OffbandMesh/meshcore-firmware/issues/2894))

| Task | Pts |
|---|---|
| **B1 · The list:** every board and env with an external amplifier, from its schematic or module datasheet, starting from finding 18. Each entry cites its source. Boards with no amplifier are listed too, so nothing is left unclassified. | 3 |
| **B2 · The values:** for each amplifier board, the maximum safe drive, from the vendor's specification, or from a bench sweep on a unit we hold. The GAT562 30S sweep is already on file (#2831). A board with no evidence goes in a table for the owner, with what's known. Nothing is guessed. | 3 |
| **B3 · Set them:** `MAX_LORA_TX_POWER`, or a TX power table where a measured curve exists, on each amplifier board, with the source cited beside it. The amplifier list for A5's check lives here, as data. | 2 |
| **B4 · Epic verification:** every changed env builds, the list and every ruling are posted on the issue, and the docs-impact record is written. | 1 |

### Epic A: one function, duplicates deleted ([#2893](https://github.com/OffbandMesh/meshcore-firmware/issues/2893))

| Task | Pts |
|---|---|
| **A1 · Failing tests,** positive and negative: the one function against a mock range for every radio family the fleet builds. That's SX1262/SX1268 and LR1110 (−9..22), SX1276 (2..17 and 20, so 18 and 19 give 17, and 0 gives 2), STM32WLx's two PA paths, LR2021 below 1 GHz, and ESP-NOW. Each is taken from the RadioLib or ESP-IDF source it cites. Then a board maximum below the chip's, and a board with a TX power table. The saved field accepts a value only through the setter: a `static_assert` that `int8_t` can't be assigned to it. An out-of-range stored value reads back in range. Every write path saves and replies correctly: CLI `set tx` on each role, the app frame, the GUI save, KISS, terminal chat, `/prefs.json` and the legacy loads. A test that the radio reports its range before prefs load on every role (finding 10). Each fails before A2 and A3. | 5 |
| **A2 · The one function and the board's range:** `offband::limitTxPower(requested)` clamps to the board's maximum, then to the nearest value the radio accepts. The board's maximum is `MAX_LORA_TX_POWER` where the build sets one, and otherwise the radio's own top. Each radio reports its range once, when it starts (choice 1): RadioLib classes through `checkOutputPower()`, and ESP-NOW from its documented range. On a board with a TX power table, the setting is an index into the table, not a chip drive, so its range is the table's (0..`MAX_LORA_TX_POWER`). The chip check is skipped there, because the table's drives are already proven valid at compile time (`isValidTable`). A `static_assert` keeps such a board's `MAX_LORA_TX_POWER` within the table. Where a board sets a maximum, a `static_assert` also keeps its `LORA_TX_POWER` at or below it, so the radio's boot drive can't start above the board's limit. One function, no fallback number. | 4 |
| **A3 · One way in:** the saved TX field becomes a one-byte type whose only write is `set()`, which calls A2's function and returns what it saved and whether it was capped. Assigning a plain number to it doesn't compile. `ConfigSerializer` gets an overload that parses into a temporary and calls `set()`. The two legacy binary loaders read into a temporary and call `set()`, never into the field's bytes. When the radio reports its range, the stored value goes through `set()` once, so a constructor default ends up in range too. That's the same function, not a second rule. The type lives in `src/helpers/` and is shared, so it is the one setter for every prefs class. Both `RadioPrefs` copies on base (`src/helpers/CommonCLI.h`, `examples/companion_radio/NodePrefs.h`) hold it, and neither keeps a setter body of its own. `RadioLibWrapper::setTxPower()` calls the same function. Epic A is built on base, ahead of #2186 (choice 2). #2186 then rebuilds onto it: `CommonRadioPrefs` holds this type rather than its `uint8_t` virtuals, and the 1.18 `set tx` uses `set()` with no `RadioCliOverrides` check. | 4 |
| **A4 · Delete the duplicates:** the seven per-path checks; `kBoardTxPowerMax`'s 30 fallback and the companion's `LORA_TX_POWER` fallback; both unsigned setter bodies; the maximum passed as a parameter; the six dead `radio_set_tx_power()` functions and their declarations; the three single-line role callbacks, replaced by one; the per-site `#2761`/`#2762` comments; and the per-path tests that A1's suite replaces. The app frame, the GUI's `txMax()` and the CLI reply read A2's maximum. The PR reports net lines removed. | 4 |
| **A5 · Build check:** config-lint fails any env on B3's amplifier list that has neither `MAX_LORA_TX_POWER` nor a TX power table, and any env B1 didn't classify. It's proven with mutation negatives. A board maximum above its chip's top is caught at boot (choice 1): the radio's own range wins, the reply says `capped at N`, and the boot writes a safety-log record. | 2 |
| **A6 · Docs:** the CLI reference for `set tx` and its `capped at N` reply, the board guides that mention a TX range, the docs-impact record, and a changelog fragment. | 2 |
| **A7 · Epic verification:** native suite and the full CI matrix. On the bench, after a full backup each: a plain SX1262 board as a repeater and as a companion (`set tx 30` saves 22 and replies `capped at 22`; `get tx`, the app and a reboot all show 22; the transmitted level is unchanged), and the L1 Pro 1W (its table board's output is unchanged across 0..22). Results posted on the issue. | 3 |

## 4. Order and dependencies

- **Epics A and B both start once this plan merges, and run alongside each other.** B's edits are build flags and data only.
- **Epic A goes before #2186** (choice 2, owner 2026-12-30: *"you probably need to go before #2186 merges and BlackFinch needs to build/rebuild around you"*). A is built on `firmware-base`. #2186 isn't pushed and has no PR, so it rebuilds onto A: its `CommonRadioPrefs` holds A3's type, and its 1.18 `set tx` drops the `RadioCliOverrides` check (finding 3). BlackFinch is told before A3 starts, and again when A merges.
- **Epic A's PR merges after Epic B's.** A5's build check fails any amplifier board that B hasn't given a maximum.
- A3 and A4 touch `CommonCLI`, the companion's `NodePrefs`, `MyMesh` in every role, and `ui-gui/`. ChartreuseOtter's Epic Z (#2633) edits `ui-gui/` and has confirmed it changes no TX code. Reserve on Agent Mail before editing, and whichever lands second rebases.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Epics B and A: build, test, open their PRs, and the A7 bench flashes. | The Feature's two Epics. |
| **Merges** | 2: Epic B's PR, then Epic A's, each after owner approval. | One PR per Epic. |
| **Epic verification** | Owner. He approves each PR after its verification results are posted. | B's evidence is per-board sources and rulings. A's includes on-air checks that no command the merge hook runs can make. |
| **Owner steps during the run** | Rule on every B2 board without evidence. Name the plain SX1262 bench unit for A7, and put the L1 Pro 1W on USB. | Rulings and his own hardware. |
| **Stops** | A B1 board that can't be classified. Any A2 range a radio reports that disagrees with the RadioLib source. Any A7 step that fails, or a transmitted level that changes on a board that wasn't capped. | Each means the plan's assumption is wrong. Report and wait. |
| **Flash** | The two A7 bench units, each after a full backup, on the owner's go for the A7 session. | The grant format allows one device per flash budget, so `flash` is `null`. |

```grant-terms
{
  "epic_chain": [2894, 2893],
  "chain": false,
  "verification": { "mode": "owner" },
  "merge": { "budget": 2, "basis": "Two Epics (B, A), one PR each" },
  "flash": null,
  "reset": null,
  "expires_after_hours": 336
}
```

`expires_after_hours` is 336 because Epic A's PR waits on Epic B's, and B waits on per-board evidence and the owner's rulings.

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| A2, a radio that reports no range | What its range is | **stop at build time.** Every radio class compiled into an env must report one. An env that doesn't compile is better than a guessed range. |
| A3, a `set()` before the radio has reported its range | What the board's range is yet | **stop loudly.** The value is held unchanged, the safety log records it, and it goes through `set()` when the range arrives. A1 proves no role calls `set()` before `radio_init()` (finding 10). |
| A2, a requested value inside a chip's gap (SX1276 18 or 19) | Whether to round down or up | **round to what the chip accepts:** `checkOutputPower()`'s own `clipped` value, 17 for 18 and 19 (`SX1278.cpp:407`), reported as `capped at 17`. Below the chip's minimum it can only go up, to the minimum (SX1276: 2), and that's reported as capped too. |
| A5, a board on neither B3 list | Whether it has an amplifier | **fail the build.** B1 classifies every env, so an unlisted one is new and needs classifying. |
| B2, a board with no vendor figure and no unit | Its safe maximum | **ask:** it goes in the owner's table with what's known, and nothing is set until he rules. |
| A7, a transmitted level that changes on a board that wasn't capped | Whether the change is intended | **stop:** post the measurement, and the owner rules. |

No branch proceeds on an unconfirmed condition, so no fail-open grant is needed.

## 7. Verification

- **Named command:** `pio test -e native` and config-lint (`scripts/` checks run by CI), plus a build of every changed env. Each Epic's PR shows the outputs. The full CI matrix is the merge gate.
- **Acceptance bar:** A1's tests pass, positive and negative. A5's mutation negatives fail as intended. B4's list and rulings, and A7's bench results, are posted on their issues.

## 8. Done when

- One function decides whether a TX value is in range. A search for `limitTxPower(` or `constrain(` on the TX field, outside that function and its tests, finds nothing.
- A write to the saved TX field that skips the setter doesn't compile.
- Every role saves and shows the value the radio actually applies, and the reply says `capped at N` when it was limited.
- Every board has one maximum, the same for every role on that board.
- Every amplifier board sets its own maximum or TX power table, citing its source, and config-lint fails one that doesn't.
- Every duplicate in §3 A4 is deleted, and the PR reports net lines removed.
- The full CI matrix is green, and both PRs are merged.

## 9. Your choices

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | Where a board with no maximum of its own gets its range | **Ask the radio.** At start-up each radio reports its own range: RadioLib's `checkOutputPower()` for every RadioLib chip, which already knows the SX1276 gap and the STM32WL's two PA paths. No table of chips in the firmware. A board maximum set above the chip's top is caught at boot rather than at build time. **This differs from step 1 of the approach recorded on #2887, which said "fails the build".** | **A table in the firmware.** One entry per radio class (seven), kept in step with RadioLib by a test. A board maximum above its chip's top fails the build, as #2887 says. But it's a second copy of what RadioLib already knows, which is the kind of duplicate this Feature deletes. | A | **A (owner, 2026-12-30).** |
| 2 | When Epic A is built | **After #2186 merges.** The setter goes into `CommonRadioPrefs`, which #2186 adds, and the 1.18 `set tx` gets it with no override. | **Now, on base.** A writes its own shared radio-prefs setter, and #2186 rebases onto it and drops `RadioCliOverrides`. A lands sooner, but two branches build the same class. | A | **B (owner, 2026-12-30):** *"you probably need to go before #2186 merges and BlackFinch needs to build/rebuild around you."* #2186 has no PR and isn't pushed, so waiting had no end date. A3's shared type is the setter, so #2186 adopts it rather than building a second one. |
| 3 | The L1 Pro 1W's drive ceiling in its radio class (`DriveCeilingRadio`, `WIO_1W_DRIVE_CEILING=10`) | **Keep it.** It's a hardware stop on raw drive, inside the radio class, below every software path, including one added later that skips the wrapper. It's one class on one board, and a different rule from the setting's maximum. | **Delete it.** The board's TX power table already tops out at raw 10, and every path maps through the table, so a compile-time check that the table's top raw drive is at or below 10 does the same job. About 60 lines and a test suite less. The Gemini review of this plan recommended B, as a second runtime clamp. | A | **A (owner, 2026-12-30).** |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| ChartreuseOtter's three companion sites: the constructor default, `txMax()` and `applyPreset` (Agent Mail 2091) | Findings 9 and 15; A3, A4 |
| BlackFinch's `uint8_t` setter trap (Agent Mail 2054) | Finding 11; A3 |
| My Agent Mail 2055 told BlackFinch to keep `RadioCliOverrides`. That was wrong under the ruling, and Agent Mail 2090 says so. | Finding 3; A4 |
| GAT562 30S conducted sweep (#2831) | B2 |

Feature #2887, Epics P #2892, A #2893 and B #2894, and task P1 #2895 are filed, each with a Citadel task. The Epic A and B tasks are filed when this plan merges.

Agent: FuchsiaPuma (session 470679d4)
