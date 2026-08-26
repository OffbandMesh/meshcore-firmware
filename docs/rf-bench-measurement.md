# Conducted TX power measurement — bench procedure

**Status:** validated 2026-08-25 against four boards.
**Applies to:** measuring a MeshCore/Offband radio's conducted output at the antenna port with a tinySA (epic #898).

Every setting below has a reason and a documented failure mode. They were all learned by getting them wrong first; the wrong version of each produced confident, plausible, incorrect numbers rather than an obvious error.

---

## 1. The core problem: a burst signal on a swept analyser

A LoRa advert at SF7 / 62.5 kHz is roughly **150–200 ms** of RF. A spectrum analyser sweeping a wide span is somewhere else most of the time.

Measured on our instrument: a 2 MHz sweep completes in **153 ms**, so the analyser sits on the carrier's ~9 bins for about `153 × 9/290 ≈ 4.7 ms` per sweep — **about 3% of the time**. Most bursts are never sampled at all.

Observed consequence: a ~2-in-10 capture rate, wildly scattered readings, and a "deficit" of 6.9 dB that did not exist.

**Everything else in this document follows from that.**

---

## 2. Settings

| Setting | Value | Why |
|---|---|---|
| **Span** | **ZERO** — `sweep 910525000 910525000 290` | The analyser parks on the carrier instead of sweeping past it. This is the fix; the rest are refinements. |
| **RBW** | **100 kHz** | MUST exceed the signal's 62.5 kHz occupied bandwidth. Narrower and the filter sees only part of the chirp's energy at a time and **under-reads**, regardless of everything else. 100 kHz is the smallest step that clears it. |
| **sweeptime** | **0.4 s** | Longer than one burst, so a triggered capture contains the whole thing. |
| **Trigger** | `trigger <level>` then `trigger normal` | The burst defines the capture instant. Free-running misses bursts in the gaps between sweeps — measured **0/10** captured free-running versus **10/10** triggered. |
| **Trigger level** | **midway between measured floor and measured signal**, in dB | See below. This one is subtle and got us twice. |
| **ext_gain** | **−40.2** (this chain) | Compensates chain loss so the display reads output power. **Cannot be read back on this firmware** — set it explicitly every run. |
| **Detector** | peak | Burst envelope power. |

### Determining the trigger level — do not guess it

1. **Measure the noise floor**: arm, wait, read — **repeat 4× and take the MEDIAN.** A single sample can catch a stray advert and report a floor 50 dB too high. Observed three separate times in one session.
2. **Probe the signal**: set the highest tx level, fire a few adverts with a permissive trigger, take the median.
3. **Place the trigger midway between the two.**

Worked example: floor −63.6, signal +20.3 → trigger **−21.6**, which is 42 dB above noise and 42 dB below signal.

---

## 3. Failure modes, and what each looks like

Each of these is real, each cost bench time, and **none announced itself as an error**.

| Failure | Symptom | Fix |
|---|---|---|
| **Wide span** | ~2-in-10 capture, huge scatter, readings biased LOW | zero span |
| **Trigger too near the floor** | Spreads of 44–65 dB. Noise fires the trigger, the capture is spent, the real burst is missed | derive the level from the signal, not the floor |
| **Free-running (no trigger)** | 0/10 captured | `trigger normal` |
| **Non-triggering cycle** | Returns the **previously held trace** and masquerades as data | clear and read a baseline before arming; a reading identical to it never triggered |
| **`max` as the statistic** | Inflates with sample count, never settles, one stray event carries a whole level | **median** of N gated cycles |
| **Stop-when-flat convergence rule** | Exits exactly when no rare high burst has landed, so it is biased LOW; its "spread" is unequal sample sizes | **fixed N**, always reported |
| **Instrument state assumed** | tinySA silently clamps to its LOW range (350 MHz max) and IGNORES 910 MHz sweeps, returning noise **indistinguishable from a dead RF chain** | **read the sweep back and refuse to measure if it did not apply** |
| **Trigger still armed when the floor is sampled** | The "noise floor" reads back as the *signal* — clearing MAX HOLD does **not** reset the trigger, so with nothing new crossing it the trace keeps holding the last burst. One T096 run read a floor of **+27.3** this way | `trigger auto` **before** clearing, every time — `arm_hold()` alone is not enough |
| **Wrong DTR polarity for the board class** | Either the board reboots mid-sweep (Espressif native USB) or it is silent and looks like dead hardware (nRF52 TinyUSB). Both are silent failures | take it from `serial_class` in the registry; **refuse to run** if it is absent rather than defaulting — see §8 |
| **Upper-median at even N** | `sorted(v)[len(v)//2]` is the *upper* of the two middles, which leans toward the stray-high captures the gating exists to reject | true median, and an **odd** cycle count so the question cannot arise |
| **Single-sample noise floor** | Floor 50 dB too high; every threshold derived from it is wrong | median of 4 |
| **Ambient traffic attributed to the board** | A level frozen at one value across different tx settings | gated cycles plus median — see §4 |

---

## 4. Why gated cycles and the median

Do **not** arm MAX HOLD, let it accumulate over a window, and read the peak. That captures every burst in the window regardless of who sent it — on a mesh bench, another node's traffic gets attributed to the board under test. That produced a reading frozen at −16.80 dBm across three different tx settings.

Instead, per cycle: **clear the hold → fire ONE commanded burst → read.**

The commanded burst is present in *every* cycle; ambient traffic in only *some*. The **median therefore converges on the commanded signal and rejects the rest** — with no need for a sterile bench.

Other radios on the air are normal and **must not have to be unplugged** to take a measurement.

Report the median. Keep `max` if you like, but it is not the figure of merit.

---

## 5. Instrument resolution — 0.5 dB

Measured from raw trace data (`data 0`): 290 points, gaps only at 0.5 dB and multiples, two distinct fractional parts across the whole trace.

**Board-to-board differences below 0.5 dB are unmeasurable with this instrument.** Two clean runs of the same board at the same level can differ by one step. Do not read exact agreement between boards as the boards being identical — it means they are within half a dB.

The internal amplitude representation is 1/16 dB, which is why `ext_gain -40.2` is actually applied as −40.1875, and why every reading ends in `.30` or `.80`.

---

## 6. Chain

| Element | Value | Basis |
|---|---|---|
| Pad + SMA cable | **39.73 dB** | MEASURED — NanoVNA S21, repeated across two days, 0.25 dB agreement |
| IPEX pigtail | **0.5 dB** | **ESTIMATED** — structurally unmeasurable, see below |
| **Total / `ext_gain`** | **40.2 dB / −40.2** | |
| Error bar | **±0.6 dB** | 0.5 (pad) + ~0.3 (pigtail estimate) |

**Verify the VNA's isolation floor before trusting any high-attenuation measurement.** Measuring 40 dB near the instrument's dynamic-range limit reads *leakage*, not the pad, and always **under-states** attenuation. Ours measured −64.62 dB against the pad's −39.73 — about 25 dB of margin, so it was never floor-limited. Visual confirmation: the pad trace is flat and stable, the isolation trace is pure noise.

**The pigtail cannot be isolated.** The board's only RF port *is* the IPEX connector, so the pigtail is present in every possible configuration and never cancels out of a substitution measurement. It can only ever be an estimate, and the estimate must stay visible rather than buried in an instrument setting.

---

## 7. Validation — and the limits of ours

Measure a board with a **known prior value** taken by an independent method.

**What we actually have is weaker than that, and it should not be described as external validation.** Our check was `rc32-bench-1` at tx 16: **+13.30** on this method against **+13.10** measured earlier — 0.2 dB apart, inside one quantisation step. But the earlier figure came from *our own previous method*, on *our own chain*, at the one level where the old wide-span approach still worked. It is a self-consistency check, not an independent one.

Nothing here has been reproduced on another bench, by another operator, or against a calibrated source. Tracked as [#1009](https://github.com/OffbandMesh/meshcore-firmware/issues/1009), which does **not** close on silence.

**What we can claim:** run-to-run repeatability of **≤0.5 dB**, measured — two complete 15-level passes on ST-P deviated by at most one quantisation step, 11 of 15 levels identical.

Without a genuinely independent check, a self-consistent method can be self-consistently wrong. That is exactly what happened for most of a session.

---

## 8. Serial access — board-class differences

| Board class | DTR | Note |
|---|---|---|
| **ESP32** (S3, C6) | **False** | Asserting DTR **reboots the board** — measured, uptime 119440 ms → 13187 ms. A reboot silently reverts `tempradio`. |
| **nRF52840** | **True** | Its USB CDC gates output on DTR; with DTR deasserted the board is completely silent. |

Opposite requirements. Hold **one** connection for the whole run rather than opening a port per command.

**`tempradio` is a foot-gun.** It changes the live radio params but **not** `_prefs`, so `get radio` keeps reporting the old values while the radio transmits on the new ones. It is RAM-only — a reboot clears it — and on nRF52 nothing clears it until the window expires. A board left on SF12 is invisible to a mesh running SF7 and reports SF7 when asked.

---

## 9. Implementation — run it with this, not a copy of it

```bash
python scripts/rf_sweep.py --board ST-P --levels 5-12,16-22 --sa-port COM5 \
  --topology "<radio> -> pigtail -> 40dB pad -> SMA cable -> tinySA HIGH"
```

**Do not copy this script to make a per-board variant.** That is how this epic accumulated three drifting runners that lost the raw captures for four of six boards ([#1011](https://github.com/OffbandMesh/meshcore-firmware/issues/1011)). Everything that varies is already a flag.

| File | Role |
|---|---|
| `scripts/rf_sweep.py` | the runner — level specs, per-level durable output, run orchestration |
| `scripts/rf_bench.py` | the instrument — `configure()` (readback, raises on mismatch), `gated_measure()`, chain resolution, redaction |
| `scripts/radio_session.py` | the held serial session — `for_serial_class()` **raises rather than defaulting** on DTR polarity |

- `--board` resolves **usb_serial and serial_class** from `hardware-devices.yaml`. Never VID:PID — one Espressif PID covers S3/C3/C6/H2 alike ([#503](https://github.com/OffbandMesh/meshcore-firmware/issues/503)).
- Output is **JSONL, appended and fsync'd per level**, with a header record carrying the settings actually used. A kill at any point leaves every finished level on disk **with its raw per-cycle values**. Results land in `docs/measurements/`.
- `--run-offset N` when appending another pass to an existing file, so two passes cannot both be called "run 2".
- `--deadline` is a runaway guard, not a schedule. Default 150 min; a 15-level 2-run sweep at 11 cycles takes ~75.

74 tests across `scripts/test_rf_bench.py` and `scripts/test_rf_sweep.py`, including one that proves `max` returns a stray value where the median returns the true one, and one that kills a writer process outright and asserts the completed levels survive.

Results: [#963](https://github.com/OffbandMesh/meshcore-firmware/issues/963), and `docs/rf-tx-power-results.md`. Device fault found with this method: [#984](https://github.com/OffbandMesh/meshcore-firmware/issues/984).
