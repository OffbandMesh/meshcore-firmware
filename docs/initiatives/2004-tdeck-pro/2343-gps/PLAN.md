# Feature PLAN: T-Deck Pro GPS — Off / On / Power save, defaulting to Power save

| | |
|---|---|
| **Feature** | [#2343](https://github.com/OffbandMesh/meshcore-firmware/issues/2343) |
| **Serves** | Initiative [#2004](https://github.com/OffbandMesh/meshcore-firmware/issues/2004), LilyGo T-Deck Pro e-paper (H693) device support. It follows the #2341 power measurement. |
| **Status** | For the owner's approval by merge. The §9 choices are open; 1, 2 and 5 wait on Epic A's measurements. |
| **Owner** | @Strycher |
| **Last updated** | 2026-11-29 |

## At a glance

- **What:** the T-Deck Pro gets the standard GPS setting, Off / On / Power save, and a fresh install starts in Power save. That is the owner's ruling of 2026-11-28.
- **Why:** the GPS is powered from boot and never used. It costs 16 mA of a 120 mA idle, 13%, for nothing (#2341). Power save gives the board a position and a clock, and gives most of that 16 mA back between fixes.
- **How:**
  - Measure the u-blox module on this board first: its baud, its current in each state, and whether the log traffic on its input disturbs it.
  - Then reuse the shared mode machine the badge and the T1000-E already ship.
  - On this board, "GPS off between fixes" means the module's own standby command with its power held, not cutting its power. The side-port log shares the module's input line, and cutting the power would take that log down.
- **Done when:** a fresh install on the bench unit starts in Power save, all three modes behave, the side-port log stays live in every GPS state, and idle current in Power save is measured against the 120 mA baseline. All of it is in CI, and the owner has seen it on the unit.

## 1. Diagnosis

Tags: [verified] means observed on the unit or confirmed by a search; [read] means read in source or in a vendor document, not run; [measured] means a bench number.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | No T-Deck Pro env builds GPS support. `ENV_INCLUDE_GPS` is unset on every one, so Setup's GPS row reads Off whatever is chosen. `TDeckProBoard::begin()` holds `PIN_GPS_EN` (GPIO39) high anyway, as LilyGo's firmware does, so the module is never driven while unpowered. | `variants/lilygo_tdeck_pro/platformio.ini`, `TDeckProBoard.cpp` [verified by search]; `HARDWARE.local.md`, 2026-11-26 [verified]. | Epic B turns GPS on in these envs. |
| 2 | The powered-but-unused module costs **16 mA of a 120 mA idle**, with the screen asleep at 80 MHz. | #2341 power probe, run 2, phase 1 [measured, one run]. | The saving Power save is after. |
| 3 | **The module shares UART0 with the side-port log.** The module's TX goes to GPIO44 and its RX comes from GPIO43. GPIO43 is U0TXD, which carries the boot ROM's console, the boot beacon and the live log mirror at 115200. The bench rig reads it on P6. Every T-Deck Pro env is a `_diag` env until beta. | LilyGo `examples/factory2/utilities.h` (`BOARD_GPS_RXD 44`, `BOARD_GPS_TXD 43`), branch `HD-V2-250915` [read]; `LogMirrorUart.h` writes UART0's FIFO directly [read]; the rig's captures [verified]. | The design problem in this Feature (§3, Epic B). |
| 4 | The module is a u-blox MIA-M10Q. Its factory UART baud is **38400**. LilyGo's firmware opens it at 38400 and falls back to 9600. | u-blox M10 SPG 5.10 interface description UBX-21035062, `CFG-UART1-BAUDRATE` default 38400 [read]; LilyGo `peri_gps.cpp` `gps_init()` [read]; `HARDWARE.local.md` [verified]. | The log runs at 115200, so either the module is moved to 115200 or the two can't share the line. Epic A confirms the baud on the unit. |
| 5 | **The module can sleep on command.** `UBX-RXM-PMREQ` puts it into backup or standby for a set time (up to 12 days), or until a configured pin wakes it. The wake pins are UART RX, EXTINT0/1 and SPI CS, and each is opt-in. Entering software standby clears the module's RAM configuration, so anything that must survive goes in its battery-backed (BBR) layer. | UBX-21035062 §3.16.6 [read]; u-blox M10 integration manuals as quoted in public excerpts [read, secondhand]. | With its power held, GPIO43 never drives an unpowered input, so the log stays live. Epic A measures the standby current and checks the log doesn't wake it. |
| 6 | The module also has **its own power save**, `CFG-PM-OPERATEMODE` on/off (PSMOO) or cyclic tracking (PSMCT), with an update period, a retry period after a failed fix, and acquisition time limits. | UBX-21035062 §4.9.15 [read]. | An alternative to the host machine, §9 choice 2. |
| 7 | The Off / On / Power save machine exists and ships on the QCC badge and the T1000-E: `src/helpers/GpsPowerMode.h`, with backoff, the stored mode byte beside `gps_enabled`, and the GPS-screen states. It powers the GPS through the sensor manager's `gps` setting. | `GpsPowerMode.h`, `main.cpp` `the_mesh.gpsPowerLoop()`, `MyMesh.cpp` [read]; `test/test_gps_power_mode` [verified by search]. | Reused as is. Only the T-Deck's "power" action changes (§3). |
| 8 | `EnvironmentSensorManager`, the T-Deck Pro's sensor manager, already has the `gpsHasFix()` / `gpsSnapshot()` accessors the duty cycle needs. | `EnvironmentSensorManager.h:63`, `:70` [read]. | No new sensor manager. How it opens the GPS serial port and drives `PIN_GPS_EN` on this board is B1's first check. |
| 9 | Setup → Node's GPS row in `ui-gui` is an on/off toggle. `ui-gui` is shared with the HV4 TFT and R8 GUI builds. | `ui-gui/SetupScreens.cpp`, `nGps` with `kTog` [read]. | B4 makes it a three-mode picker. `nextGpsMode()` already offers Power save only where it is compiled in. |
| 10 | A fresh install's GPS mode is "unset", which resolves to **On**. The only first-boot setting is `DEFAULT_GPS_ENABLED`. | `GpsPowerMode.h` `gpsModeFromPrefs`; `MyMesh.h:86`, `MyMesh.cpp:2176` [read]. | B3 adds a per-board default mode, so the T-Deck Pro starts in Power save. |
| 11 | Cutting `PIN_GPS_EN` needs GPIO43 detached first, or U0TXD feeds the unpowered module through its input protection and the line clamps low. While it is detached, the log is dark. | #2324 diagnosis; #2341 phase 1 [verified]. | The reason Power save sleeps the module by command on this board (choice 2). |
| 12 | The GUI diag env's boot-time P6 line probe (#2324) power-cycles the GPS at every boot. | `TDeckProBoard.cpp`, `OFFBAND_P6_LINE_PROBE` [read]. | Any baud or config the module keeps across a power cycle has to survive that. Carried-in item, §10. |
| 13 | **No EXTINT line to the module is known.** LilyGo's pin list names only the module's TX and RX (GPIO44, GPIO43), its time pulse (`BOARD_GPS_PPS`, GPIO1, an output from the module) and its power enable (GPIO39). | LilyGo `utilities.h` [read]. The schematic itself wasn't checked. | Without EXTINT, the only early wakes from standby are the module's own timer, a UART RX edge (which the log makes constant), or a power cycle. That's why §3.6 is a power cycle. B1 checks the schematic before B2 is built; if an EXTINT is routed to a GPIO, B2 uses it instead. |
| 14 | Whether the module comes back from a **timed** standby at 115200 isn't known. Standby clears its RAM configuration (row 5), so it comes back at 115200 only if it restores from BBR on wake. Whether BBR survives a `PIN_GPS_EN` power cycle depends on how the module's backup supply is wired, which isn't known either. | Not yet observed. | A2 measures both: the baud after the link stage's timed standby, and the baud at the next boot after the run's power cut. |

## 2. Scope

**In:**
- GPS on the T-Deck Pro envs.
- The UART0 sharing design.
- Off / On / Power save on the shared machine, with Power save as the fresh-install default on this board.
- The three-mode picker in `ui-gui`, wherever Power save is compiled in.
- CI with positive and negative tests, docs, bench verification and `OUTCOMES.md`.

**Out:**
- BLE and the radio. They are never turned off to save power (owner, 2026-11-28).
- The screen-off clock drop. It's already on through `ClockPolicy.h`, 240 → 80 MHz, verified as `[gui] screen off cpu=80`.
- The remaining ~50–60 mA idle floor (light sleep, peripherals). That's #2341's next round.
- Position features beyond what the shared GPS code already gives (map, radar, zone).
- GPS on any other board.

## 3. The UART0 design (proposed; Epic A settles its facts)

1. **One baud on the line.** At boot the firmware finds the module's baud (38400 expected, row 4) and sends one `UBX-CFG-VALSET`:
   - `CFG-UART1-BAUDRATE` = 115200
   - `CFG-UART1INPROT-NMEA` = off, leaving UBX as the only input protocol
   - written to the RAM and BBR layers

   From then on the module and the log share GPIO43 at 115200. The command is the only thing sent at another baud, once per boot, in a few milliseconds.
2. **The log goes into the module's input and is ignored.** With NMEA input off, the module only acts on a UBX frame, which needs the `0xB5 0x62` sync and a valid checksum. Plain log text can't form one. Epic A checks this under a heavy log load.
3. **The module's output is read on UART1, input only, from GPIO44.** UART1's TX is never routed, so nothing but UART0 drives GPIO43.
4. **Host commands go out on UART0** at 115200, written whole into the FIFO so a log line can't land inside a frame. The production version takes the log mirror's lock, so a line from the other core can't interleave either. The probe doesn't.
5. **Power save's "off between fixes" is `UBX-RXM-PMREQ` standby** with the wait as its duration, no wake pin, and the module's power held. The machine already knows each wait (`next_wait_ms`), so the module wakes on its own timer.
6. **Waking it early** (a mode change, or the re-arm gesture `gpsShouldRearm()` exists for) is a short power cycle on `PIN_GPS_EN`, because no EXTINT line is known (row 13):
   - GPIO43 is detached first, then reattached once power is back. The log is dark only for that window: the detach, the power-off, the power-on and its settle delay, about 250 ms as written today. B2 times it, and every early wake logs its window.
   - The module then comes up at its factory baud unless BBR survived (row 14). The boot configuration runs again with the log already live.
   - If BBR doesn't survive, an early wake is also a cold start, which loses the ephemeris and costs a longer search. Early wakes are rare (a mode change or the re-arm gesture), so that is accepted. A scheduled wake is always the module's own timer, never a power cycle.
7. **The machine stays as it is.** On this board, the shared machine's `gps_on = false` becomes "standby", through the board's power action, which also gets the mode. So Off and a Power-save sleep can still differ (choice 1). Turning the machine's boolean into a three-state power request was considered and not taken: the badge and the T1000-E would gain a state they can't act on, and the difference is a property of this board's wiring, not of the mode rules.

**Why not cut the power between fixes, as the badge does:** the log would be dark for as long as the GPS sleeps, which in Power save is most of the time (row 11). The diag surface is how this board's bench work is done.

**Why not the module's own power save (row 6):** it doesn't do the shared machine's backoff, and it doesn't report the states the GPS screen shows (`Searching`, `Sleeping`, `BackedOff`). It would also make the T-Deck behave differently from the badge and the T1000-E under the same setting. It stays an option (choice 2) if Epic A shows standby saving much less than cutting the power.

## 4. Epics

Tasks are 4 points or smaller. Each code-bearing Epic ends with a verification task and gets one PR. Gemini 2.5 Pro reviews each task before it closes.

### Epic P: PLAN OF RECORD ([#2344](https://github.com/OffbandMesh/meshcore-firmware/issues/2344))

| Task | Points |
|---|---|
| **P1 · Write this plan** ([#2348](https://github.com/OffbandMesh/meshcore-firmware/issues/2348)): Gemini-reviewed, committed. | 2 |
| **P2 · Push, PR, merge** ([#2349](https://github.com/OffbandMesh/meshcore-firmware/issues/2349)): merging is the owner's approval. | 1 |

### Epic A: M10 DIAGNOSIS ([#2345](https://github.com/OffbandMesh/meshcore-firmware/issues/2345))

Started alongside the plan on the owner's word ("Start #2343", 2026-11-29). It's bench-only: the probe stays on its branch, like the #2341 probe, and isn't merged. The UBX helper it adds, `src/helpers/gps/UbxFrame.h`, is pure and host-tested, and B2 carries it into the merged code.

| Task | Points |
|---|---|
| **A1 · Probe image** ([#2350](https://github.com/OffbandMesh/meshcore-firmware/issues/2350)):<br>• **The UBX and NMEA helpers:** pure, with positive and negative native tests.<br>• **The link stage at boot:** a baud scan, the VALSET, 60 s under a heavy log load, and standby with no wake pin and then with UART RX as a wake pin, each timed to the first sentence, plus the baud after the timed wake.<br>• **Four current phases** like #2341: running; standby with the normal log; standby under a heavy log load; and `PIN_GPS_EN` low.<br>Gated behind `OFFBAND_M10_PROBE` in the GUI diag env. | 3 |
| **A2 · Bench run** ([#2351](https://github.com/OffbandMesh/meshcore-firmware/issues/2351)): on the owner's go naming the unit, flash, hold the P6 capture, and the owner unplugs USB with the screen asleep. Record everything in `HARDWARE.local.md`, on #2345 and in §1 here.<br>Measured values:<br>• the baud and the VALSET's ACK<br>• sentence counts and module restarts (TXT banners) under load<br>• both standby wake times<br>• the baud after a timed standby (row 14)<br>• the baud at the next boot after the power cut, i.e. whether BBR survives `PIN_GPS_EN`<br>• the current per state, including what the log load adds in standby<br>**Not measured here:** time to fix. The bench is indoors, where #1553's badges never fixed, so a fix-time number has to come from B7 outdoors. | 2 |

### Epic B: GPS MODES ([#2346](https://github.com/OffbandMesh/meshcore-firmware/issues/2346))

Its tasks are filed from this plan once it merges and Epic A's results are in.

| Task | Points |
|---|---|
| **B1 · GPS on, and the serial wiring:**<br>• `ENV_INCLUDE_GPS` and `OFFBAND_GPS_POWER_SAVE` in the T-Deck Pro envs.<br>• The module read on UART1, input only, from GPIO44.<br>• Check how `EnvironmentSensorManager` opens its port and drives `PIN_GPS_EN` here, and make sure nothing claims GPIO43 (row 8).<br>• The boot-time baud find and VALSET (§3.1), with its ACK logged. | 3 |
| **B2 · The T-Deck's GPS power action:**<br>• The machine's `gps_on = false` sends a timed standby; an early wake is the short power cycle (§3.5, §3.6); Off is per choice 1.<br>• Host commands go through the log mirror's lock (§3.4).<br>• `UbxFrame.h` comes in from Epic A's branch with its tests.<br>• Every standby, wake and power cycle logs one line, with the reason. | 4 |
| **B3 · Fresh-install default:** a per-board default mode, with the T-Deck Pro at Power save.<br>• `DEFAULT_GPS_MODE` defaults to `kGpsModeUnset`, so no other board changes. It's set beside `DEFAULT_GPS_ENABLED` where `MyMesh` initializes fresh prefs.<br>• The T-Deck Pro envs set `DEFAULT_GPS_ENABLED=1` and `DEFAULT_GPS_MODE=2` (Power save). `gpsModeFromPrefs()` itself doesn't change.<br>• A prefs file that already holds `gps_enabled` and `mode` keeps them. Existing T-Deck Pro units are handled per choice 5.<br>• Host tests:<br>&nbsp;&nbsp;– a fresh install with the board default resolves to Power save;<br>&nbsp;&nbsp;– a stored mode or a stored `gps_enabled = 0` wins over it;<br>&nbsp;&nbsp;– a board with no default still resolves to its old behavior (unset → On when enabled). | 2 |
| **B4 · The three-mode picker in `ui-gui`:** Setup → Node's GPS row cycles Off / On / Power save through `nextGpsMode()`, and offers Power save only where it is compiled in. Writes go through `gpsStoredModeForPick()`, so Off and then On returns to Power save. The HV4 TFT and R8 GUI builds keep their behavior unless their envs opt in. | 3 |
| **B5 · CI:**<br>• config-lint: the T-Deck Pro envs set GPS, Power save and the default mode, and no env routes UART1 TX to GPIO43.<br>• The native suite: B3's tests and the UBX tests.<br>• Negative cases for each. | 2 |
| **B6 · Docs:** the T-Deck Pro guide's GPS section and the `docs/changes/` record. | 1 |
| **B7 · Bench flash and Epic verification:** on the owner's go, flash and hold the capture.<br>• A wiped-prefs boot shows Power save.<br>• Each mode logs its activity, and the P6 log stays live throughout, apart from the ~250 ms early-wake gaps, which are logged.<br>• A fix outdoors if the owner takes the unit out; indoors, the backoff states. | 2 |
| **B8 · Push, PR, merge.** | 1 |

### Epic C: INTEGRATION TESTING ([#2347](https://github.com/OffbandMesh/meshcore-firmware/issues/2347))

| Task | Points |
|---|---|
| **C1 · Integrated bench run:** the merged build, on battery with the screen asleep, in Power save for an owner-chosen time. Idle current is measured as in #2341 against the 120 mA baseline. The capture shows a clean boot, the duty cycle's states, and no gap in the log beyond the logged early wakes. | 2 |
| **C2 · `OUTCOMES.md`** beside this plan: plain summary first, then what was delivered, the evidence, and what's left. | 2 |
| **C3 · Push, PR, merge.** | 1 |

## 5. Order and dependencies

P and A → B → C.

- **A before B.** B2's design is §3.5 or the alternative in choice 2, and that is decided on A2's numbers.
- **B1 before B2.** B2 sends commands on the line B1 sets up.
- **B3 and B4 are independent of the UART work** and can be built in parallel inside the Epic.
- **Files:** B touches `variants/lilygo_tdeck_pro/*`, `src/helpers/gps/UbxFrame.h`, `src/helpers/LogMirrorUart.h` (the lock), `examples/companion_radio/MyMesh.*` (the default) and `ui-gui/SetupScreens.cpp` (the picker). `LogMirrorUart.h` and `MyMesh` are shared by every board, so B's PR runs the full matrix.

## 6. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Epics B and C as written, holding merges to each Epic's PR, **but Epic B starts only after A2's results are posted on #2345 and choices 1, 2 and 5 are ruled on them.** If A2 hits a stop in §7, the grant doesn't cover B until the owner rules on the redesign. | A2 decides whether §3 holds at all. The grant mustn't let code start on a design the measurements haven't confirmed. |
| **Merges** | 2 | One PR each for Epics B and C. This plan's own merge is the approval, not a grant use. Epic A doesn't merge. |
| **Epic verification** | The owner approves each Epic's PR. | Each one ends on a bench result only the owner can see. |
| **Owner steps** | Unplug USB in A2 and C1. Take the unit outdoors in B7 if he wants a fix checked. | Power and sky are what's under test. |
| **Flash** | None in the grant. Each device operation gets the owner's go naming the unit. | Owner directive 2026-11-04. |
| **Module writes** | A VALSET to the module's RAM and BBR layers only (baud, NMEA input). Never its flash layer. | A flash-layer write would change the module's factory behavior beyond any firmware image. The MIA-M10Q may not have a flash layer at all. |

```grant-terms
{
  "epic_chain": [2346, 2347],
  "chain": true,
  "starts_after": "A2 (#2351) results posted on #2345 and §9 choices 1, 2 and 5 ruled",
  "verification": { "mode": "owner" },
  "merge": { "budget": 2, "basis": "One PR each for Epic B (#2346, GPS modes) and Epic C (#2347, OUTCOMES.md). This plan's own PR merges as the approval and uses no budget; Epic A (#2345) is bench-only and does not merge." },
  "flash": null,
  "reset": null,
  "expires_after_hours": 336
}
```

## 7. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| A2 | No NMEA at 38400, 9600 or 115200 | **stop**: report the scan on #2345. No design is built on a module we can't hear. |
| A2 | The VALSET draws a NAK, or the module doesn't talk at 115200 after it | **stop**: report it. §3.1 doesn't hold. |
| A2 | Under the heavy log load, bad sentences or TXT banners (module restarts) appear that don't appear without it | **stop**: report it. §3.2 doesn't hold, and sharing GPIO43 needs the owner's ruling. |
| A2 | With no wake pin, the module talks before its standby timer ends | **stop**: report it. The log is waking it, and §3.5 doesn't hold. |
| A2 | After a timed standby the module doesn't talk at 115200 (row 14) | **stop**: report it. §3.5 would need a baud find and a VALSET after every wake. Whether that's acceptable is the owner's ruling. |
| A2 | Standby under the heavy log load draws measurably more than standby with the normal log | Report both numbers. It goes into choices 1 and 2. |
| A2 | Standby saves much less than cutting the power | Report both numbers. Choice 2 is the owner's, on them, with the recommendation's threshold. |
| B1 | The schematic shows an EXTINT line routed to a GPIO (row 13) | Report it on #2346. B2 uses it for the early wake in place of the power cycle; that is inside the plan, not a redesign. |
| B7 / C1 | Any unlogged gap in the P6 log | **stop**: report it. The design's promise is a live log. |
| A2 / B7 / C1 flash | The connected unit doesn't match the registered identity | **stop**: `pio-flash` refuses. Never pass `--approve-class-match` without the owner's word. |
| Any boot | SafeBoot's boot count reaches 3 | **stop** all port-opens until the unit has run 60 s. |

`"flash": null` means the grant covers no device operation, so each flash asks the owner.

## 8. Verification

- **Named command:** `pio run -e LilyGo_TDeck_Pro_companion_radio_ble_gui_diag` and `pio run -e LilyGo_TDeck_Pro_companion_radio_ble_diag`, the native suite, and the full config-lint job. B's PR also runs the full build matrix, because `LogMirrorUart.h` and `MyMesh` are shared.
- **Acceptance bar:**
  - A fresh install on `tdeck-pro-1` starts in Power save.
  - All three modes behave as the GPS screen says.
  - The P6 log stays live in every state, apart from logged early-wake gaps.
  - Idle current in Power save is measured and recorded against the 120 mA baseline.

## 9. Your choices

Choices 1, 2 and 5 are best ruled after A2; 3 and 4 can be ruled now.

| # | Question | Options | Recommendation |
|---|---|---|---|
| 1 | What **Off** does to the module (B2). | (a) Cut its power, as the badge does. The log is dark while GPS is Off. (b) Standby with no end, power held. The log stays live, at standby's cost. | Rule on A2's standby current. If standby is within a mA or so of power-off, (b): the log stays whole and nothing is detached. If not, (a): Off is a choice the user makes, and a dark log while it holds is a known, logged state. |
| 2 | How **Power save** sleeps between fixes (B2). | (a) UBX standby with power held (§3.5). (b) Cut the power, as the badge does, with the log dark while asleep. (c) The module's own power save (row 6). | (a) if standby, under the normal log, draws within 2 mA of power-off. Otherwise rule on the numbers. Standby also keeps the module's ephemeris and time (a hot start) where a power cut may not (row 14), which means shorter, cheaper searches after each sleep. (c) loses the shared machine's backoff and states. |
| 3 | Which envs default to Power save (B3). | (a) Both T-Deck Pro envs, GUI and plain. (b) The GUI env only. | (a). The ruling was for the board. |
| 4 | The picker in other `ui-gui` builds (B4). | (a) The three-mode picker shows wherever Power save is compiled in, which today is the T-Deck Pro only among `ui-gui` boards. (b) T-Deck Pro only, by flag. | (a). It is the same rule `nextGpsMode()` already applies, and a board that later compiles Power save gets the picker with no UI change. |
| 5 | **Existing T-Deck Pro units** (B3). Their prefs already hold `gps_enabled = 0`, the old default, from a time when the setting did nothing. | (a) Leave the stored value: they start Off, and the user picks a mode in Setup. (b) A one-time migration: a T-Deck Pro whose prefs have no `mode` key, written before GPS existed on this board, moves to Power save once. | (a). A stored setting isn't overwritten, and the release note says how to turn it on. (b) is a few lines, but it overrides a value the user may have set on purpose, and it can't tell the two apart. |

## 10. Carried-in work

| Item | Goes to |
|---|---|
| The boot-time P6 line probe (#2324) power-cycles the GPS at every boot (row 12) | B1 checks the boot configuration runs after it. Whether the probe stays in the env once #2324 is closed is #2324's call, not this Feature's. |
| #2341's remaining 50–60 mA idle floor | #2341's next probe round, with BLE and the radio left on. |

## 11. Review

Gemini 2.5 Pro reviewed this plan on 2026-11-29 ($0.03).

**Fixed in the plan:**
- **The grant is staged.** Epic B starts only after A2's results are posted and choices 1, 2 and 5 are ruled (§6).
- **The baud after a timed wake** is its own diagnosis row (14), with an A2 measurement and a stop if it isn't 115200. BBR surviving a power cut is measured too.
- **The early wake** names the EXTINT question (row 13), with a B1 check of the schematic. It states exactly what the log-dark window covers, and that B2 times and logs it. It accepts the cold-start cost because early wakes are rare.
- **Log traffic in standby** gets its own current phase in A1 (standby under a heavy log load), and a §7 branch.
- **Fix time** is named as not measurable on the indoor bench, and goes to B7 outdoors. Choice 2 now weighs the hot start that standby keeps.
- **B3** names exactly where the default goes and what its tests cover. Existing units are choice 5.
- **Choice 2** has a threshold: standby within 2 mA of power-off.

**Answered, not taken:**
- **"Replace the machine's `gps_on` with a three-state power request."** The difference is this board's wiring, not the mode rules. The badge and the T1000-E would get a state they can't act on (§3.7).
- **"Make the log-load test a multi-hour soak in A."** A is a go/no-go measurement. The long run is C1, in Power save on the merged build, and any unlogged gap or module restart there is a stop (§7).
