# Feature PLAN: one battery reading, N.NN V, on every Offband screen

| | |
|---|---|
| **Feature** | [#2673](https://github.com/OffbandMesh/meshcore-firmware/issues/2673) · Citadel `Crosswire-96g` |
| **Serves** | Standalone. No initiative plan covers on-screen formatting across UI families. |
| **Status** | Draft. Approved when this PR merges. |
| **Owner** | @Strycher |
| **Last updated** | 2026-12-26 |

## At a glance

- **What:** every Offband screen draws the battery voltage the same way: volts, two decimals, a space, then `V`. For example `4.02 V`.
- **Why now:** the same reading is drawn four different ways today. The badge says `3931 mV`, the T-Echo Card says `4.02V`, the OLED sensors page says `4.02` with no unit, and the GUI says `4.02 V`. The float-based screens also round x.xx5 differently from the GUI.
- **How:** one Epic adds one shared, host-tested formatter and routes all 11 places through it.
- **Done when:** all 11 places draw `N.NN V` from `offband::formatVolts()`, and its tests, the native suite and the CI matrix pass.

## Decisions

| Decision | Ruling |
|---|---|
| Unit on screen | Volts with two decimals, rounded to the nearest 10 mV. One unit across screens reads as one product, and two decimals is enough for someone holding the device (owner, 2026-12-26). |
| Logs, CLI replies, telemetry, stats JSON | Stay in millivolts, for bench work (owner, 2026-12-26). |
| Scope | All 11 places in §1, including the sensor pages' voltage rows (owner, 2026-12-26: "Build all 11"). |
| Structure | A Feature above Epic #2666 (owner, 2026-12-26). |
| Percent readouts and battery icons | Unchanged. |
| A reading of 0 | Each screen keeps what it shows today: `—` in GUI Settings, `no reading` on the badge SafeBoot line, `0.00 V` elsewhere. Only the number's format changes. |

## 1. Diagnosis

Surveyed on firmware-base `be98231b` and re-checked on `c25ab6f1`, under #2667.

| # | Screen | Where | Today |
|---|---|---|---|
| 1 | GUI Home, battery cell | `src/helpers/gui/GuiViews.cpp:236` `batterySub()` | `4.02 V · 3d 4h up`, integer rounding |
| 2 | GUI Settings › Power: battery now, full charge at, shutdown at, the stepper | `src/helpers/gui/SettingsViews.cpp:197` `voltsText()` | `4.02 V`, integer rounding |
| 3 | GUI repeater status sheet, the remote node's battery | `src/helpers/gui/NodeViews.cpp:233` | `4.02 V`, its own integer math |
| 4 | GUI sensor list, voltage rows | `src/helpers/gui/SensorViews.cpp:134` | `%.2f` + `V`, float rounding |
| 5 | Badge Settings › Battery, current reading | `examples/companion_radio/ui-new/BadgeScreens.cpp:1528` | `reading 3931 mV` |
| 6 | Badge Settings › Battery, the 100% point | `examples/companion_radio/ui-new/BadgeScreens.cpp:1534` | `100% at 4150 mV` |
| 7 | Badge diag self-test, SafeBoot line | `variants/qcc_badge/QccSelfTest.h:19` | `SafeBoot: 4172 mV` |
| 8 | `ui-new` OLED sensors page, `voltage` row | `examples/companion_radio/ui-new/UITask.cpp:544` | `%6.2f`, no unit |
| 9 | `ui-tiny` (T-Echo Card) sensors page, `voltage` row | `examples/companion_radio/ui-tiny/UITask.cpp:316` | `%6.2f`, no unit |
| 10 | `ui-tiny` Home | `examples/companion_radio/ui-tiny/UITask.cpp:155` | `BATT: 4.02V`, float, no space |
| 11 | `ui-tiny` scrolling status bar | `examples/companion_radio/ui-tiny/ScrollingStatusBar.h:75` | `4.02V`, float, no space |

Two more findings:
- **Float rounding.** Rows 4 and 8–11 format `mv / 1000.0f` with `%.2f`. 3935 mV is `3.9349999` as a float, so those rows draw `3.93`, while rows 1–3 draw `3.94`.
- **Width.** Row 10 is drawn with the 6x10 font on the T-Echo Card's 72 px panel (`U8g2Display.h`, `OLED_WIDTH 72`), which fits 12 characters. `BATT: 4.02 V` is 12 characters, so it fits for any reading under 10 V.

**Unchanged:**
- Percent readouts: the GUI status bar, the badge status line and Battery summary, and the `ui-orig` battery-beep alert.
- Battery icons on `ui-new`, `ui-orig` and the badge.
- Repeater, room server and sensor screens: they draw no battery today. #1793 plans one, and it should use this formatter.
- The T-Deck Pro SafeBoot e-paper screen (`src/helpers/SafeBootEinkScreen.h`): switched to volts on its own branch, `epic/2145-2147-tdeck-pro-charger-lvp`.

## 2. Scope

**In:**
- A new `src/helpers/ui/VoltsText.h`.
- Its test suite, `test/test_volts_text`.
- Rows 1–11 routed through it, and `test_qcc_selftest` updated.
- The badge guide's Battery section, and a docs-impact record.

**Out:**
- Percent readouts and icons.
- Every non-screen output: logs, CLI, telemetry, the companion protocol's battery field and stats JSON. Protocol and stock-client interop are untouched.
- `SafeBootEinkScreen.h`, which belongs to the T-Deck Pro charger epic.
- #1793's new repeater battery line.

## 3. Epics

### Epic A: one formatter, every screen routed through it ([#2666](https://github.com/OffbandMesh/meshcore-firmware/issues/2666))

| Task | Pts |
|---|---|
| **A0 · DIAGNOSE** ([#2667](https://github.com/OffbandMesh/meshcore-firmware/issues/2667)): the survey in §1 | 1 |
| **A1 · PLAN** ([#2668](https://github.com/OffbandMesh/meshcore-firmware/issues/2668)): owner review of the survey and the plan | 1 |
| **A2 · BUILD** ([#2669](https://github.com/OffbandMesh/meshcore-firmware/issues/2669)): `VoltsText.h` and `test_volts_text`, written test-first. Rows 1–11 routed through it, with `test_qcc_selftest` updated. The docs. Checked by the native suite, config-lint, the docs gate and one build per UI family. | 3 |
| **A3 · TEST, the Epic verification** ([#2670](https://github.com/OffbandMesh/meshcore-firmware/issues/2670)): the PR's `ci-green` matrix, with the evidence recorded | 1 |
| **A4 · push, PR and merge** ([#2671](https://github.com/OffbandMesh/meshcore-firmware/issues/2671)) | 1 |

**The formatter** lives in `src/helpers/ui/VoltsText.h`. It is header-only, in `namespace offband`, and has no Arduino dependency, so the native tests compile it directly.

| Name | Does |
|---|---|
| `constexpr size_t kVoltsTextLen` | A buffer size that holds the widest reading, `4294967.30 V`, and its terminator. |
| `size_t formatVolts(uint32_t mv, char* out, size_t n)` | Writes `N.NN V`. Rounds half up to the nearest 10 mV in integer math, so there is no overflow at `UINT32_MAX`. Returns the text's length. |
| `size_t formatVoltsF(float volts, char* out, size_t n)` | For LPP sensor rows, which arrive as float volts. Rounds once, straight to hundredths, in single precision. Rounding to millivolts first would round twice and turn 0.0049 V into `0.01 V`, and `double` would pull software emulation into the nRF52, whose FPU is single-precision. A value it can't read as a voltage (NaN, negative, or above `kMaxFloatVolts` = 167,772 V, where a float stops resolving hundredths) draws `-.-- V`. |

The callers:
- **Rows 1–3** replace their own integer math with the call. Their text does not change.
- **Rows 4, 8 and 9** call `formatVoltsF` on the LPP value.
- **Rows 5–7, 10 and 11** call `formatVolts` on the millivolts they already hold.

## 4. Order and dependencies

One Epic, built in this order:
1. The formatter and its tests.
2. The GUI rows, 1–4.
3. The badge rows, 5–7.
4. The OLED rows, 8–11.
5. The docs.

The only shared files are `test_qcc_selftest` and the badge guide. #1793, if it lands later, depends on this formatter. Nothing here depends on it.

## 5. Grants and authorization

| Term | Proposed | Why |
|---|---|---|
| **What merging this plan authorizes** | Epic #2666 as described in §3: one PR | The whole Feature is one Epic |
| **Merges** | 1 | One Epic, one PR |
| **Epic verification** | The owner | A visible change on every screen family; the owner judges it |
| **Owner steps during the run** | None | The tests and builds are host and CI |
| **Stops** | A failing matrix env that needs a layout change beyond §3, or any screen where the new text doesn't fit | Those change what the owner agreed to |
| **Flash** | None | No device flash is needed. A hardware look, if the owner wants one, is a separate per-flash approval |

```grant-terms
{
  "epic_chain": [2666],
  "chain": false,
  "verification": { "mode": "owner" },
  "merge": { "budget": 1, "basis": "one Epic (#2666), one PR; the Feature has no other Epic" },
  "flash": null,
  "reset": null,
  "expires_after_hours": 24
}
```

## 6. Can't-tell branches

| Where | Can't tell what | Does |
|---|---|---|
| `formatVolts`, `formatVoltsF` | `out` is null or `n` is 0 | **stop:** writes nothing and returns 0 |
| `formatVolts`, `formatVoltsF` | The buffer is shorter than the text | **stop:** truncates and keeps the terminator, never overruns. Every caller sizes its buffer at least `kVoltsTextLen`, and a test pins that the widest reading fits |
| `formatVoltsF` | The float is NaN, negative, or above `kMaxFloatVolts` | **stop:** draws `-.-- V`, never a made-up number. It can't be reached from the LPP decoders, because the LPP voltage is unsigned 0.01 V in 16 bits, which tops out at 655.35 V |
| Callers | The board reports 0 mV | Unchanged from today. GUI Settings `—`, the SafeBoot line `no reading`, elsewhere `0.00 V`. This plan adds no new branch here |

## 7. Verification

- **Named command:** `pio test -e native`, plus `test_volts_text`, `test_qcc_selftest`, `test_settings_views`, `test_gui_views`, `test_node_views` and `test_sensor_views` called out. Then the PR's `ci-green`.
- **Acceptance bar:** `test_volts_text` covers:
  - rounding at x.xx5 and x.xx4
  - the carries at 4995 and 9995
  - 0, 4 and 5 mV
  - `UINT32_MAX`
  - a short buffer, a null buffer and a zero-length buffer
  - the float bridge, including NaN and negative values
  
  The existing GUI view tests pass unchanged for rows 1–3, which proves their text did not move.

## 8. Done when

- Rows 1–11 draw `N.NN V` from `offband::formatVolts()`/`formatVoltsF()`, and no on-screen battery voltage is formatted anywhere else.
- The native suite, config-lint, the docs gate and the `ci-green` matrix pass.
- The badge guide shows the volts form.
- The owner merges the PR.

## 9. Your choices

None open. The owner settled the scope (all 11) and the structure (a Feature) on 2026-12-26.

## 10. Carried-in work

| Item | Goes to |
|---|---|
| #1793's planned repeater battery line ("mV and percent") | #1793 uses this formatter. A comment on #1793 records it |
| T-Deck Pro SafeBoot e-paper low-battery screen | `epic/2145-2147-tdeck-pro-charger-lvp` |
