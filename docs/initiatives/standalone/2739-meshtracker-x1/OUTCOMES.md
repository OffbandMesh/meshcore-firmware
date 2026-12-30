# MeshTracker X1 bring-up: outcomes

Feature [#2739](https://github.com/OffbandMesh/meshcore-firmware/issues/2739). Plan of record: [PLAN.md](PLAN.md).

## In short

Offband builds for the Seeed SenseCAP MeshTracker X1 in all four roles: BLE companion, USB companion, repeater and room server. The X1 gets:
- the low-voltage protection the rest of the fleet has;
- a battery reading that SafeBoot and the board agree on;
- GPS power save;
- diagnostic twins of both companions.

It builds in CI, is in the release list and is in the web flasher. Two LR2021 radio driver faults are fixed, affecting every LR2021 board: the X1 and the Meshnology W12.

**On the owner's unit, the bench ran three roles:** the BLE companion, the repeater and the room server. The USB companion was built but not run. Not tested on hardware: the low-battery sleep (the case is sealed), GPS power save (GPS ships off) and the frequency change from Epic B. See What's left.

The bench unit is sealed, so nothing here opened the case, unplugged the battery or measured current. Every check used USB, the button, the firmware's own CLI and log, and the owner's phone.

## What shipped

| Epic | What | PR |
|---|---|---|
| **A** [#2753](https://github.com/OffbandMesh/meshcore-firmware/issues/2753), bring-up | A full two-pass backup of the unit as received, and a QSPI fix to the dump tool so it could take one. SafeBoot on every role: sleep at 3,400 mV, wake at 3,700 mV, wake on the button. The running cutoff at 3,400 mV. SafeBoot reads the battery against the same 3.0 V reference as the board, and a config-lint check keeps any new variant from mixing the two. GPS power save. The `_diag` twins. CI matrix, release list and flasher entries. A draft guide. | [#2784](https://github.com/OffbandMesh/meshcore-firmware/pull/2784), head `a756f21b` |
| **B** [#2754](https://github.com/OffbandMesh/meshcore-firmware/issues/2754), LR2021 fixes | `setParams()` puts the radio in standby before reconfiguring it, logs every refused step in every build, and reads the frequency back. A packet that never completes stops reading as a busy channel after its time is up. | [#2786](https://github.com/OffbandMesh/meshcore-firmware/pull/2786), head `4db024ff` |
| **C** [#2755](https://github.com/OffbandMesh/meshcore-firmware/issues/2755), integration | C1 and C2, the bench runs below, and this record (C3). | this PR |

**What the bench ran:** `test/2755-x1-merged` at `a7a76963`, which is Epic A's head `a756f21b` with Epic B's three code commits cherry-picked on top. Epic B's later head `4db024ff` adds only its documentation-impact record, so no firmware changed after the bench run. Each image's build ID (`OBND_SHA=a7a7696`) was checked before it was flashed.

Every change carries positive and negative tests in CI:
- `test_x1_battery`: the board and SafeBoot agree at every ADC count, and the wrong reference sleeps a charged cell.
- `test_lr2021_config` and `test_lr2021_rx`.
- config-lint's `check_safeboot_vbat_reference.py` with its own test.

Native suite 2994/2994 on Epic B's branch. `ci-green` passes on both PRs.

## The evidence

All on the owner's sealed X1, with a USB capture running on the bench host.

- **The battery reading matches the cell (C1, [#2778](https://github.com/OffbandMesh/meshcore-firmware/issues/2778)).** `[SafeBoot] Vbat=4229 mV stable -- continuing boot` on USB, and the board's running reading agreed (4,2xx mV). Plan finding 4 had predicted that SafeBoot, left at its default reference, would read about 17% low and put a charged cell to sleep at every boot. It didn't, so Epic A's reference fix holds on hardware.
- **Pairing, messaging and the radio (C1).**
  - PIN 123456 accepted (`auth result=ok`), and after a reboot the app reconnected bonded.
  - The owner sent messages over the mesh and got replies.
  - The radio came up at `freq=910.525 bw=62.5 sf=7 cr=5 tx=22` and received steadily with no errors (`rx=103 err=0 err_flags=0x0000`).
- **Epic B's timeout on real traffic (C1).** The log shows `LR2021: cleared a stuck header after 1213ms` and `cleared a preamble with no header after 91ms`, and the radio kept receiving. Before #2776, each of those packets would have left the radio reporting a busy channel indefinitely.
- **The repeater and room server (C2, [#2779](https://github.com/OffbandMesh/meshcore-firmware/issues/2779)).**
  - Each answered its USB CLI: `ver` `1.7.1-1.17.0`, `get radio` `910.525,62.5,7,5`.
  - Each sent an advert, and **the owner saw it in his app**, as a repeater and then as a room server.
  - Each was receiving mesh traffic (`stats-radio`, last RSSI -36 to -37).
- **Role swaps keep the companion's state (C2).** After the repeater and the room server, the companion went back on and the owner's app reconnected with no new pairing (`bonded=1`).

## What we learned on the way

- **Serial DFU keeps the settings, including a stored BLE PIN.**
  - The unit arrived configured by its previous owner. Our firmware loaded that stored PIN, so 123456 failed on every attempt with BLE status `0x84` (passkey mismatch). The log said so plainly, but nothing told the user.
  - The owner ruled a wipe. It used the standard nRF52 erase image (#2692), built from its pinned source, and a reflash.
  - **That cost two flashes the plan hadn't counted,** and the last two C2 flashes ran on one-flash approvals.
  - Lesson: a used unit should be wiped before its first Offband image. A bring-up plan should count that wipe, or say why it isn't needed.
- **The erase image doesn't reach the X1's QSPI chip.** It formats internal flash only. On the X1, contacts and channels live on the external chip, so a previous owner's data there can survive a wipe. The full backup taken in A2 holds both, if it ever has to be restored.
- **The X1's bootloader does have a UF2 drive.** Plan finding 10 recorded serial DFU only, and that's still what the 1200-baud touch gives. When the erase image hands over to the bootloader through `enterUf2Dfu()`, a mass-storage device appears. The draft guide's "no UF2 drive" is right for the normal update path.
- **Boot lines are easy to lose.** The capture reopened the port after the boot summary on most flashes, so several images were checked through their CLI, the owner's app and later log lines instead.

## What's left

- **The frequency change without a reboot (B1) is unit-tested, not hardware-verified.** The owner ruled the bench test skipped. We agreed that a firmware read-back proves nothing on its own; the independent form would use the mesh as the instrument (move to an empty frequency, confirm traffic stops, move back, confirm it resumes).
- **GPS power save wasn't reached on the bench.** GPS ships off (`enabled=0`), and power save applies only while it's on.
- **The low-battery sleep itself wasn't run down.** The case is sealed. The thresholds and the button wake are tested in CI only.
- **The X1 doesn't record why it reset.** A reboot from the app logged `reset=Not available ... retained memory held none`. Against the no-silent-failures rule, that's a follow-up to file.
- **~~The X1 has no status LED, so it has no running heartbeat.~~ Corrected 2026-12-30: that was a wrong reading.** The X1 has an RGB status LED whose green channel is the heartbeat pin. On the companion, the color status code put that pin on PWM and the heartbeat's blink never reached it ([#2819](https://github.com/OffbandMesh/meshcore-firmware/issues/2819)). Fixed under [plan #2873](../2873-x1-status-led/PLAN.md), where the bench results are recorded.
- **The fleet SafeBoot reference bug, [#2783](https://github.com/OffbandMesh/meshcore-firmware/issues/2783).** 22 nRF52 variants read the battery in SafeBoot at a reference their math doesn't assume. It's filed on its own; the new lint check lists those variants so no new board joins them.
