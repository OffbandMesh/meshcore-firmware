# Feature PLAN: T-Deck Pro GPS — Off / On / Power save

| | |
|---|---|
| **Feature** | [#2343](https://github.com/OffbandMesh/meshcore-firmware/issues/2343) |
| **Serves** | Initiative [#2004](https://github.com/OffbandMesh/meshcore-firmware/issues/2004), LilyGo T-Deck Pro e-paper (H693) device support. It follows the #2341 power measurement. |
| **Status** | For the owner's approval by merge. The §8 choices are open. Rewritten 2026-11-29 on the research pass ([#2343 comment](https://github.com/OffbandMesh/meshcore-firmware/issues/2343#issuecomment-7253658187)), which replaced the first version's design. |
| **Owner** | @Strycher |
| **Last updated** | 2026-11-29 |

## At a glance

- **What:** the T-Deck Pro gets the standard GPS setting, Off / On / Power save, on the shared mode machine the badge and the T1000-E already ship.
  - **Release builds start in Power save.**
  - **`_diag` builds start in On** and can still select Power save for testing (owner's rulings, 2026-11-28 and 2026-11-29).
- **Why:** the GPS is powered from boot and never used. It costs 16 mA of a 120 mA idle (#2341). Power save gives back nearly all of that and still gives a position and a clock about hourly.
- **How:**
  - **Reading** the GPS uses our existing auto-baud, input only, at 38400. Nothing is ever sent to the module.
  - **Power save** cuts `GPS_EN` between fixes, which puts the module in its hardware backup mode. The board's coin cell was expected to keep its clock and satellite data, so it hot-starts. **On tdeck-pro-1 it didn't:** one 215 ms cut cost 35 min to a fix indoors (#2364). Power save stays selectable, but it's no longer a default.
  - **Before the power is cut, GPIO43 is released.** It's both the module's input and the side-port log line, and the vendor forbids driving the module's pins while it's unpowered.
- **Done when:**
  - every T-Deck Pro build, release and diag, starts in On;
  - all three modes behave;
  - every log gap is logged;
  - Power save's idle current is measured against the 120 mA baseline;
  - all of it is in CI, and the owner has seen it on the unit.

## 1. Diagnosis

Tags:
- **[sch]** LilyGo's V1.1 schematic.
- **[ds]** MIA-M10Q data sheet, UBX-22015849.
- **[im]** MIA-M10Q integration manual, UBX-21028173.
- **[read]** read in source.
- **[measured]** observed on tdeck-pro-1.
- **[inference]** reasoned, not observed.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | No T-Deck Pro env builds GPS support (`ENV_INCLUDE_GPS` unset). `TDeckProBoard::begin()` holds `PIN_GPS_EN` (GPIO39) high, so the module runs unused. | `variants/lilygo_tdeck_pro/` [read]; `HARDWARE.local.md` | Epic B turns GPS on. |
| 2 | The unused module costs **16 mA** of a 120 mA idle, screen asleep. | #2341, phase 1 [measured, one run] | The saving Power save is after. |
| 3 | Wiring: GPIO43 (U0TXD) goes to the module's RX through R37 (22 Ω), and the module's TX goes to GPIO44 through R35 (22 Ω). PPS goes to GPIO1. `GPS_VDD` (VCC and V_IO) is switched by `GPS_EN` (GPIO39). **V_BCKP is a rechargeable MS621FE coin cell**, charged from VDD3V3 through D8 and R15, so it's independent of `GPS_EN`. **EXTINT isn't connected.** | [sch] page 3 | Cutting `GPS_EN` is hardware backup mode, not a reset. There's no wake line. |
| 4 | **GPIO43 is also the P6 log line.** The boot ROM, the boot beacon and the live log mirror (115200) all transmit on it. Every T-Deck Pro env is a `_diag` env until beta. | `LogMirrorUart.h` [read]; the rig's captures [measured] | The module's input and the diag surface share one wire. |
| 5 | The module's factory baud is **38400**. | [im] §3.2.1; [measured]: 36 good sentences in 3 s at 38400, none at 9600 or 115200 | `GPS_BAUD_RATE=38400`. |
| 6 | **The module disables its UART RX after more than 100 frame errors in one second.** The 115200 log on its 38400 input causes exactly that. | [im] §3.2.1. [measured]: on 2026-11-29 every command sent was ignored, by two routes, at a correctly set 38400 (#2351). The link between the two is [inference]. | **Nothing is sent to the module.** The design needs no commands (§3). |
| 7 | **The module's pins must not be driven while it's unpowered.** | [ds] p.11; [im] §3.6.3.1. #2324 saw the line clamp low [measured]. | GPIO43 is released before `GPS_EN` goes low. The P6 log is dark while the GPS is unpowered. |
| 8 | Currents at 3 V, default constellations: **acquisition about 15 mA, tracking about 13 mA, hardware backup 28 µA from V_BCKP, software standby about 46 µA.** A hot start is about 1 s while the ephemeris is under about 4 h old. A cold start is about 28 s. | [ds] tables 16 and 18; [im] §3 | Power save by power cut costs next to nothing between fixes. Software standby would gain nothing. |
| 9 | `EnvironmentSensorManager` already has passive, non-blocking **auto-baud** (#149/#216/#233). Its candidates are `GPS_BAUD_RATE`, 115200 and 9600. It has the `gpsHasFix()` / `gpsSnapshot()` accessors the duty cycle needs. | `EnvironmentSensorManager.cpp` `autoBaudStep()` [read] | Reused. The env sets `GPS_BAUD_RATE=38400`. |
| 10 | `initBasicGPS()` calls `Serial1.setPins(PIN_GPS_TX, PIN_GPS_RX)`, that is (rx, tx). Then `Serial1.begin(baud)` with no pins. In this core, `begin()` with no pins fills a missing TX from the default `TX1`, which is **GPIO16 on the ESP32-S3**. **GPIO16 is `LCD_RST`, the e-paper's reset** [sch]. Routing TX to GPIO43 would take over the log line. | `HardwareSerial.cpp:262-319`, `HardwareSerial.h:150-160` (framework 3.20017) [read] | Input-only has to be explicit: `begin()` gets the RX pin and TX = -1. B1 checks GPIO16 and GPIO43 on the bench. |
| 11 | `MicroNMEALocationProvider` drives `pin_en` inactive in its **constructor**, which runs at static init, before any board code. `stop()` does the same. On this board both would cut the module's power while GPIO43 still drives its input. Its existing `peripher_power` hook is a `RefCountedDigitalPin` with no virtual methods, so it can't carry a board-specific sequence. | `MicroNMEALocationProvider.h:80-130`; `RefCountedDigitalPin.h` [read] | The T-Deck target constructs the provider with `pin_en = -1`, so it never touches `GPS_EN`. The existing hook is reused rather than a new callback added (#2359): `RefCountedDigitalPin`'s `claim()` and `release()` become virtual, which changes nothing for the boards that use it. `begin()` and `stop()` already call them. The T-Deck passes a subclass that runs its sequence (B2). |
| 12 | The Off / On / Power save machine (`GpsPowerMode.h`) ships on the badge and the T1000-E. Power save there cuts and restores power through the provider's `stop()` / `begin()`. It backs off indoors. | `GpsPowerMode.h`, `main.cpp` `gpsPowerLoop()` [read] | Reused unchanged. |
| 13 | Meshtastic's T-Deck Pro variant: 38400, RX 44, TX 43, PPS 1. Between fixes it uses **hard sleep (EN off)** when the interval is long. LilyGo's own firmware sleeps the GPS only through `BOARD_GPS_EN`. Neither has anything else on GPIO43. | Meshtastic `variants/esp32s3/t-deck-pro/variant.h`, `GPS.cpp setPowerState()` @56972cb; LilyGo `ui_deckpro_port.cpp:97` [read] | Same approach. Our extra constraint is the log on GPIO43. |
| 14 | A fresh install's GPS mode is "unset", which resolves to On. `DEFAULT_GPS_ENABLED` is the only first-boot setting. | `GpsPowerMode.h` `gpsModeFromPrefs`; `MyMesh.h:86` [read] | B3 adds a per-board default mode. |
| 15 | Setup → Node's GPS row in `ui-gui` is an on/off toggle. `ui-gui` is shared with the HV4 TFT and R8 GUI builds. | `SetupScreens.cpp` `nGps` [read] | B4: a three-mode picker where Power save is compiled in. |
| 16 | The core's `initBasicGPS()` starts the GPS and stops it again, then the stored setting starts it. On ESP32 that stop detects nothing: auto-baud finds the module later, in `loop()`. With B2 the stop is a real power cut. On tdeck-pro-1 one 215 ms cut lost the module's time for 24 min and its fix for 35 min, against a fix at 13.3 s with no cut (#2364). | `EnvironmentSensorManager.cpp` [read]; P6 capture [measured, one unit] | The T-Deck envs set the core's `PERSISTANT_GPS`, which skips that stop, and config-lint fails an env without it. V_BCKP did not hold on this unit (B7). |

## 2. Scope

**In:**
- GPS on the T-Deck Pro envs: reading by auto-baud, input only.
- The GPS power action with GPIO43 released.
- Off / On / Power save on the shared machine.
- Defaults: On for release and diag (ruled 2026-11-30).
- The three-mode picker.
- CI, docs, bench verification and `OUTCOMES.md`.

**Out:**
- Sending the module any command: configuration, constellation choice, software standby. If one is ever wanted, the log mirror must first stop tripping the RX disable (row 6). Choice 3 names it as a separate follow-up.
- BLE and the radio. They are never turned off to save power (owner, 2026-11-28).
- The screen-off clock drop. It's already on through `ClockPolicy.h`.
- The remaining ~50–60 mA idle floor. That's #2341's next round.
- GPS on any other board.

## 3. Design

1. **Reading.** `ENV_INCLUDE_GPS`, `OFFBAND_GPS_POWER_SAVE` and `GPS_BAUD_RATE=38400` in the T-Deck Pro envs. UART1 takes RX on GPIO44 only, with TX passed as -1 to `begin()` so no default TX pin is routed (row 10). Auto-baud locks at 38400.
2. **Power.** One board call for "GPS power on or off" on this board, reached only through the provider's existing power object, `peripher_power` (row 11). The provider itself is built with `pin_en = -1`.
   - **Off:**
     1. Log the reason and the planned wait.
     2. Wait for the log mirror's FIFO to drain.
     3. Detach U0TXD from GPIO43, and release GPIO44 from UART1.
     4. Hold **both GPIO43 and GPIO44 low as outputs, with pulls off.** A floating or pulled-up pin could feed the unpowered module through its input protection, and its TX through R35 is the GPIO44 path. Low is the one state that can't.
     5. Then `GPS_EN` low.
   - **On:**
     1. `GPS_EN` high.
     2. Settle for **200 ms**, the delay the #2341 probe used cleanly on this board (one run).
     3. GPIO44 back to UART1 RX, then U0TXD back on GPIO43 through the IO mux.
     4. Log how long the log was dark.
   - **Log bytes written during the window are dropped, by design.** The pad is off the UART, not the UART off the pad. The two log lines account for the gap. The log mirror has no lock, so a line from the other core can be lost inside the window. It can't corrupt anything outside it.

   This is the #2341 probe's `probeGpsPower()` made a shipping function. The badge and the T1000-E don't change.
3. **Modes.**
   - **On** keeps the module powered; the log is live.
   - **Power save** duty-cycles the power through the shared machine. Between fixes the module is in hardware backup and the log is dark.
   - **Off** follows choice 1.
4. **Every gap in the log is logged.** A line just before the detach gives the reason and the planned wait. A line just after the reattach gives how long the log was dark. A capture can then account for every gap, per the no-silent-failures rule.
5. **Defaults.** On in every T-Deck Pro env, release and `_diag` (ruled 2026-11-30, after #2364). That's the existing `DEFAULT_GPS_ENABLED=1`, as on the QCC badge: a fresh install with no mode stored resolves to On. No new `DEFAULT_GPS_MODE` is needed, so none is added.

## 4. Epics

Tasks are 4 points or smaller. Each code-bearing Epic ends with a verification task and gets one PR. Gemini 2.5 Pro reviews each task before it closes.

### Epic P: PLAN OF RECORD ([#2344](https://github.com/OffbandMesh/meshcore-firmware/issues/2344))

| Task | Points |
|---|---|
| **P1 · Write this plan** ([#2348](https://github.com/OffbandMesh/meshcore-firmware/issues/2348)): Gemini-reviewed, committed. Rewritten on the research pass. | 2 |
| **P2 · Push, PR, merge** ([#2349](https://github.com/OffbandMesh/meshcore-firmware/issues/2349)): merging is the owner's approval. | 1 |

### Epic A: M10 DIAGNOSIS ([#2345](https://github.com/OffbandMesh/meshcore-firmware/issues/2345))

Bench-only and unmerged. It ran on 2026-11-29 and gave rows 5 and 6 their measurements. Its other questions are answered by the documents (rows 3, 7, 8):
- the standby and backup currents are datasheet values;
- whether config survives a power cut follows from V_BCKP on the coin cell.

Power save's actual current is measured in B7, on the real code, not on a probe.

| Task | Status |
|---|---|
| **A1 · Probe image** ([#2350](https://github.com/OffbandMesh/meshcore-firmware/issues/2350)) | Built, reviewed and run. `UbxFrame.h` stays on the bench branch, since nothing here sends commands. |
| **A2 · Bench run** ([#2351](https://github.com/OffbandMesh/meshcore-firmware/issues/2351)) | Baud measured. Commands ignored, explained by row 6. Current phases not run, because they would have measured software standby, which this design doesn't use. |

### Epic B: GPS MODES ([#2346](https://github.com/OffbandMesh/meshcore-firmware/issues/2346))

| Task | Points |
|---|---|
| **B1 · GPS on, input only:**<br>• The env flags (§3.1).<br>• `initBasicGPS()` takes an input-only path when the board defines no module RX pin: RX pin plus TX = -1 to `begin()`. Shared code, behind a check that leaves every board with a TX pin exactly as it is.<br>• Bench readback: GPIO16 keeps `LCD_RST` (the panel still resets and draws) and GPIO43 keeps U0TXD (the log is unbroken).<br>• Auto-baud locks at 38400 after the boot P6 probe's power cycle (row 16). | 3 |
| **B2 · The T-Deck's GPS power call** (§3.2, §3.4):<br>• The sequence in §3.2, each step logged, with how long the log was dark.<br>• The provider's existing `peripher_power` hook carries it: `RefCountedDigitalPin`'s methods become virtual, and a native test pins the base class's behavior for every board that already uses it.<br>• The T-Deck target passes `pin_en = -1` and its power object. A config-lint check stops the T-Deck target from ever giving the provider `GPS_EN` directly.<br>• The step order is pure and host-tested: release before power-off, power before release, and pins never driven high while the module is unpowered.<br>• `PERSISTANT_GPS` on every T-Deck env, so boot doesn't cut the power (row 16), guarded by the same config-lint check. | 3 |
| **B3 · Per-build defaults** (§3.5):<br>• `-D DEFAULT_GPS_ENABLED=1` on the T-Deck Pro's shared hardware section, the existing flag, so every env starts in On. No new `DEFAULT_GPS_MODE` (ruled 2026-11-30: On replaces Power save as the release default).<br>• Existing units per choice 2.<br>• Host tests:<br>&nbsp;&nbsp;– a fresh install with `gps_enabled = 1` and no mode stored resolves to On;<br>&nbsp;&nbsp;– a stored mode or `gps_enabled = 0` wins;<br>&nbsp;&nbsp;– a board with no default resolves as before. | 2 |
| **B4 · Three-mode picker in `ui-gui`:** Setup → Node's GPS row cycles Off / On / Power save through `nextGpsMode()`, offering Power save only where it's compiled in. Writes go through `gpsStoredModeForPick()`, so Off and then On returns to Power save. The HV4 TFT and R8 GUI builds keep their behavior. | 3 |
| **B4a · Only an explicit user selection changes the setting** ([#2430](https://github.com/OffbandMesh/meshcore-firmware/issues/2430)), owner's rule 2026-12-01, after tdeck-pro-1 went from Power save to Off with nobody choosing it:<br>• The GPS row opens a picker instead of stepping on each press, on every GUI build. **This supersedes B4's "the HV4 TFT and R8 GUI builds keep their behavior":** their on/off toggle becomes an Off / On picker, because a toggle lets one stray press change the setting. A touch the e-paper replayed after the refresh that drew the picker is ignored.<br>• `MyMesh::setGpsMode()` and `setGpsEnabled()` are the only writers after boot, and each names its source in the log. A guard in the main loop logs an ERROR and restores the user's selection if anything else changes the stored pair.<br>• The GUI shows the setting: a Power-save sleep reads "Asleep" or "No sky", never "Off".<br>• config-lint: `check_gps_mode_writers.py` fails any unmarked write to `gps_enabled` or `gps_mode`, with its own negative tests. | 3 |
| **B5 · CI:**<br>• config-lint: the T-Deck Pro envs set GPS, Power save, the baud and the On default.<br>• config-lint: no T-Deck Pro env defines `PIN_GPS_RX`. In MeshCore's naming that's the *module's* RX, i.e. the ESP32's TX pin to it, GPIO43. `PIN_GPS_TX` (the module's TX, the ESP32's RX, GPIO44) is defined.<br>• The native suite: B2's and B3's tests.<br>• Negative cases for each, including an env that drops `DEFAULT_GPS_ENABLED=1`, and an env that defines `PIN_GPS_RX`. | 2 |
| **B6 · Docs:** the T-Deck Pro guide's GPS section: the three modes, the defaults, and that a diag build's side-port log pauses while the GPS sleeps. Plus the `docs/changes/` record. | 1 |
| **B7 · Bench flash and Epic verification:** on the owner's go, flash and hold the capture.<br>• **On:** sentences flow, the log is unbroken, the panel resets and draws.<br>• **Power save, selected on the diag build:** the sleep and wake lines with their log-dark times. Every gap in the capture is accounted for. The rig's line-level readings show no garbage at the transitions.<br>• **Hot start:** time to first sentence after a wake. A fix outdoors if the owner takes the unit out.<br>• **Current:** idle current in Power save, on battery with the screen asleep, measured from the gauge as in #2341, against the 120 mA baseline. Also the current while the GPS sleeps, against #2341's power-off phase (104 mA). Clearly more would mean the module is being back-fed (§3.2). | 3 |
| **B8 · Push, PR, merge.** | 1 |

### Epic C: INTEGRATION TESTING ([#2347](https://github.com/OffbandMesh/meshcore-firmware/issues/2347))

| Task | Points |
|---|---|
| **C1 · Integrated bench run:** the merged build. A fresh install of a diag env shows On. Power save, selected, runs for an owner-chosen time on battery with the capture held. Every log gap is accounted for, and nothing else in the capture changes. | 2 |
| **C2 · `OUTCOMES.md`** beside this plan: plain summary first, then what was delivered, the evidence, and what's left. | 2 |
| **C3 · Push, PR, merge.** | 1 |

### Epic D: POWER SAVE RECOVERY ([#2627](https://github.com/OffbandMesh/meshcore-firmware/issues/2627))

Added 2026-12-25 on the owner's ruling ("Build the fix now"), from B7's result in [#2364](https://github.com/OffbandMesh/meshcore-firmware/issues/2364).

**Why.** On tdeck-pro-1 on 2026-12-01, every Power save wake was a cold start: cutting `GPS_EN` lost the module's backup data. The try that got a fix had the time at 127 s and the fix at 132 s. Two other 180 s tries got nothing, not even the time. After one miss, every retry got the shared 90 s probe window, ended before a cold start could finish, and the wait backed off toward 8 h. Power save could never recover.

**What, and what it doesn't settle.** The retry gets the same 180 s as the first try, so after a miss every retry has the first try's chance, not none. A try still running when the module has sent the time runs on to 300 s. Neither makes a cold start faster or brings the backup data back. Whether the backup cell holds through the cut (row 3; a fix 11.6 s after a full power-off on 2026-12-25 suggests it now does) is measured in C1.

| Task | Points |
|---|---|
| **D1 · The machine** ([#2628](https://github.com/OffbandMesh/meshcore-firmware/issues/2628)):<br>• `OFFBAND_GPS_PROBE_ATTEMPT_MS` sets the retry window, default 90000.<br>• `OFFBAND_GPS_PROGRESS_CAP_MS`, default 0 (off): a try whose window ends while the module is acquiring (it has sent the time, or reports satellites in use) runs on to the cap, decided once at the window's end. The satellite count alone is no signal: it read 0 for the whole of every cold search on 12-01.<br>• Host tests, positive and negative, including the 12-01 timing. | 2 |
| **D2 · The T-Deck Pro opts in** ([#2629](https://github.com/OffbandMesh/meshcore-firmware/issues/2629)): 180000 and 300000 on `[LilyGo_TDeck_Pro_hw]`, required by `check_tdeck_gps_power.py` with negative tests and by `#error` guards in `target.cpp`. Every other board keeps 90 s and no extension. | 1 |
| **D3 · Push, PR, merge** ([#2630](https://github.com/OffbandMesh/meshcore-firmware/issues/2630)), with this amendment, the guide draft's Power save paragraph and the `docs/changes/` record. | 1 |

The bench check is C1's Power save run, which records each wake's time to fix and whether a try was extended.

## 5. Order and dependencies

P → B → D → C. Epic A is done (§4). D lands before C1, so the integrated run tests it.

- **B1 before B2.** B2's power call runs on the input-only port B1 sets up.
- **B3 and B4 are independent of B1 and B2** and can be built in parallel inside the Epic.
- **Files:** B touches:
  - `variants/lilygo_tdeck_pro/*`
  - `src/helpers/sensors/EnvironmentSensorManager.*` (input-only path)
  - `src/helpers/sensors/MicroNMEALocationProvider.h` (the board's power call)
  - `examples/companion_radio/MyMesh.*` (the default)
  - `ui-gui/SetupScreens.cpp` (the picker)

  The sensor manager, the provider and `MyMesh` are shared by many boards, so B's PR runs the full matrix.

## 6. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Epics B and C as written, end to end, holding merges to each Epic's PR. B2 builds Off per the choice 1 ruling. | The plan is the master layout. The research pass and the owner's default rulings settle what the first version left to measurement. |
| **Merges** | 2 | One PR each for Epics B and C. This plan's own merge is the approval, not a grant use. Epic A doesn't merge. |
| **Epic verification** | The owner approves each Epic's PR. | Each ends on a bench result only the owner can see. |
| **Owner steps** | Unplug USB in B7 and C1 for the battery measurement. Take the unit outdoors in B7 if he wants a fix checked. | Power and sky are what's under test. |
| **Flash** | None in the grant. Each device operation gets the owner's go naming the unit. | Owner directive 2026-11-04. |
| **Module writes** | None. Nothing is sent to the module. | Row 6, and §2 Out. |

```grant-terms
{
  "epic_chain": [2346, 2347],
  "chain": true,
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
| B1 | UART1 can't be started input-only. Some pin gets routed to TX: GPIO16 (`LCD_RST`), GPIO43, or any other. | **stop**: report the pad functions read back. Nothing ships that drives a pin it shouldn't. |
| B1 | Auto-baud doesn't lock at 38400 within a minute of boot | **stop**: report the capture. |
| B2 / B7 | A gap in the P6 log without a matching sleep/wake line | **stop**: report it. The design's promise is that every gap is accounted for. |
| B7 | After a wake under 4 h, the first sentence takes much longer than a hot start (tens of seconds) | Report it with the times. That suggests V_BCKP isn't held on this unit (coin cell absent or flat). Then whether Power save is still worth it is the owner's call, on the numbers. |
| B7 | Power save's idle current is not clearly below On's | **stop**: report both numbers. |
| B7 | The current while the GPS sleeps is clearly above #2341's power-off phase | **stop**: report it. The module is likely being back-fed through a pin, and §3.2's pin states are wrong for this board. |
| B7 / C1 flash | The connected unit doesn't match the registered identity | **stop**: `pio-flash` refuses. Never pass `--approve-class-match` without the owner's word. |
| Any flash | A flash stalls right after `Stub running` | One power-on reset (RST), then retry. Not repeated attempts (2026-11-29, `HARDWARE.local.md`). |
| Any boot | SafeBoot's boot count reaches 3 | **stop** all port-opens until the unit has run 60 s. |

`"flash": null` means the grant covers no device operation, so each flash asks the owner.

## 8. Your choices

| # | Question | Options | Recommendation |
|---|---|---|---|
| 1 | What **Off** does. | (a) Cut the power, as the badge does. The module sits in hardware backup (28 µA from the coin cell), and the P6 log is dark while Off holds. (b) Keep it powered and ignore it. The log stays live, but it costs the full ~15 mA. | (a). Off is a choice to stop spending power on the GPS, and (b) spends it anyway. On a diag build, a user who wants the log keeps GPS On, which is the diag default. |
| 2 | **Existing T-Deck Pro units** (B3). Their prefs hold `gps_enabled = 0`, the old default, from when the setting did nothing. | (a) Leave the stored value: they start Off, and the user picks in Setup. (b) A one-time migration to the build's default. | (a). A stored setting isn't overwritten, and the release note says how to turn GPS on. (b) can't tell the old default from a deliberate Off. |
| 3 | **Commanding the module**, for example a GPS-only constellation choice. That saves about 4 mA in acquisition [ds table 16]. | (a) Not in this Feature (§2 Out). (b) A separate follow-up, which first has to stop the log mirror tripping the RX disable (row 6). | (a) now, and (b) as its own Feature if wanted. It needs a log-mirror change across the T-Deck's diag surface, and Power save already gives most of the saving. |
| 4 | The picker in other `ui-gui` builds (B4). | (a) The three-mode picker shows wherever Power save is compiled in. Today that's the T-Deck Pro only, among `ui-gui` boards. (b) T-Deck Pro only, by flag. | (a). It's the rule `nextGpsMode()` already applies. |

**Ruled** (2026-11-28 / 2026-11-29): the three modes; Power save as the release default; On as the diag default, with Power save still selectable; BLE and the radio never turned off for power.

**Ruled 2026-11-30, superseding the release default above:** On is the default for every T-Deck Pro build, release and diag. Power save stays selectable. Why: on tdeck-pro-1 the coin cell didn't hold the module's backup data through a power cut, and one 215 ms cut cost 35 min to a fix indoors (#2364), so every Power save wake would be a cold start. Measured on one unit, indoors.

## 9. Carried-in work

| Item | Goes to |
|---|---|
| The first version of this plan proposed moving the module to 115200 and sleeping it by UBX command, with Epic A to measure it. The research pass replaced that design (rows 6–8). | This rewrite. The record is on #2343 and #2351. |
| `src/helpers/gps/UbxFrame.h` and its tests | Stay on Epic A's bench branch. Choice 3(b) would pick them up. |
| #2341's remaining 50–60 mA idle floor | #2341's next probe round, with BLE and the radio left on. |

## 10. Review

Gemini 2.5 Pro reviewed this rewrite on 2026-11-29 ($0.027).

**Fixed in the plan:**
- **The provider's constructor runs at static init,** so "go through a board call" couldn't reach it. The T-Deck target now builds the provider with `pin_en = -1`, and power goes through the provider's existing power object, made overridable (row 11, §3.2, B2).
- **Pin states while unpowered.** Both GPIO43 *and* GPIO44 are held low with pulls off. A floating or pulled-up pin could feed the unpowered module, and GPIO44's path through R35 was missed (§3.2).
- **The settle time** is stated: 200 ms, the delay the #2341 probe used on this board.
- **B7** adds the current while the GPS sleeps, against #2341's power-off phase, as the check for back-feeding, with a §7 stop. It also checks the rig's line levels at the transitions.
- **B5's pin naming** is spelled out against MeshCore's convention. `PIN_GPS_RX` is the module's RX, the ESP32's TX. Gemini read the first wording as reversed.

**Answered, not taken:**
- **"A mutex or event group to pause the log mirror."** The mirror isn't a task; it's a FIFO writer called from whatever context logs. Detaching the pad leaves the UART running, so bytes written in the window are dropped, not corrupted. The window is bounded and logged on both sides (§3.2).
- **"A logic analyzer on GPIO43."** There isn't one on this bench. The rig reads the line and its levels, and that is the instrument (B7).
- **"Reject the grant."** The grant's concern was B2's vagueness, which is now specific (row 11, B2).
