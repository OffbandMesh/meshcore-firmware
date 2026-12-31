# T-Deck Pro battery: outcomes

Feature [#2140](https://github.com/OffbandMesh/meshcore-firmware/issues/2140). Plan of record: [PLAN.md](PLAN.md).

## In short

The T-Deck Pro now knows its battery. It reads the cell from its fuel gauge, shows a real level on the status bar and the Power page, and reports when it is on USB. It writes a charge profile sized for the cell and keeps it written. When the cell runs low, it stops the radio, leaves a low-battery screen on the e-paper that says why it is off and how to recover, and sleeps until the cell is charged. On USB the charger brings the cell back and the board starts by itself, with no RST.

Before this Feature the image read the battery as 0 mV, had no cutoff and no boot gate. On 2026-11-12 the bench unit lost USB power to a bad cable, ran its cell flat with no warning, and restarted over and over as it died (plan rows 1, 6 to 8).

All of it ran on the bench unit, `tdeck-pro-1`, with the capture rig logging, and the owner saw each screen on the device. The thresholds were tested with high-threshold test images, as the owner ruled. A full run-down of the cell at the shipping thresholds was not done.

## What shipped

| Epic | What | Landed |
|---|---|---|
| **A** [#2144](https://github.com/OffbandMesh/meshcore-firmware/issues/2144), battery reading | The gauge is read by our own BQ27220 driver. The owner had ruled for LilyGo's library on 2026-12-12, and this record said the library shipped until an audit corrected it on 2026-12-30; which one stays is the owner's decision ([#2930](https://github.com/OffbandMesh/meshcore-firmware/issues/2930)). `TDeckProBoard` returns the gauge's voltage and state of charge, and the charger's power-good bit as external power. A battery-capacity setting (`bcap`, default the stock 1,400 mAh cell) is written to the gauge only when it differs. | PR [#2554](https://github.com/OffbandMesh/meshcore-firmware/pull/2554), `c71fe48e`, 2026-12-19 |
| **B** [#2145](https://github.com/OffbandMesh/meshcore-firmware/issues/2145), charger | At boot the firmware writes LilyGo's profile for the 1,400 mAh cell: 1,000 mA input limit, 3,300 mV minimum system voltage, 512 mA fast charge, 128 mA pre-charge and termination, 4,208 mV charge target, watchdog off. It reads the profile back, and the 5 s charger read restores any register the chip has dropped. | PR [#2690](https://github.com/OffbandMesh/meshcore-firmware/pull/2690), `09153a52`, 2026-12-26 |
| **C** [#2146](https://github.com/OffbandMesh/meshcore-firmware/issues/2146), low-voltage protection | The running cutoff at 3,400 mV, and SafeBoot's boot gate reading the gauge before the board starts: sleep below 3,400 mV, wake at 3,700 mV. Config-lint holds the two to one policy. Three fixes found on the bench: C7 [#2647](https://github.com/OffbandMesh/meshcore-firmware/issues/2647) (the ESP32 sleep no longer wakes at once on its button), C8 [#2648](https://github.com/OffbandMesh/meshcore-firmware/issues/2648) (the low-battery screen, and the cutoff hands off to SafeBoot's timed sleep), C9 [#2649](https://github.com/OffbandMesh/meshcore-firmware/issues/2649) (the power enables are held off through the sleep). | PR [#2690](https://github.com/OffbandMesh/meshcore-firmware/pull/2690), `09153a52`, 2026-12-26 |
| **D** [#2147](https://github.com/OffbandMesh/meshcore-firmware/issues/2147), integration | D1 [#2568](https://github.com/OffbandMesh/meshcore-firmware/issues/2568), the integrated bench run; this record (D2 [#2569](https://github.com/OffbandMesh/meshcore-firmware/issues/2569)). | D1's plan corrections in PR #2690; this record in its own PR |

Every change carries positive and negative tests in CI: the native suite (`test_bq27220`, `test_battery_chips`, `test_battery_gauge`, `test_tdeck_pro_lvp` and others) and config-lint's `scripts/test_tdeck_pro_env.py`, which fails a T-Deck Pro image that drops the gauge reader, the charge profile, the cutoff, the boot gate or their shared thresholds.

## The evidence

All on `tdeck-pro-1` with the rig's capture, unless stated.

- **Reading (A6, 2026-12-13, [#2316](https://github.com/OffbandMesh/meshcore-firmware/issues/2316)).** At its first boot the gauge took the setting's 1,400 mAh, replacing the 3,000 mAh it had held in A1. The owner read 96% on the status bar and 1,400 mAh on the Power page, both matching the gauge's log line. Pulling the cable dropped power-good to 0 and the board kept running on about 111 mA. Replugging started a fast charge at +744 mA. Neither change reset the board.
- **What the charger was doing before (A1, [#2144](https://github.com/OffbandMesh/meshcore-firmware/issues/2144)).** The chip was not running LilyGo's profile. It was set for a 2,048 mA fast charge on the 1,400 mAh cell with its 40 s watchdog on, and the gauge measured +2,243 mA at 45.5 °C. That reading is why Epic B writes a profile.
- **The cell's real capacity (2026-11-28, [#2146](https://github.com/OffbandMesh/meshcore-firmware/issues/2146)).** An idle run from full to brownout delivered about 1,334 mAh at 124 to 139 mA. At that load 3.4 V leaves about 50 minutes and 3.3 V about 20.
- **The early bus start doesn't disturb touch or the keyboard.** C2b's separate check folded into D1 (plan §3). Every touch and keyboard status line in the bench capture from 2026-11-27 to 2026-12-28 reported `bus_err=0`: 899 for touch and 901 for the keyboard, including every run of the early-bus build.
- **The profile holds.** Across about 8,669 power-good charger readings in the rig captures, the charger read done, fast charge or pre-charge every time, except during one fault on 2026-12-27 (below).
- **Cutoff to sleep to recovery (D1, [#2568](https://github.com/OffbandMesh/meshcore-firmware/issues/2568) and [#2648](https://github.com/OffbandMesh/meshcore-firmware/issues/2648)).** With test images at a 4,000 / 4,050 mV line, the cutoff drew the low-battery screen on the glass in 1.28 s and handed off to SafeBoot. The hold ran 13 timer wakes in a row over 1 h 52 min with the board powered throughout and no instant button wake, and stayed held through a rest bounce to 4,007 mV. Plugging in USB didn't wake it early; at its next timer wake the gauge read 4,052 mV, over the wake line, and it booted with no RST. The owner saw the low-battery screen and saw it recover on USB.

## What we learned on the way

- **The charger charges a board that SafeBoot holds asleep.** The plan didn't count on this. A held board on USB comes back by itself once the cell reaches the wake line.
- **A second T-Deck Pro on 2026-12-27 wouldn't charge, and the firmware couldn't say why.** This was a tester's unit in use, not the bench unit and not part of this plan's bench runs. The cause was a loose ground in a battery connector, found by hand. On USB the charger read power-good with charging enabled, but it sat idle, and nothing told the user. A plugged-in board with a cell under 3.7 V also stayed dark until the cell charged. Both are Epic E [#2729](https://github.com/OffbandMesh/meshcore-firmware/issues/2729) below.
- **"No reading" stays an unknown, never a low.** A gauge that doesn't answer reads 0 mV, and both the cutoff and the boot gate treat that as no reading and carry on. That same second unit showed it on 2026-12-28: its gauge was silent, SafeBoot logged `Vbat read 0 mV ... taken as no reading`, and the radio came up normally.

## What's left

- **Epic E [#2729](https://github.com/OffbandMesh/meshcore-firmware/issues/2729), PR [#2735](https://github.com/OffbandMesh/meshcore-firmware/pull/2735), green and awaiting merge.** On USB, SafeBoot boots a low cell instead of holding it asleep, and the board logs and shows "Not charging" when the charger has power but won't charge. Its bench check is [#2732](https://github.com/OffbandMesh/meshcore-firmware/issues/2732).
- **A run-down at the shipping thresholds.** By D1 the bench unit carried a 5,200 mAh cell, with the gauge's capacity setting changed to match, and the owner ruled the high-threshold test (§9 choice 6) because running that cell down takes weeks. So the 3,400 / 3,700 mV set has not tripped on hardware. Host tests drive the cutoff and boot-gate rules at those values, and config-lint checks the envs set them.
- **A charging indicator.** The GUI still shows no "charging" state on any board (plan §2, out of scope). Epic E adds only the "Not charging" warning.
- **Release builds.** Both T-Deck Pro envs are still `_diag` envs (plan §2).
- **The power path on battery.** The plan's §11 answer, that on battery alone the system rail follows the cell and the charger's 3,300 mV minimum doesn't hold it up, was never checked against the BQ25896 datasheet. It matters to where the cutoff sits. Nothing on the bench contradicted it.
