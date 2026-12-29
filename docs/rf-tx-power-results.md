# Measured TX power — Offband board results

**Conducted output power at the antenna port, measured on a tinySA.**

Method: [`rf-bench-measurement.md`](./rf-bench-measurement.md). Every figure here was produced by that procedure — if you are adding a result, follow it, because numbers from a different method are not comparable to these.

**Last updated:** 2026-12-28 (GAT562 30S added: first complete two-run canonical sweep, peak +28.90 dBm, on a 39.8 dB chain. See its note.) Prior: 2026-12-11 (Photon-1W is now a canonical row in the fleet comparison, by owner ruling of 2026-12-11. It was swept a second time on the canonical method the same day, on Offband 1.7.1. Same curve as 2026-12-07: peak +29.30 dBm, and the two days' two-run means never differ by more than 1 dB. tx 0 read +15.30 in one run and +17.30 in the other. See its note.) Prior: 2026-12-07 (Photon-1W re-measured -- its first complete two-run canonical sweep, on Offband 1.7.1. Same curve as August within 1 dB, except tx 0, which reads 2 dB lower. See its note.)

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

⚠ **The series has had no control since 2026-08-25.** The `ext_gain -40.2` chain figure and the four-board +20.30 agreement both date from that day. **Every absolute reading taken since — RAK3401 and Photon-1W included — was measured with no known-good reference board on the chain in the same session.** If any part of the chain moved (a connector, the pad, an instrument setting, the tinySA firmware update under [#966](https://github.com/OffbandMesh/meshcore-firmware/issues/966)), all of those figures drift together and nothing in the data would reveal it.

*Shape* conclusions are unaffected — flat stretches, knees, dips and board-to-board gaps are same-chain same-session comparisons. *Absolute* dBm values are the ones carrying this caveat. A known-good control run is owed before any figure here is published outside the repo.

The pigtail loss is an **estimate and cannot be measured** on this setup — the board's only RF port is the IPEX connector, so it is present in every possible configuration and never cancels out.

---

## Results

Conducted dBm at the antenna port. `SF7 / BW 62.5 kHz / CR 4:5 @ 910.525 MHz`, median of gated single-burst captures per level — 10 per level for the first five boards, 11 for ST-P and HV4.3 (odd, so the median is unambiguous; see "Adding a result").

```
                      no FEM                          with FEM              1 W PA
tx     RC52     RC32     RCC6   RAK4631    T096     ST-P    HV4.3   RAK3401   Photon  GAT562-30S
16    +13.30   +13.30   +13.30   +14.30   +26.30   +26.30   +26.30   +27.30   +29.30   +27.40
17    +14.80   +14.30   +14.80   +18.30   +27.30   +27.30   +27.30   +28.30   +29.30   +28.40
18    +14.80   +14.30   +15.30   +18.30   +27.30   +27.30   +27.30   +28.30   +29.30   +28.40
19    +17.30   +17.30   +17.30   +18.80   +27.30   +27.30   +27.30   +28.30   +29.30   +28.90
20    +18.30   +18.30   +18.30   +19.30   +27.30   +27.30   +27.30   +29.30   +29.30   +28.40
21    +19.30   +19.30   +19.30   +20.30   +27.30   +27.30   +27.30   +29.30   +29.30   +28.40
22    +20.30   +20.30   +20.30   +20.30   +27.30   +27.30   +27.30   +29.30   +29.30   +28.40
```

RAK3401, Photon and GAT562 30S were measured over wider ranges than the others;
their full curves are in their notes below. The GAT562 30S column was measured
through a 39.8 dB chain, not the 40.2 dB one in the table above.

- **RAK3401** below tx 16: 10 +23.30, 11 +23.30, 12 +24.30, 13 +25.30,
  14 +26.30, 15 +26.30.
- **Photon** below tx 16: 10 +28.30, 11 +28.30, 12 +28.30, 13 +28.30,
  14 +28.80, 15 +28.80. Its real control range is **below tx 10** and is the
  only board here swept into negative drive — see its note. (These are the
  August figures. The 2026-12-07 canonical sweep reads +28.80 at tx 13 and the
  same as August at the other five, in both runs.)

⚠ **The RAK3401 column is provisional — it is `RAK3401-radio-3`, the board with
the failing PA.** There is only one RAK3401 in the registry; every measurement
file resolved `board=RAK3401-radio-3` on COM14, including ones whose *filenames*
say "bench-3" (a naming error, not a second unit). The +29.30 figures were
captured during one of that board's good intervals, while it read −17.60/−18.60
for most of the same session.

The owner replaced the faulty PA module on 2026-08-30 and the fault cleared
([#984](https://github.com/OffbandMesh/meshcore-firmware/issues/984)). **The
board has not been re-measured since the swap.** Treat this column as
provisional until it is — a post-repair sweep is what makes it trustworthy.

*RC52 has a FEM but performs as though it does not — see [#858](https://github.com/OffbandMesh/meshcore-firmware/issues/858).*

**Which run each column is.** The three FEM boards were each measured more than once; the columns above are **T096 run 2**, **ST-P run 3**, **HV4.3 run 1** and **RAK3401 run 1** — not averages, not best-of. Their other runs agree within one quantisation step at every level. Say which run a column is when you add one, otherwise a later reader cannot tell a real difference from a run-to-run step. The **Photon** column is the August sweep (run 1 of `photon-1w-beta6-full-postcycle-20260830.jsonl`); the 2026-12-07 canonical sweep reads the same +29.30 at all seven levels shown, in both of its runs. The **GAT562-30S** column is run 1 of `2831-gat562-30s-canonical-20261228.jsonl`.

| Board | Silicon | FEM | Peak | At tx 22 | Tracks `set tx`? |
|---|---|---|---|---|---|
| **RC52** | nRF52840 | HT-RA62A | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RC32** | ESP32-S3 | none | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RCC6** | ESP32-C6 | none | +20.30 | −1.70 | yes, 1:1 from tx 19 |
| **RAK4631** | nRF52840 | none | +20.30 | −1.70 | partly — hot early, flat 17–19 |
| **T096** | nRF52840 | KCT8103L | **+27.30** | **+5.30** | **no — saturated throughout** |
| **ST-P** | ESP32-S3 | GC1109 (V4.2) | **+27.30** | **+5.30** | **no — saturated throughout** |
| **HV4.3** | ESP32-S3 | KCT8103L (V4.3) | **+27.30** | **+5.30** | **no — saturated throughout** |
| **RAK3401** | nRF52840 | SKY66122 (1 W) | **+29.30** | **+7.30** | partly — +6.0 dB over 12 steps, flat stretches |
| **Photon-1W** | ESP32-C6 | E22-900M30S (1 W) | **+29.30** | **+7.30** | **no — 1.0 dB over 12 steps; dial is dead above drive 4** |
| **GAT562 30S** | nRF52840 | 1 W PA | **+28.90** | **+6.40** | partly: rises to tx 17, flat above it |

---

## What the numbers say

**Four boards converge on +20.30 dBm.** RC52, RC32, RCC6 and RAK4631 all reach the same figure at tx 22 with a **−1.70 dB** deficit, across two vendors and three MCU families. That −1.70 is best read as the measurement chain rather than the radios.

**+20.30 is not a ceiling.** All three working FEM boards reach **+27.30** — above the SX1262's own +22 rating, because their FEMs contribute real gain. Read +20.30 as *bare SX1262 through this chain*, not as a limit boards hit.

**Three working FEMs all deliver ~7 dB. RC52's delivers nothing.** T096 (KCT8103L), ST-P (GC1109) and HV4.3 (KCT8103L) all reach +27.30, across two FEM parts and two board designs. RC52 has an HT-RA62A and lands exactly with the FEM-less boards. With three independent counter-examples this is not "our FEM boards read low"; it is **RC52 specifically**, which narrows [#858](https://github.com/OffbandMesh/meshcore-firmware/issues/858) considerably.

**The V4.2 / V4.3 FEM difference does not appear in transmit at all.** ST-P (GC1109) and HV4.3 (KCT8103L) are the same board design with different FEM parts, and their curves differ by at most one quantisation step at every one of 15 levels. The V4.2/V4.3 distinction is an **RX-path** matter — whether an independent LNA-bypass line exists — and carries no TX consequence. Do not use a unit's FEM part to predict its output power.

**`set tx` behaviour is not uniform.** The four converging boards track their setting 1:1 above tx 19. None of the three FEM boards responds in this range at all — ~1 dB of range for 6 dB of commanded change.

**The FEM boards' control range is tx 5–12, not 16–22.** T096, ST-P and HV4.3 are all linear below ~12 and saturated above ~16, with the knee bracketed identically on all three. **The table above therefore shows every FEM board entirely in compression** — their useful numbers are in the per-board notes.

**A flat 17→18 step appears on three of the four unsaturated boards** (RC52, RC32, RAK4631; RCC6 steps one quantisation unit). The three FEM boards are also flat there, but that is compression, a different cause — counting them alongside the others, as an earlier revision of this page did, conflated the two.

**Mechanism for the unsaturated case — RadioLib's PA table, not the radios.** `SX1262::setOutputPower` does not pass our number to the chip. It indexes a lookup table at `power + 9` and programs `(paDutyCycle, hpMax, paVal)` from it:

```cpp
int8_t  paVal       = optimize ? paTable[power + 9].paVal       : power;
uint8_t paDutyCycle = optimize ? paTable[power + 9].paDutyCycle : 0x04;
uint8_t hpMax       = optimize ? paTable[power + 9].hpMax       : 0x07;
```

At the flat step the table holds the chip's power register constant and merely trades one knob against the other:

| `set tx` | paDutyCycle | hpMax | paVal |
|---:|---:|---:|---:|
| 17 | 1 | 6 | **22** |
| 18 | 2 | 5 | **22** |

`paVal` is already pinned at its maximum of 22 from tx 17 upward, so **tx 17–22 cannot differ by much on any board** — the remaining levels only shuffle duty cycle and hpMax. That is a property of the driver, is board-independent, and explains why the step is flat on radios that are nowhere near compression.

The table is upstream's, tuned for output measured at a bare SX1262's own port ([RadioLib#1628](https://github.com/jgromes/RadioLib/issues/1628)) with no downstream amplifier in the model. It is **not** a defect for its intended use, and it is overridable — `setPaTable()` is public API. Tracked for the Photon in [#1021](https://github.com/OffbandMesh/meshcore-firmware/issues/1021).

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

### RAK3401 — reaches spec, but only on some builds, and it still drops out

RAK10724 WisMesh 1W Booster (RAK3401 nRF52840 + RAK13302 / SKY66122 1 W PA), measured on `offband-v1.5.0-beta6`, sha `569a933`, clean build. Two runs, 11 gated captures per level:

```
tx    run1     run2   delta        tx    run1     run2   delta
10  +23.30   +23.30   +0.00        17  +28.30   +28.30   +0.00
11  +23.30   +23.80   +0.50        18  +28.30   +28.30   +0.00
12  +24.30   +24.30   +0.00        19  +28.30   +28.80   +0.50
13  +25.30   +25.30   +0.00        20  +29.30   +29.30   +0.00
14  +26.30   +26.30   +0.00        21  +29.30   +29.30   +0.00
15  +26.30   +26.30   +0.00        22  +29.30   +29.30   +0.00
16  +27.30   +27.30   +0.00
```

11 of 13 levels identical, max deviation 0.50 dB. **+29.30 at tx 22 is within one quantisation step of RAK's published 30.0 dBm.**

**It does not track `set tx` 1:1** — +6.0 dB across 12 commanded steps, with flat stretches at 14–15, 17–19 and 20–22, and a ceiling of +29.30 from tx 20 up. RAK's own table specifies a flat **+8.0 dB** offset, linear from setting 1 to 22 (1→9.0 … 22→30.0). This board hits the top of that but does not follow the shape.

**⚠ The same board measured −17.60 dBm for most of this session.** Across four earlier firmware images — including upstream MeshCore 1.16.0 stock — two supplies, two cables, and both tx 20 and 22, it read −17.60/−18.60, roughly 47 dB down. It reached spec only on `test/984-dio2-rfswitch-ab` and `beta6`. Do not read this entry as "the board is fine."

**⚠ The low state still appears inside this sweep.** Run 2's probe at tx 22 read **−7.2** before the levels ran, and one capture at tx 22 came back **−33.6** (`[-33.6, +29.3 ×10]`, spread 62.9 dB). The median held, so the table figure is unaffected, but the fault is not absent — it is intermittent at a low rate.

A separate 12-minute advert watch on this board caught 51 bursts: **14 at +28.30 to +29.30 and 37 between −18.60 and −53.60**, alternating in blocks with nothing touched at the bench (`docs/measurements/rak3401-radio-3-ble-advertwatch-20260830.log`).

Related: [#984](https://github.com/OffbandMesh/meshcore-firmware/issues/984). The SKY66122 mode table (datasheet 204782G, Table 9) has CSD=1/CPS=1 common to both RX and TX, with **CTX alone** selecting transmit; on the RAK13302 schematic `CORE_IO3` drives CSD and CPS together while **CTX comes from SX1262 DIO2**.

### Photon-1W — reaches 1 W, but `set tx` does essentially nothing

`photon-c6` (MeshSmith Photon-1W: Seeed XIAO ESP32-C6 + Ebyte E22-900M30S, SX1262 with an integrated 1 W PA). Measured on `offband-v1.5.0-beta6` (sha `569a933`), repeater role, after a power cycle. **The only board here swept into negative drive.**

**Status, 2026-12-11: canonical, and in the fleet comparison.** Owner ruling, 2026-12-11: "Change Photon-1W to Canonical, held out should no longer be true." That ends the ruling of 2026-08-31, which kept the board out of the tested comparison. In the fleet report (`docs/rf-fleet-report.html`) its matrix rows are the two runs of the 2026-12-11 sweep below, and its line on the comparison chart is run 1. [#1021](https://github.com/OffbandMesh/meshcore-firmware/issues/1021), about its power dial, is still open.

#### Re-measured 2026-12-11 on Offband 1.7.1 — second canonical sweep

Same unit, measured as it sat, **not flashed**: `version` replied `1.7.1-1.17.0`, the same reply as on 2026-12-07. Canonical method — tx −9..22, 2 runs, 11 captures per level — radio `910.525,62.5,7,5`, chain `rc52-bench` at 40.2 dB. All 64 levels returned 11 of 11 captures, none stale, none flagged `contested`, and the run recorded no reset.

```
 tx               -9     -8     -7     -6     -5     -4     -3     -2     -1      0
Aug 30         +8.31  +8.31  +9.31 +11.80 +11.30 +13.30 +13.30 +13.30 +15.30 +17.30
Dec 7 run 1    +8.31  +8.31 +10.30 +12.30 +11.30 +13.30 +13.30 +12.80 +14.30 +15.30
Dec 7 run 2    +7.81  +7.81  +9.31 +11.80 +11.30 +13.30 +13.30 +13.30 +14.80 +15.30
Dec 11 run 1   +7.31  +7.81  +8.31 +11.30 +10.80 +13.30 +13.30 +12.80 +14.30 +15.30
Dec 11 run 2   +7.81  +7.81  +9.31 +11.30 +11.30 +13.30 +13.30 +13.30 +14.80 +17.30

 tx                1      2      3      4      5      6      7      8      9     10
Aug 30        +18.30 +19.30 +20.30 +25.30 +22.30 +25.30 +24.30 +24.80 +26.80 +28.30
Dec 7 run 1   +17.30 +19.30 +20.30 +25.30 +22.30 +25.30 +24.30 +24.80 +26.80 +28.30
Dec 7 run 2   +18.30 +19.30 +20.30 +24.80 +22.30 +25.30 +24.30 +25.30 +26.30 +28.30
Dec 11 run 1  +17.30 +18.80 +20.30 +24.80 +21.80 +24.80 +23.30 +24.30 +26.30 +28.30
Dec 11 run 2  +18.30 +18.80 +20.30 +25.30 +22.30 +25.30 +24.30 +24.80 +26.80 +28.30

 tx               11     12     13     14     15     16     17     18     19     20     21     22
Aug 30        +28.30 +28.30 +28.30 +28.80 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30
Dec 7 run 1   +28.30 +28.30 +28.80 +28.80 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30
Dec 7 run 2   +28.30 +28.30 +28.80 +28.80 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30
Dec 11 run 1  +28.30 +28.30 +28.30 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30
Dec 11 run 2  +28.30 +28.30 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30
```

- **Peak unchanged: +29.30 dBm.** Both runs hold it from tx 15 through tx 22, and run 2 reaches it at tx 14. On 2026-12-07 and in August it was first reached at tx 16.
- **Same curve as 2026-12-07.** All four December runs read the same figure at 13 of 32 levels. Taking the mean of each sweep's two runs, the two days agree exactly at 18 levels and never differ by more than 1.00 dB.
- **tx 0 read both of its earlier values in one sweep:** +15.30 in run 1, the 2026-12-07 figure, and +17.30 in run 2, the August figure. It is the only level where the two runs of this sweep differ by more than 1.00 dB. **Cause not investigated.**
- **Run 2 reads the same as or higher than run 1 at every level:** identical at 17, higher by 0.50 dB at 11, by 1.00 dB at 3 (tx −7, 1 and 7) and by 2.00 dB at tx 0. Run 1 matches the August curve exactly at 15 of 32 levels, run 2 at 24. **Cause not investigated.**
- **The backward steps reproduce again.** tx 5 drops 3.00 dB in both runs; tx 7 drops 1.50 dB in run 1 and 1.00 in run 2. tx −5 and tx −2 each read 0.50 dB below the level beneath them in run 1 only.
- **No control board was measured in this session**, so the caveat at the top of this page applies to these absolute values too.

Four things a reader of the raw file should know:

- **Run 1's noise-floor read came in high** — −50.60 dBm against −62.85 for run 2 — which put run 1's trigger at −10.7 dBm against −16.8. One of the four samples behind that read is +28.8 dBm. The lowest run-1 median is +7.31, 18.0 dB above that trigger, and no capture was lost. Cause not established.
- **`repeat` was off as found and was left off.** On 2026-12-07 it was on as found, switched off for the sweep and switched back on afterward, so both sweeps were measured with it off. The bench command log holds no entry for this board between the two sweeps; what turned it off is not established.
- **The board had been power-cycled.** Its USB connection stopped answering the evening before, and the board was unplugged and re-plugged about two and a half hours before the sweep began.
- **The chain was not re-described for this sweep.** It is recorded as assumed unchanged from 2026-12-07.

Data: `photon-1w-canonical-20261211.jsonl`, runner at commit `e061bc5e`.

#### Re-measured 2026-12-07 on Offband 1.7.1 — first complete two-run canonical sweep

Same unit, measured as it sat, **not flashed**: `version` replied `1.7.1-1.17.0` (Offband 1.7.1 on MeshCore 1.17.0). Canonical method — tx −9..22, 2 runs, 11 captures per level — radio `910.525,62.5,7,5`, chain `rc52-bench` at 40.2 dB. All 64 levels returned 11 of 11 captures, none stale, and the run recorded no reset.

```
 tx            -9     -8     -7     -6     -5     -4     -3     -2     -1      0
Aug 30     +8.31  +8.31  +9.31 +11.80 +11.30 +13.30 +13.30 +13.30 +15.30 +17.30
Dec run 1  +8.31  +8.31 +10.30 +12.30 +11.30 +13.30 +13.30 +12.80 +14.30 +15.30
Dec run 2  +7.81  +7.81  +9.31 +11.80 +11.30 +13.30 +13.30 +13.30 +14.80 +15.30

 tx             1      2      3      4      5      6      7      8      9     10
Aug 30    +18.30 +19.30 +20.30 +25.30 +22.30 +25.30 +24.30 +24.80 +26.80 +28.30
Dec run 1 +17.30 +19.30 +20.30 +25.30 +22.30 +25.30 +24.30 +24.80 +26.80 +28.30
Dec run 2 +18.30 +19.30 +20.30 +24.80 +22.30 +25.30 +24.30 +25.30 +26.30 +28.30

 tx            11     12     13     14     15     16     17     18     19     20     21     22
Aug 30    +28.30 +28.30 +28.30 +28.80 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30
Dec run 1 +28.30 +28.30 +28.80 +28.80 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30
Dec run 2 +28.30 +28.30 +28.80 +28.80 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30 +29.30
```

- **Peak unchanged: +29.30 dBm from tx 16 through tx 22, in both runs.**
- **Same curve as August.** Run 1 matches the August curve exactly at 25 of 32 levels and run 2 at 24. Every other level is within 1.0 dB, with one exception.
- **The exception is tx 0: +15.30 in both runs, against +17.30 in August** — 2.0 dB lower. The two December runs agree with each other there. **Cause not investigated.**
- **Run-to-run:** identical from tx 10 up, within 1.0 dB below it.
- **The backward steps reproduce on newer firmware.** tx 5, tx 7 and tx −5 each read below the level beneath them in both runs — the same three points as August. tx 5 drops 3.00 dB in run 1 and 2.50 in run 2; tx 7 drops 1.00 dB in both.
- **No control board was measured in this session**, so the caveat at the top of this page applies to these absolute values too.

Two things a reader of the raw file should know:

- **Run 2's noise-floor read came in high** — −32.4 dBm against −63.1 for run 1 — which put run 2's trigger at −1.5 dBm where it normally sits near −17. The lowest run-2 median is +7.81, 9.3 dB above that trigger, and no capture was lost. Cause not established.
- **Seven of the 64 levels are flagged `contested`** (spread above 3.0 dB). In each, the spread comes from one capture that reads 2 dB or more below the other ten; the medians are unaffected.

Data: `photon-1w-canonical-20261207.jsonl`. The run was made from the working tree that became commit `e061bc5e` ([#2479](https://github.com/OffbandMesh/meshcore-firmware/issues/2479)); the file's header names `e73ba59c`, the commit before it, because those changes were uncommitted at the time.

#### August 2026 measurement (beta6)

**Full curve, drive −9 to 22:**

```
 tx    -9     -8     -7     -6     -5     -4     -3     -2     -1      0
dBm  +8.31  +8.31  +9.31 +11.80 +11.30 +13.30 +13.30 +13.30 +15.30 +17.30

 tx     1      2      3      4      5      6      7      8      9     10
dBm +18.30 +19.30 +20.30 +25.30 +22.30 +25.30 +24.30 +24.80 +26.80 +28.30

 tx    11     12     13     14     15     16     17     18     19  20-22
dBm +28.30 +28.30 +28.30 +28.80 +28.80 +29.30 +29.30 +29.30 +29.30 +29.30
```

**The dial is dead across the range users actually use.** From tx 10 to 22 — 12 dB of commanded change — output moves **1.0 dB**, and both apparent steps sit at the instrument's 0.5 dB quantisation. `set tx 16` through `set tx 22` are the same radio. The E22's PA has ~+18 dB small-signal gain and saturates near drive 16, well below the variant's shipped `LORA_TX_POWER=20`.

**It is offset, not dead.** 21 dB of genuine range exists (+8.31 to +29.30), but essentially all of it lives below drive 10 and most below drive 4. −9 is a hard floor: `SX1262::checkOutputPower` range-checks −9…22 and rejects anything lower, and our wrapper discards that return code — so `set tx -10` would save a pref the radio never applied.

**Four drive points go backwards** and must never be selected by any mapping. Each one lines up exactly with a `paVal` drop in RadioLib's PA table (index `power + 9`):

| tx | paDutyCycle | hpMax | paVal | measured | |
|---:|---:|---:|---:|---:|---|
| 3 | 1 | 1 | 20 | +20.30 | |
| 4 | 1 | 1 | **22** | +25.30 | paVal peaks |
| 5 | 2 | 2 | **11** | **+22.30** | **−3.00 dB** |
| 6 | 3 | 1 | 21 | +25.30 | recovers |
| 7 | 1 | 2 | **17** | **+24.30** | **−1.00 dB** |
| 8 | 4 | 2 | 13 | +24.80 | |
| 9 | 1 | 2 | 20 | +26.80 | |

Also −5 (+11.30, below −6's +11.80). Every dip is a config change, not a drive change. **Whether the wobble originates in the chip or in the PA's response to those configs is untested** — separating them needs a measurement at the PA input, which this board's single IPEX port does not expose. [#1021](https://github.com/OffbandMesh/meshcore-firmware/issues/1021) tests it by rebuilding with `optimize=false`, which holds the config fixed and varies only `paVal`.

**Do not read the flat 10–22 stretch as "saturated PA, nothing to see."** That is what it looks like from the range everyone sweeps, and it is why this went unnoticed. The pathology only appears below drive 5, where **no other PA board in this table has ever been swept.**

**⚠ CLI dropout under sustained TX.** On the first beta6 run the board accepted levels 10–12 normally, then at tx 13 seven of eleven sends went unacknowledged, and from tx 14 on `get tx` returned empty for every level — the runner refused to measure them rather than mis-attribute. Run 2 aborted at its calibration probe (4/4 unacknowledged). A power cycle cleared it completely and the full 13-level sweep then ran with no rejections. Not reproduced since; recorded because it cost a run and the board was left at the wrong tx.

Data: `photon-1w-beta6-full-postcycle-20260830.jsonl`, `photon-1w-beta6-lowsweep-20260830.jsonl`, and the aborted `photon-1w-beta6-full-20260830.jsonl` (kept — its rejections are the dropout evidence).

### GAT562 30S — usable dial up to tx 17, about 1 dB short of the vendor's 30 dBm

`gat562-30s-1` (GAT562 30S Mesh Kit: nRF52840 + SX1262 with a 1 W PA). Measured 2026-12-28 on an Offband repeater build, `offband-v1.7.1-446-gfa132cf`, for [#2831](https://github.com/OffbandMesh/meshcore-firmware/issues/2831). Canonical method: tx −9..22, 2 runs, 11 captures per level, radio `910.525,62.5,7,5`. All 64 levels returned 11 of 11 captures, none stale, none flagged `contested`, and the run recorded no reset.

**Chain: `wio-1w-bench-20261227`, 39.8 dB ±0.6 dB**, measured as an assembly. It is not the 40.2 dB chain most boards here used.

```
 tx         -9     -8     -7     -6     -5     -4     -3     -2     -1      0
run 1    +6.40  +6.40  +7.90 +10.40  +9.90 +11.90 +12.40 +11.90 +13.40 +14.40
run 2    +6.40  +6.90  +7.90 +10.40 +10.40 +11.90 +12.40 +11.90 +13.40 +14.40

 tx          1      2      3      4      5      6      7      8      9     10
run 1   +14.40 +14.40 +17.40 +20.40 +20.40 +21.40 +21.40 +22.90 +23.40 +25.40
run 2   +14.40 +14.40 +17.40 +20.40 +20.40 +21.40 +21.40 +22.40 +23.40 +25.40

 tx         11     12     13     14     15     16     17     18     19     20     21     22
run 1   +25.40 +25.90 +26.40 +27.40 +27.40 +27.40 +28.40 +28.40 +28.90 +28.40 +28.40 +28.40
run 2   +25.40 +26.40 +26.40 +27.40 +27.40 +27.90 +28.90 +28.40 +28.90 +28.90 +28.40 +28.40
```

- **Peak +28.90 dBm**, at tx 19 in both runs, and at tx 17 and 20 in run 2.
- **Flat from tx 17 up.** Every level from 17 to 22 reads +28.40 or +28.90, one quantisation step apart. Settings above 17 buy nothing measurable.
- **Below that the dial works, unevenly.** Output climbs from +6.40 at tx −9 to +28.40/+28.90 at tx 17. The largest steps are +3.0 dB at tx 3 and again at tx 4; tx 0 to 2 are flat.
- **Repeatability:** 25 of 32 levels identical between runs, and the other seven differ by 0.50 dB.
- **Backward steps are 0.50 dB at most:** tx −2 in both runs, and tx −5, 18, 20 and 21 in one run each. It does not show the Photon's 3 dB drop at tx 5.
- **Widest spread within a level was 2.5 dB** (tx −4, run 1). Two single captures in run 1, one at tx 17 and one at tx 18, read +30.40; the median at both levels is +28.40.

**Against the vendor's table**, which is for 869 MHz where this sweep is at 910.525 MHz. Measured values are the mean of the two runs:

| tx | Vendor | Measured | Difference |
|---:|---:|---:|---:|
| 0 | 13.6 | +14.40 | +0.80 |
| 3 | 20.0 | +17.40 | −2.60 |
| 5 | 22.6 | +20.40 | −2.20 |
| 8 | 25.8 | +22.65 | −3.15 |
| 10 | 27.4 | +25.40 | −2.00 |
| 12 | 28.8 | +26.15 | −2.65 |
| 14 | 29.8 | +27.40 | −2.40 |
| 16 | 30.0 | +27.65 | −2.35 |
| 19 | 30.0 | +28.90 | −1.10 |
| 22 | 30.0 | +28.40 | −1.60 |

The peak is 1.1 dB under the vendor's 30.0, which is outside the ±0.6 dB chain error. **Whether that comes from the frequency, this unit, its supply or the RadioLib PA table is not established.** The kit was on USB power with its battery fitted: 4153 mV before the sweep, 4167 mV after.

**No control board was measured in this session**, so the caveat at the top of this page applies to these absolute values too.

Data: `2831-gat562-30s-canonical-20261228.jsonl`.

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
