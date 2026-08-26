# Measured TX power — Offband board results

**Conducted output power at the antenna port, measured on a tinySA.**

Method: [`rf-bench-measurement.md`](./rf-bench-measurement.md). Every figure here was produced by that procedure — if you are adding a result, follow it, because numbers from a different method are not comparable to these.

**Last updated:** 2026-08-26

---

## Read this before using any number below

**These are single-bench figures.** One chain, one instrument, one operator. They have not been independently reproduced by anyone else. Treat them as one lab's measurements, not as specifications.

| Term | Value | Note |
|---|---|---|
| Chain loss | **40.2 dB** | 39.73 measured + 0.5 **estimated** pigtail |
| Chain error bar | **±0.6 dB** | 0.5 (pad) + ~0.3 (pigtail estimate) |
| Instrument resolution | **0.5 dB** | measured, not spec — see below |
| Run-to-run repeatability | **≤0.5 dB** | measured on T096, two runs |

**Differences smaller than about 1 dB between any two boards here are not meaningful.** The instrument quantises at 0.5 dB and repeatability is one step on top of that.

The pigtail loss is an **estimate and cannot be measured** on this setup — the board's only RF port is the IPEX connector, so it is present in every possible configuration and never cancels out.

---

## Results

Conducted dBm at the antenna port. `SF7 / BW 62.5 kHz / CR 4:5 @ 910.525 MHz`, median of 10 gated single-burst captures per level.

```
tx     RC52     RC32     RCC6   RAK4631    T096
16    +13.30   +13.30   +13.30   +14.30   +26.30
17    +14.80   +14.30   +14.80   +18.30   +27.30
18    +14.80   +14.30   +15.30   +18.30   +27.30
19    +17.30   +17.30   +17.30   +18.80   +27.30
20    +18.30   +18.30   +18.30   +19.30   +27.30
21    +19.30   +19.30   +19.30   +20.30   +27.30
22    +20.30   +20.30   +20.30   +20.30   +27.30
```

| Board | Silicon | FEM | Peak | At tx 22 | Tracks `set tx`? |
|---|---|---|---|---|---|
| **RC52** | nRF52840 | HT-RA62A | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RC32** | ESP32-S3 | none | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RCC6** | ESP32-C6 | none | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RAK4631** | nRF52840 | none | +20.30 | −1.70 | partly — hot early, flat 17–19 |
| **T096** | nRF52840 | KCT8103L | **+27.30** | **+5.30** | **no — saturated throughout** |

---

## What the numbers say

**Four boards converge on +20.30 dBm.** RC52, RC32, RCC6 and RAK4631 all reach the same figure at tx 22 with a **−1.70 dB** deficit, across two vendors and three MCU families. That −1.70 is best read as the measurement chain rather than the radios.

**+20.30 is not a ceiling.** T096 reaches **+27.30** — above the SX1262's own +22 rating, because its KCT8103L FEM contributes real gain. Read +20.30 as *bare SX1262 through this chain*, not as a limit boards hit.

**A FEM predicts nothing on its own.** RC52 has one and lands with the FEM-less boards; T096 has one and clears them by 7 dB. RC52's contributes nothing in transmit ([#858](https://github.com/OffbandMesh/meshcore-firmware/issues/858)).

**`set tx` behaviour is not uniform.** The four converging boards track their setting 1:1 above tx 19. T096 does not respond at all — 1.5 dB of range across both runs for 6 dB of commanded change.

**A flat 17→18 step appears on four of five boards** (RC52, RC32, RAK4631, T096 — RCC6 steps one quantisation unit). Reproduced across two independent runs on T096. No mechanism established.

---

## Per-board notes

### T096 — measured outside its operating range

⚠ **The sweep above does not cover this board's design point.**

Its variant sets `LORA_TX_POWER=9`, commented *"9dBm + ~13dB KCT8103L gain = ~22dBm output"*, and `MAX_LORA_TX_POWER=22` commented *"Max SX1262 output → ~28dBm at antenna"*.

Our +27.30 matches that ~28 dBm prediction — the only figure in this table corroborated by an independent documented expectation.

But it implies **~13 dB of FEM gain at 9 dBm drive and only ~6 dB at 22 dBm** — the FEM is compressing hard, which is why the curve is flat. **tx 16–22 is entirely inside compression.** The board ships at tx 9 and was found at tx 10.

**Not yet measured: tx 5–12**, the range this board actually runs in and where the control still does something.

### RAK4631

Runs ~1 dB hotter than the RadioCore boards at tx 16 and exceeds its commanded setting at tx 17 (+1.30). Reaches +20.30 by tx 21 rather than 22.

### RC52

Originally reported as ~6.9 dB deficient with a ceiling near +15 ([#858](https://github.com/OffbandMesh/meshcore-firmware/issues/858)). **That was a measurement artifact** — see below. It behaves like the other RadioCore boards.

---

## Faults found

### `wismesh1w-repeater` (RAK3401 1W) — NOT TRANSMITTING

[#984](https://github.com/OffbandMesh/meshcore-firmware/issues/984). Measured ~**−55 dBm** against +20.30 from working boards on the same chain — roughly 76 dB down — and its adverts are not heard by any local node. Two independent layers agreeing.

Cause unknown. **Do not quote that figure as an output power:** with nothing hearing it, stray coupling is as plausible as a weak conducted signal. It establishes the *absence* of a working transmit path, not a level.

---

## Superseded — do not cite these

An earlier swept-measurement setup produced these, all wrong:

| Claim | Reality |
|---|---|
| RC52 ~6.9 dB deficit | artifact — RC52 reaches +20.30 like its peers |
| ~+15 dBm ceiling on all boards | artifact — true figure +20.30, and T096 clears it |
| Output *drops* at tx 20 | artifact — real steps are +1.00 |
| RadioLib `paOptTable` explains that drop | explained an artifact |
| FEM contributes ~25 dB | that was an **unpowered** FEM attenuating |

**Root cause:** the analyser swept 2 MHz for a 62.5 kHz burst signal. Measured `sweeptime` 153 ms → it sat on the carrier's ~9 bins about **3% of the time** and missed most bursts. Full account in [`rf-bench-measurement.md`](./rf-bench-measurement.md).

---

## Adding a result

1. **Follow [`rf-bench-measurement.md`](./rf-bench-measurement.md).** Different method → not comparable → do not add it to the table.
2. **Record the chain and its error bar** with the result. If your chain differs from 40.2 dB, say so.
3. **Run it twice.** One run does not bound repeatability.
4. **State the board's design tx range**, and whether you measured inside it — the T096 entry above is what happens when you don't.
5. **Report medians, never max.** A running maximum inflates with sample count.
6. Note anything unresolved rather than smoothing it out.

## Open

- **[#1009](https://github.com/OffbandMesh/meshcore-firmware/issues/1009)** — independent validation. Nothing here is confirmed off this bench.
- **T096 at tx 5–12** — its actual operating range, unmeasured.
- EIRP — everything here is *conducted*. Antenna gain is not included.
