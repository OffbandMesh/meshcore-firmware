# Feature PLAN: T-Deck Pro SD card on one shared SPI bus

| | |
|---|---|
| **Feature** | [#2674](https://github.com/OffbandMesh/meshcore-firmware/issues/2674) · Citadel `Crosswire-fnk` |
| **Serves** | Initiative [#2004](https://github.com/OffbandMesh/meshcore-firmware/issues/2004), LilyGo T-Deck Pro e-paper device support. It builds on bring-up (Feature [#2005](https://github.com/OffbandMesh/meshcore-firmware/issues/2005), finding 6) and unblocks Epic O's T-Deck Pro scope (offline maps, [#1700](https://github.com/OffbandMesh/meshcore-firmware/issues/1700), O4g [#2685](https://github.com/OffbandMesh/meshcore-firmware/issues/2685)). |
| **Status** | For the owner's approval by merge. All four §9 choices ruled 2026-12-26. |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-26 |

## At a glance

- **What:** the T-Deck Pro's micro-SD card works in the GUI build, on the one SPI bus it shares with the e-paper panel and the radio. That bus gets a single owner with real arbitration, and the panel's refresh stops blocking the radio.
- **Why now:** the card is held off the bus today, so the Pro has no SD message history and can't get offline maps. Separately, every screen refresh stops the main loop for 0.7 to 1.2 seconds, and the radio is serviced from that loop.
- **How:**
  - Measure today's behavior on `tdeck-pro-1`, and write the rules as failing tests.
  - Move the panel onto ESP-IDF's SPI driver and the radio onto the shared-bus HAL, the same model the color T-Deck has used since Epic J.
  - Turn the card on through the existing `GuiSd` / `SdCard` code.
  - Take the panel's refresh off the main loop, so the radio and the card run while the glass changes.
  - Soak all three together on the bench.
- **Done when:** the card mounts, hot-swaps and formats on the Pro. A soak with continuous card writes and panel refreshes loses no packet and logs no SPI error. Before and after timings are recorded, and the owner has seen it on the unit.

## 1. Diagnosis

Read 2026-12-26 at `firmware-base` `09153a52`. Each row is tagged by evidence grade.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | The panel, the SX1262 and the micro-SD share one SPI bus: SCK 36, MOSI 33, MISO 47. Chip selects: panel 34, radio 3, card 48. **[verified in config]** | `variants/lilygo_tdeck_pro/platformio.ini:3-4, 34-44, 84-88`; LilyGo V1.1 schematic, sheet 3 (bring-up plan row 3). | Three devices, one bus. Every Epic is about who drives it. |
| 2 | Today the panel and the radio share one Arduino `SPIClass(FSPI)`, `SPI1`. Whichever begins it first, the other's `begin()` returns early. **[verified]** | `variants/lilygo_tdeck_pro/target.cpp:36-41`; `src/helpers/gui/hw/EinkPanel.cpp:13`. | That works for two devices, but only through Arduino's driver. |
| 3 | The card is held off the bus. `TDECK_PRO_SD_CS=48` is driven high at boot, and `PIN_SD_CS` is deliberately not set. A CI check fails any Pro env that sets it. **[verified]** | `platformio.ini:41-44`; `TDeckProBoard.cpp:124-129`; `scripts/test_tdeck_pro_env.py:739-740`. | No card on the Pro. The check has to flip from forbidding `PIN_SD_CS` to requiring it, in the GUI env. |
| 4 | The GUI's card driver is ESP-IDF's `sdspi` on `SPI2_HOST`, which is FSPI on the S3. Arduino's `SPIClass` writes the same peripheral's registers underneath ESP-IDF's driver, so the two can't share one bus. **[verified]** | `src/helpers/gui/hw/SdCard.cpp:28-38`; `src/helpers/radiolib/EspSharedSpiHal.h:8-12`. Arduino-ESP32 3.3.11's `cores/esp32/esp32-hal-spi.c` drives `spi_dev_t` registers directly, with no `spi_bus_initialize` or `spi_bus_add_device` call, and never runs a DMA transfer. | Turning the card on as-is would break the panel and the radio. That is why it was held off. |
| 5 | The color T-Deck solved the same three-device bus. Display, card and radio are devices on SPI2 under ESP-IDF's bus lock (Epic J [#1434](https://github.com/OffbandMesh/meshcore-firmware/issues/1434), owner's option A, 2026-10-21). The radio reaches the bus through `EspSharedSpiHal`, and `SharedSpiSession` holds the lock from a command's start to its end. Both are host-tested. **[verified]** | `variants/lilygo_tdeck/target.cpp:6-17`; `src/helpers/radiolib/EspSharedSpiHal.h`, `SharedSpiSession.h`; `test/test_shared_spi_session`. | The radio side and the card side already exist and are proven on a shipping board. The Pro needs the panel side. |
| 6 | GxEPD2, the panel library, drives SPI through a `SPIClass*`. Its calls aren't virtual, and it sends one byte per call at 4 MHz. It can't be pointed at an ESP-IDF device without changing the library. **[verified]** | GxEPD2 1.6.2, `GxEPD2_EPD.h:120`, `GxEPD2_EPD.cpp:177-236`. The panel's controller is a UC8253 (`GxEPD2_310_GDEQ031T10.h:6`). | One bus owner means a panel driver of our own on ESP-IDF's `spi_master`. |
| 7 | A refresh blocks the main loop. `GuiPanel::push()` returns only when the panel is done, and it is called from the UI loop. On `tdeck-pro-1`, **2,270 partial refreshes took 696–772 ms (median 701)** and **127 full refreshes took 1,171–1,196 ms**. **[verified]** | `EinkPanel.h:50-53`; `LvglPort.cpp:92`; rig capture `C:/Dev/.offband/captures/wroom-sniffer-2/tdeck-pro-1-p6.log`, 2026-11-27 to 2026-12-26, `[gui] eink:` lines from `OFFBAND_EINK_TIMING`. | For most of every second the screen is changing, the loop isn't running. |
| 8 | Refresh time barely depends on how much is sent. Small windows (under 20,000 px) averaged **703 ms** (n=509), full-screen windows **770 ms** (n=20). **[computed from the same capture]** | Each `partial refresh` line paired with the `partial window` line after it. GxEPD2 sends the window twice per refresh: into the controller's "current" RAM before it, and into its "previous" RAM after it (`GxEPD2_BW.h:430`, `writeImageAgain`). | Sending data is at most about 70 ms of a refresh. The other ~700 ms is the panel's own waveform, with BUSY held high and **no SPI traffic at all**. A faster bus saves at most ~70 ms. Taking the refresh off the loop gives back ~700 ms. |
| 9 | The radio's interrupt only sets a flag. Received packets and queued sends are handled in `the_mesh.loop()`, in the same task as the UI loop. **[verified]** **During a refresh, a received packet waits up to 1.2 s, and a send waits the same. Whether a second packet in that window overwrites the first is [hypothesis]; Epic A measures it.** | `examples/companion_radio/main.cpp:951, 1279, 1462`. | This is the "radio waits" cost, and it is the loop, not the bus. |
| 10 | The card's archive work runs one slice per mesh-loop tick, and a slice over 20 ms is logged as slow. **[verified]** | `examples/companion_radio/MyMesh.cpp:6092`; `src/helpers/gui/hw/GuiSd.h` (`kSlowMs`). | Card traffic is cooperative, so it never preempts the panel or the radio. The bus lock is for correctness between drivers, not for contention between tasks. |
| 11 | SafeBoot's low-battery screen (#2648) draws through GxEPD2 on an Arduino `SPIClass` before `board.begin()`, and only on a refused boot, which ends in deep sleep and a reset. **[verified]** | `src/SafeBoot.cpp:893-940`; `src/helpers/SafeBootEinkScreen.h:40-48`. | It never shares a boot with the ESP-IDF bus, so it can stay on GxEPD2. |
| 12 | The screen painted before the low-voltage cutoff (`lvglPaintBeforeSleep()`, #2648) calls the same blocking `push()`. **[verified]** | `LvglPort.cpp:425-445`. | That paint must stay blocking when the normal refresh stops blocking (Epic D). |
| 13 | That second send, into "previous", comes from the same buffer LVGL draws into, after the refresh ends. **[verified]** | `GxEPD2_BW.h:430, 527`. | Once the refresh stops blocking, LVGL can draw into that buffer while the glass is changing. The image that was sent has to be kept apart, or the next partial refresh diffs against the wrong picture. |
| 14 | Everything that touches the bus runs in one task: the radio, the card's slices and the panel. **[verified]** | `main.cpp:951-1462`; `MyMesh.cpp:6092`; `LvglPort.cpp:92`. | The bus lock never actually waits on another task. It keeps three drivers from interleaving inside one transaction, which is what matters here. |

## 2. Scope

**In:**
- The Pro's GUI env, `LilyGo_TDeck_Pro_companion_radio_ble_gui_diag`, and any GUI env added for the Pro later.
- Our own UC8253 panel driver on ESP-IDF's `spi_master`, with DMA for frame data.
- The radio on `EspSharedSpiHal` in that env.
- The card through the existing `GuiSd` / `SdCard` code, with its interface unchanged for Epic O.
- SD message history (Epic I's archive), with mount, hot-swap, usage and format as on the R8 and the T-Deck.
- The panel's refresh off the main loop (§9 choice 2).
- CI checks that fail a Pro GUI build that drives the bus the old way.
- The Pro user guide's SD section.

**Out:**
- **Map tiles.** They stay in Epic O. This Feature delivers the card Epic O reads through.
- **The text-UI env** (`LilyGo_TDeck_Pro_companion_radio_ble_diag`, `GxEPDDisplay`). It stays on Arduino's `SPIClass` with the card held off, as the bring-up fallback image (§9 choice 4).
- **SafeBoot's low-battery screen.** It stays on GxEPD2 (row 11).
- **Other boards.** The color T-Deck and the R8 already run this model, and their code is reused, not changed.

## 3. Epics

Tasks are 3–4 points. Each Epic ends with a verification task and gets one PR. The Epic issues and Citadel tasks were filed 2026-12-26, after the §9 rulings; each Task's issue is filed when its Epic starts.

### Epic P: PLAN OF RECORD ([#2693](https://github.com/OffbandMesh/meshcore-firmware/issues/2693))

| Task | Pts |
|---|---|
| **P1 · Write the plan** ([#2694](https://github.com/OffbandMesh/meshcore-firmware/issues/2694)): this document, Gemini-reviewed, with the owner's §9 rulings written in. | 3 |
| **P2 · Push, PR and merge** ([#2695](https://github.com/OffbandMesh/meshcore-firmware/issues/2695)). Merging is the owner's approval. | 1 |

### Epic A: BASELINE — today's bus and refresh, measured and pinned as a failing check ([#2698](https://github.com/OffbandMesh/meshcore-firmware/issues/2698))

| Task | Pts |
|---|---|
| **A1 · Bench baseline on `tdeck-pro-1`:** a diag-only build that splits each refresh into data sent and BUSY wait, logs how long the loop was held, and records radio activity that arrived during a refresh: how long a received packet waited, and whether one was lost. One flash, captured on the rig. The numbers go on #2674 as the "before" column. | 3 |
| **A2 · The bus rule as a check that fails today:** the Pro config check gains the new rule. A Pro GUI env must set `PIN_SD_CS`, put the radio on the shared-bus HAL, and never begin Arduino SPI on FSPI. Its negative test is today's tree, which the check flags. The rule joins `ci-green` for the Pro in Epic C, when the env first passes it. The refresh-step tests are written in D1, ahead of D1's code. | 3 |
| **A3 · Epic verification.** | 1 |

### Epic B: ONE BUS — the panel and the radio on ESP-IDF's bus lock ([#2699](https://github.com/OffbandMesh/meshcore-firmware/issues/2699))

| Task | Pts |
|---|---|
| **B1 · Our UC8253 driver, core:** a `spi_master` device on `SPI2_HOST` with commands from the UC8253 data sheet: init, full refresh, hibernate and wake. Each command and its data go out under one bus hold, the rule `SharedSpiSession` applies to the radio, so no other device's bytes land between them. Frame buffers live in PSRAM; data goes out by DMA through a small bounce buffer allocated as DMA-capable internal RAM. Same blocking `push()` as today. Host tests for the framing. | 4 |
| **B2 · Partial windows:** the controller's partial-window commands, the 8-pixel x alignment, and the after-refresh write into "previous" RAM (row 8), matched against A1's timings and images. | 3 |
| **B3 · The radio on `EspSharedSpiHal`:** in the Pro GUI env, as the T-Deck does it, with every chip select driven high before the bus starts. One shared constant sets the bus's largest transfer, used by whichever of the panel and the radio starts the bus first, sized for the panel's bounce buffer and the card's sector transfers. GxEPD2 leaves the GUI build; it stays for SafeBoot's screen and the text env. | 3 |
| **B4 · Epic verification:** a bench flash. Refresh times are the same as A1 or better, images match, the radio sends and receives, and the timings are recorded. | 2 |

### Epic C: THE CARD — mounted, hot-swapped and formatted on the Pro ([#2700](https://github.com/OffbandMesh/meshcore-firmware/issues/2700))

| Task | Pts |
|---|---|
| **C1 · Turn the card on:** `PIN_SD_CS=48` in the GUI env, `SdCard` and `GuiSd` unchanged. The SafeBoot deselect list and the boot-time chip-select parking keep covering the card. A2's rule joins `ci-green` for the Pro. The Pro guide's SD section is written. | 3 |
| **C2 · Epic verification:** a bench flash. The card mounts, hot-swaps, shows usage, formats, and catches up the message history. The radio's register reads are checked right after card traffic, since a card that holds MISO after it is deselected corrupts them (#1728). Owner-visible on the unit. | 2 |

### Epic D: REFRESH OFF THE LOOP — the radio and the card run while the glass changes ([#2701](https://github.com/OffbandMesh/meshcore-firmware/issues/2701))

In this Feature by the owner's ruling (§9 choice 2).

| Task | Pts |
|---|---|
| **D1 · Non-blocking refresh:** the refresh has three steps: idle, sending, panel busy. `push()` returns once sending ends, and LVGL may draw again from then on. The image that was sent is kept for the after-refresh write into "previous" RAM (row 13). Nothing is sent to the panel while BUSY is high: not a new refresh, not hibernate, not a power-off. Those wait, bounded by the BUSY limit. A refresh that overruns the limit is logged and the next one is made full. The pre-cutoff paint (row 12) stays blocking. The host tests for these steps are written first. | 4 |
| **D2 · Touch and keys during a refresh:** today they are read from the busy hook inside `push()` (#2110, #2430). They move to the loop, with the same rule: a press made while the panel is busy is queued and replayed once the glass shows the new screen, never handed to widgets the user can't see yet. Tests carry the #2110 and #2430 cases over. | 3 |
| **D3 · Epic verification:** a bench flash. The loop's free time during a refresh and the radio's wait are measured against A1. | 1 |

### Epic E: INTEGRATION TESTING — all three on the bus at once ([#2702](https://github.com/OffbandMesh/meshcore-firmware/issues/2702))

| Task | Pts |
|---|---|
| **E1 · Soak on `tdeck-pro-1`:** to the owner's design (§9 choice 3). For 2 hours, `hv4-r2-saw-1` sends a numbered message every 10 s, while the Pro writes to the card continuously and refreshes the panel every 2 s. Pass: every number received, every reply sent, no SPI or card error. Before and after timings go on #2674. The board runs it by itself ([#2932](https://github.com/OffbandMesh/meshcore-firmware/issues/2932), `src/helpers/diagnostics/BenchSoak.h`): built with `OFFBAND_BENCH_SOAK` on the command line, 40 minutes of redraws alone for D3, then the soak. **Result, 2026-12-31:** no SPI or card error, but 4 of 742 timed packets lost. The owner decided the same day that the lost packets are fixed after this Feature's PR, on [#1503](https://github.com/OffbandMesh/meshcore-firmware/issues/1503). | 3 |
| **E2 · Owner's bench result, and [OUTCOMES.md](OUTCOMES.md)** ([#2951](https://github.com/OffbandMesh/meshcore-firmware/issues/2951)). | 2 |

## 4. Order and dependencies

- **A → B → C → D → E.** A sets the "before" numbers and the failing tests. B makes the bus ESP-IDF-only, and C and D both need that. C comes before D so the card is in place when the loop is changed, and D's timing then includes card traffic.
- **C and D touch different files.** C touches the env, `UITask` and the guide; D touches `EinkPanel` and `LvglPort`. They stay sequential anyway, one branch per Epic, so a bench result always belongs to one change.
- **Files other sessions hold:** the Pro's `platformio.ini` base section also carries FoggyCreek's `OFFBAND_TABLES_IN_PSRAM` line (#2665). Whoever lands second rebases. `LvglPort.cpp` is shared with every GUI board; D's changes are inside `#ifdef GUI_PANEL_EINK`.
- **Epic O** reads the card through `GuiSd` / `SdCard`, which this plan doesn't change. O4g (#2685) can start once Epic C merges.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Building Epics A to E in order, as written, with each Epic's PR going to the owner. | The design is settled here, so each Epic doesn't re-ask it. |
| **Merges** | 5: one PR each for A, B, C, D and E. | One PR per Epic, per canon. This plan's own PR is the approval and uses none. |
| **Epic verification** | Owner. | Every Epic except A changes how the radio reaches the bus, which is a bench question. |
| **Owner steps during the run** | One flash go per bench step (A1, B4, C2, D3, E1), a card inserted and pulled for C2, and the soak itself. | The bench unit is hardwired to the rig. Each flash needs his go naming the unit. |
| **Stops** | Any lost packet or SPI error on the bench. A refresh slower than A1's. Any change `GuiSd` / `SdCard` would need. | Each is a design question, not a fix-forward. The last one is Epic O's interface. |
| **Flash** | None granted. Each flash gets its own go. | Standing rule. |

```grant-terms
{
  "epic_chain": [2698, 2699, 2700, 2701, 2702],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 5, "basis": "One PR each for Epic A (baseline and failing tests), Epic B (one bus), Epic C (the card), Epic D (refresh off the loop) and Epic E (integration testing and OUTCOMES.md). This plan's own PR merges as the approval and uses no budget." },
  "flash": null,
  "reset": null,
  "expires_after_hours": 336
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| Panel `begin()` | `spi_bus_initialize` or `spi_bus_add_device` fails, or the bounce buffer can't be allocated | **stop**: the panel reports not ready and logs why, as `GuiPanel` does today. The radio's HAL brings the bus up itself on a headless boot (row 5). |
| A panel refresh | BUSY never drops within the limit (10 s, today's GxEPD2 value) | **stop**: the refresh is abandoned and logged, and the next one is full. It never reports a refresh it didn't see finish. |
| A radio transaction | The bus lock can't be taken. It waits without a limit and nothing in another task holds it (row 14), so this is a missing or broken device handle | **stop**: the transfer returns false and RadioLib reports the error, as on the T-Deck (`SharedSpiSession`). |
| `turnOff()`, hibernate, or a power-off of the panel | Whether a refresh is still running | **stop and wait**: BUSY is checked first, and nothing is sent until it drops, up to the BUSY limit. Past the limit, the panel is reset rather than sent a command mid-refresh. |
| Card mount | The card answers with something unexpected | **stop**: `Unreadable`, backed off, never formatted unasked (existing `SdCard::mount()`). |
| A card write | The card errors mid-write | **stop**: treated as pulled, unmounted, shown red, caught up on the next mount (existing `GuiSd`). |
| The pre-cutoff paint | A non-blocking refresh is still running when the cutoff wants to paint | **stop and wait**: the paint waits for that refresh to end, up to the BUSY limit, then paints blocking. |

No branch proceeds on a condition it can't confirm. Nothing needs a fail-open grant.

## 7. Verification

- **Named command:** `pio test -e native` plus `python scripts/test_tdeck_pro_env.py`, and a build of `LilyGo_TDeck_Pro_companion_radio_ble_gui_diag`. Every Epic's PR shows their output. `ci-green` runs the full matrix.
- **Acceptance bar:** A2's check flags today's tree and passes from Epic C on. It fails a Pro GUI env that sets no `PIN_SD_CS`, keeps the radio off the shared-bus HAL, or begins Arduino SPI on FSPI. D1's refresh-step tests pass. The bench numbers from A1, B4, D3 and E1 sit side by side on #2674.

## 8. Done when

- The card mounts, hot-swaps, shows usage and formats on the Pro, from the GUI env.
- SD message history runs on the Pro.
- The panel, the card and the radio share one bus owner, with host tests for the rules in `ci-green`.
- The soak loses no packet and logs no SPI error.
- Panel refresh, loop free time and radio wait are measured before and after, and recorded on #2674.
- The owner's bench result is recorded.

## 9. Your choices

⭐ marks the recommendation. The last column is the owner's.

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | **Who owns the bus?** | ESP-IDF's bus lock for all three, the model the color T-Deck has run since Epic J. The panel gets our own UC8253 driver with DMA; the radio and the card reuse proven code. | Arduino's `SPIClass` for all three. GxEPD2 stays. The card moves to Arduino's SD library, so `SdCard` grows a second implementation the R8 and T-Deck don't use. No DMA. | ⭐ A | **A** (2026-12-26) |
| 2 | **Take the refresh off the main loop (Epic D) in this Feature?** | Yes. It is where the time is: ~700 ms of loop time back per refresh (rows 7-9). | No. Ship the card on Epics A–C and plan D as its own Feature later. The radio keeps waiting up to 1.2 s per refresh. | ⭐ A | **A** (2026-12-26) |
| 3 | **Soak design for E1** (test design is yours) | Proposed: 2 hours. A second bench radio sends a numbered message every 10 s. The Pro writes to the card continuously and refreshes the panel every 2 s. Pass: every number received, every reply sent, no SPI or card error. | Your own duration, traffic and bar. | A as a starting point | **A** (2026-12-26). The sender: `hv4-r2-saw-1`, the Heltec V4-R2 SAW unit already on the bench USB bus (owner's suggestion). Its image is read first; any reflash gets its own go. |
| 4 | **The text-UI env** | Stays as it is: Arduino SPI, card held off. It is the bring-up fallback. | Also moves to ESP-IDF and gets the card. That means porting `GxEPDDisplay` as well. | ⭐ A | **A** (2026-12-26) |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| Bring-up plan finding 6: "Epic C settles how the class shares that bus with the radio" | Settled for two devices then. This Feature settles it for three. |
| Epic O's T-Deck Pro scope (O4g [#2685](https://github.com/OffbandMesh/meshcore-firmware/issues/2685)) | Unblocked when Epic C merges. |
| The guide draft's line "the SD card ... not used by this image" (`2005-bringup/GUIDE-DRAFT.md:226`) | Rewritten in C1. |

Each Epic gets its GitHub issue and Citadel task before this plan is pushed, so the grant can name them. Each Task gets its issue and Citadel task when its Epic starts, per canon.

## 11. Review

Gemini (`gemini-3.8-flash`, thinking low) reviewed the draft on 2026-12-26 for $0.0355. Thirteen findings, each checked against the code:

| # | Finding | Disposition |
|---|---|---|
| 1 | Whichever device starts the bus fixes its largest transfer; a small value breaks the card's sector transfers. | **Taken:** one shared constant (B3). |
| 2 | An SD card can hold MISO after it is deselected and corrupt the radio's reads. | **Taken:** checked on the bench in C2. `SdCard` already parks the card's chip select on every release (#1728). |
| 3 | Another device's bytes can land between a panel command and its data. | **Taken:** one bus hold per command and its data (B1). |
| 4 | A non-blocking refresh needs separate sending and busy steps, and nothing sent while BUSY is high. | **Taken** (D1), and sharpened by rows 8 and 13: GxEPD2 writes "previous" RAM from the live buffer after the refresh, so the sent image must be kept. |
| 5 | Touch handled live during a refresh would hit widgets not yet on the glass. | **Taken:** D2 keeps queue-and-replay. |
| 6 | `turnOff()` or a power-off mid-refresh. | **Taken:** a §6 row and D1. |
| 7 | Row 4 is wrong: Arduino-ESP32 3.x's `SPIClass` wraps `spi_master`. | **Refuted:** 3.3.11's `esp32-hal-spi.c` writes the registers directly and never calls `spi_bus_initialize`. Evidence added to row 4. |
| 8 | DMA from PSRAM; the bounce buffer must be DMA-capable internal RAM. | **Taken:** spelled out in B1. |
| 9 | Clocks differ between devices (radio 8 MHz, panel 4 MHz, card 20 MHz). | **No change:** each driver is its own `spi_master` device, and the driver sets each device's clock per transaction. B4 and E1 exercise all three. |
| 10 | Host tests can't cover GxEPD2's refresh before our driver exists. | **Taken:** A2 is the config check; the refresh-step tests are written first in D1. |
| 11 | B1 is too big for one task. | **Taken:** split into B1 (core) and B2 (partial windows). |
| 12 | A radio transfer that can't take the lock loses the packet; reset the radio on failure. | **No change:** the lock waits without a limit, and everything on the bus runs in one task (row 14), so it can't time out behind a card write. |
| 13 | §9 choice 1, option B: Arduino's SD library does use DMA. | **Refuted:** its `sd_diskio.cpp` goes through `SPIClass::writeBytes` / `transferBytes`, and the 3.3.11 SPI HAL runs no DMA transfer. |

## 12. Duplicate-code audit (2026-12-30)

With Epics B, C and D built and on the bench, the owner asked for an audit of the T-Deck Pro code: anything duplicated, bloated, or written new where the codebase already had it. Four read-only reviews covered the screen and bus, the power code, input and GPS, and the diagnostics and scripts. Each finding below was checked by hand against the source before an issue was filed.

**This Feature's own code ([#2928](https://github.com/OffbandMesh/meshcore-firmware/issues/2928)):**

| # | Found | Fix |
|---|---|---|
| S1 | `HeldEvents`, a queue for buttons pressed during a refresh, repeated `FixedEventQueue` | `FixedEventQueue<ButtonPress, 8>`; the class is gone and its test runs on the shared queue |
| S2 | "The next refresh must be full" was kept by the panel driver and again by `GuiPanel` | The driver's alone; the port reads it through `GuiPanel::mustBeFull()` |
| S3 | "A refresh is running" was kept by the pacer and again by the LVGL port | The pacer's alone: `EinkPacer::running()` says which kind |
| S4 | The rule that only the GUI env sets `PIN_SD_CS` was in two guard scripts | `check_tdeck_pro_shared_bus.py` alone, now over every section |
| S5 | Each refresh's total time was logged twice | The `[gui]` line has the total; the `[bus]` line has how it splits |
| S6 | `TouchQueue::take()` repeated `peek()`; the GUI bench test had its own copy of the pixel writer | `take()` calls `peek()`; the test calls `ucSetPixel()` |

**The shared card code ([#2929](https://github.com/OffbandMesh/meshcore-firmware/issues/2929)).** §3's Epic C reused it unchanged. The owner approved changing it on 2026-12-30, so the color T-Deck and the V4-R8 change too.

| # | Found | Fix |
|---|---|---|
| C1 | `SdArchive::catchUp()` walked the whole message store twice on every loop pass, with nothing to copy | It returns at once when the newest message is already on the card |
| C2 | The SD card page redrew every 2 seconds, a visible flicker on e-paper | It redraws only when a value it shows differs |
| C3 | `GuiSd::revision()` and `SdMonitor::revision()` had no caller and missed two of the shown values | Both are gone |

**The merged battery, touch and GPS code ([#2930](https://github.com/OffbandMesh/meshcore-firmware/issues/2930)):**

| # | Found | Fix |
|---|---|---|
| P1 | Reading the gauge and the charger over I2C was written out five times | `PowerChipWire` does all of it, SafeBoot's early reads included |
| P2 | Each gauge read fetched nine values for the three in use, and a failure on a spare one threw away a good voltage | It reads status, voltage and percentage |
| P3 | `safeBootScreenVolts()` repeated `formatVolts()` | `formatVolts()` everywhere |
| P4 | The charger's settings were decoded in two places | `decodeChargerSettings()`; the profile log line now gives the watchdog in seconds |
| P5 | A test had its own copy of SafeBoot's sampling loop | `safeBootSample()`, called by SafeBoot and the test |
| P6 | Dead code: the touch chip probe, `lvglLastTouch()`, the timed full refresh, and chip fields only tests read | Gone |
| P7 | The GPS power-off waited for the log twice | Once |

The audit also found that the battery's gauge driver is our own, not LilyGo's library as the owner had ruled on 2026-12-12, and that the battery documents said otherwise. The documents are corrected; which driver stays is the owner's decision, tracked on #2930.

**Left for later ([#2931](https://github.com/OffbandMesh/meshcore-firmware/issues/2931)):** nine copies that reach other boards and need testing there. The first is the low-voltage cutoff's timing and logging, which four screens each carry and which have drifted apart.
