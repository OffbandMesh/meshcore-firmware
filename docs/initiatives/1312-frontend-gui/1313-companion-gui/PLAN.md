# Feature PLAN: on-device companion GUI

| | |
|---|---|
| **Feature** | [#1313](https://github.com/OffbandMesh/meshcore-firmware/issues/1313) · Citadel `Crosswire-k77` |
| **Serves** | Initiative [#1312](https://github.com/OffbandMesh/meshcore-firmware/issues/1312), Frontend GUI. The Initiative has no plan of record of its own yet; this Feature delivers its main outcome. |
| **Diagnosis** | Epic [#1314](https://github.com/OffbandMesh/meshcore-firmware/issues/1314), D1–D5 (done; outside the grant chain) |
| **Plan Epic** | [#1328](https://github.com/OffbandMesh/meshcore-firmware/issues/1328) (this plan; outside the grant chain) |
| **Build chain** | A [#1425](https://github.com/OffbandMesh/meshcore-firmware/issues/1425) → B [#1426](https://github.com/OffbandMesh/meshcore-firmware/issues/1426) → C [#1427](https://github.com/OffbandMesh/meshcore-firmware/issues/1427) → D [#1428](https://github.com/OffbandMesh/meshcore-firmware/issues/1428) → E [#1429](https://github.com/OffbandMesh/meshcore-firmware/issues/1429) → F [#1430](https://github.com/OffbandMesh/meshcore-firmware/issues/1430) → G [#1431](https://github.com/OffbandMesh/meshcore-firmware/issues/1431) → H [#1432](https://github.com/OffbandMesh/meshcore-firmware/issues/1432) → I [#1433](https://github.com/OffbandMesh/meshcore-firmware/issues/1433) → J [#1434](https://github.com/OffbandMesh/meshcore-firmware/issues/1434) → K [#1435](https://github.com/OffbandMesh/meshcore-firmware/issues/1435); then O [#1700](https://github.com/OffbandMesh/meshcore-firmware/issues/1700), after I and Epic W [#1891](https://github.com/OffbandMesh/meshcore-firmware/issues/1891) |
| **Design of record** | `docs/frontend-gui/Offband MeshCore GUI design-handoff.zip`, spec v0.3 |
| **Status** | Draft. Approved when this PR merges. |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-31 (Epic W, #1891) |

## At a glance

- **What:** a real on-device GUI for the companion on color panels. It covers status bar, home, chats, compose, nodes, map (radar) and settings. It runs on the Heltec V4 TFT first, then the V4 R8 TFT and the T-Deck, and stays usable from the phone app at the same time.
- **Why now:** these boards show the inherited MeshCore status screen. Everything the GUI needs exists in firmware, but it reaches only the phone: message history lives on the phone, request replies go only to the phone link, and command logic sits inside the phone-frame parser.
- **How:** eleven Epics.
  1. Foundation: display, touch, input, theme.
  2. A firmware data layer the GUI can call.
  3. An on-device message store.
  4. Four screen Epics.
  5. Landscape layouts.
  6. R8 and T-Deck ports.
  7. Integration testing.
- **Done when:** the V4 TFT and V4 R8 TFT run every class-A screen standalone and with a phone connected, from a GUI env built in CI, within the measured memory budget. The T-Deck builds and runs class B.

## 1. Diagnosis

Verified in Epic #1314. Every Epic below traces back to a row here.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | The design defines 17 screens across three layout classes (A 240×320, B 320×240, C wide), five themes as token tables, a status bar, an input map, and Settings mapped from the app. It has 11 gaps. | D1 [#1323](https://github.com/OffbandMesh/meshcore-firmware/issues/1323#issuecomment-5976944131) | Screen Epics D–H; gaps in §9 |
| 2 | Message history exists only as a queue the phone drains (`offline_queue`, 256 frames on the V4 TFT). Sent text isn't kept. The only on-device store is the badge-only `BadgeStore`. | D2 [#1324](https://github.com/OffbandMesh/meshcore-firmware/issues/1324#issuecomment-5977196529) finding 1 | Epic C |
| 3 | Login, status, trace and path replies go only to the phone link and are dropped with no app connected. | D2 finding 2 | B3 |
| 4 | Send, advert, radio save, share contact, set time and reboot are inline in `handleCmdFrame`. The badge's `ui*` methods are the precedent for callable versions. | D2 finding 3 | B2 |
| 5 | Many fields are missing or phone-only: per-channel notification mode, canned messages, median SNR, the demod floor per SF, a 1-hour airtime window, per-contact SNR/RSSI and unread count, last advert time, and the packet log. | D2 tables | B4, B6 |
| 6 | GPS has no 2D/3D signal (`getAltitude()` discards the valid flag), no time since the fix was lost, and one satellite count. | D2 review; verification on [#1327](https://github.com/OffbandMesh/meshcore-firmware/issues/1327#issuecomment-6054252731) | B5 |
| 7 | A radio failure halts boot (`main.cpp:495`). Subsystem phases exist only as trace markers. | [#1327 verification](https://github.com/OffbandMesh/meshcore-firmware/issues/1327#issuecomment-6054252731) | G5 |
| 8 | There's no touch driver and no LVGL in firmware. The CHSC6x library has no license; Seeed's MIT library has a CHSC6x reader. SensorLib (MIT) has GT911. | D3 [#1325](https://github.com/OffbandMesh/meshcore-firmware/issues/1325#issuecomment-5977646495) finding 6; [correction](https://github.com/OffbandMesh/meshcore-firmware/issues/1325#issuecomment-6054903080) | A4, J1 |
| 9 | The second (USER) button pin is Offband's TX LED on both Heltec kits (GPIO35 V4, GPIO46 R8). No second button is defined. | D3 finding 1 | A2, I2 |
| 10 | The R8 TFT env disagrees with Meshtastic and wadamesh on the reset pins and isn't in CI. Its SD shares the display SPI bus (CS GPIO3). The V4 V1 kit has no SD slot. | D3 findings 2–3 | I1–I3 |
| 11 | Internal RAM is the binding budget. With a phone connected there's about 117 KB at the low-water mark and a 106–110 KB largest block; PSRAM (2 MB V4-R2, 8 MB R8) is unused. Static data can't live in PSRAM. | D4 [#1326](https://github.com/OffbandMesh/meshcore-firmware/issues/1326#issuecomment-6018595802) | A3, C2 |
| 12 | A 350-contact save blocks the main loop about 1.8 s. | D4 [save](https://github.com/OffbandMesh/meshcore-firmware/issues/1326#issuecomment-6010349447) | B7 |
| 13 | LVGL 8.3.11 on the current panel path (40 MHz SPI, no DMA, one 1/10 buffer) scrolls at 9.3 / 14.1 / 16.9 fps at 80 / 160 / 240 MHz. The flush is partly CPU-bound. | D4 [LVGL](https://github.com/OffbandMesh/meshcore-firmware/issues/1326#issuecomment-6030843573) | A3, A5 |

**Owner decisions this plan is built on** ([#1327](https://github.com/OffbandMesh/meshcore-firmware/issues/1327#issuecomment-6054993245), [#1326](https://github.com/OffbandMesh/meshcore-firmware/issues/1326#issuecomment-6030843573)):
1. Our own CHSC6x driver in the first GUI Epic.
2. Message store: PSRAM working copy, persisted to SD where present and to flash elsewhere.
3. The phone queue and protocol stay unchanged.
4. Board order: V4 TFT → R8 → T-Deck.
5. The CrowPanel is a separate Feature.
6. MAX_CONTACTS stays at 350.
7. LVGL 8.3.11, with v9 evaluated later.
8. The nine undrawn Settings screens are built to the drawn grammar, then owner review.
9. LVGL's own RAM cost is not measured separately.
10. GUI builds are BLE-only. WiFi+BLE coexistence is measured later.
11. Messages are 160 bytes.
12. The CPU runs at 240 MHz with the screen on and 80 MHz with it off.
13. The contacts save must not run on the drawing path.
14. Every board gets a GUI env and a non-GUI env.
15. MIT only: nothing is copied from wadamesh.

## 2. Scope

**In:**
- Class A (240×320 portrait) and class B (320×240 landscape) layouts for every screen in D1 except the map tiles.
- Themes Offband, Steel, Mono HC and Accent; Look Modern and Classic; Barlow Condensed and JetBrains Mono as LVGL bitmap fonts (both OFL-1.1).
- Input: USR and AUX buttons, CHSC6x touch (Heltec), and keyboard, trackball and GT911 (T-Deck). Button map (owner, A7 bench 2026-10-15, #1451; replaces D1's PRG/USER map):
  - **USR** (the board's user button, GPIO0 on the V4) works as on stock MeshCore: click = next / scroll down, double-click = previous, hold 1.2 s = select (CLI rescue in the first 8 s after boot), triple-click = buzzer on/off. Hold 3 s = **pocket lock**: screen off, and only USR wakes it.
  - **AUX** (the TFT kit's second button): click = previous / scroll up, hold = back.
  - **Touch:** tap = open, swipe = back.
  - Multi-click window: 400 ms from release to the next press.
- The firmware data layer and message store the screens need. The phone keeps working exactly as today.
- Targets: Heltec V4 TFT, Heltec V4 R8 TFT, LilyGo T-Deck.

**Out:**
- **CrowPanel Advance 7 (ESP32-P4) and class C wide layouts:** a separate Feature, filed when this plan merges. This includes the class-C-only "heard on air" packet log on the wide Home.
- **T-Deck Pro and the E-ink theme:** a later Feature (see §9).
- **Map tiles:** Radar only until the tile-licensing question is settled (see §9).
- **WiFi status on GUI builds:** they're BLE-only, per decision 10.
- **MAX_CONTACTS above 350, a phone-protocol change, and an LVGL 9 migration.**
- **The SafeBoot menu UI:** it needs its own design pass (see §9).

## 3. Epics

Tasks are 3–4 points. Each Epic opens with failing tests for the logic it adds and ends with a verification task and one PR. Each Epic's verification is a bench image on the owner's board; per the bench rule, the next Epic starts after his bench test.

### Epic A: GUI foundation on the Heltec V4 TFT

| Task | Pts |
|---|---|
| **A1 · Failing tests:** native tests for the signal-bar scale (SNR margin over the SF floor), theme token tables (every token, every theme), the input-map dispatcher (button and touch events to actions) and the CPU clock policy (screen state to MHz). | 3 |
| **A2 · GUI env:** `heltec_v4_tft_companion_radio_ble_gui` plus a `_diag` twin, added to CI. GPIO35 becomes the AUX button in GUI envs only; the TX LED stays in the others. Fix `boards/heltec_v4.json`'s RAM ceiling, which reports the PSRAM size. | 3 |
| **A3 · LVGL 8.3.11 and display driver:** ST7789 with DMA flush and two 1/10-screen buffers in internal RAM, so drawing overlaps the transfer. Checked with `tools/diag/lvgl-bench-1326` and `OFFBAND_MEM_TELEMETRY`: scroll at least the measured 16.9 fps at 240 MHz, largest internal block recorded. | 4 |
| **A4 · CHSC6x touch driver:** our own MIT driver, polled on I2C1 (SDA47/SCL48, no interrupt pin; D3 summary table, from Meshtastic's V4 TFT variant, confirmed on the bench first) at 0x2E, as an LVGL input device. Seeed's MIT reader is the reference. Tested on the bench: tap position across the panel. | 3 |
| **A5 · Input and power:** USR/AUX press and hold per the §2 button map, touch, wake and sleep, dim and screen-off timers. 240 MHz screen-on and 80 MHz screen-off, logged. | 3 |
| **A6 · Themes and fonts:** token tables for Offband, Steel, Mono HC and Accent; Look Modern and Classic; the font table (Barlow Condensed and JetBrains Mono, OFL-1.1 license kept with the font files). | 4 |
| **A7 · Epic verification:** native tests green, CI green, bench image on `heltec-v4-tft-1` showing a themed test screen driven by touch and buttons. | 1 |

### Epic B: GUI data layer (companion firmware, no screens)

| Task | Pts |
|---|---|
| **B1 · Failing tests** for B2–B7 logic: command API results, reply routing, metric windows, GPS fix type, prefs round-trip, save scheduling. | 3 |
| **B2 · Command API:** send DM and channel, advert, join channel, save radio (restart), reset paths, share contact, set time, reboot, moved out of `handleCmdFrame` into methods. The phone frames call the same methods, so their behavior is unchanged (the CI matrix and existing tests are the check). | 4 |
| **B3 · Reply routing:** login, status, trace and path replies also delivered to the GUI, and kept when no phone is connected. | 4 |
| **B4 · Metrics:** median SNR of the last 8 packets, an SF→demod-floor table (SX1262 datasheet), TX airtime over a rolling hour, last advert time and mode, heard counts by type, and per-contact last SNR/RSSI and unread DM count. | 4 |
| **B5 · GPS:** 2D/3D from MicroNMEA's altitude-valid flag (the value `getAltitude()` discards today), and time since the fix was lost. | 3 |
| **B6 · Prefs:** per-channel notification mode (All / Mentions / Off) and the new-channel default, 9 canned messages, theme, accent, look, brightness, dim, rotation. All persisted with a versioned prefs layout. | 4 |
| **B7 · Contacts save off the drawing path:** the 1.8 s rewrite may no longer block the GUI. It's measured with the `[mem] contacts_save` line and a frame-time check during a save. | 3 |

C6 also checks the reverse risk: a 350-contact save running while the store writes. Both share the flash partition, and neither may stall the other past the next frame.
| **B8 · Epic verification:** tests green, CI green; phone app behavior unchanged on the bench (send, receive, admin login, radio save). | 1 |

### Epic C: on-device message store

| Task | Pts |
|---|---|
| **C1 · Failing tests:** ring wrap, thread index, unread counts, the 160-byte limit, the versioned header, persistence round trip, and corrupt or unknown-version files. | 3 |
| **C2 · Store core in PSRAM:** threads (channels, DMs, rooms) and a ring of fixed records holding sender, time, route or hops, echo count, SNR, text up to 160 bytes, own flag and delivery status. Persistence goes through one backend interface with two implementations, flash (C3) and SD (I4), so SD-primary (decision 2) needs no store change when the R8 arrives. | 4 |
| **C3 · Flash persistence:** two files on SPIFFS, a small thread/unread index written often and the ring written lazily. Writes never run on the drawing path. V4 limit 1,000 messages (§9). | 4 |
| **C4 · Own messages and echoes:** sent messages kept, and the "heard ×N" echo count for your own channel sends (HeardRepeats today only marks Delivered and is badge-only). | 3 |
| **C5 · Feed:** incoming DMs and channel messages go into the store alongside the unchanged phone queue (decision 3), so the phone download no longer means the device forgets. | 3 |
| **C6 · Epic verification:** tests green; survives a reset on the bench; memory telemetry recorded; a contacts save during store writes stalls neither. | 1 |

### Epic D: core screens, class A

| Task | Pts |
|---|---|
| **D1 · Failing tests:** view models for the status bar, home cells, the chat list sort and the compose byte counter. | 3 |
| **D2 · Status bar:** clock, unread, LoRa bars (long-press shows SNR, RSSI and noise), BLE, GPS states, battery with a charging bolt where the board reports charging. | 3 |
| **D3 · Home and Lock:** the six cells and Send advert; the lock screen with the two newest unread items. | 4 |
| **D4 · Chats and Conversation:** the thread list and the bubble view with the route meta line; the bell opens the notification sheet. | 4 |
| **D5 · Compose:** on-screen QWERTY with key preview and snap, canned chips, a /160 byte counter, send. | 4 |
| **D6 · Notification sheet:** the per-channel mode. | 3 |
| **D7 · Epic verification:** bench image; the owner runs a chat session standalone and with the phone connected. | 1 |

### Epic E: Nodes

| Task | Pts |
|---|---|
| **E1 · Failing tests:** filters, search matching (name prefix or key hex), the unread view. | 3 |
| **E2 · Nodes list:** type chips, Unread toggle, rows with tile, hops, last heard, bars and SNR. | 4 |
| **E3 · Search:** search with the on-screen keyboard, and the button-only letter wheel. | 4 |
| **E4 · Node detail:** repeater telemetry grid, path, and the actions Admin login, Trace and Ping (§9 defines Ping and Relayed); DM and Share contact for chat nodes. | 4 |
| **E5 · Epic verification:** bench image. | 1 |

### Epic F: Map (radar)

| Task | Pts |
|---|---|
| **F1 · Failing tests:** distance and bearing, ring scaling. | 3 |
| **F2 · Radar:** own position, pins by type, 1/2/3 km rings, selection sheet. Map tiles under it are Epic O. | 4 |
| **F3 · Epic verification:** bench image with GPS. | 1 |

### Epic O: offline maps (#1700)

The Map tab is a radar with no map under it. The owner wants real maps on the GUI radios that work with no network: the radio downloads an area over Wi-Fi onto its SD card, then draws it offline.

**Why the radio doesn't download from OSM's tile server.** OSM's data license (ODbL) is fine, with "© OpenStreetMap contributors" on the map. OSM's own tile server is the problem: its usage policy forbids offline use, "save this area" downloads and fetching tiles the user isn't looking at ([OSMF tile usage policy](https://operations.osmfoundation.org/policies/tiles/), read 2026-10-28). A field radio needs exactly that. OSM publishes its data for bulk download, so **offband-prod renders the tiles from OSM data and serves whole areas**, because it's our server (owner, 2026-10-28, #1700). The Offband client moves to the same source (OffbandMesh/meshcore-client#1027).

**What we started from** (O0, [#2658](https://github.com/OffbandMesh/meshcore-firmware/issues/2658#issuecomment-8106448908)):
- Epic W's Wi-Fi on demand (#1891) isn't on `firmware-base`.
- Only the V4 R8 TFT (`PIN_SD_CS=3`) and the T-Deck (`PIN_SD_CS=39`) have the card driver. The V4 TFT has no slot. The T-Deck Pro's card is held off a bus it shares with the radio and the panel.
- LVGL has no image decoder enabled.
- offband-prod is arm64, 4 vCPU, 7.5 GiB RAM, with 54 G free, behind nginx and Cloudflare.
- Cloudflare's CDN terms (2026-12-14) let it limit free, Pro and Business sites that serve a disproportionate share of pictures or large files.
- A 50 km square is ~41 MB at z8–z15 and ~161 MB at z8–z16 (estimated at 12 KB per tile).

**Rulings (owner, 2026-12-26, [#1700](https://github.com/OffbandMesh/meshcore-firmware/issues/1700#issuecomment-8107479507)):**

| # | Question | Ruling |
|---|---|---|
| 1 | Epic W | Everything that doesn't need Wi-Fi is built now. The download (O4f) waits for Epic W to land: one Wi-Fi and BLE lifecycle, not two. Epic W (#1891, owner 2026-10-28) supersedes decision 10's Bluetooth-only MVP for GUI builds. |
| 2 | V4 TFT | No maps. Its Map tab stays the radar and says a card slot is needed. |
| 3 | T-Deck Pro | In, with black-and-white e-paper maps. Its card on the shared bus is Feature #2674 (SilverWaterfall). O4g follows it. |
| 4 | Rendering | On demand from a regional vector extract, cached after the first build |
| 5 | Coverage | The US at launch, widened as disk measurements allow |
| 6 | Zoom | z8–z15 standard; z16 only for small areas |
| 7 | Radio tile format | 256-px palette-indexed tiles (8-bit color, 1-bit e-paper), deflate-compressed, drawn by LVGL's built-in indexed-image support with no PNG or JPEG decoder. Standard PNG for the client. |
| 8 | Packaging | One PMTiles v3 file per area, resumable and hash-checked |
| 9 | Area shape | Fixed grid cells, one z10 tile each (about 26–35 km wide across the US, narrowing with latitude), built once and cached for everyone |
| 10 | Limits | Open, rate-limited per IP, at most 16 cells per download, no account |
| 11 | Delivery | A DNS-only hostname straight to offband-prod, after O3a measures its traffic allowance; R2 if it's too small |
| 12 | Style and refresh | Our own simplified, high-contrast style, light first, plus the e-paper style; monthly rebuild, with the map date shown per area |
| 13 | Grant | Epic O in `epic_chain`, merge budget +1; the offband-infra PR is separate; one go per flash |

**Design:**
- **Server (`OffbandMesh/offband-infra`).**
  - A renderer on loopback turns the US vector extract into tiles in two styles and caches them.
  - Standard `/{style}/{z}/{x}/{y}.png` serves the client.
  - The radio gets cell packs. Each z10 cell is one PMTiles v3 file holding z10–z15 in the radio's tile format, with a manifest (style, map date, size, SHA-256). z8–z9 come in one shared overview pack.
  - Packs support HTTP Range, are rate-limited per IP and capped at 16 cells per session, and are rebuilt monthly.
  - nginx and the host checks follow the Feature #1022 shape: services on loopback, and the host answering only on 22, 80 and 443.
- **Radio.**
  - The pack reader is pure and host-tested.
  - A pack's directory (uncompressed, about 1,400 entries per cell) is read into PSRAM once, when the pack opens.
  - Tiles are inflated by the ESP32-S3's ROM `tinfl_decompress` (`esp32s3.rom.ld`). The decompressor state (about 11 KB) and a whole-tile output buffer live in PSRAM, so no 32 KB window is allocated and nothing comes from internal RAM. Each tile lands in an LVGL indexed image descriptor (palette plus indices) that LVGL's built-in decoder draws. Decoded tiles are kept in an LRU cache in PSRAM.
  - The map layer sits under the radar. The map uses the integer zoom whose metres per pixel, at the radio's latitude, is nearest the radar's current scale. The rings and node markers are drawn at the map's true scale, so a node sits on the same spot on both.
  - "© OpenStreetMap contributors" is always shown on the map. Settings › About adds that the data is under the ODbL, with `openstreetmap.org/copyright`.
  - Where no cell covers the view, the radar stays, with a line saying no map is on the card for this area and how to get one.
  - Maps live under `/maps/` on the card, behind Epic I's bus arbitration.
  - The download writes to a temporary file, checks it against the manifest, then renames it into place, so a partial pack is never drawn.
  - The download's Wi-Fi and TLS memory follows Epic W's memory rule. Below that rule's threshold it doesn't start, and the screen says why.
- **Boards.**
  - V4 R8 TFT and T-Deck: maps.
  - T-Deck Pro: maps after #2674, with step-wise pan.
  - V4 TFT: the radar only.

| Task | Issue | Content |
|---|---|---|
| O0 | #2658 | DIAGNOSE: ground truth (done) |
| O1 | #2659 | PLAN: this section, every choice answered first |
| O2 | #2660 | DESIGN: mockups for the area picker, download progress, saved maps and the map screen |
| O3a | #2675 | Measure: the US extract and a sample cell on offband-prod, plus its traffic allowance |
| O3b | #2676 | Renderer, cache and XYZ tiles in two styles |
| O3c | #2677 | z10 cell packs as PMTiles v3, with limits |
| O3d | #2678 | nginx site, host checks and deploy |
| O4a | #2679 | Pack reader and tile lookup, host-tested |
| O4b | #2680 | Tile inflate and the decoded-tile cache |
| O4c | #2681 | The map layer under the radar |
| O4d | #2682 | Saved maps on the card |
| O4e | #2683 | Area picker, progress and saved-maps screens |
| O4f | #2684 | The download over Wi-Fi (after Epic W) |
| O4g | #2685 | T-Deck Pro maps (after #2674) |
| O5 | #2663 | TEST: Epic verification on the GUI boards, with the owner |
| O6 | #2664 | Push, PR and merge |

O3 is [#2661](https://github.com/OffbandMesh/meshcore-firmware/issues/2661) and O4 is [#2662](https://github.com/OffbandMesh/meshcore-firmware/issues/2662), the parents of their lettered tasks.

**Stops:**
- The owner's yes on O2's mockups before O4e.
- The owner's go before O3a's run on offband-prod, and before O3d's deploy.
- Epic W merged before O4f. #2674 merged before O4g.
- A go per flash at O5.

**Merges:** one firmware PR for Epic O, holding every O task, on the owner's approval. It therefore follows Epic W and #2674. The tile service gets its own PR in `offband-infra`. This plan section lands first, in its own plan PR (#2686), outside the merge budget (owner, 2026-12-26).

### Epic G: Settings and boot

| Task | Pts |
|---|---|
| **G1 · Failing tests:** settings value formatting and validation (frequency range, TX power maximum). | 3 |
| **G2 · Settings list and Radio:** Save restarts the radio. | 4 |
| **G3 · Messages & alerts and Display.** | 4 |
| **G4 · Node, Radio stats, Privacy, Blocked, Contacts:** built to the drawn grammar for owner review. | 4 |
| **G5 · Connectivity (BLE only), Power, Actions, Debug, About device:** built to the drawn grammar for owner review. | 4 |
| **G6 · Boot screen:** the subsystem list from the setup phases, recorded as state the screen reads. Radio failure halts boot, so the screen never shows a failed radio row. | 3 |
| **G7 · Epic verification:** bench image; the owner reviews the nine built-to-grammar screens. | 1 |

### Epic H: class B landscape

| Task | Pts |
|---|---|
| **H1 · Failing tests:** layout selection by rotation. | 3 |
| **H2 · Class B layouts for every screen above** (48 px rail). | 4 |
| **H3 · Rotation setting:** portrait 0° and landscape 90°/270°. | 3 |
| **H4 · Epic verification:** bench image, rotated. | 1 |

### Epic I: Heltec V4 R8 TFT

| Task | Pts |
|---|---|
| **I0 · Failing tests:** SD bus arbitration (a flush and an SD write never overlap), SD backend round trip, fallback when the card is missing, hot-swap, the first-boot copy and the resync. | 4 |
| **I1 · Reset pins:** reconciled against the Expansion Board V2 schematic and checked on the bench, using a backup and restore of `Strycher-WR8`. | 3 |
| **I2 · GUI env:** `heltec_v4_r8_tft_companion_radio_ble_gui` plus `_diag`, added to CI. AUX is GPIO46. Coordinated with Epic #1322 (V4-R8 variant). | 3 |
| **I3 · SD driver on the shared display SPI bus:** SD access is arbitrated against panel flushes. | 4 |
| **I4 · SD store backend:** the store persists to SD when a card is present, 5,000 messages (§9). | 3 |
| **I6 · Design:** mockups for the owner's answer: the header disk icon (green healthy, red unavailable), the first-boot copy notice, and Settings → SD card. | 2 |
| **I7 · Hot-swap:** removal and reinsertion detected while running; the card remounts without a reboot. | 3 |
| **I8 · Copy and resync:** history is copied from flash to the card on first boot, with a notice if it's slow; flash keeps the newest 1,000 throughout (option B); while the card is out the store runs on flash, and what arrived meanwhile syncs to the card when it returns. | 4 |
| **I9 · SD in the GUI:** the header disk icon (green healthy, red unavailable), Settings → SD card (status, used/free/total, Format card), and the copy notice. | 3 |
| **I5 · Epic verification:** bench image on the R8, including a pull and reinsert, the first-boot copy and a format. | 1 |

SD card decisions (owner, 2026-10-21, #1433): the card can be swapped while running; history is copied to the card on first boot, and flash keeps the newest 1,000 as today while the card holds up to 5,000 (option B); a missing card falls back to flash and shows a red disk icon in the header (green while the card is present and healthy), and flash syncs back when it returns; Settings gets an SD card page.

### Epic J: LilyGo T-Deck

| Task | Pts |
|---|---|
| **J0 · Failing tests:** keyboard and trackball events to input-map actions, and Alt+1–9 to canned messages. | 3 |
| **J1 · GT911 touch through SensorLib (MIT).** | 3 |
| **J2 · Keyboard and trackball input:** the compose screen hides the on-screen keys; Alt+1–9 sends canned messages. | 4 |
| **J3 · SD store backend:** CS GPIO39, bus shared with the display and LoRa. | 3 |
| **J4 · Epic verification:** CI build; bench if a unit is available (§9). | 1 |

### Epic K: Integration testing

| Task | Pts |
|---|---|
| **K1 · End-to-end:** on the V4 TFT and R8, GUI and phone used together for a day of normal use, with memory telemetry logged. Results recorded. | 4 |
| **K2 · LVGL 9 evaluation:** a written comparison, no migration (decision 7). | 3 |
| **K3 · Sign-off:** the Feature's done-when list checked off. | 1 |

### Epic S: the badge's sound system on the GUI (#1765)

The GUI never joined the shared tune engine (`ToneEngine.h`, #1788), so the client hides tunes for the V4 TFT and the R8, and a channel's tune is dropped. Epic S has its own plan of record and grant: [1765-gui-sound/PLAN.md](1765-gui-sound/PLAN.md). The owner ruled on 2026-12-24 that custom typed tunes, the T-Deck speaker and SD sound files are later Epics.

### Epic Y: Settings › Experimental and the Queen City Con switch (#2632)

The QCC badge boots holding the conference channels (`variants/qcc_badge/QccChannels.h`, #1364). A GUI radio at the con gets none of them, and the conference behavior built into the GUI images runs with no way to turn it off. The owner asked on 2026-12-25 for an on-device Experimental section, like the client's, with a switch for it.

**Rulings (owner, 2026-12-25):**
- The switch starts Off, on a fresh flash and on an upgrade. While it's Off, no channels are joined.
- Turning it on joins the channels. Turning it off removes nothing.
- It's on every GUI board: the V4 TFT, the R8, the T-Deck and the T-Deck Pro.
- The Offband client's Experimental section drives the same switch in this Epic.

**Design:**
- **The join.** `src/helpers/gui/ConferenceJoin.h` plans it without writing anything:
  - each missing channel goes, by key, into the first free slot, in the badge table's order
  - a channel already held keeps its slot, name and settings
  - a full table joins what fits and counts the rest
  - The radio does the writes through the app's own channel path (`cmdSetChannel`), so each new channel gets the default notification mode and its Chats thread. #test and #echo get the badge's silent tune.
  - Keys come from each channel's name. A real-crypto test pins every derived key to the badge table's stored key.
- **The setting.** It is `qcc` in the GUI's saved settings (`/prefs.json`, "gui" group), default 0, so an older file loads Off.
- **The gate.** `AbstractUITask::conferenceOn()` defaults to true, so the badge, the T1000-E and the Wio Tracker behave as before. The GUI returns its switch, and `MyMesh` checks it at both places the conference behavior runs.
- **The client.** Two new sub-codes on the device-UI command, 0x24 GET and 0x25 SET (a SET to On runs the same join; 0x23 turned out to be claimed by Epic F's published plan for `INTRO_INBOUND`, #2490/#2494), plus capability tag 0x0A in the 0xC5 capability list. The contract is in `OffbandConfigProtocol.h`. The client half is a separate issue against the client.
- **The screen.** A new Experimental page in Setup, after Debug and before About device. The join's result shows in the row's hint. Mockups: [`2632-qcc-switch/epic-y-experimental-mockups.html`](2632-qcc-switch/epic-y-experimental-mockups.html).

| Task | Issue | Content |
|---|---|---|
| Y0 | #2639 | The join planner and the gate, with host tests |
| Y1 | #2640 | The saved setting, and the gate wired to it |
| Y2 | #2641 | Settings › Experimental and the switch, to the approved mockups |
| Y3 | #2642 | The 0xC5 sub-codes and capability tag, radio side; the client issue filed |
| Y4 | #2643 | Epic verification on the GUI boards, with the owner |
| Y5 | #2644 | Push, PR and merge |

**Stops:** the mockups' yes before Y2, and the bench at Y4. Merge: one PR, approved by the owner's merge token.

### Epic Look: Home as rounded cards, and the Tinted theme (#2623)

On 2026-12-24 the owner compared the GUI with another firmware's Home and Settings screens: *"We don't have to change our theme necessarily, but Cairn looks prettier than ours."* Other firmware is a source of ideas only, never code or assets.

**Rulings (owner):**
- Home becomes six separate cards on Modern, for every theme (2026-12-25: *"Yes, move home to 6 cells as separate cards."*). The cells and their contents don't change. Classic keeps today's hairline grid.
- Tinted is a fifth theme, with color-filled tiles. It is an option; the default theme doesn't change.
- Mockups approved on 2026-12-26 (*"those are looking nice"*), choice by choice:
  1. Settings' main page becomes a two-across tile grid on Modern, in every theme; Classic keeps the list. (Settings today is a list with a 20 px icon tile per row, not a grid.) Owner: *"I would be cautious about using their exact coloring and shape, but yes, that's a good looking layout."*
  2. Cards (Home's cells, the Settings tiles) get a 10 px corner. Rows, fields and buttons keep the 6 px `radius`. Owner: *"yes on 10px"*.
  3. Tinted's colors as drawn: a navy field (`bg` #10182E) and eight category fills, each at least 4.5:1 against white text. Owner: *"again, be careful about replicating Cairn too closely, but yes."* The palette was chosen from #2623's written description, not sampled from the other firmware's screenshots.
  4. Type tiles in Nodes and Chats, in Tinted: translucent, the category color at about 45% over the navy (mockup 14). Owner: *"I think I like 14 translucent the best, it provides better contrast with the icon images."*
- **Color icons** (owner, 2026-12-26: *"Yes, color icons with Noto Color Emoji in this Epic"*). The screens' own icons (Settings pages, type tiles, Home's cards) become color images made from Noto Color Emoji, replacing today's one-color font glyphs, which can't carry color because an LVGL font stores shape only. The artwork is under the SIL Open Font License 1.1 (googlefonts/noto-emoji `LICENSE`, changed from Apache 2.0 to OFL on 2024-07-29 in `254596e5`; that repo's README still says Apache), the same license as the one-color Noto Emoji already in our fonts. It ships with its license and a credit, the resized icons stay under OFL, and they are never sold on their own. Emoji inside messages keep the one-color glyphs; color there would be its own Epic, starting with a flash measurement. This supersedes the colored-glyph proposal for Offband (mockups 16–17). Owner, the same day, *"Yes to all three"*:
  - Mono HC keeps the one-color icons (it is the sunlight theme), and so does the T-Deck Pro's e-paper, which can't show color.
  - Home's cards each get a small color icon beside the cell's name, in every theme.
  - Classic uses the color icons too; it changes shapes, not icons.
  - **On Tinted's filled tiles, each icon gets a thin white outline** (owner 2026-12-26: *"Let's try C, keep B in reserve."*). Measured first: Noto's person blue (#1976D2) is 1.1–1.6:1 on Tinted's solid fills and 2.3–2.8:1 on its translucent type tiles, so plain icons vanish on some tiles. The outline is white on the fill, which Tinted guarantees at 5.1:1 or better. It is a second icon set (about 43 KB), drawn only where the theme fills tiles. Reserve option B: the plain icon on a light disc. Rejected: white one-color glyphs on fills (D; owner: *"I almost never see that anymore"*).
  - **Send advert stays on screen** (owner 2026-12-26: *"Shrink the cards so Send advert fits"*). The cards' gaps had pushed it half below the tab bar in portrait. Home cards now have a 4 px gap and 3 px padding top and bottom (Settings tiles keep 6 px), the name row is the name's height with the icon spilling into the padding, and a growing holder pins Send advert in place of the spacer. A shell test holds it in both looks and both orientations. Classic in landscape had been wrapping to three rows from a 1 px width error predating this Epic; fixed with it.

**Design:**
- **Tokens first** (`src/helpers/gui/GuiTheme.h`). `LookTokens` gains `card_radius` (Modern 10, Classic 0). `ThemeTokens` gains a fill per tile category (radio, mesh, messages, location, hardware, power, appearance, system), the ink drawn on a fill, and a `filled_tiles` switch. The four existing themes keep `filled_tiles` off and draw exactly as today; host tests pin their values. A theme changes colors only, so the issue's proposed tile title size is not a theme token.
- **Tinted is `ThemeId` 4**, appended so every saved id keeps its meaning. An older firmware that reads 4 already falls back to Offband (`GuiPrefs::sanitize()`), and so does any unknown id. The theme is a GUI setting the client doesn't reach, so no wire change.
- **Screens.** `buildHome()` draws cards on Modern and the hairline grid on Classic; the Settings list becomes a grid on Modern; node and chat type tiles read the fills in Tinted; Display › Theme shows five tiles. The T-Deck Pro stays on Mono HC (`kEinkTheme`).
- Mockups: [`2623-modern-look/epic-look-mockups.html`](2623-modern-look/epic-look-mockups.html).

| Task | Issue | Content |
|---|---|---|
| Look-0 | #2653 | Mockups and this section, to the owner's yes |
| Look-1 | #2654 | The card corner, category fills and Tinted as tokens, with host tests |
| Look-1b | #2672 | The color icon set from Noto Color Emoji, as LVGL images, with its flash cost |
| Look-2 | #2655 | Home as cards, Settings as a grid, type tiles and the color icons, and Tinted under Theme |
| Look-3 | #2656 | Epic verification on the GUI boards, with the owner |
| Look-4 | #2657 | Push, PR and merge |

**Stops:** the mockups' yes (given), and the bench at Look-3. Merge: one PR, approved by the owner's merge token.

### Epic Speaker: the T-Deck plays the tune engine through its speaker (#2720)

Epic S left the color T-Deck silent: it has no buzzer, and its speaker sits behind an I2S amplifier that the buzzer code cannot drive. Epic Speaker makes "has sound" one switch rather than "has a buzzer pin", adds a tone generator proven against the buzzer library, and adds the T-Deck's I2S output behind the same buzzer class. It also adds "Speaker" wording and a volume control to Settings, designed first. It has its own plan of record and grant: [2720-tdeck-speaker/PLAN.md](2720-tdeck-speaker/PLAN.md). Sound files from the SD card and the T-Deck Pro (#2637) stay out.

### Epic Z: a DMs tab, a tab bar that scrolls, and message requests (#2633)

A sixth tab for direct messages and rooms, with Chat narrowed to channels, on a tab bar that scrolls so tabs keep their size. Message requests (single-key DM introductions, #2327) reach the GUI at parity with the Offband client: start one by sending a DM, see and accept or decline pending requests, and see on your own message whether it is waiting or was not accepted, and why. A new on-screen banner carries DMs, rooms, requests and notifying channels. It builds on Epic F (#2490, merged in #2717). Epic Z has its own plan of record and grant: [2633-dms-tab/PLAN.md](2633-dms-tab/PLAN.md), with the owner's rulings of 2026-12-25 and 2026-12-27 and the approved mockups.

### Epic W: Wi-Fi beside Bluetooth (#1891)

GUI builds are Bluetooth-only (decision 10, MVP). Epic W adds Wi-Fi that runs beside Bluetooth, turns on and off without a reboot, carries a TCP companion client, and comes up on demand for a map download (Epic O, O4f). It supersedes decision 10 for GUI builds (owner, 2026-10-28).

**What we started from**
- W1–W4 are built and closed: replies per client, the memory rule for a start, and live on and off. On the V4 R8 TFT, Wi-Fi and Bluetooth ran together through 10 cycles with the phone connected, and 95 cycles ran without a crash.
- Those measurements were taken in November on Arduino 2.0.17. The base now builds on Arduino 3.3.11, so each board is measured again before its limits are set.
- Faults still open: about 42 B of memory lost per start, failed joins that don't say why, background scans that sometimes find nothing, and the V4 R8 TFT's field reboots of 2026-11-04, whose cause was never found.

**Rulings (owner)**

| # | Question | Ruling | Date |
|---|---|---|---|
| 1 | Boards | T-Deck Plus and T-Deck Pro are required. V4 R8 TFT and V4 TFT are wanted, for parity with Wadamesh and for maps. | 2026-12-30 |
| 2 | Several clients | Each reply goes only to the client that asked. Pushes go to all. One TCP client first. | 2026-10-30 |
| 3 | Restarts | The switch survives a reboot. After an unclean reset with Wi-Fi on, it comes back off and says so. | 2026-11-11 |
| 4 | On demand | On and Off are the only choices shown until something uses "On demand". | 2026-11-11 |
| 5 | Release builds | In release builds as well, off until someone turns it on. | 2026-12-31 |
| 6 | Choosing a network on the radio | Mockups approved: [epic-w-network-entry-mockups.html](epic-w-network-entry-mockups.html). One network is remembered, on the storage already in use. The password is dots, with Show. The list works with Wi-Fi off. | 2026-12-31 |

**Design**
- One lifecycle (`WifiLifecycle.h`) decides every start and stop. It is pure and host-tested, and no Wi-Fi call is made outside it.
- A start needs enough free internal memory and a large enough single block (`WifiStartGuard.h`). Below either, Wi-Fi stays off and the screen says why. The limits come from readings on the board, taken per framework. The first start since boot has its own, higher limits, because about 18 KB of it stays allocated after Wi-Fi goes off.
- While Wi-Fi is on, the network stack's send buffers go to PSRAM. On the V4 R8 that leaves about 33 KB of internal RAM free at the lowest point while sending, up from under 9 KB (#2925).
- The network, its password and the Wi-Fi switch are stored once, in the `wifi` storage the observer already uses (`WifiStore.h`). The GUI keeps no copy of its own.
- A network picked on the radio is tried before it replaces the saved one, so a mistyped password can't lose the one that works.
- Each GUI build takes Wi-Fi from one shared section in `platformio.ini`, and `check_esp32_helper_files.py` fails a build that has only part of it.
- Message-request notices go to each client that opted in, and to no other.
- On demand isn't a setting. One job at a time asks for Wi-Fi and gives it back (`WifiJob.h`), whatever the switch says, through the same lifecycle and memory rule. A job that can't get a first connection fails once, with its reason. A drop after that is retried. Turning the switch off stops the job. Apps can't connect while only a job has Wi-Fi up.
- If a board can't meet the memory rule, memory is freed for it. The rule isn't loosened.
- Bluetooth off shuts the whole Bluetooth stack down on the touchscreen builds, so its memory comes back, and on starts it again without a restart (owner, 2026-12-31). Turning it on has its own memory rule (`BleStartGuard.h`), because the library waits forever for a start that ran out of memory.

| Task | Issue | Content |
|---|---|---|
| W1–W4 | #1917, #1918, #1924, #1942 | Replies per client, the memory measurements and rule, live on and off (done) |
| W5 | #1979 | The bench run on the V4 TFT, with the phone |
| W6 | #1980 | The memory lost per start, and the driver's shutdown timeout |
| W7 | #1981 | Say why a join failed or dropped |
| W8 | #1982 | Scans that find nothing |
| W9 | #2117 | The switch in Settings › Connectivity, and choosing, storing and forgetting a network there |
| W10 | #2924 | Message-request notices per client |
| W11 | #2925 | Wi-Fi on all four boards, each one's memory measured on Arduino 3.3.11 |
| W12 | #2927 | Balanced sharing of the radio between Wi-Fi and Bluetooth, as the observer does |
| W13 | #2937 | Choose, join and forget a network on the radio |
| W14 | #2944 | Bluetooth off shuts the whole stack down, and on starts it again without a restart |
| W15 | #2955 | Wi-Fi on demand, for O4f: up for one job, then fully off again |
| | #2165 | Each boot's crash record on the SD card, for reboots away from a computer |
| To file | | The 100-cycle test of both radios |

**Stops**
- The owner's yes on mockups before the network-entry screen is built (given 2026-12-31).
- A go per flash.
- The owner's bench result on all four boards before the push.

**Done when**
- All four boards run Wi-Fi and Bluetooth together, with 64 KB of internal memory free after boot and the start limits measured on each.
- 100 on and off cycles of each radio, interleaved, end with the memory where it started, both radios working, and the state shown matching the radio.
- The effect on the phone's link, LoRa receive and the screen's frame rate during a Wi-Fi transfer is measured and recorded on #1891.

**Merges:** one PR, on the owner's approval. O4f follows it.

### Epic Files: read the SD card's files over Wi-Fi (#3017)

Reading the log, the saved messages or the maps means pulling the card out. With Wi-Fi on, this Epic lets a browser or `curl` on the same network list the card and copy its files after giving the radio's PIN. It is read only. It runs in the main loop on Epic W's connection, with no second Wi-Fi stack. It has its own plan of record and grant: [3017-sd-over-wifi/PLAN.md](3017-sd-over-wifi/PLAN.md). Access point mode and writing to the card stay out.

## 4. Order and dependencies

A → B → C → D → E → F → G → H → I → J → K, one at a time. Epic O (#1700) comes after Epic I's SD layer and Epic W (#1891). Its T-Deck Pro task also follows Feature #2674.

- A goes first because every screen needs the display, input and theme.
- B and C come before the screens because the screens read their APIs.
- D–H all edit the same UI tree, so they run serially to avoid conflicts.
- I and J reuse everything above.
- **Shared files:** `examples/companion_radio/MyMesh.{h,cpp}` (B, C), `variants/heltec_v4/platformio.ini` (A), and `variants/heltec_v4_r8/platformio.ini` (I). The last is coordinated with Epic #1322's owner through Agent Mail reservations.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Building Epics A–K as written, in order, and Epic O (#1700). Epic O's deploy and its run on offband-prod each still need the owner's go. | The plan is the argument for the grant |
| **Merges** | 12: one per Epic, A–K, plus Epic O's firmware PR. Epic O's `offband-infra` PR is approved in that repo. | Each Epic gets one PR |
| **Epic verification** | Owner: each Epic's PR plus his bench test of its image | The GUI is judged on the device |
| **Owner steps during the run** | A bench test at the end of each Epic; review of the nine built-to-grammar Settings screens (G7) | Bench each slice before the next |
| **Stops** | After each Epic's bench image, until the owner's bench result | As above |
| **Flash** | Not in the grant: a go per flash at each bench step | §9 choice 2 |

```grant-terms
{
  "epic_chain": [1425, 1426, 1427, 1428, 1429, 1430, 1431, 1432, 1433, 1434, 1435, 1700],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 12, "basis": "one merge per build Epic, A through K (#1425-#1435), plus Epic O's firmware PR (#1700, section 3)" },
  "flash": null,
  "reset": null,
  "expires_after_hours": 168
}
```

`epic_chain` stays empty until the build Epics have issue numbers (§9 choice 1). An empty chain can't mint, so nothing is authorized by accident. Under choice 1A the Epics are filed and their numbers written here before the PR opens. Under 1B a one-line amendment fills them after the merge, before the mint.

Epic K has no failing-tests task: it tests the whole Feature on hardware rather than adding logic.

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| Touch init (A4) | The CHSC6x doesn't answer at 0x2E | **stop** touch: the GUI runs buttons-only and the status line says touch is unavailable |
| Store load (C3, I4) | The file header has an unknown version or is corrupt | **stop**: the file is kept aside unread, the store starts empty, and a notice is shown. Nothing is overwritten |
| Store (C2) | The PSRAM allocation fails | **stop** the store: the GUI shows history as unavailable, and the phone queue is unaffected |
| SD mount (I3, J3) | A board with a slot can't mount the card | **fail-open — needs grant**: persist to flash at the flash limit and show "SD unavailable" |
| Remote action (E4) | A login, status or trace reply never arrives | **stop**: timeout, shown as "no reply" |
| Contact type (E2) | A contact's type is outside the four known | **stop**: shown with an "unknown" tile, never guessed as a type |
| Clock (D2, D3) | The clock isn't synced | **stop**: times shown as "--", never as a 1970 date |
| Compose (D5) | The text is over 160 bytes | **stop**: Send is disabled |
| Prefs load (B6) | A stored pref is out of range | **stop**: that pref reverts to its default and the event is logged |

## 7. Verification

- **Named command:** `pio test -e native` and `pio run -e heltec_v4_tft_companion_radio_ble_gui`, plus the CI matrix (`ci-green`) on every PR.
- **Acceptance bar:**
  - each Epic's native tests (A1, B1, C1, D1, E1, F1, G1, H1), written failing first;
  - the owner's bench test of each Epic image;
  - `[mem]` telemetry on each GUI image, with the largest internal block recorded in the PR.

## 8. Done when

- The V4 TFT and V4 R8 TFT GUI envs build in CI and run every class-A and class-B screen in scope, standalone and with the phone connected.
- Messages survive a reset and the phone download. The phone app works as before.
- A contacts save doesn't freeze the screen.
- The T-Deck GUI env builds and runs class B with keyboard, trackball and touch.
- K1's day of use is recorded with no lockups and the memory telemetry attached.

## 9. Your choices

| # | Question | Option A | Option B | Rec. | Your choice |
|---|---|---|---|---|---|
| 1 | When are the build Epics A–K filed? | Before this plan's PR, so `epic_chain` holds real numbers at merge, as #1385 did. This overrides #1313's "no build Epic before the plan merges." | After the merge, then a one-line amendment PR fills `epic_chain` before the mint | ⭐ A | A |
| 2 | Flash at bench steps | One go per flash, covering all its steps (backup, erase, write, restore), as #1385 did | A flash budget in the grant | ⭐ A | A |
| 3 | What is "Ping" on node detail? | A status request (round trip with telemetry) | A trace | ⭐ A | A |
| 4 | "Relayed" on repeater detail | Sent flood + direct counts from the status reply | Drop the cell | ⭐ A | A |
| 5 | "Heap" on repeater detail | Drop the cell (not in the repeater's status reply) | Add heap to the repeater status reply (a repeater protocol change) | ⭐ A | A |
| 6 | Satellites "seen" in the GPS state | Show satellites used only | Add GSV parsing for seen | ⭐ A | A |
| 7 | Message limits | V4 1,000 in flash; 5,000 with SD | V4 500; 2,000 with SD | ⭐ A | A |
| 8 | T-Deck without a unit on hand | Build and CI only; bench when one is available | Buy one before Epic J | ⭐ A | A |
| 9 | T-Deck Pro (e-ink) | A later Feature | Add to this Feature | ⭐ A | A |
| 10 | Map tiles | Out of this Feature (Radar only) | In, after you settle tile licensing | ⭐ A | A, then **B**: the owner put Epic O (#1700) under this Feature on 2026-10-21, and settled tile sourcing on 2026-10-28 (offband-prod renders from OSM data). Epic O's rulings are in §3. |
| 11 | SafeBoot menu UI | Its own design pass later | Build it to the drawn grammar now | ⭐ A | A |
| 12 | Accent theme's 8 preset colors | You name them | Derive 8 from the Offband palette for your review | ⭐ B | B |
| 13 | "flood · 14" in the conversation header | Echoes heard of your own last message | Hop count of the thread's last message | you define | A |
| 14 | App "Enable Message Tracing" | Maps to Debug › packet log | Drop it | ⭐ A | A |
| 15 | GUI env naming | `_gui` suffix, e.g. `heltec_v4_tft_companion_radio_ble_gui` | Replace the TFT companion envs | ⭐ A | A |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| CrowPanel Advance 7 (ESP32-P4) bring-up and class C layouts | A new Feature under #1312, filed when this plan merges |
| `boards/heltec_v4.json` reports the PSRAM size as the RAM ceiling | A2 |
| WiFi+BLE coexistence RAM (decision 10, later) | A later task under #1312 |
| #788, the color theme for the existing non-GUI UI | Stays separate under #1312 |
| `tools/diag/lvgl-bench-1326` and `OFFBAND_MEM_TELEMETRY` (#1388) | Used by A3, C6 and K1 |

When this plan merges, each Epic and Task gets a GitHub issue and a Citadel task, per canon.
