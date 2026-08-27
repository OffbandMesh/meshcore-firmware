# Measured TX power — Offband board results

**Conducted output power at the antenna port, measured on a tinySA.**

Method: [`rf-bench-measurement.md`](./rf-bench-measurement.md). Every figure here was produced by that procedure — if you are adding a result, follow it, because numbers from a different method are not comparable to these.

**Last updated:** 2026-08-26 (HV4.3 added -- the V4.2/V4.3 FEM difference does not appear in TX; corrected the "T096-specific" reading of the design-point shortfall)

---

## Read this before using any number below

**These are single-bench figures.** One chain, one instrument, one operator. They have not been independently reproduced by anyone else. Treat them as one lab's measurements, not as specifications.

| Term | Value | Note |
|---|---|---|
| Chain loss | **40.2 dB** | 39.73 measured + 0.5 **estimated** pigtail |
| Chain error bar | **±0.6 dB** | 0.5 (pad) + ~0.3 (pigtail estimate) |
| Instrument resolution | **0.5 dB** | measured, not spec — see below |
| Run-to-run repeatability | **≤0.5 dB** | measured on ST-P, two complete 15-level runs (330 captures) |

**Differences smaller than about 1 dB between any two boards here are not meaningful.** The instrument quantises at 0.5 dB and repeatability is one step on top of that.

The pigtail loss is an **estimate and cannot be measured** on this setup — the board's only RF port is the IPEX connector, so it is present in every possible configuration and never cancels out.

---

## Results

Conducted dBm at the antenna port. `SF7 / BW 62.5 kHz / CR 4:5 @ 910.525 MHz`, median of gated single-burst captures per level — 10 per level for the first five boards, 11 for ST-P and HV4.3 (odd, so the median is unambiguous; see "Adding a result").

```
                      no FEM                          with FEM
tx     RC52     RC32     RCC6   RAK4631    T096     ST-P    HV4.3
16    +13.30   +13.30   +13.30   +14.30   +26.30   +26.30   +26.30
17    +14.80   +14.30   +14.80   +18.30   +27.30   +27.30   +27.30
18    +14.80   +14.30   +15.30   +18.30   +27.30   +27.30   +27.30
19    +17.30   +17.30   +17.30   +18.80   +27.30   +27.30   +27.30
20    +18.30   +18.30   +18.30   +19.30   +27.30   +27.30   +27.30
21    +19.30   +19.30   +19.30   +20.30   +27.30   +27.30   +27.30
22    +20.30   +20.30   +20.30   +20.30   +27.30   +27.30   +27.30
```

*RC52 has a FEM but performs as though it does not — see [#858](https://github.com/OffbandMesh/meshcore-firmware/issues/858).*

**Which run each column is.** The three FEM boards were each measured more than once; the columns above are **T096 run 2**, **ST-P run 3** and **HV4.3 run 1** — not averages, not best-of. Their other runs agree within one quantisation step at every level. Say which run a column is when you add one, otherwise a later reader cannot tell a real difference from a run-to-run step.

| Board | Silicon | FEM | Peak | At tx 22 | Tracks `set tx`? |
|---|---|---|---|---|---|
| **RC52** | nRF52840 | HT-RA62A | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RC32** | ESP32-S3 | none | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RCC6** | ESP32-C6 | none | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RAK4631** | nRF52840 | none | +20.30 | −1.70 | partly — hot early, flat 17–19 |
| **T096** | nRF52840 | KCT8103L | **+27.30** | **+5.30** | **no — saturated throughout** |
| **ST-P** | ESP32-S3 | GC1109 (V4.2) | **+27.30** | **+5.30** | **no — saturated throughout** |
| **HV4.3** | ESP32-S3 | KCT8103L (V4.3) | **+27.30** | **+5.30** | **no — saturated throughout** |

---

## What the numbers say

**Four boards converge on +20.30 dBm.** RC52, RC32, RCC6 and RAK4631 all reach the same figure at tx 22 with a **−1.70 dB** deficit, across two vendors and three MCU families. That −1.70 is best read as the measurement chain rather than the radios.

**+20.30 is not a ceiling.** All three working FEM boards reach **+27.30** — above the SX1262's own +22 rating, because their FEMs contribute real gain. Read +20.30 as *bare SX1262 through this chain*, not as a limit boards hit.

**Three working FEMs all deliver ~7 dB. RC52's delivers nothing.** T096 (KCT8103L), ST-P (GC1109) and HV4.3 (KCT8103L) all reach +27.30, across two FEM parts and two board designs. RC52 has an HT-RA62A and lands exactly with the FEM-less boards. With three independent counter-examples this is not "our FEM boards read low"; it is **RC52 specifically**, which narrows [#858](https://github.com/OffbandMesh/meshcore-firmware/issues/858) considerably.

**The V4.2 / V4.3 FEM difference does not appear in transmit at all.** ST-P (GC1109) and HV4.3 (KCT8103L) are the same board design with different FEM parts, and their curves differ by at most one quantisation step at every one of 15 levels. The V4.2/V4.3 distinction is an **RX-path** matter — whether an independent LNA-bypass line exists — and carries no TX consequence. Do not use a unit's FEM part to predict its output power.

**`set tx` behaviour is not uniform.** The four converging boards track their setting 1:1 above tx 19. None of the three FEM boards responds in this range at all — ~1 dB of range for 6 dB of commanded change.

**The FEM boards' control range is tx 5–12, not 16–22.** T096, ST-P and HV4.3 are all linear below ~12 and saturated above ~16, with the knee bracketed identically on all three. **The table above therefore shows every FEM board entirely in compression** — their useful numbers are in the per-board notes.

**A flat 17→18 step appears on three of the four unsaturated boards** (RC52, RC32, RAK4631; RCC6 steps one quantisation unit). The three FEM boards are also flat there, but that is compression, a different cause — counting them alongside the others, as an earlier revision of this page did, conflated the two. No mechanism established for the unsaturated case.

---

## Per-board notes

### T096 — the useful range is tx 5–12, and the variant's design-point comment is wrong

The table above (tx 16–22) sits **entirely inside FEM compression**. This board ships at `LORA_TX_POWER=9` and was found at tx 10, so that sweep never covered where it actually runs. Measured separately, two runs:

```
tx    run1     run2   delta
 5   +14.80   +14.80   0.00
 6   +15.30   +15.30   0.00
 7   +17.80   +17.30  -0.50
 8   +18.80   +18.80   0.00
 9   +19.30   +19.30   0.00   <- variant design point
10   +21.30   +21.30   0.00   <- as-found setting
11   +21.30   +21.30   0.00
12   +22.30   +22.30   0.00
```

7 of 8 levels identical, one differing by a single quantisation step. 160 captures, 0 stale.

**The knee is bracketed between tx 12 and 16:**

| range | output gain | per dB commanded |
|---|---|---|
| tx 5 → 12 | **+7.5 dB** for 7 | ~1:1 — FEM linear, control works |
| tx 16 → 22 | **+1.0 dB** for 6 | saturated — control does nothing |

**⚠ The variant's design-point comment does not hold.** [`variants/heltec_t096/platformio.ini:24`](../variants/heltec_t096/platformio.ini) states *"9dBm + ~13dB KCT8103L gain = ~22dBm output"*. Measured at tx 9: **+19.30 dBm**, implying **+10.3 dB** of FEM gain, not ~13.

**2.7 dB short — outside both the ±0.6 dB chain error and the 0.5 dB repeatability, and reproduced across two runs.**

The same comment's top-end claim (`MAX_LORA_TX_POWER=22 → ~28dBm`) matched our +27.30 well.

**⚠ Correction (2026-08-26).** An earlier revision of this page concluded from this that the shortfall was "about the T096 board, not a vendor habit." **Measuring HV4.3 — the same KCT8103L part — disproved that**, and the corrected reading is:

| tx | T096 | HV4.3 | |
|---|---|---|---|
| 9 | +19.30 | +19.30 | **identical** |
| 10 | +21.30 | +22.30 | 1.0 dB |
| 22 | +27.30 | +27.30 | identical |

Both boards imply **~+10.3 dB** of FEM gain at tx 9, not ~13. **The "~13 dB" figure is wrong on both boards** — it is a datasheet typical, not a measurement. `heltec_v4`'s comment lands on 22 dBm only because it names **tx 10**, one commanded step higher, where the compression curve happens to reach +22.30.

So the two comments differ mainly in *which level they point at*, and the shared gain figure is optimistic in both. That is closer to a vendor habit than to a T096 defect.

**Practical consequences:**

- FEM gain in the linear region is **~+10.3 dB**, steady across tx 7–12 in both runs.
- At its as-found **tx 10** the board delivers **+21.30 dBm**.
- The setting that actually yields ~22 dBm *while still linear* is **tx 12**, not tx 9.
- Above tx 12 you gain almost nothing and drive the FEM into compression.

### ST-P — a GC1109 FEM that works, and a variant comment that holds

Heltec V4.2, GC1109 FEM, running a v1.17.0 repeater build. Two complete 15-level passes, 11 gated cycles per level, 330 captures, 2 stale:

```
tx     5      6      7      8      9     10     11     12
run1 +14.80 +17.30 +17.30 +18.80 +19.30 +22.30 +22.30 +23.30
run3 +14.30 +17.80 +17.30 +18.80 +19.30 +22.30 +22.30 +23.30

tx    16     17     18     19     20     21     22
run1 +26.30 +27.30 +27.30 +27.30 +27.80 +27.30 +27.80
run3 +26.30 +27.30 +27.30 +27.30 +27.30 +27.30 +27.30
```

**Max deviation 0.50 dB — one quantisation step. 11 of 15 levels identical.** This pair is where the ≤0.5 dB repeatability figure at the top of this page comes from.

**✅ The variant's design-point comment is correct here.** [`variants/heltec_v4/platformio.ini`](../variants/heltec_v4/platformio.ini) says *"If it is configured as 10 here, the final output will be 22 dbm."* Measured at tx 10: **+22.30**, inside one quantisation step. Confirmed twice — HV4.3 reads +22.30 at tx 10 as well.

**⚠ It is correct for the level it names, not because the underlying gain figure is right.** An earlier revision of this page read the contrast with T096 as evidence that T096's shortfall was board-specific. It is not — see the correction in the T096 note above. Both variants' implied FEM gain is ~+10.3 dB; `heltec_v4` reaches 22 dBm only because it points at tx 10 rather than tx 9.

| range | output gain | per dB commanded |
|---|---|---|
| tx 5 → 12 | **+8.5 dB** for 7 | ~1:1 — FEM linear, control works |
| tx 16 → 22 | **+1.0 dB** for 6 | saturated — control does nothing |

Same knee position as T096, bracketed between tx 12 and 16.

### HV4.3 (`hv4-bench-1`) — the FEM part makes no difference in transmit

Heltec V4.3, KCT8103L FEM, silkscreen-confirmed. Same `heltec_v4` variant and same board design as ST-P, which carries the **other** FEM part. Repeater build, forwarding off.

```
tx        5      6      7      8      9     10     11     12
HV4.3 +14.30 +17.30 +17.30 +18.30 +19.30 +22.30 +22.80 +23.30
ST-P  +14.30 +17.80 +17.30 +18.30 +19.30 +22.30 +22.30 +23.30

tx       16     17     18     19     20     21     22
HV4.3 +26.30 +27.30 +27.30 +27.30 +27.30 +27.30 +27.30
ST-P  +26.30 +27.30 +27.30 +27.30 +27.30 +27.30 +27.30
```

**Nothing differs by more than one quantisation step across all 15 levels.** GC1109 and KCT8103L are interchangeable as far as conducted output power goes; their difference is the RX-path LNA-bypass line.

Also matches T096 exactly at tx 9 (+19.30) and at the top (+27.30), which is what disproved the "T096-specific" reading above.

| range | output gain | per dB commanded |
|---|---|---|
| tx 5 → 12 | **+9.0 dB** for 7 | ~1:1 — FEM linear, control works |
| tx 16 → 22 | **+1.0 dB** for 6 | saturated — control does nothing |

**Run 2 is partial (10 of 15 levels) and is not the published column.** The board dropped off USB mid-level at tx 18 — Windows error 22, a stale handle after re-enumeration — and it came back on the same port afterwards. Over the 10 levels both runs cover, max deviation is 0.50 dB with 8 identical. Run 1 is complete and is what the table shows. **Unresolved:** both this board's and ST-P's second passes ended at tx 18, from different proximate causes. A brownout under sustained FEM load has not been ruled out.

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

1. **Use `scripts/rf_sweep.py`.** Not a copy of it, not a fresh script. Different method → not comparable → do not add it to the table.
2. **Keep the raw per-cycle captures.** The runner writes them to `docs/measurements/*.jsonl` automatically; commit that file alongside the table edit. This is not optional bookkeeping — four of the boards above exist only as printed medians, so when a question came up about the median estimator it was answerable in seconds for the two boards that kept their captures and unanswerable at any price for the other four.
3. **Record the chain and its error bar** with the result. If your chain differs from 40.2 dB, say so.
4. **Run it twice, completely.** One run does not bound repeatability, and a truncated second run does not either — say which run the published column is.
5. **State the board's design tx range**, and whether you measured inside it — the T096 entry above is what happens when you don't.
6. **Report medians, never max.** A running maximum inflates with sample count. Use an odd cycle count so the median is unambiguous; at even N the upper-middle leans toward the stray-high captures the gating exists to reject.
7. Note anything unresolved rather than smoothing it out.

## Open

- **[#1009](https://github.com/OffbandMesh/meshcore-firmware/issues/1009)** — independent validation. Nothing here is confirmed off this bench.
- EIRP — everything here is *conducted*. Antenna gain is not included.
