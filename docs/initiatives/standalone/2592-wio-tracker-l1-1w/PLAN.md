# Feature PLAN: Seeed Wio Tracker L1 Pro 1W support

| | |
|---|---|
| **Feature** | [#2592](https://github.com/OffbandMesh/meshcore-firmware/issues/2592) · Citadel `Crosswire-77n` |
| **Serves** | Standalone. Board support for a new radio that Offband-testers already hold. |
| **Status** | Approved: PR #2646 merged 2026-12-27. Amendment 1 (owner ruling 1 of 2026-12-28: a measured TX power table replaces the drive cap) is approved when its PR merges. |
| **Owner** | Strycher |
| **Last updated** | 2026-12-29 (amendment 3, owner ruling 2026-12-29: Epic D is dropped, because every role was already verified on the bench unit. Changed: At a glance, §3 (the Epic list and the dependency notes), §8, §10. §5 is left as written: it records what the original merge authorized.) Before that, 2026-12-28 (amendment 2, owner direction 2026-12-28: the tester's unit is on the owner's bench, so every on-device check runs there, and Epics B and C run as one Epic, #2823. Changed: At a glance, §3 (Epic B), §8.) Before that, 2026-12-28 (amendment 1: the drive cap of 12 became a measured 0-22 TX power table, from the #2734 sweep. Changed: At a glance, findings 4 and 12, §2, A2, A5, the design section, §4, the tester sheet, stops, §6, §8, §9 choice 3 (ruled: default 22) and §10.) |

## At a glance

- **What:** Offband companion, then repeater, room server and sensor firmware for the Seeed Wio Tracker L1 Pro 1W.
- **Why now:** units are in testers' hands. No Offband image is safe on the board. The regular L1 images never power the radio, and they request full chip drive into a 1 W amplifier.
- **How:** Epic A brings up the companion with a measured TX power table: the user's 0-22 setting translates to a raw chip drive, 22 to raw 10 (+28.9 dBm), and nothing above raw 10 ever reaches the chip. It also makes every board that sets a TX maximum enforce it on every role and path, which fixes Station G2 and Meshnology W12 builds that ignore theirs today. Epic B (#2823, Epics B and C merged) adds the other roles.
- **Done when:** every role boots and passes its verification on the bench 1W, the envs are in CI and the release list, and the user guide covers the board.

**Amendment 2 (2026-12-28):** a tester's 1W is on the owner's bench. A6, A7 and the #2734 sweep ran on it. Every on-device check from Epic B on runs on that unit, flashed by the session under the owner's per-flash approval, with a full flash backup first. No diagnostic builds go out to testers. The original text, kept below for Epic A, assumed the owner had no unit.

**Amendment 3 (2026-12-29):** Epic D is dropped (owner ruling, 2026-12-29). It was to run every role together on a unit and record the result in `OUTCOMES.md`, and it was written when the plan assumed testers would do the on-device checks. Every role has since been checked on the bench unit: the companion by the owner (Epic A, #2596), and the repeater, room server and sensor under Epic #2823 (results on #2825). An integration run would repeat those checks and verify nothing new. No `OUTCOMES.md` is written for this Feature.

## 1. Diagnosis

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | The SX1262 and its amplifier sit behind a power switch: `LORA_PWR_EN` on P0.14 (D33) turns on a TPS62A03 3.3 V regulator that feeds the radio module. | [verified] Seeed system block diagrams; upstream MeshCore `variants/wio-tracker-l1-1w/variant.h:83-85` (`SX126X_POWER_EN LORA_PWR_EN`); Meshtastic `seeed_wio_tracker_L1_Pro_1W` variant | Without driving it, the radio never powers up. The L1 images don't drive it. Needs its own variant (A1). |
| 2 | The radio module is an SX1262 plus a Skyworks SKY66122-11 front end, rated to 30 dBm. | [verified] Seeed Dev Kit datasheet (SKU 100098816), spec table | Chip drive is amplified. The board default of `LORA_TX_POWER=22` (`variants/wio-tracker-l1/platformio.ini:14`) would overdrive it. |
| 3 | Seeed warns: "do not configure the SX1262 chip's transmit power to 14 dBm", because it can saturate the amplifier or collapse the supply. Seeed also says the default output is 30 dBm, and that output falls to 22 dBm at about 3.512 V. | [verified] Seeed product guide, page 2 | 14 is a known-bad drive. Anything below it is unmeasured. |
| 4 | When this plan was written, nobody had published a measured drive-to-output figure for this board. Upstream MeshCore caps drive at 2 only on its unreleased `dev` branch (`f312df71`, 2026-12-15), with no measurement or stated reason; its `main` branch and its 1.18.0 and 1.19.0 releases set `LORA_TX_POWER=22` with no cap. Meshtastic's 10-11 dB gain table is marked "TODO: verify against measured output". | [verified 2026-12-27] upstream branches and tags; Meshtastic `src/configuration.h` | The original cap of 12 was inferred. Finding 12 replaces it with a measurement. |
| 5 | Our firmware passes the TX setting straight to the chip. Every path ends at `RadioLibWrapper::setTxPower()` → `setOutputPower()` (`src/helpers/radiolib/RadioLibWrappers.cpp:56-57`). The radio's `begin()` receives `LORA_TX_POWER` (`src/helpers/radiolib/CustomSX1262.h:56`, `:61`), and RadioLib's `SX1262::begin()` applies it by calling the virtual `setOutputPower()`. | [verified] code read; RadioLib `src/modules/SX126x/SX1262.cpp` (`begin()` → `setOutputPower(cfg.power)`) and `SX1262.h:161` (`virtual ... override`) | On the 1W, a radio-class `setOutputPower()` override is the one place every raw drive passes, boot included, so the raw-10 stop lives there (A2). The table applies in the wrapper, so boot needs the table's value passed in explicitly (A2). Fleet-wide, the clamp sits in `RadioLibWrapper::setTxPower()`, with a build check covering boot (A9). |
| 6 | The TX setting has four entry points, and they disagree. The companion app's command rejects values above `MAX_LORA_TX_POWER` with `ERR_CODE_ILLEGAL_ARG` (`examples/companion_radio/MyMesh.cpp:4911-4916`, `:6589`). CLI `set tx` saves any integer unchecked, with no range at all (`src/helpers/CommonCLI.cpp:1522-1525`). Prefs loading limits it to −9..30 (`CommonCLI.cpp:390`, `:500`) or −9..`MAX_LORA_TX_POWER` (`MyMesh.cpp:2755`). `MAX_LORA_TX_POWER` defaults to `LORA_TX_POWER` (`examples/companion_radio/MyMesh.h:97-98`). | [verified] code read | The owner's rule, "accept, save at the maximum, report it", needs changes on the app and CLI paths (A9). |
| 7 | Pin map: Seeed's wiki table disagrees with upstream and Meshtastic on LoRa CS, MOSI, MISO, VDET, BAT_ADC and charge STAT. Seeed's block diagrams, captioned "Based on schematic V1.2", side with upstream and Meshtastic on every one. | [verified] diagrams read 2026-12-24; table in #2592 | Use the diagram pins. The first tester boot confirms them (A6, A7). |
| 8 | The nRF52 core calls `initVariant()` before it starts the loop task that runs `setup()`. Upstream's 1W `initVariant()` drives `VBAT_ENABLE` HIGH. SafeBoot runs from `setup()` (`examples/companion_radio/main.cpp:460`). | [verified] Adafruit nRF52 core `cores/nRF5/main.cpp`; upstream `variant.cpp:66-68` | The battery divider is already on when SafeBoot reads it. The env must leave `SAFEBOOT_VBAT_ENABLE_PIN` undefined, as the L1 does (#602): SafeBoot releases that pin to its inactive level after sampling (`src/SafeBoot.cpp`, `readVbatMillivoltsLight()`), which would switch the divider off. A reading below 1000 mV is taken as "no battery" and boot continues (`src/SafeBoot.cpp:921-927`, `kSafeBootMinPlausibleMv` in `src/helpers/SafeBootWake.h:125`), so a dead or wrong battery pin reading near 0 mV boots. Only a reading between 1000 mV and the 3400 mV sleep threshold sends the board back to sleep. |
| 9 | D5 is the amplifier's VDET detector input, not an RF switch. The RF switch is DIO2. | [verified] Seeed diagrams; upstream variant | D5 stays undriven. |
| 10 | Two boards set a hardware TX limit that their repeater and room server builds ignore. Station G2 sets `MAX_LORA_TX_POWER=19` ("max output without burning out the PA") and Meshnology W12 sets `MAX_LORA_TX_POWER=4` (GC1109 front end, saturates at about 3-4 dBm). Both set it in the base section that their repeater and room server envs inherit. Only the companion reads `MAX_LORA_TX_POWER`. `CommonCLI` saves `set tx` unchecked and reloads with a flat −9..30 (finding 6), so `set tx 22` on a Station G2 or W12 repeater is saved and applied. Both boards also build a KISS modem, whose `HW_CMD_SET_TX_POWER` saves and applies the value unchecked (`examples/kiss_modem/KissModem.cpp:593-604`), and W12 builds a terminal chat, whose `set tx` does the same (`examples/simple_secure_chat/main.cpp:496`). | [verified] code read: `variants/station_g2/platformio.ini:21`, `variants/meshnology_w12/platformio.ini:31`, `src/helpers/CommonCLI.cpp:390`, `:500`, `:1522-1525`; every role's runtime power change ends at `radio_driver.setTxPower()` (companion `MyMesh.cpp:2906`, `:6592`; repeater `MyMesh.cpp:1355`, `:1461`; room server `:730`, `:841`; sensor `SensorMesh.cpp:775`, `:858`; KISS `main.cpp:67`; terminal chat `main.cpp:591`). [hypothesis] the PA damage itself; not observed on hardware. Present since upstream. | Every board's maximum has to apply on every path, not only in the companion (A9). |
| 11 | Most boards' "maximum" is their default TX setting, not a hardware limit. 10 of 94 variant files set `MAX_LORA_TX_POWER`; in the companion the other 84 fall back to `LORA_TX_POWER` (`examples/companion_radio/MyMesh.h:97-98`). The repeater, room server and sensor have no per-board maximum at all. | [verified] survey of `variants/*/platformio.ini`, 2026-12-26 | A9 keeps each board's current effective range: companion maximum unchanged, CLI maximum 30 wherever a board sets none. On a board that sets no maximum, the companion and the repeater keep different ranges, as they do today. Unifying those would change ranges on 84 variant files, so it is not part of this plan. |
| 12 | Measured on a tester's unit, conducted through a 40 dB pad into a tinySA (±0.6 dB), raw drive −9 to 15: output peaks at +28.9 dBm at drive 10 in all six runs. Drives 11-13 give no more, and drives 14 and 15 read +29.4. The curve backtracks between drives 3 and 8 (drive 4 reads +25.8 averaged over its six runs, drive 5 +22.4), because RadioLib's optimized PA table changes duty cycle, hpMax and register value together. Seeed's Wio-SX1262-1W module datasheet recommends a setting of 12 at most and warns that damage risk is extremely high above 15. | [verified] #2734 sweep, data in `docs/measurements/2734-wio-l1pro-1w-sweep-20261227.jsonl` (PR #2756); Seeed module datasheet p.8 | Owner ruling 1 (2026-12-28): a 0-22 table with 22 at raw 10 (A2). |

## 2. Scope

**In:**
- A `variants/wio-tracker-l1-1w/` variant with the diagram pin map and `LORA_PWR_EN` sequencing.
- The 1W's measured 0-22 TX power table, through the #1021 per-board table mechanism, plus a radio-level stop at raw 10, per owner ruling 1 (2026-12-28).
- Every board handles a request above its own maximum the same way: save the maximum and answer OK, on the app command and the CLI (owner ruling, 2026-12-26). This fixes the Station G2 and W12 repeaters (finding 10).
- Companion BLE and USB envs with `_diag` twins (Epic A). Repeater (Epic B). Room server and sensor (Epic C).
- CI matrix and `.github/release-envs.txt` entries, a `docs/changes` record, and a user-guide page with a warning not to flash L1 images onto the 1W.
- Diagnostic builds to testers through `diag-build.yml`, per owner ruling 4.

**Out:**
- The #1955 tune feature on this board (owner ruling 2).
- Upstream's per-transmit OCP check and its opt-in battery TX guard (`WIO_L1_1W_TX_GUARD`). Neither has a measurement behind it. The #2734 sweep ran on battery plus USB, held 4.18-4.19 V and saw no reset through raw 15, so it gives no evidence either is needed at a full battery. The low-battery behavior Seeed describes (finding 3) is still unmeasured and decides it. If so, it gets its own Epic.
- Detecting an L1 image on 1W hardware at runtime. The image can't tell which board it's on without powering the radio. The user guide warning covers it.

## 3. Epics

Each Epic ends with a verification task and gets one PR. Epic A is filed (#2596). Epics B and C were filed as one Epic, #2823. Epic D was dropped by amendment 3.

**Epic B: repeater, room server and sensor ([#2823](https://github.com/OffbandMesh/meshcore-firmware/issues/2823)), amendment 2.** Epics B and C as one Epic, one PR, one bench session, per the owner's direction to be efficient. B1 ([#2824](https://github.com/OffbandMesh/meshcore-firmware/issues/2824)): `WioTrackerL1_1W_repeater`, `_room_server` and `_sensor` on the `[WioTrackerL1-1W]` base, plus a `_repeater_diag` twin (not released); CI matrix, release list, flasher map, guide. B2 ([#2825](https://github.com/OffbandMesh/meshcore-firmware/issues/2825)): flash backup, then the repeater diag build (boot, applied drive at or below raw 10 for setting 22, advert heard with RSSI/SNR), then the room server and sensor (boot and advert), on the bench 1W. Nothing new is designed; every role reuses A1, A2, A9 and A10.

### Epic A: companion bring-up ([#2596](https://github.com/OffbandMesh/meshcore-firmware/issues/2596))

| Task | Pts |
|---|---|
| **A1 · Variant directory, pin map and `LORA_PWR_EN` sequencing ([#2597](https://github.com/OffbandMesh/meshcore-firmware/issues/2597)):** copy the L1 variant as a base and apply the diagram pins (finding 7). `LORA_PWR_EN` stays LOW until radio init (so it is LOW during a SafeBoot sleep), goes HIGH before radio init, stays HIGH while the radio is in use, and goes LOW at power-off. `VBAT_ENABLE` HIGH in `initVariant()`. No `SAFEBOOT_VBAT_ENABLE_PIN` (finding 8). D5 undriven. Checked by a build of every 1W env and a pin-map unit test against the diagram table. | 4 |
| **A2 · TX power table and drive stop ([#2598](https://github.com/OffbandMesh/meshcore-firmware/issues/2598)):** the 1W's table entry (`OFFBAND_TX_MAP_WIO_L1_1W`) in the #1021 mechanism, the 1W radio-class stop at raw 10, and the 1W env values. See "TX power design" below. Positive and negative native tests in CI. | 3 |
| **A9 · Every board enforces and saves its own maximum (filed when this plan merges):** `RadioLibWrapper::setTxPower()` clamps to `MAX_LORA_TX_POWER` whenever the build defines it, so no role or caller can exceed it. The app command and `CommonCLI` save the maximum and answer OK instead of rejecting or saving unchecked. Fixes the Station G2 and W12 repeaters and room servers (finding 10). See "TX power design" below. Native tests, plus builds of every Station G2 and W12 env. | 4 |
| **A10 · KISS modem and terminal chat save the maximum (filed when this plan merges):** `KissModem::handleSetTxPower()` and the terminal chat's `set tx` save and report the clamped value, so their reported setting matches what the radio uses. Native tests in `test_kiss_modem`. | 3 |
| **A3 · Boot beacon and charge STAT on the diag builds ([#2599](https://github.com/OffbandMesh/meshcore-firmware/issues/2599)):** `OFFBAND_BOOT_BEACON` on the `_diag` twins. The first boot prints the SafeBoot battery reading, the `LORA_PWR_EN` state, radio init status and the applied drive. The `_diag` builds also log, on every change, the saved setting and the raw drive the radio class actually applies, so a tester can see the table and the raw-10 stop work, not just the saved setting. Charge STAT on P1.15. | 3 |
| **A4 · Envs, CI matrix and release list ([#2600](https://github.com/OffbandMesh/meshcore-firmware/issues/2600)):** `WioTrackerL1_1W_companion_radio_ble`, `WioTrackerL1_1W_companion_radio_usb` and their `_diag` twins. Add the release envs to `ci.yml` and `.github/release-envs.txt`. config-lint passes. | 3 |
| **A5 · Changes record and user guide draft ([#2601](https://github.com/OffbandMesh/meshcore-firmware/issues/2601)):** `docs/changes` entry. A user-guide page covering the board, its TX power table (the setting is 0-22 like every board, and the page lists the measured dBm for each, with 22 at about +28.9 dBm, about 780 mW), and the warning against L1 images. The CLI reference documents the fleet-wide change: `set tx` above a board's maximum saves the maximum and replies "OK - capped at N". | 3 |
| **A6 · Diag build to testers ([#2602](https://github.com/OffbandMesh/meshcore-firmware/issues/2602)):** dispatch `diag-build.yml` for the BLE `_diag` env. Send the tester the link and the test sheet (below). | 3 |
| **A7 · Epic A verification on a tester's 1W ([#2603](https://github.com/OffbandMesh/meshcore-firmware/issues/2603)):** the tester sheet's steps, all passing. | 3 |
| **A8 · Push, PR and merge Epic A ([#2604](https://github.com/OffbandMesh/meshcore-firmware/issues/2604))** | 1 |

#### TX power design (A2)

Owner ruling 1 (2026-12-28), as recorded on #2592: *a measured 0-22 TX power table, no cap.* It replaces the interim cap of 12 (2026-12-26) and the cap of 10 (2026-12-27). The user's TX number is stored and reported as set. At transmit time the firmware translates it to a raw SX1262 drive through the 1W's table. "The cap goes away when the table goes in" (owner, 2026-12-28): nothing is clamped or rewritten on the 1W, so ruling 5's save-at-the-maximum and ruling 6's "OK - capped at N" never fire for a 0-22 request on it.

- **The table** (raw drive and measured output for each user setting; user 0 = raw −9, 22 = raw 10, owner 2026-12-28). All 17 distinct measured levels from raw −9 to 10 are used. Raws −8, −5 and −2 were measured and left out: −8 and −5 read the same as −9 and −6, and −2 reads lower than −3. Each dBm figure is the mean of every run at that raw drive. Output never decreases as the setting rises, so raws 4-8 appear out of drive order.

  | User | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 |
  |---|---|---|---|---|---|---|---|---|---|---|---|---|
  | Raw | −9 | −7 | −7 | −6 | −6 | −4 | −3 | −1 | −1 | 0 | 1 | 2 |
  | dBm | 6.4 | 7.4 | 7.4 | 10.4 | 10.4 | 12.4 | 12.7 | 14.4 | 14.4 | 17.2 | 17.4 | 18.4 |

  | User | 12 | 13 | 14 | 15 | 16 | 17 | 18 | 19 | 20 | 21 | 22 |
  |---|---|---|---|---|---|---|---|---|---|---|---|
  | Raw | 2 | 3 | 3 | 5 | 7 | 8 | 6 | 4 | 9 | 9 | 10 |
  | dBm | 18.4 | 20.4 | 20.4 | 22.4 | 23.4 | 24.4 | 25.6 | 25.8 | 26.5 | 26.5 | 28.9 |

- **The mechanism is #1021's, not a new one.** One pure header holds the per-board tables, each selected by a build flag named for the radio module. It is applied once, in `RadioLibWrapper::setTxPower()`, after A9's clamp. A setting below 0 (the save paths accept −9 to −1) maps to entry 0, and one above 22 to entry 22, so the lookup never indexes outside the table. The prefs keep what the user asked for. The 1W adds its entry, `OFFBAND_TX_MAP_WIO_L1_1W`, after the #1021 mechanism merges. Boards without a table are unchanged (identity).
- **Boot goes through the table too.** `begin()` applies its power argument at boot straight through `setOutputPower()`, not through the wrapper (finding 5). Passed `LORA_TX_POWER` as it is today, it would apply the user setting as a raw drive: a default of 17 would boot at raw 17, stopped to 10, instead of raw 8. So on the 1W, the radio's `begin()` call is given the table's raw value for `LORA_TX_POWER`, from the same lookup the wrapper uses.
- **A stop at the radio stays, as the backstop.** The 1W radio class overrides `setOutputPower()` and stops any raw drive above 10 before the chip sees it. The table's own top entry is 10, so the stop changes nothing in normal use. It catches a boot value that skipped the lookup, and any caller added later that skips the wrapper.
- **1W values (A2):** the 1W base env sets `-D MAX_LORA_TX_POWER=22`, the user scale's top. It also sets `-D LORA_TX_POWER=22` (§9 choice 3, owner 2026-12-28), which boots at raw 10 through the table. The companion app already reads its maximum from `CMD_DEVICE_QUERY` (`MyMesh.cpp:4537`). A value of 22 saved by other firmware loads as 22, which the table sends as raw 10.
- **Every board enforces and saves its own maximum (A9 and A10, choice 1 ruled "every board"):**
  - **Radio wrapper, every role:** `RadioLibWrapper::setTxPower()` clamps to `MAX_LORA_TX_POWER` when the build defines it (by build flag, so a companion's `MyMesh.h` default never reaches this file). Every runtime power change on every role goes through it (finding 10). Boards that set no maximum are unchanged.
  - **Boot:** `begin()` applies `LORA_TX_POWER` without passing the wrapper. A build-time check (a `static_assert` in the wrapper plus a config-lint rule) fails any build where `LORA_TX_POWER` exceeds `MAX_LORA_TX_POWER`, so boot can never start above the maximum. Every board passes today (Station G2 7 of 19, W12 4 of 4) [verified: `variants/station_g2/platformio.ini:20-21`, `variants/meshnology_w12/platformio.ini:30-31`]. On the 1W, the radio-class stop at raw 10 (A2) covers boot as well.
  - **Companion app command and GUI** (`cmdSetTxPower`, `MyMesh.cpp:6589`): a value above the board's `MAX_LORA_TX_POWER` is saved at that maximum and answered with OK, instead of `ERR_CODE_ILLEGAL_ARG`. A value below −9 is saved as −9 the same way. Each board's companion maximum is unchanged (finding 11).
  - **CLI `set tx`:** limits the value to −9..`MAX_LORA_TX_POWER` before saving. Today this path has no limit. `CommonCLI` uses 30 when a board sets no `MAX_LORA_TX_POWER`, the same range prefs loading already applies, so those boards keep the range they have today. On Station G2 and W12, the repeater and room server now stop at 19 and 4 (finding 10).
  - **CLI reply (choice 2, ruled):** when the value was capped, the reply is "OK - capped at N", with N the limit applied: the board's maximum, or −9 at the low end. Otherwise it stays "OK". The reply always starts with "OK", because clients read that as success.
  - **Prefs loading in `CommonCLI`:** uses the same −9..`MAX_LORA_TX_POWER` range, so a value saved by other firmware loads at the board's maximum.
  - **KISS modem and terminal chat (A10):** each clamps the requested value itself, before saving it, because the KISS power callback returns nothing (`void (*)(uint8_t)`). The terminal chat's existing reply "OK - reboot to apply" becomes "OK - capped at N, reboot to apply" when capped.
  - `get tx` and the app report the saved value.
  - No other path sets TX power. `cmdSetRadio` and the temporary radio parameters don't touch it [verified: every `setTxPower(` caller listed in finding 10].
- **Tests (native suite, CI):**
  - 1W radio class: raw −9, 0 and 10 reach the chip unchanged. Raw 11, 12, 14, 22 and 30 reach the chip as 10, with the save paths and the table bypassed.
  - 1W table, row by row: each user setting 0-22 reaches the radio as its table raw value. The mapped output never decreases against the measured dBm row. User 22 reaches the chip as raw 10, and no user setting produces a raw value above 10. User −9, −1 and 0 all reach the chip as raw −9, and 23 and 30 as raw 10.
  - 1W through the wrapper, not only the lookup: `RadioLibWrapper::setTxPower()` with the 1W table built in sends 22 → raw 10, 10 → raw 1 and 0 → raw −9 to a mock radio.
  - 1W boot: the value passed to `begin()` is the table's raw value for `LORA_TX_POWER`, checked for every user setting 0-22 as a default.
  - Saving, for a maximum of 22, 19 and 4 (the 1W, Station G2, W12), and with none set (30): a value at or under the maximum is saved unchanged, and a value over it is saved and read back at the maximum. On the 1W, 22 is saved and read back as 22.
  - Reply: a capped `set tx` answers "OK - capped at N", and an uncapped one answers "OK".
  - App command: a value above the maximum returns OK and saves the maximum, never `ERR_CODE_ILLEGAL_ARG`.
  - Radio wrapper: with a maximum of 19, a request of 22 reaches the radio as 19. With none defined, 22 passes through as today.
  - KISS modem: `HW_CMD_SET_TX_POWER` above the maximum saves the maximum, `HW_CMD_GET_TX_POWER` reports it, and the callback receives it.
  - Build check: a test config with `LORA_TX_POWER` above `MAX_LORA_TX_POWER` fails config-lint.
  - 1W radio class: the test drives the override's `setOutputPower()` directly against a mock module, which is the path `begin()` takes, not only the wrapper.

## 4. Order and dependencies

- A1 first: everything builds on the variant. A2 needs the #1021 table mechanism merged (Citadel `Crosswire-k7m`, held by another session); A2 adds only the 1W entry and the stop. A2 and A3 can follow in either order. A4 needs A1-A3. A5 runs alongside. A6 and A7 need A4.
- A9 and A10 touch files other work also touches (`src/helpers/CommonCLI.cpp`, `src/helpers/radiolib/RadioLibWrappers.cpp`, `examples/companion_radio/MyMesh.cpp`, `examples/kiss_modem/KissModem.cpp`, `examples/simple_secure_chat/main.cpp`), and they change behavior on every board that sets a maximum. Reserve them on Agent Mail, build at least one env per role and platform family, and rebase onto fresh `firmware-base` before the PR.
- Epics B and C reuse A1, A2, A9 and A10 unchanged. The repeater and room server read TX power through `CommonCLI`, so A9 already covers them.

### Tester sheet (A6, A7)

Sent with the diag build. The tester does every step on their own unit.

1. **Back up first.** In the app, note the current firmware version and export contacts and settings.
2. Fit an antenna or a 50 Ω load before powering the board. Never transmit into an open port.
3. Flash: double-tap reset, then copy the UF2 from the diag-builds release onto the drive that appears.
4. Capture the first boot over USB serial. The beacon lines must show:
   - a battery reading that matches the battery (not near 0 mV, which SafeBoot treats as "no battery" and boots past)
   - `LORA_PWR_EN` high
   - radio init OK
   - an applied drive of raw 10 (the table's value for the default setting of 22, §9 choice 3)

   If the applied drive is anything other than raw 10, unplug the battery and USB before anything transmits, and send the capture.
5. Pair the app and send an advert. A second node at a known distance reports the 1W's RSSI and SNR, and the 1W reports the other node's.
6. Run `set tx 22` from the CLI. The reply must be "OK". Then `get tx` must answer 22, the serial log must show the radio applying raw drive 10, and the app shows TX power 22. Run `set tx 10`: the log must show raw 1. Run `set tx 0`: the log must show raw −9. Run `set tx 30`: the reply must be "OK - capped at 22" (ruling 5's fleet-wide behavior), `get tx` answers 22, and the log shows raw 10.
7. Send the capture and the numbers back.

**If the board won't boot** (SafeBoot read a battery value between 1000 and 3400 mV and went back to sleep): double-tap reset still opens the UF2 drive, because the bootloader runs before SafeBoot. Reflash the previous firmware and send the capture.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Epic A (#2596): build, test, open its PR, and send diag builds to testers. | Epics B-D are filed after this merges and come back for approval. |
| **Merges** | 1: Epic A's PR, after owner approval. | One PR per Epic. |
| **Epic verification** | Owner. The owner approves Epic A's PR after the tester results are posted on #2603. | The pass/fail evidence comes from tester hardware, not a command the merge hook can run. |
| **Owner steps during the run** | None required. Forwarding the diag link to testers is optional. | Testers flash their own units. |
| **Stops** | Any failing tester step in A7. Any raw drive above 10 observed anywhere. A build or test failure on any matrix env. | Each one means the plan's assumption is wrong. Report and wait. |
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
| Radio class, any raw drive request | Whether a raw drive above 10 is safe (it is above the measured peak, and 14 and up is past Seeed's recommendation) | **stop**: clamp to raw 10. The request is never applied. |
| Radio wrapper, any role, request above `MAX_LORA_TX_POWER` | Whether a caller that skipped the save-path clamp is safe | **stop**: clamp to the board's maximum at the radio. |
| Build, `LORA_TX_POWER` above `MAX_LORA_TX_POWER` | Whether boot would start above the maximum | **stop**: the build fails. |
| Prefs load | Whether a saved value from other firmware (e.g. 30) is safe | **stop**: load at the board's maximum (22 on the 1W, which its table sends as raw 10). |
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

- Companion BLE and USB images boot on a tester's 1W, and steps 4-6 of the tester sheet pass. Met: Epic A, #2596 (on the bench unit).
- No path transmits above raw drive 10, and every setting 0-22 applies its table value, proven by tests and by the diag log on the tester's unit. Met: PRs #2787 and #2809, with the diag log on the bench unit.
- Repeater, room server and sensor images pass their Epic verification on the bench 1W (Epic B, #2823). Met: results on #2825.
- The 1W envs are in the CI matrix and `.github/release-envs.txt`. Met: PRs #2787 and #2830.
- The user guide covers the board, including the warning against L1 images. Met: `docs/user/guides/wio-tracker-l1-1w.md`.

Epic D's integration run and `OUTCOMES.md` were dropped by amendment 3.

## 9. Your choices

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | An app request above the board's maximum. The cap of 12 is the 1W's maximum only; every other board keeps its own. | 1W only: the 1W saves 12 and answers OK, and every other board keeps rejecting. | **Every board:** each board saves its own maximum (12 on the 1W, unchanged on the others) and answers OK instead of rejecting. No board's maximum changes. | B | **B (owner, 2026-12-26): every board, for uniformity.** |
| 2 | CLI reply when `set tx` is capped | Plain "OK". `get tx` shows 12, but the reply doesn't say the value changed. | **"OK - capped at N"** (N is the board's maximum, 12 on the 1W). It starts with "OK", which clients treat as success: the Offband client's repeater settings screen accepts any reply starting with "OK" (`lib/screens/repeater_settings_screen.dart`, `_classifySaveResponse`), and firmware already sends "OK - interval rounded to %d" (`src/helpers/CommonCLI.cpp:1288`) and upstream's "OK - Advert sent". Closed-source clients can't be checked [hypothesis: they accept these existing "OK - …" replies, so they accept this one]. | B | **B (owner, 2026-12-26).** |
| 3 | The 1W's default TX setting (`LORA_TX_POWER`), what a fresh install transmits at before anyone changes it | **22**, full power: raw 10, +28.9 dBm, about 780 mW. "22 means the board's max" holds from first boot, the same as the board defaults that use 22. It draws the most current from a tracker battery. | A lower default, such as **17** (raw 8, +24.4 dBm, about 275 mW): a third of the power for a gentler battery draw, with the user turning it up. | A | **A (owner, 2026-12-28): default 22.** |

Choices 1 and 2 were decided on 2026-12-26, before amendment 1, and their rows keep the wording they were decided under. Both still hold fleet-wide. Where those rows say the 1W's maximum is 12, amendment 1 supersedes that: the 1W's maximum is 22 on the user scale, so a 0-22 request is never capped there, and a request above 22 is saved as 22 with "OK - capped at 22".

## 10. Carried-in work

| Item | Goes to |
|---|---|
| Owner rulings 1-4 (#2592) and §9 choices 1-2 (2026-12-26) | §3 (ruling 1, choices), §2 (rulings 2 and 4), §6 (ruling 3) |
| Owner ruling 1 of 2026-12-28 (table, no cap, user 0 = raw −9) | Amendment 1: finding 12, §2, A2, the TX power design, §6, §8 |
| RF sweep, to replace the cap with a measured table | **Done**: #2734, on a tester's unit, raw −9 to 15. Data in PR #2756. |
| #2598's body still recommends "upstream's raw 2" | Rewritten to the table and the raw-10 stop when amendment 1 merges. The every-board part moves to A9. |
| A9, every board enforces and saves its own maximum, with the Station G2 and W12 fix (finding 10) | New task under Epic A, filed when this plan merges |
| A10, KISS modem and terminal chat save the maximum | New task under Epic A, filed when this plan merges |
| Repeater, room server and sensor | Epics B and C, filed after this merges |
| Integration testing and `OUTCOMES.md` | Dropped by amendment 3: every role was already verified on the bench unit |

When this plan merges, each new Epic and Task gets a GitHub issue and a Citadel task, per canon.

Agent: FuchsiaPuma (session 470679d4)
