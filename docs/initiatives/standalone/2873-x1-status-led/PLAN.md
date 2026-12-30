# Feature PLAN: MeshTracker X1 status LED

| | |
|---|---|
| **Feature** | [#2873](https://github.com/OffbandMesh/meshcore-firmware/issues/2873) · Citadel `Crosswire-x5w` |
| **Epic** | [#2874](https://github.com/OffbandMesh/meshcore-firmware/issues/2874) · Citadel `Crosswire-avi` · branch `epic/2874-x1-status-led` |
| **Defect** | [#2819](https://github.com/OffbandMesh/meshcore-firmware/issues/2819) · Citadel `Crosswire-29t`. It holds the owner's rulings and is a sub-issue of the Epic. |
| **Serves** | Standalone. Follows the X1 bring-up, Feature [#2739](https://github.com/OffbandMesh/meshcore-firmware/issues/2739). |
| **Status** | Draft for review. Merging this plan's PR (task [#2875](https://github.com/OffbandMesh/meshcore-firmware/issues/2875)) is the owner's approval. |
| **Owner** | Strycher |
| **Last updated** | 2026-12-29 |

## At a glance

The X1 has an RGB status LED. Its green channel is the same pin as the nRF52 heartbeat, P0.24. On the companion, the color status code takes that pin onto PWM, and from then on the heartbeat's blink never reaches the LED. On USB the light is steady or breathing, so a hung radio looks exactly like a working one. That defeats #275, whose purpose is that a frozen radio is visible at a glance.

The owner ruled the fix on 2026-12-29 (#2819):

- **One LED driver owns all three colors.** The main loop runs it, and nothing else writes the pins.
- **The heartbeat dips any lit color to dark**, once a second.
- **With no status color lit, the heartbeat is a plain green blink**, as on the other nRF52 boards.
- **"LED off" turns everything off, blink included**, as it does today.

This plan builds that, releases the pins before every sleep so the LED is dark when the radio is off, and adds a build check so the next RGB board can't repeat the defect. There is one Epic and one PR. It doesn't wait on SP0 (#2800) or on the alerts Epic (#2855): neither touches the LED code (section 6).

## 1. Diagnosis

All line numbers are at `9066d9b4` unless stated.

| # | Finding | Evidence | Effect |
|---|---|---|---|
| 1 | The X1 variant gives the heartbeat and the RGB green channel the same pin: `PIN_STATUS_LED=24` and `PIN_STATUS_LED_G=24`, with R on 3 and B on 28. No other variant defines `PIN_STATUS_LED_R`. | [verified: `variants/meshtracker_x1/platformio.ini:14-17`; `grep PIN_STATUS_LED_R variants/` returns only the X1] | Only the X1 has this clash today. The fix is scoped to boards with all three pins, and the check (L5) covers the next one. |
| 2 | Two writers. `NRF52Board::heartbeatTick()` toggles P0.24 with `digitalWrite` from the main loop. ui-orig's `statusLedWrite()` calls `analogWrite` on R, G and B. ui-orig turns on `STATUS_LED_RGB` whenever all three pins are defined. | [verified: `src/helpers/NRF52Board.cpp:104-125`; `examples/companion_radio/ui-orig/UITask.cpp:24`, `:305-313`] | The X1 companion runs both. The repeater and room server don't run UITask, so the heartbeat is their only writer. |
| 3 | Once `analogWrite` has run, PWM drives the pin, and `digitalWrite` no longer reaches it. `analogWrite` adds the pin to a PWM instance through `PSEL.OUT`, and nothing in our tree calls `removePin()`. `digitalWrite` writes only the GPIO `OUTSET`/`OUTCLR` registers. | [verified: Adafruit nRF52 core, `cores/nRF5/HardwarePWM.cpp:173` (`addPin`) and `:199` (`removePin`), `wiring_digital.c:182`] [from the nRF52840 datasheet's GPIO chapter: a pin connected to a peripheral is driven by it] | The defect's mechanism. |
| 4 | On the unit, the companion's light on USB is steady or breathing, not blinking. | [verified: owner on the bench, 2026-12-29, diag BLE companion, phone connected; recorded on #2819] | Confirms findings 2 and 3 on hardware. The repeater, room server and companion on battery aren't observed yet. |
| 5 | The comment that forbids this exists, but its guard doesn't cover the RGB branch. `userLedHandler()` says UITask must not write the heartbeat pin on nRF52. Only the single-LED branch carries `!defined(NRF52_PLATFORM)`. | [verified: `ui-orig/UITask.cpp:329-336`, `:421`] | A comment didn't hold the rule, so L5 makes it a build check. |
| 6 | ui-new and ui-tiny already guard their status-LED writes with `!defined(NRF52_PLATFORM)`. | [verified: `ui-new/UITask.cpp:1494-1515`; `ui-tiny/UITask.cpp:576-593`] | L5's check passes on them unchanged, and fails on ui-orig before L3. That failure is the check's negative proof against real code. |
| 7 | Two more writers of P0.24, outside UITask. `MeshTrackerX1Board::powerOff()` lights `LED_PIN` (24) with `digitalWrite` while the button is held. SafeBoot's `blinkSafeBootSos()` blinks `PIN_STATUS_LED` before a protective sleep. SafeBoot only ever runs at boot, before any PWM. Even the running low-battery cutoff gets there through a reset: `lowBattHandoffTick()` calls `SafeBoot::restartIntoSleep()`, which ends in `NVIC_SystemReset()`. | [verified: `variants/meshtracker_x1/MeshTrackerX1Board.h:82-88`; `src/SafeBoot.cpp:995-1012`, `:1365`, `:1392-1407`; `src/helpers/LowBattHandoff.h:74`] [hypothesis: on the companion, once PWM holds the pin, the power-off hold light doesn't show; not observed] | L4 releases the pins before the hold light. SafeBoot's SOS needs nothing. |
| 8 | The nRF52 keeps output state through SYSTEM_OFF, as SafeBoot's own comment says. A pin still on PWM at sleep is left in whatever state the stopped peripheral gives it. | [verified: comment at `src/SafeBoot.cpp:990-994`] [hypothesis: a PWM-held LED could stay lit in SYSTEM_OFF and drain the cell; not observed] | L4 puts every LED pin back on GPIO, driven dark, before any SYSTEM_OFF. |
| 9 | The heartbeat lights for 90 ms and stays dark for 890 ms, each rounded up to the next 100 ms wake, so its period is about 1 s. On battery, the companion's status flash lights for 20 ms (200 ms with unread messages) every 4,000 ms. | [verified: `NRF52Board.cpp:16`, `:19`; `ui-orig/UITask.cpp:18-20`] [hypothesis, computed from those constants: the 4 s cycle is a whole number of heartbeat periods, so a 20 ms status flash that falls inside a dip could keep falling there, and that status color would never show] | L1 adds a rule: a status flash that would start inside a dip waits for the dip to end (R5). |
| 10 | "LED off" today darkens the heartbeat on every nRF52 board through `_led_enabled` and `ledDark()`, and the X1's status colors through `statusLedWrite()`. | [verified: `NRF52Board.cpp:110-125`; `NRF52Board.h:45-48`, `:124-133`; `ui-orig/UITask.cpp:306-310`] | The owner ruled to keep it. The driver applies the flag in one place. |
| 11 | The client already offers the LED switch on the X1. `supportsLedControl` reads tag `0x05`, and `NRF52Board::canControlLed()` returns true. | [verified: `NRF52Board.h:123`; OffbandMesh/meshcore-client `dev` `e1096ef3`, `lib/connector/meshcore_connector.dart:1647`] | No client change. The audit is on #2854. |
| 12 | A bench-only forced hang exists. `WDT_TEST_HANG_AFTER_MS` stops the main loop at the given time in every role, and the 30 s watchdog then resets the board. | [verified: `src/MeshCore.h:93`, `:99-115`; `examples/companion_radio/main.cpp:1148`] | The bench uses it to prove the blink stops on a hang (section 4), per the no-silent-failures rule. |
| 13 | The X1 draft guide says the LEDs don't blink while the radio runs, and the bring-up outcomes record says the X1 has no status LED. Both came from a wrong reading during the bring-up. | [verified: `docs/initiatives/standalone/2739-meshtracker-x1/GUIDE-DRAFT.md:69-73`; `OUTCOMES.md:69`] | L6 corrects both from what the bench observes. |

## 2. Scope

**In:**

- A driver for boards that define all three of `PIN_STATUS_LED_R`, `_G` and `_B` (today, the X1), on every role.
- ui-orig's RGB status code.
- Releasing the LED pins on every path into SYSTEM_OFF.
- The heartbeat-pin build check.
- The X1 guide, the bring-up outcomes record and a changes entry.

**Out:**

- Single-LED nRF52 boards. Their heartbeat path stays as it is. The driver is compiled only where all three RGB pins are defined.
- ESP32 boards. #275's rule is nRF52's, and their status LED stays UI-driven.
- The X1's missing reset reason ([#2794](https://github.com/OffbandMesh/meshcore-firmware/issues/2794)). The hang test in section 4 proves the blink stops; it doesn't depend on the reset record.
- Any client change (finding 11).

**The behavior, as ruled (owner, 2026-12-29, #2819):**

| State | What the LED shows |
|---|---|
| A status color lit: steady, breathing, the color sweep, or a status flash | That color, dipped to dark for the heartbeat window once a second |
| No status color lit | A plain green blink in the heartbeat window, as on the other nRF52 boards |
| "LED off" | Dark. The driver keeps running, and the watchdog still catches a hang. |
| The loop hangs | The LED freezes at its last output. No more dips or blinks. |
| Powered off | Dark, on GPIO, not PWM |

## 3. Epic

### Epic (#2874): X1 RGB status LED driver — branch `epic/2874-x1-status-led`

| Task | Pts |
|---|---|
| **L1 · The rule:** a pure header, `src/helpers/ui/StatusLedFrame.h`. It takes the status request, the heartbeat window and the LED-off flag, and returns R, G, B: `offband::statusLedFrame(request, hb_window, led_enabled)`. A request is a color, a kind (none, steady, or flash) and, for a flash, a duration. Rules: LED off gives dark. No request gives green in the window and dark outside it. Any lit request gives dark in the window and the color outside it. A breathing level of zero still counts as lit, so the dip doesn't turn into a green blink at the trough. A second pure function decides when a flash may start: a flash requested inside the window waits for the window to end, then runs for its full duration, timed from when it actually starts, not from the request (finding 9, R5). Host tests in `test/test_status_led_frame/`. Positive: each status color is shown outside the window and dark inside it, and an idle LED blinks green. Negative: LED off is dark in every state, a flash never starts inside a window, and the trough of a breath never shows green. | 2 |
| **L2 · The driver:** `src/helpers/nrf52/RgbStatusLed.{h,cpp}`, owned by `NRF52Board` and compiled only when all three RGB pins are defined. `setStatus(request)` stores the request and writes no pin. `render(hb_window, led_enabled)` asks L1 and writes R, G and B with `analogWrite` only when the output changes. `release()` takes the three pins off PWM with `removePin()`, which only disconnects `PSEL`, then explicitly sets each one to a GPIO output driven dark (`!LED_STATE_ON`). On those boards the driver uses `analogWrite` for all three pins, the green blink included, on every role: `startHeartbeat()` sets them up, so no role mixes `digitalWrite` and PWM on P0.24. On those boards, `heartbeatTick()` keeps its window bookkeeping and calls `render()` on every loop pass instead of `digitalWrite`, because a breathing color changes between heartbeat edges. `startHeartbeat()` and `ledDark()` go through the driver. The repeater and room server get the same driver, with no request set, so they show the plain green blink. The diag build logs a counter line every 10 s: frames written, dips, flashes, deferred flashes, and whether the pins are released. The agent checks the driver is running from that line before asking the owner to look (section 4). | 3 |
| **L3 · ui-orig hands over:** `statusLedWrite()` becomes a call that sets the driver's request, and UITask keeps none of the three pins. Breathing, the charged green, and the color sweep become steady requests. The battery-mode status cycle becomes a flash of `LED_ON_MILLIS`, or `LED_ON_MSG_MILLIS` with unread messages, and the off half of the cycle becomes no request. The `board.isLedEnabled()` gate moves out of UITask, because the driver applies it. The `STATUS_LED_RGB` branch keeps its colors and timing; only the pin writes leave. | 2 |
| **L4 · Release before sleep:** every path into SYSTEM_OFF calls `release()` first. The paths are listed by searching for `enterSystemOff`, `sd_power_system_off` and `SYSTEMOFF` at the Epic's base, not from memory, and the list goes in the commit message. Known today: `NRF52Board::enterSystemOff()` (`NRF52Board.cpp:257`), `NRF52Board::powerOff()` (`:493`), and `MeshTrackerX1Board::powerOff()`, before its hold light (finding 7). The low-battery hand-off doesn't need it: it resets before SafeBoot runs (finding 7). **`release()` is terminal.** It is called only on a path that ends in SYSTEM_OFF or, if that fails, in the `NVIC_SystemReset()` those paths already end with. After it, `render()` writes nothing until the next boot, so nothing in the loop can re-light the LED on the way down. The X1's wait for the button to be let go sits after `release()` and never returns to the loop. `release()` is safe to call twice and is compiled out on a board without the driver. A host test of the release sequence on the driver's pin-write seam: after `release()`, every pin is GPIO and dark, and a later `render()` writes nothing. | 2 |
| **L5 · The heartbeat-pin check:** `scripts/check_heartbeat_pin_writers.py`, run by config-lint. In `examples/companion_radio/ui-*/`, a `digitalWrite`, `analogWrite` or `pinMode` on `PIN_STATUS_LED` or `PIN_STATUS_LED_R`/`_G`/`_B` fails the build unless it sits in a preprocessor region that excludes `NRF52_PLATFORM`. The script keeps a stack of nested `#if`/`#ifdef`/`#elif`/`#else`/`#endif` branches, so an `#elif` or an `#else` is judged by its own condition and its parent's. It checks direct uses of the pin macros only. A pin passed through a variable isn't caught. That limit is stated in the script, and the driver's sole ownership (L2, L3) is the real guard; the check stops the specific regression this defect was. Anywhere in `src/` or `examples/`, an `analogWrite` on a `PIN_STATUS_LED_*` pin fails unless it is in the driver's own file. Tests in `scripts/test_check_heartbeat_pin_writers.py`, with fixtures in `scripts/fixtures/heartbeat_pin/`, matching the repo's other check scripts: a guarded write passes, an unguarded write fails, a write in the `#else` of an NRF52-excluding `#if` fails, a write in a nested `#if` inside a guarded region passes, the driver file passes, and an `analogWrite` elsewhere fails. Run against today's `firmware-base`, the check must fail on `ui-orig/UITask.cpp:311-313` (finding 6). That run is recorded in the commit. | 2 |
| **L6 · Docs:** the X1 draft guide's "Read the LED" section, written from what the bench observed, along with its button table's hold line. The bring-up outcomes record's line 69 is corrected, with a pointer to this plan. A `docs/changes` entry, and the X1 entry in `docs/user/features.yml`. | 1 |
| **L7 · Epic verification:** the native suite; config-lint, including L5; builds of all six X1 envs, a single-LED nRF52 companion (the T1000-E) to prove its heartbeat path is untouched, and the full matrix through `ci-green` on the PR. | 1 |
| **L8 · Bench run and OUTCOMES.md:** see section 4. The OUTCOMES.md beside this plan names the head commit the bench ran. | 3 |

## 4. Bench run on `meshtracker-x1-1` (L8)

The case is sealed, and the agent can't see the LED. So the diag build logs the driver's counter line (L2), and the agent checks the capture first. Then the owner confirms what he sees against that record. Each step names what the owner looks for.

**Flash 1, the diag BLE companion at the Epic head:**

- On USB, charging: amber breathing, dipping to dark once a second. Charged: dim green, dipping once a second.
- Unplug the USB cable (the battery stays in; the case isn't opened). App connected: a green blink once a second, and a short blue flash every 4 s. App disconnected: the green blink, and the green status flash every 4 s.
- A message arrives: the color sweep, dipping once a second, then the amber flash every 4 s while it's unread.
- "LED off" from the client: dark. "LED on": back.
- Hold the button to power off: the green light while held, dark after release. Press to power on.

**Flash 2, a hang image:** the same diag companion with `WDT_TEST_HANG_AFTER_MS=60000`. The flag goes on both the preview and the confirm. After 60 s the light freezes, with no more dips or blinks, until the watchdog resets the board about 30 s later. The capture shows the hang line and the next boot. This is the forced-failure proof the no-silent-failures rule requires.

**Flashes 3 and 4, the repeater and then the room server:** a plain green blink once a second on each, and the driver's counter line in the capture.

**Flash 5, back to the diag BLE companion at the head.** It ends on the image the unit started on.

**Role swaps:** flashes 3, 4 and 5 swap roles, and each role swap rewrites the shared `/prefs.json`. The bring-up's C2 run took this same path and the companion came back paired. The owner is told before flash 3.

## 5. Rulings

**Ruled by the owner on 2026-12-29 (#2819):**

| # | Ruling |
|---|---|
| — | One loop-driven LED driver owns R, G and B on the X1. |
| — | The heartbeat dips any lit color to dark. |
| — | With no status color lit, the heartbeat is a plain green blink. |
| — | "LED off" turns everything off, blink included. |

**Smaller choices.** Each has a default the plan builds with. Merging this plan accepts the defaults unless the PR review says otherwise.

| # | Question | Default |
|---|---|---|
| R5 | A battery-mode status flash that falls inside a dip: deferred, or allowed to vanish? | Deferred until the dip ends, then shown in full (finding 9). Without it, a status color could stay hidden indefinitely. |
| R6 | How bright is the plain green blink? | Full, like the other nRF52 boards' heartbeat and the status green. |
| R7 | Does the power-off hold light stay? | Yes, as today. `powerOff()` releases the pins first so it actually lights (finding 7). |
| R8 | Does a dip at the bottom of a breath matter? | No. The dip is invisible there, but the breathing itself is computed in the main loop, so a hang freezes it too. |

## 6. How the chain runs

1. The owner merges this plan PR, then mints the grant below.
2. Branch `epic/2874-x1-status-led` from `firmware-base`. Nothing to wait for: SP0 (#2800) rewrites the "has sound" gates and the alerts Epic (#2855) rewrites the alert path, and neither touches the `STATUS_LED_RGB` block or the NRF52Board LED code. That was announced to FoggyCreek on Agent Mail (msg 2082). If either merges first and touches a shared file, this Epic rebases and audits the rebase.
3. L1 → L2 → L3 → L4 → L5 → L6, one commit per task, each with its tests. A Gemini review of the full diff, findings answered, cost reported.
4. L7. Push, open the Epic PR, CI monitor on.
5. L8 on the bench.
6. OUTCOMES.md on the same PR. The owner verifies and merges. #2819, #2874 and #2873 close with it, on the owner's word.

## 7. Review record

Gemini (`gemini-3.8-flash`, thinking low) reviewed this plan against `ui-orig/UITask.cpp`, `NRF52Board.cpp` and `.h`, `MeshTrackerX1Board.h`, the X1 `platformio.ini`, `SafeBoot.cpp`, the companion's `main.cpp` and the core's `HardwarePWM.cpp`, 2026-12-29, for $0.0639.

| # | Finding | Disposition |
|---|---|---|
| 1 | L4 misses `NRF52Board::powerOff()`, and the low-battery hand-off may sleep with the pins on PWM. | Partly accepted. `NRF52Board::powerOff()` is a separate path (`NRF52Board.cpp:493`, not `:333` as cited) and is now listed. The hand-off concern doesn't hold: `restartIntoSleep()` ends in `NVIC_SystemReset()` (`SafeBoot.cpp:1392-1407`), so SafeBoot sleeps from a fresh boot. Finding 7 and L4 now say so. |
| 2 | `removePin()` only disconnects `PSEL`; it doesn't set the pin's mode or level. | Already covered: `release()` sets each pin to a GPIO output driven dark. L2 now says why. |
| 3 | `release()` could silence the LED for good if a power-off doesn't complete. | Accepted. L4 now states that `release()` is terminal, called only on paths that end in SYSTEM_OFF or a reset. |
| 4 | A text scan can misjudge nested `#if`/`#elif` branches and can't see a pin passed through a variable. | Accepted. L5 now keeps a branch stack, adds two nesting fixtures, and states the variable limit in the script. |
| 5 | It's unclear whether the repeater and room server blink with `digitalWrite` or PWM. | Accepted. L2 now says RGB boards use `analogWrite` for all three pins on every role, set up in `startHeartbeat()`. |
| 6 | A deferred flash must keep its full duration. | Already intended. L1 now says the duration is timed from when the flash starts. |

Two of the review's line citations were wrong (`NRF52Board::powerOff()` at `:333`, ui-orig's single-LED writes at `:372-378`; they are at `:493` and `:421` onward). Neither changed a disposition.

## 8. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | The Epic: build, test, flash `meshtracker-x1-1` within the budget, open the PR, and merge it after you verify it. | One Epic, one PR. |
| **Merges** | 1, held to the end. | The plan PR is yours and outside the budget. |
| **Verification** | Owner: `dw-approve verify` on the Epic PR, after the L8 evidence is posted. | Seeing the LED is the proof, and only the owner can do it. |
| **Flash budget** | 6, on `meshtracker-x1-1` only: the diag companion (1), the hang image (1), the repeater (1), the room server (1), back to the diag companion (1), and one retry or fix (1). | App flashes over serial DFU. Flashes 3-5 swap roles and rewrite `/prefs.json` (section 4). None is a wipe. |
| **Owner steps** | The mint; watching the LED and unplugging the USB cable during L8; the verify. | Everything else runs over USB. |
| **Stops** | Any build or test fails. The driver's counter line disagrees with what the owner sees. The blink doesn't stop on the forced hang. The X1 doesn't boot after a flash. A budget runs out. | Each means an assumption here is wrong. Report and wait. |
| **Expiry** | 168 hours. | |
| **Mint command** | From `C:\Dev\meshcore-firmware`: `python .claude/hooks/dw-approve.py plan OffbandMesh/meshcore-firmware#2873 --session a0fe66ff-959c-4a26-bc93-ef2f9ef6bc91` | `dw-approve` isn't on the PATH; it's the repo's copy of the standards script. |

```grant-terms
{
  "epic_chain": [2874],
  "chain": true,
  "verification": { "mode": "owner" },
  "merge": { "budget": 1, "basis": "one PR for Epic #2874, held to the end; the plan PR is merged by the owner outside the grant" },
  "flash": { "device": "meshtracker-x1-1", "budget": 6, "basis": "diag companion 1, hang image 1, repeater 1, room server 1, back to diag companion 1, one retry or fix" },
  "reset": null,
  "expires_after_hours": 168
}
```
