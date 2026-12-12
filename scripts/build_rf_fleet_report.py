#!/usr/bin/env python3
"""Generate the fleet TX-power comparison page from the measurement JSONL.

The board comparison is the deliverable. Photon-1W is in it by owner ruling of
2026-12-11 ("Change Photon-1W to Canonical, held out should no longer be
true."), which ended the ruling of 2026-08-31 that kept it out. It also keeps a
section of its own, because it has two canonical sweeps and an August reference
to set beside each other. Every
figure a board contributed is read from docs/measurements/ at build time where
a machine-readable run exists. The older boards predate the runner and their
figures are transcribed from docs/rf-tx-power-results.md -- those are marked
`doc` in the coverage table so nobody mistakes a transcription for a re-read.

    python scripts/build_rf_fleet_report.py      # writes docs/rf-fleet-report.html
"""
from __future__ import annotations

import datetime
import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
MEAS = ROOT / "docs" / "measurements"
OUT = ROOT / "docs" / "rf-fleet-report.html"

# Categorical slots 1-6 of the validated default palette, in fixed order.
# validate_palette.js: light ALL PASS (contrast WARN -> relief shipped as direct
# labels + table view); dark ALL PASS. Never cycle, never re-order per chart.
# Only boards measured on the CANONICAL method appear in the comparison:
# -9..22 every level, 2 runs, 11 cycles, 3.0 s settle, RBW 100 kHz, repeater,
# on the firmware each run's header records (beta6 for the September four). Everything else is PENDING with no numbers, or sits in the fenced
# historical block. A cell exists only where a run produced it.
# Hues are assigned in fixed order and never cycled or re-ordered per chart.
# These are slots 1-5 of the validated categorical palette (dataviz
# references/palette.md), light and dark columns as published. Re-validated
# 2026-10-09 as a five-colour set on the adjacent pairlist: light passes with
# contrast warnings on three slots (relief = direct labels + the matrix), dark
# passes outright. The earlier four-colour set borrowed two Okabe-Ito hues
# whose dark steps sat outside the dark lightness band; they were replaced by
# the palette's own slots when the fifth board arrived, so the set validates
# whole.
# The MeshSmith Photon-1W is the sixth series, slot 6 (green) of the same
# palette. It was measured on the canonical method on 2026-12-07 and 2026-12-11
# and kept out of the comparison under the owner's ruling of 2026-08-31; the
# owner's ruling of 2026-12-11 put it in. The six-colour set was validated on
# the adjacent pairlist on 2026-12-10 and again on 2026-12-11: light passes with
# contrast warnings on three slots (relief = direct labels + the matrix), dark
# passes outright.
PHOTON = "MeshSmith Photon-1W"

SERIES = [
    ("Heltec V4.3",      "#2a78d6", "#3987e5"),
    ("Heltec T096",      "#eb6834", "#d95926"),
    ("Heltec RCC6",      "#1baf7a", "#199e70"),
    ("Heltec RC32",      "#eda100", "#c98500"),
    ("Heltec V4-R8 SAW", "#e87ba4", "#d55181"),
    (PHOTON,             "#008a17", "#0aac23"),
]

CANON_FILES = {
    "Heltec V4.3":      "heltec-v43-beta6-canonical-20260831.jsonl",
    "Heltec T096":      "heltec-t096-beta6-canonical-20260831.jsonl",
    "Heltec RCC6":      "heltec-rcc6-beta6-canonical-20260901.jsonl",
    "Heltec RC32":      "heltec-rc32-beta6-canonical-20260902.jsonl",
    "Heltec V4-R8 SAW": "hv4-r8-saw-1-e8490b1-canonical-20261009.jsonl",
    PHOTON:             "photon-1w-canonical-20261211.jsonl",
}

# An earlier canonical sweep of a compared board. The newest sweep is the
# board's row and its line on the chart; the earlier one is read by the same
# mechanical check and set beside it in the board's own section, level by level,
# so a repeat sweep adds to the record instead of replacing it.
PRIOR_FILES = {
    PHOTON: "photon-1w-canonical-20261207.jsonl",
}

# Series that are also drawn as rings somewhere on the page (a second run set
# against the first), and so need a ring swatch for that legend.
RINGED = [PHOTON]

# A canonical run that carries a recorded deviation says so in its own Method
# cell and in the status table. The row is not silently promoted or demoted:
# whether it stands is the owner's ruling, recorded on the issue named here.
CANON_NOTES = {
    "Heltec V4-R8 SAW": ("repeat ON for the whole run (setup batch refused, #1347); "
                         "stray bursts explain its single-capture outliers, medians unaffected"),
}

# Why each board is not in the comparison. Stated per board: the reasons differ
# and the difference decides how much bench time each one costs.
PENDING = [
    ("Heltec V4.2",
     "measured on the fabricated 5-12,16-22 spec; never swept below 5 or at 13-15"),
    ("RAK3401",
     "canonical row still owed. The pre-repair row below is on the fabricated "
     "spec; the replacement module read +29.3 dBm at tx 22 on 2026-08-30 but "
     "never a full canonical run. On 2026-10-09 three RAK13302 modules were "
     "measured at tx 18..22 only (owner-specified diagnostic, #1409): +24/+21, "
     "+15 and -7 dBm at tx 22 on a chain the V4-R8 then proved. Needs TWO full "
     "canonical runs -- IN_5V and EXT_5V -- landing as two rows, per owner "
     "requirement 2026-08-31 (see rf-bench-measurement.md, per-board additions)"),
    ("Heltec RC52", "no runner-produced data has ever existed for this board"),
    ("RAK4631", "no runner-produced data has ever existed for this board"),
]

META = {
    "Heltec V4.3":         ("ESP32-S3", "KCT8103L",    "hv4-bench-1"),
    "Heltec V4-R8 SAW":    ("ESP32-S3", "KCT8103L + SAW", "hv4-r8-saw-1"),
    "Heltec T096":         ("nRF52840", "KCT8103L",    "heltec-t096-1"),
    "MeshSmith Photon-1W": ("ESP32-C6", "E22 1W",      "photon-c6"),
    "Heltec V4.2":         ("ESP32-S3", "GC1109",      "ST-P"),
    "RAK3401":             ("nRF52840", "SKY66122 1W", "RAK3401-radio-3"),
    "Heltec RC52":         ("nRF52840", "HT-RA62A",    "-"),
    "Heltec RC32":         ("ESP32-S3", "none",        "rc32-bench-1"),
    "Heltec RCC6":         ("ESP32-C6", "none",        "rcc6-bench-1"),
    "RAK4631":             ("nRF52840", "none",        "-"),
}

# EVERY board stays in the matrix. Rows are UPDATED as boards are re-measured;
# they are never removed. A row whose method is older says so in its own Method
# column and keeps the readings it has -- dropping it loses real data and makes
# the table look like the board does not exist.
#
# Pre-runner readings, transcribed from docs/rf-tx-power-results.md. No recorded
# RBW, cycles, settle, chain or instrument firmware.
PRE_RUNNER = {
    "Heltec RC52": {16: 13.30, 17: 14.80, 18: 14.80, 19: 17.30, 20: 18.30, 21: 19.30, 22: 20.30},
    "RAK4631":     {16: 14.30, 17: 18.30, 18: 18.30, 19: 18.80, 20: 19.30, 21: 20.30, 22: 20.30},
    # Heltec RCC6 (2026-09-01) and Heltec RC32 (2026-09-02) had their
    # pre-runner rows REPLACED by canonical runs, not deleted -- each board
    # keeps its row, it just states a better method now. Both canonical sweeps
    # reproduced the retired figures across the overlap (RCC6 13 of 14, RC32
    # 11 of 14, every miss a single 0.5 dB quantization step), which is what
    # makes the old numbers safe to retire rather than merely outvoted.
}

# Runner-produced but on a level set that is not the canonical one. Read from
# the raw files at build time, same as the canonical rows.
NON_CANON = {
    "Heltec V4.2": ("ST-P-hv42-20260826.jsonl", 3, "5-12,16-22 (fabricated spec)"),
    "RAK3401":     ("rak3401-bench-3-beta6-full-20260830.jsonl", 1, "10-22, pre-PA-swap"),
}

# The Photon's August 2026 readings: full level coverage, but assembled from two
# single-run sweeps. They were its matrix row until the first canonical sweep
# (2026-12-07) replaced them; they stay here as the reference curve in the
# Photon section.
PHOTON_AUG = [("photon-1w-beta6-lowsweep-20260830.jsonl", 1),
              ("photon-1w-beta6-full-postcycle-20260830.jsonl", 1)]

CANON_LO, CANON_HI = -9, 22


def read_curve(name: str, run: int) -> dict[int, float]:
    """One named run, never a blend.

    Boards were swept more than once and the runs differ by up to one
    quantisation step. Taking whichever run happened to be written first mixes
    them, which turns a run-to-run step into an apparent board difference -- the
    exact conflation rf-tx-power-results.md calls out. The run is named here for
    the same reason it is named there.
    """
    out: dict[int, float] = {}
    for line in (MEAS / name).open(encoding="utf-8"):
        d = json.loads(line)
        if (d.get("kind") == "level" and d.get("run") == run
                and d.get("median_dbm") is not None):
            out[d["tx"]] = d["median_dbm"]
    if not out:
        raise SystemExit(f"{name}: no levels for run {run}")
    return out


def collect() -> dict[str, dict]:
    """Both runs per board, and refuse anything that is not the canonical set.

    The build will not place a board in the comparison unless its run covers
    -9..22 in full. That is the mechanical form of the requirement: every board
    measured at the same levels by the same method, or it is not a comparison.
    """
    return {name: _collect_one(name, CANON_FILES[name]) for name, _l, _d in SERIES}


def _collect_one(name: str, filename: str) -> dict:
    runs: dict[int, dict[int, float]] = {}
    fw = "firmware unrecorded"
    for line in (MEAS / filename).open(encoding="utf-8"):
        d = json.loads(line)
        if d.get("kind") == "header":
            # The build stamp the runner read from `version`; a canonical
            # run refuses to start without one (#1035), so this is never
            # inferred.
            fw = ((d.get("build") or {}).get("offband_version")
                  or d.get("firmware") or fw)
        if d.get("kind") == "level" and d.get("median_dbm") is not None:
            runs.setdefault(d["run"], {})[d["tx"]] = d["median_dbm"]
    r1, r2 = runs.get(1, {}), runs.get(2, {})
    # Each run on its own. The union of the two passed a file whose second run
    # stopped early, and the page then said "2 runs" over half a row (Gemini
    # review, 2026-12-11).
    canon = list(range(CANON_LO, CANON_HI + 1))
    for label, run in (("run 1", r1), ("run 2", r2)):
        if sorted(run) != canon:
            raise SystemExit(
                f"{name}: {label} has {len(run)} measured levels, not the "
                f"canonical {CANON_LO}..{CANON_HI} set -- refusing to put a "
                "non-canonical run in the comparison")
    agree = sum(1 for t in r1 if t in r2 and abs(r1[t] - r2[t]) < 0.01)
    dev = max((abs(r1[t] - r2[t]) for t in r1 if t in r2), default=0.0)
    return {"r1": r1, "r2": r2, "agree": agree, "n": len(r1), "dev": dev, "fw": fw,
            "span": max(r1.values()) - min(r1.values()),
            "lo": min(r1.values()), "hi": max(r1.values())}


def read_detail(filename: str) -> dict:
    """Header, per-run floor and trigger, every level record and the summary."""
    out: dict = {"header": {}, "starts": {}, "levels": {}, "summary": {}}
    for line in (MEAS / filename).open(encoding="utf-8"):
        d = json.loads(line)
        kind = d.get("kind")
        if kind == "header":
            out["header"] = d
        elif kind == "run_start":
            out["starts"][d["run"]] = d
        elif kind == "level":
            out["levels"][(d["run"], d["tx"])] = d
        elif kind == "summary":
            out["summary"] = d
    return out


def collect_all() -> list[dict]:
    """Every board, in one list, with whatever data each actually has.

    Rows are updated as boards are re-measured; none is ever dropped. A board
    with older data keeps its readings and states its method, because removing
    the row loses real measurements and reads as though the board does not
    exist.
    """
    rows: list[dict] = []
    canon = collect()
    for name, _l, _d in SERIES:
        d = canon[name]
        method = f"-9..22, 2 runs, {d['fw']}"
        if name in CANON_NOTES:
            method += "; " + CANON_NOTES[name].split(" (")[0]
        rows.append({"name": name, "curve": d["r1"], "r2": d["r2"],
                     "status": "canonical", "method": method})
    for name, (fn, run, method) in NON_CANON.items():
        rows.append({"name": name, "curve": read_curve(fn, run), "r2": None,
                     "status": "old", "method": method})
    for name, curve in PRE_RUNNER.items():
        rows.append({"name": name, "curve": curve, "r2": None, "status": "old",
                     "method": "pre-runner, method unrecorded"})
    return rows


# The right margin holds the direct labels. It is sized for the longest board
# name ("MeshSmith Photon-1W"); the plot itself keeps its 690 px width.
W, H = 904, 430
L, R, T, B = 62, 152, 26, 52
Y0, Y1 = 6.0, 32.0
PW, PH = W - L - R, H - T - B

# The tested set was never swept below tx 5; the preliminary board reaches -9.
# Two x-domains rather than one padded domain, so neither chart shows a wide
# empty margin implying data that was never taken.
X0, X1 = CANON_LO, CANON_HI


def px(tx: float) -> float:
    return L + (tx - X0) * PW / (X1 - X0)


def py(v: float) -> float:
    return T + (Y1 - v) * PH / (Y1 - Y0)


def segments(curve: dict[int, float]) -> list[list[tuple[int, float]]]:
    """Split on gaps so a missing range is drawn as a break, not interpolated."""
    segs: list[list[tuple[int, float]]] = []
    run: list[tuple[int, float]] = []
    for t in sorted(curve):
        if run and t != run[-1][0] + 1:
            segs.append(run)
            run = []
        run.append((t, curve[t]))
    if run:
        segs.append(run)
    return segs


def build_chart(data: dict[str, dict]) -> str:
    parts: list[str] = []
    labels: list[tuple[float, float, int, str]] = []   # (y, x, series index, name)
    for i, (name, _l, _d) in enumerate(SERIES, start=1):
        c = data[name]["r1"]
        pts = " ".join(f"{px(t):.1f},{py(v):.1f}" for t, v in sorted(c.items()))
        parts.append(f'<polyline class="s{i}" points="{pts}"/>')
        last = max(c)
        parts.append(f'<circle class="cap s{i}f" cx="{px(last):.1f}" cy="{py(c[last]):.1f}" r="4"/>')
        labels.append((py(c[last]), px(last), i, name))
    # Two FEM boards end on the same +27.3, so their direct labels would print on
    # top of each other. Labels are placed top-down and pushed apart by one line
    # height; the cap dot stays on the data point, only the text moves.
    MIN_GAP = 13.0
    placed: list[tuple[float, float, int, str]] = []
    for y, x, i, name in sorted(labels):
        if placed and y - placed[-1][0] < MIN_GAP:
            y = placed[-1][0] + MIN_GAP
        placed.append((y, x, i, name))
    for y, x, i, name in placed:
        parts.append(f'<text class="dlab s{i}t" x="{x+9:.1f}" y="{y+4:.1f}">{name}</text>')
    # drive 4 -- where two of the three boards measured so far overshoot
    parts.append(f'<line class="marker" x1="{px(4):.1f}" y1="{T}" x2="{px(4):.1f}" y2="{T+PH}"/>')
    parts.append(f'<text class="marklab" x="{px(4)+5:.1f}" y="{T+13}">drive 4</text>')
    return _svg("chart", "hit", "cross",
                "Conducted output power against commanded tx level for the boards "
                "measured on the canonical method", "".join(parts))


def _svg(svg_id: str, hit_id: str, cross_id: str, label: str, marks: str) -> str:
    """The shared frame: grid, ticks, axis titles, crosshair and hover target."""
    gx = "".join(
        f'<line class="grid" x1="{px(t):.1f}" y1="{T}" x2="{px(t):.1f}" y2="{T+PH}"/>'
        f'<text class="tick" x="{px(t):.1f}" y="{T+PH+18}" text-anchor="middle">{t}</text>'
        for t in range(X0, X1 + 1, 3))
    gy = "".join(
        f'<line class="grid" x1="{L}" y1="{py(v):.1f}" x2="{L+PW}" y2="{py(v):.1f}"/>'
        f'<text class="tick" x="{L-10}" y="{py(v)+4:.1f}" text-anchor="end">{v}</text>'
        for v in range(0, 31, 5))
    return f"""<svg id="{svg_id}" viewBox="0 0 {W} {H}" role="img"
     aria-label="{label}">
  {gx}{gy}
  {marks}
  <line id="{cross_id}" class="cross" x1="0" y1="{T}" x2="0" y2="{T+PH}" style="opacity:0"/>
  <rect id="{hit_id}" x="{L}" y="{T}" width="{PW}" height="{PH}" fill="transparent"/>
  <text class="axis" x="{L+PW/2:.1f}" y="{H-10}" text-anchor="middle">commanded set tx</text>
  <text class="axis" transform="translate(16,{T+PH/2:.1f}) rotate(-90)" text-anchor="middle">dBm at antenna port</text>
</svg>"""


def fmt_tx(t: int) -> str:
    return f"&minus;{-t}" if t < 0 else str(t)


def fmt_db(v: float, nd: int = 2) -> str:
    """Signed, with a real minus sign."""
    return f"{v:+.{nd}f}".replace("-", "&minus;")


def tx_spans(ts) -> str:
    """Levels as text; three or more consecutive levels collapse to 'a to b'."""
    ts = sorted(ts)
    if not ts:
        return "none"
    groups = [[ts[0]]]
    for t in ts[1:]:
        if t == groups[-1][-1] + 1:
            groups[-1].append(t)
        else:
            groups.append([t])
    bits: list[str] = []
    for g in groups:
        if len(g) >= 3:
            bits.append(f"{fmt_tx(g[0])} to {fmt_tx(g[-1])}")
        else:
            bits.extend(fmt_tx(t) for t in g)
    return ", ".join(bits)


def day_label(ts: str) -> str:
    """A sweep's short name, from its own header timestamp (UTC): 'Dec 11'."""
    day = datetime.date.fromisoformat(ts[:10])
    return f"{day:%b} {day.day}"


def photon_section(d: dict, slot: int) -> tuple[str, dict]:
    """The Photon-1W's own section: its newest canonical sweep (the one on the
    comparison chart) against its earlier canonical sweep and its August sweeps.

    Every figure and every claim in this section is computed here from the
    measurement files. Where a sentence states something a sweep must have got
    right (no lost capture, no reset, no method deviation), the build stops
    instead of printing it if the file says otherwise.
    """
    name = PHOTON
    fn, pfn = CANON_FILES[name], PRIOR_FILES[name]
    r1, r2 = d["r1"], d["r2"]
    levels = list(range(CANON_LO, CANON_HI + 1))
    n_reads = 2 * len(levels)
    aug: dict[int, float] = {}
    for afn, run in PHOTON_AUG:
        aug.update(read_curve(afn, run))
    if sorted(aug) != levels:
        raise SystemExit(f"{name}: the August sweeps do not cover {CANON_LO}..{CANON_HI}")

    def checked(filename: str) -> dict:
        """Read a sweep and stop the build unless it is whole and clean."""
        out = read_detail(filename)
        h, s = out["header"], out["summary"]
        whole = len(out["levels"]) == n_reads and all(
            rec["n"] == h["cycles"] and not rec.get("stale") and not rec.get("send_failed")
            and not rec.get("peak_failed") and not rec.get("base_failed")
            for rec in out["levels"].values())
        if not whole:
            raise SystemExit(f"{filename}: not every level kept all {h['cycles']} captures")
        if (h.get("method_deviation") is not None or s.get("reset_detected")
                or s.get("teardown_errors") or s.get("runs_completed") != 2):
            raise SystemExit(
                f"{filename}: deviation, reset, teardown error or missing run on record")
        return out

    det, pdet = checked(fn), checked(pfn)
    hdr, starts, lv = det["header"], det["starts"], det["levels"]
    phdr, pstarts, plv = pdet["header"], pdet["starts"], pdet["levels"]
    cycles = hdr["cycles"]
    lab, plab = day_label(hdr["ts"]), day_label(phdr["ts"])
    if lab == plab or hdr["ts"] <= phdr["ts"]:
        raise SystemExit(f"{name}: {fn} is not the later of the two canonical sweeps")
    # The earlier sweep's medians, through the same canonical-set check.
    prior = _collect_one(name, pfn)
    p1, p2 = prior["r1"], prior["r2"]
    ptop = max(p1.values())
    same_fw = hdr["firmware"] == phdr["firmware"]
    all4 = [t for t in levels
            if max(r1[t], r2[t], p1[t], p2[t]) - min(r1[t], r2[t], p1[t], p2[t]) < 0.01]
    cross = {t: max(abs(a - b) for a in (r1[t], r2[t]) for b in (p1[t], p2[t]))
             for t in levels}
    cross_db, cross_tx = max((v, t) for t, v in cross.items())
    over1 = [t for t in levels if cross[t] > 1.01]

    top = max(r1.values())
    top_lv = [t for t in levels if abs(r1[t] - top) < 0.01 and abs(r2[t] - top) < 0.01]
    same1 = [t for t in levels if abs(r1[t] - aug[t]) < 0.01]
    same2 = [t for t in levels if abs(r2[t] - aug[t]) < 0.01]
    gaps = sorted(((max(abs(r1[t] - aug[t]), abs(r2[t] - aug[t])), t) for t in levels),
                  reverse=True)
    (worst_db, worst_tx), next_db = gaps[0], gaps[1][0]
    ident_from = CANON_HI + 1
    for t in reversed(levels):
        if abs(r1[t] - r2[t]) >= 0.01:
            break
        ident_from = t

    def back(c: dict[int, float]) -> list[int]:
        return [t for t in levels[1:] if c[t] < c[t - 1] - 0.01]

    b1, b2, ba = back(r1), back(r2), back(aug)
    both = [t for t in b1 if t in b2]
    one = sorted(set(b1) ^ set(b2))
    steps = "; ".join(
        f"tx {fmt_tx(t)} ({fmt_db(r1[t] - r1[t - 1])} and {fmt_db(r2[t] - r2[t - 1])}&nbsp;dB)"
        for t in sorted(both, key=lambda t: r1[t] - r1[t - 1]))
    one_txt = f" One run only does so at tx {tx_spans(one)}." if one else ""
    aug_txt = ("August did so at the same levels." if sorted(ba) == sorted(both)
               else f"August did so at tx {tx_spans(ba)}.")
    pboth = [t for t in back(p1) if t in back(p2)]
    prior_back_txt = (f"Both runs of the {plab} sweep did so at the same levels."
                      if sorted(pboth) == sorted(both)
                      else f"Both runs of the {plab} sweep did so at tx {tx_spans(pboth)}.")

    # The run-start floor read: name whichever run read higher, never assume.
    hi_run = 1 if starts[1]["floor_dbm"] >= starts[2]["floor_dbm"] else 2
    sh, sl = starts[hi_run], starts[3 - hi_run]
    low_hi = min((r1 if hi_run == 1 else r2).values())
    samples = ", ".join(fmt_db(v, 1) for v in sh["floor_samples"])
    cont = {run: [t for t in levels if lv[(run, t)].get("contested")] for run in (1, 2)}
    n_cont = len(cont[1]) + len(cont[2])
    lone = n_cont > 0 and all(
        sum(1 for v in lv[(run, t)]["values"]
            if abs(v - lv[(run, t)]["median_dbm"]) >= 2.0) == 1
        for run in (1, 2) for t in cont[run])
    lone_txt = (f" In each of them exactly one capture of the {cycles} sits 2&nbsp;dB or more "
                "from the median." if lone else "")
    widest = max(rec["spread_db"] for rec in lv.values())
    if n_cont:
        cont_txt = (f"{n_cont} of the {n_reads} level reads carry the runner's "
                    "<code>contested</code> flag, its marker for a wide spread between "
                    f"captures: run 1 at tx {tx_spans(cont[1])}; run 2 at tx "
                    f"{tx_spans(cont[2])}.{lone_txt} The figures on this page are medians.")
    else:
        cont_txt = (f"None of the {n_reads} level reads carries the runner's "
                    "<code>contested</code> flag, its marker for a wide spread between "
                    f"captures. The widest spread at any level is {widest:.2f}&nbsp;dB.")
    pn_cont = sum(1 for rec in plv.values() if rec.get("contested"))
    prior_txt = (f"The {plab} sweep carried that flag on {pn_cont} of its {n_reads} reads, and "
                 f"its run-start floor reads were {fmt_db(pstarts[1]['floor_dbm'])} and "
                 f"{fmt_db(pstarts[2]['floor_dbm'])}&nbsp;dBm.")

    # Marks, bottom to top: August reference, run 1 line, run 2 rings.
    def pts(c: dict[int, float]) -> str:
        return " ".join(f"{px(t):.1f},{py(v):.1f}" for t, v in sorted(c.items()))

    marks = [f'<polyline class="saug" points="{pts(aug)}"/>',
             f'<polyline class="s{slot}" points="{pts(r1)}"/>']
    marks += [f'<circle class="ring s{slot}" cx="{px(t):.1f}" cy="{py(v):.1f}" r="4"/>'
              for t, v in sorted(r2.items())]
    last = max(r1)
    marks.append(f'<text class="dlab ink" x="{px(last)+12:.1f}" y="{py(r1[last])+4:.1f}">'
                 f'{fmt_db(r1[last])}</text>')
    marks.append(f'<line class="marker" x1="{px(4):.1f}" y1="{T}" x2="{px(4):.1f}" y2="{T+PH}"/>')
    marks.append(f'<text class="marklab" x="{px(4)+5:.1f}" y="{T+13}">drive 4</text>')
    chart = _svg("pchart", "phit", "pcross",
                 "Conducted output power against commanded tx level for the MeshSmith "
                 f"Photon-1W: both runs of the {hdr['ts'][:10]} sweep and the August 2026 "
                 "sweeps",
                 "".join(marks))

    def differs(t: int) -> bool:
        vals = (aug[t], p1[t], p2[t], r1[t], r2[t])
        return max(vals) - min(vals) >= 0.01

    diff_lv = [t for t in levels if differs(t)]
    diff_rows = "".join(
        f"<tr><th scope='row' class='num'>{fmt_tx(t)}</th><td class='num'>{fmt_db(aug[t])}</td>"
        f"<td class='num'>{fmt_db(p1[t])}</td><td class='num'>{fmt_db(p2[t])}</td>"
        f"<td class='num'>{fmt_db(r1[t])}</td><td class='num'>{fmt_db(r2[t])}</td></tr>"
        for t in diff_lv)

    rp = hdr["radio_parsed"]
    day, pday = hdr["ts"][:10], phdr["ts"][:10]
    fw_txt = ("on the same firmware" if same_fw
              else f"on Offband <code>{phdr['firmware']}</code>")
    peak_txt = ("Its peak is the same figure." if abs(ptop - top) < 0.01
                else f"Its peak was {fmt_db(ptop)}&nbsp;dBm.")
    over_txt = (f" It is above 1.00&nbsp;dB at tx {tx_spans(over1)}, and at no other level."
                if over1 else "")
    if sh["floor_dbm"] - sl["floor_dbm"] >= 3.0:
        floor_txt = (
            f"Run {hi_run}'s noise-floor read returned {fmt_db(sh['floor_dbm'])}&nbsp;dBm "
            f"against run {3 - hi_run}'s {fmt_db(sl['floor_dbm'])}, which put its capture "
            f"trigger at {fmt_db(sh['trigger_dbm'], 1)}&nbsp;dBm against "
            f"{fmt_db(sl['trigger_dbm'], 1)}. The four samples behind that read are {samples}"
            f"&nbsp;dBm. The lowest run-{hi_run} median, {fmt_db(low_hi)}&nbsp;dBm, sits "
            f"{low_hi - sh['trigger_dbm']:.1f}&nbsp;dB above that trigger, and no capture was "
            "lost. The cause of the higher floor read is not established.")
    else:
        floor_txt = (
            f"The two run-start noise-floor reads are {fmt_db(starts[1]['floor_dbm'])} and "
            f"{fmt_db(starts[2]['floor_dbm'])}&nbsp;dBm.")
    html = f"""<section id="photon-1w">
  <h2>MeshSmith Photon-1W &mdash; two canonical sweeps and the August reference</h2>
  <p>Measured {day} on Offband <code>{hdr["firmware"]}</code> as the board sat, not flashed:
  tx &minus;9 to 22, {hdr["runs"]} runs, {cycles} captures per level, {hdr["settle_s"]}&nbsp;s
  settle, no method deviation on record and no device reset during the sweep. All {n_reads}
  level reads kept every capture. This is the board's second sweep on the canonical method; the
  first, on {pday} {fw_txt}, is set beside it below.</p>
  <p>It is <strong>on the comparison chart above</strong>, drawn from run 1 of this sweep, by the
  owner's ruling of 2026-12-11. From 2026-08-31 until that ruling it was kept out of the tested
  comparison. <a href="https://github.com/OffbandMesh/meshcore-firmware/issues/1021">#1021</a>,
  the issue about its power dial, is still open. Its row in the full matrix carries this sweep,
  the most recent.</p>
  <figure>
    {chart}
    <div class="legend">
      <span class='lg'><i class='key k{slot}'></i>{lab} run 1</span>
      <span class='lg'><i class='key dot k{slot}r'></i>{lab} run 2</span>
      <span class='lg'><i class='key kaug'></i>August 2026<span class='sub'>two single-run sweeps, beta6</span></span>
    </div>
    <figcaption>MeshSmith Photon-1W only. Median of {cycles} gated single-burst captures per
    level, SF{rp["sf"]} / BW&nbsp;{rp["bw_khz"]}&nbsp;kHz / CR&nbsp;4:{rp["cr"]} at
    {rp["freq_mhz"]}&nbsp;MHz. The line is {lab} run 1, the rings are {lab} run 2, the
    dashed line is August. The {plab} sweep is in the table below, not on the chart. Hover for
    values.</figcaption>
  </figure>
  <ul>
    <li><strong>Peak {fmt_db(top)}&nbsp;dBm at tx {tx_spans(top_lv)}, in both runs.</strong></li>
    <li><strong>Against the {plab} sweep:</strong> all four runs read the same figure at
    {len(all4)} of {len(levels)} levels. {peak_txt} The largest difference between a run of one
    sweep and a run of the other is {cross_db:.2f}&nbsp;dB, at tx {fmt_tx(cross_tx)}.{over_txt}</li>
    <li>Run 1 reads exactly the August figure at {len(same1)} of {len(levels)} levels and run 2
    at {len(same2)}. The largest difference from August is {worst_db:.2f}&nbsp;dB, at tx
    {fmt_tx(worst_tx)}: {fmt_db(r1[worst_tx])} and {fmt_db(r2[worst_tx])} in this sweep,
    {fmt_db(p1[worst_tx])} and {fmt_db(p2[worst_tx])} on {plab}, against
    {fmt_db(aug[worst_tx])} in August. No other level of this sweep differs from August by more
    than {next_db:.2f}&nbsp;dB. The cause of the tx {fmt_tx(worst_tx)} difference has not been
    investigated.</li>
    <li>The two runs of this sweep are identical at {d["agree"]} of {d["n"]} levels, and at
    every level from tx {fmt_tx(ident_from)} up. The largest run-to-run difference is
    {d["dev"]:.2f}&nbsp;dB.</li>
    <li>Both runs read lower than the level beneath them at {steps}.{one_txt}
    {prior_back_txt} {aug_txt}</li>
  </ul>
  <h3>Levels where any of the five curves differs</h3>
  <table class="mini tight"><thead><tr><th class="num">tx</th><th class="num">August</th>
  <th class="num">{plab} run 1</th><th class="num">{plab} run 2</th>
  <th class="num">{lab} run 1</th><th class="num">{lab} run 2</th></tr></thead>
  <tbody>{diff_rows}</tbody></table>
  <p class="note">The other {len(levels) - len(diff_lv)} of {len(levels)} levels read the same
  in all five and are in the matrix below.</p>
  <div class="panel">
    <h3>Caveats on this sweep</h3>
    <p>{floor_txt}</p>
    <p>{cont_txt}</p>
    <p>{prior_txt}</p>
    <p>No reference board was measured in this session, so absolute dBm carries the same caveat
    as the rest of this page.</p>
  </div>
  <p class="sub">Data: <code>docs/measurements/{fn}</code>. Earlier canonical sweep:
  <code>{pfn}</code>. August reference:
  {" and ".join(f"<code>{afn}</code>" for afn, _r in PHOTON_AUG)}.</p>
</section>"""
    curves = {f"{lab} run 1": {str(k): v for k, v in r1.items()},
              f"{lab} run 2": {str(k): v for k, v in r2.items()},
              "August 2026": {str(k): v for k, v in aug.items()}}
    return html, curves


PILL = {"canonical": ("ok", "canonical"),
        "old":       ("wait", "old method")}


def matrix(rows_in: list[dict]) -> str:
    """EVERY board, every level it has. Rows are updated, never removed.

    A blank cell means that level was not swept on that board -- not zero, not
    unknown-but-probably. The Method column says how each row was measured, so
    a canonical row and an old-method row can sit in the same table without
    either being mistaken for the other.
    """
    txs = list(range(X0, X1 + 1))
    head = "".join(f"<th class='num'>{t}</th>" for t in txs)
    key_of = {n: f"k{i}" for i, (n, _l, _d) in enumerate(SERIES, start=1)}
    out = []
    for r in rows_in:
        name = r["name"]
        si, fem, _u = META[name]
        cls, label = PILL[r["status"]]
        swatch = key_of.get(name, "blank")
        c = r["curve"]
        tds = "".join(f"<td class='num'>{c[t]:+.2f}</td>" if t in c
                      else "<td class='na'>&middot;</td>" for t in txs)
        # c1..c4 mark the FROZEN columns. Explicit classes rather than
        # nth-child: the run-2 rows below have a different cell makeup (three
        # empty <td> where the main row has content), so a positional selector
        # would drift between them.
        out.append(f"<tr><th scope='row' class='c1'><i class='key {swatch}'></i>{name}</th>"
                   f"<td class='sub c2'>{si}</td><td class='sub c3'>{fem}</td>"
                   f"<td class='c4'><span class='pill {cls}'>{label}</span></td>"
                   f"<td class='sub'>{r['method']}</td>{tds}</tr>")
        if r["r2"]:
            c2 = r["r2"]
            tds2 = "".join(f"<td class='num'>{c2[t]:+.2f}</td>" if t in c2
                           else "<td class='na'>&middot;</td>" for t in txs)
            out.append("<tr class='r2'><th scope='row' class='c1'>"
                       "<i class='key blank'></i>"
                       "<span class='sub'>run 2</span></th><td class='c2'></td>"
                       "<td class='c3'></td>"
                       f"<td class='c4'></td><td class='sub'>repeatability check</td>{tds2}</tr>")
    return (f"<thead><tr><th class='c1'>Board</th><th class='c2'>Silicon</th>"
            f"<th class='c3'>FEM</th><th class='c4'>Status</th>"
            f"<th>Method</th>{head}</tr></thead><tbody>{''.join(out)}</tbody>")


def status_table(rows_in: list[dict], data: dict[str, dict]) -> str:
    """What each row still needs before it counts as canonical."""
    out = []
    key_of = {n: f"k{i}" for i, (n, _l, _d) in enumerate(SERIES, start=1)}
    detail = dict(PENDING)
    for r in rows_in:
        name = r["name"]
        si, fem, _u = META[name]
        cls, label = PILL[r["status"]]
        swatch = key_of.get(name, "blank")
        if r["status"] == "canonical":
            d = data[name]
            why = (f"{d['agree']}/{d['n']} levels identical between runs, max "
                   f"{d['dev']:.2f} dB; span {d['span']:.2f} dB "
                   f"({d['lo']:+.2f} to {d['hi']:+.2f})")
            if name in CANON_NOTES:
                why += (f". Deviation on record: {CANON_NOTES[name]} -- owner ruling "
                        "owed on whether the row stands")
        else:
            why = detail.get(name, "needs a canonical -9..22 run")
        out.append(f"<tr><th scope='row'><i class='key {swatch}'></i>{name}</th>"
                   f"<td class='sub'>{si}</td><td class='sub'>{fem}</td>"
                   f"<td><span class='pill {cls}'>{label}</span></td>"
                   f"<td class='sub'>{why}</td></tr>")
    return ("<thead><tr><th>Board</th><th>Silicon</th><th>FEM</th><th>Status</th>"
            f"<th>What it needs</th></tr></thead><tbody>{''.join(out)}</tbody>")


def historical_table() -> str:
    txs = list(range(16, 23))
    head = "".join(f"<th class='num'>{t}</th>" for t in txs)
    rows = []
    for name, c in HISTORICAL.items():
        si, fem, _u = META[name]
        tds = "".join(f"<td class='num'>{c[t]:+.2f}</td>" for t in txs)
        rows.append(f"<tr><th scope='row'>{name}</th><td class='sub'>{si}</td>"
                    f"<td class='sub'>{fem}</td>{tds}</tr>")
    return (f"<thead><tr><th>Board</th><th>Silicon</th><th>FEM</th>{head}</tr></thead>"
            f"<tbody>{''.join(rows)}</tbody>")


def main() -> None:
    data = collect()
    rows_all = collect_all()
    # Every board has one hue wherever it is drawn: its slot in SERIES.
    slot_of = {n: i for i, (n, _l, _d) in enumerate(SERIES, start=1)}
    ringed = [(slot_of[n], l, d) for n, l, d in SERIES if n in RINGED]
    photon_slot = slot_of[PHOTON]
    # Two families of class, because SVG and HTML colour through different
    # properties:
    #   .s* / .s*f / .s*t  -> SVG marks     (stroke / fill)
    #   .k*                -> HTML swatches (background)
    #   .k*r               -> HTML ring swatch, for a series drawn as rings
    # `fill` does nothing on an HTML <i>, so the legend, the table row keys and
    # the tooltip need background rules of their own or they render invisible
    # while the chart itself looks correct.
    series_css_l = "".join(
        f".s{i}{{stroke:{l}}} .s{i}f{{fill:{l}}} .s{i}t{{fill:{l}}} .k{i}{{background:{l}}}\n"
        for i, (_n, l, _d) in enumerate(SERIES, start=1))
    series_css_l += "".join(
        f".k{i}r{{background:transparent;border:2px solid {l}}}\n"
        for i, l, _d in ringed)

    # Fully-qualified descendant selectors rather than CSS nesting: a bare
    # `.s1 {}` nested inside a `:root[...]` block relies on native nesting and
    # silently does nothing where that is unsupported, which would render the
    # dark chart with the light palette's strokes.
    def dark_rules(scope: str) -> str:
        return "".join(
            f"{scope} .s{i}{{stroke:{d}}} {scope} .s{i}f{{fill:{d}}} "
            f"{scope} .s{i}t{{fill:{d}}} {scope} .k{i}{{background:{d}}}\n"
            for i, (_n, _l, d) in enumerate(SERIES, start=1)) + "".join(
            f"{scope} .k{i}r{{border-color:{d}}}\n"
            for i, _l, d in ringed)

    series_css_media = dark_rules(':root:not([data-theme="light"])')
    series_css_stamp = dark_rules(':root[data-theme="dark"]')
    legend = "".join(
        f"<span class='lg'><i class='key k{i}'></i>{n}"
        f"<span class='sub'>{META[n][1]}</span></span>"
        for i, (n, _l, _d) in enumerate(SERIES, start=1))

    ph = data[PHOTON]
    photon_html, photon_curves = photon_section(ph, photon_slot)
    geom = {"L": L, "T": T, "PW": PW, "PH": PH, "X0": X0, "X1": X1, "W": W}
    # One entry per chart on the page; the hover script wires each the same way.
    payload = json.dumps([
        {"svg": "chart", "hit": "hit", "cross": "cross",
         "series": [n for n, _l, _d in SERIES],
         "keys": [f"k{i}" for i in range(1, len(SERIES) + 1)],
         "curves": {n: {str(k): v for k, v in data[n]["r1"].items()}
                    for n, _l, _d in SERIES},
         "geom": geom},
        {"svg": "pchart", "hit": "phit", "cross": "pcross",
         "series": list(photon_curves),
         "keys": [f"k{photon_slot}", f"dot k{photon_slot}r", "kaug"],
         "curves": photon_curves,
         "geom": geom},
    ])
    done, waiting = len(SERIES), len(PENDING)
    total = done + waiting
    # Run-to-run difference at the bottom two levels, every compared board, from
    # the files. The panel's rows and its one-sentence claim are both built from
    # this, and the build stops if the files stop supporting the claim. Four of
    # these rows were typed-in numbers and only the Photon-1W was checked
    # (Gemini review, 2026-12-11).
    panel_order = ["Heltec T096", "Heltec V4.3", "Heltec RC32", "Heltec RCC6",
                   "Heltec V4-R8 SAW", PHOTON]
    if sorted(panel_order) != sorted(n for n, _l, _d in SERIES):
        raise SystemExit("the -9/-8 panel does not list exactly the compared boards")
    panel = {n: (abs(data[n]["r1"][-9] - data[n]["r2"][-9]),
                 abs(data[n]["r1"][-8] - data[n]["r2"][-8])) for n in panel_order}
    over = [(n, t) for n in panel_order for t, v in zip((-9, -8), panel[n]) if v > 0.51]
    if over != [("Heltec T096", -9)]:
        raise SystemExit("the -9/-8 panel says only Heltec T096 exceeds one step, and "
                         f"only at -9; the files say {over}")
    panel_rows = "\n".join(
        f'    <tr><th scope="row">{n}</th><td class="num">{d9:.2f}</td>'
        f'<td class="num">{d8:.2f}</td></tr>' for n, (d9, d8) in panel.items())

    # The Photon-1W against the other compared boards, run 1 of each: the curves
    # the chart draws. Each sentence built from these is checked here first, and
    # the build stops instead of printing one the files do not support.
    levels = list(range(CANON_LO, CANON_HI + 1))
    others = [n for n, _l, _d in SERIES if n != PHOTON]
    ph_r1, ph_r2 = ph["r1"], ph["r2"]
    margin = {t: ph_r1[t] - max(data[n]["r1"][t] for n in others) for t in levels}
    m_lo, m_hi = min(margin.values()), max(margin.values())
    if m_lo <= 0:
        raise SystemExit(f"{PHOTON}: not the highest run-1 curve at every level; the "
                         "comparison paragraph says it is")
    m_lo_tx = [t for t in levels if abs(margin[t] - m_lo) < 0.01]
    m_hi_tx = [t for t in levels if abs(margin[t] - m_hi) < 0.01]
    ph_top = max(ph_r1.values())
    next_top = max(max(data[n]["r1"].values()) for n in others)
    ph_flat_from = CANON_HI + 1
    for t in reversed(levels):
        if min(ph_r1[t], ph_r2[t]) < ph_top - 1.0 - 0.001:
            break
        ph_flat_from = t
    if not ph_r1[5] < ph_r1[4] - 0.01:
        raise SystemExit(f"{PHOTON}: run 1 does not fall back at drive 5; the drive-4 "
                         "sentence says it does")
    ph_dev_tx = [t for t in levels if abs(abs(ph_r1[t] - ph_r2[t]) - ph["dev"]) < 0.01]
    ph_day = datetime.date.fromisoformat(
        read_detail(CANON_FILES[PHOTON])["header"]["ts"][:10]).isoformat()

    status_html = status_table(rows_all, data)

    html = f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Offband Radio TX Power</title>
<meta name="claude:search" content="Offband's RF bench report of conducted transmit power for LoRa mesh radio boards, measured level by level from tx -9 to 22. A line chart compares the boards measured on the canonical method, a full matrix lists every board at every level it was swept, and a separate section covers the MeshSmith Photon-1W. Also called the fleet TX power report or the radio table.">
<link rel="preconnect" href="https://fonts.googleapis.com">
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Archivo:wght@500;600;700&family=IBM+Plex+Mono:wght@400;500;600&family=Source+Serif+4:opsz,wght@8..60,400;8..60,600&display=swap">
<style>
:root {{
  --ground:#F2F5F6; --surface:#FCFCFB; --sunk:#E8EDEF;
  --ink:#0F1519; --ink-2:#3C4A51; --muted:#66757C; --rule:#D2DBDE;
  --accent:#1B6C87; --accent-soft:#D9E9EF; --band:#9AA8AE;
  --bad:#A2332C; --bad-soft:#F5E2E0; --warn:#8A5E12; --warn-soft:#F6EEDC;
  --ok:#2C6B4E; --ok-soft:#DCEBE3;
  --shadow:0 1px 2px rgba(15,21,25,.06),0 8px 24px -16px rgba(15,21,25,.26);
}}
{series_css_l}
@media (prefers-color-scheme: dark) {{
  :root:not([data-theme="light"]) {{
    --ground:#0C1114; --surface:#1A1A19; --sunk:#141B1F;
    --ink:#E4EDF0; --ink-2:#B3C2C8; --muted:#82969E; --rule:#26343A;
    --accent:#59B6D4; --accent-soft:#16323D; --band:#5C6B72;
    --bad:#E4837A; --bad-soft:#341E1C; --warn:#D7A748; --warn-soft:#2E2611;
    --ok:#7FBE9C; --ok-soft:#16281F;
    --shadow:0 1px 2px rgba(0,0,0,.5),0 10px 30px -18px rgba(0,0,0,.85);
  }}
}}
{series_css_media}
:root[data-theme="dark"] {{
  --ground:#0C1114; --surface:#1A1A19; --sunk:#141B1F;
  --ink:#E4EDF0; --ink-2:#B3C2C8; --muted:#82969E; --rule:#26343A;
  --accent:#59B6D4; --accent-soft:#16323D; --band:#5C6B72;
  --bad:#E4837A; --bad-soft:#341E1C; --warn:#D7A748; --warn-soft:#2E2611;
  --ok:#7FBE9C; --ok-soft:#16281F;
  --shadow:0 1px 2px rgba(0,0,0,.5),0 10px 30px -18px rgba(0,0,0,.85);
}}
{series_css_stamp}
*{{box-sizing:border-box}}
body{{margin:0;background:var(--ground);color:var(--ink);
  font-family:"Source Serif 4",Georgia,serif;font-size:17px;line-height:1.6;-webkit-font-smoothing:antialiased}}
.wrap{{max-width:66rem;margin:0 auto;padding:clamp(1.5rem,4vw,3.25rem) clamp(1rem,4vw,2rem) 5rem;
  display:flex;flex-direction:column;gap:2.25rem}}
h1,h2,h3{{font-family:Archivo,"Helvetica Neue",Arial,sans-serif;text-wrap:balance;margin:0;line-height:1.15}}
h1{{font-size:clamp(2rem,5vw,3rem);font-weight:700;letter-spacing:-.02em}}
h2{{font-size:1.45rem;font-weight:600;letter-spacing:-.01em;padding-bottom:.5rem;border-bottom:2px solid var(--rule)}}
h3{{font-size:1rem;font-weight:600;color:var(--ink-2)}}
p{{margin:0;max-width:66ch}}
section{{display:flex;flex-direction:column;gap:1rem}}
.mono,.num{{font-family:"IBM Plex Mono",ui-monospace,Menlo,monospace;font-variant-numeric:tabular-nums}}
.eyebrow{{font-family:"IBM Plex Mono",monospace;font-size:.72rem;letter-spacing:.14em;
  text-transform:uppercase;color:var(--muted)}}
.lede{{font-size:1.18rem;color:var(--ink-2);max-width:62ch}}
figure{{margin:0;background:var(--surface);border:1px solid var(--rule);border-radius:6px;
  padding:1rem 1rem .75rem;box-shadow:var(--shadow);overflow-x:auto}}
figcaption{{font-size:.85rem;color:var(--muted);margin-top:.5rem;max-width:70ch}}
svg{{display:block;width:100%;min-width:44rem;height:auto}}
.grid{{stroke:var(--rule);stroke-width:1}}
.tick,.axis{{font-family:"IBM Plex Mono",monospace;fill:var(--muted);font-size:11px}}
.axis{{font-size:12px}}
polyline[class^=s]{{fill:none;stroke-width:2;stroke-linejoin:round;stroke-linecap:round}}
.dlab{{font-family:Archivo,sans-serif;font-size:12px;font-weight:600}}
.dlab.ink{{fill:var(--ink)}}
polyline.saug{{stroke:var(--muted);stroke-width:1.5;stroke-dasharray:5 4}}
.ring{{fill:var(--surface);stroke-width:1.5}}
.cap{{stroke:var(--surface);stroke-width:2}}
.cross{{stroke:var(--ink-2);stroke-width:1;stroke-dasharray:3 3}}
.marker{{stroke:var(--warn);stroke-width:1;stroke-dasharray:4 3;opacity:.8}}
.marklab{{font-family:"IBM Plex Mono",monospace;font-size:10px;fill:var(--warn)}}
.stats{{display:grid;grid-template-columns:repeat(auto-fit,minmax(10rem,1fr));gap:1px;
  background:var(--rule);border:1px solid var(--rule);border-radius:6px;overflow:hidden}}
.stat{{background:var(--surface);padding:.9rem 1.1rem;display:flex;flex-direction:column;gap:.25rem}}
.stat .v{{font-family:"IBM Plex Mono",monospace;font-size:1.5rem;font-weight:600;
  font-variant-numeric:tabular-nums;letter-spacing:-.02em}}
.stat .k{{font-family:"IBM Plex Mono",monospace;font-size:.66rem;letter-spacing:.1em;
  text-transform:uppercase;color:var(--muted)}}
.hist{{border:1px dashed var(--rule);border-radius:7px;padding:1.1rem;
  display:flex;flex-direction:column;gap:.9rem;background:var(--sunk)}}
.legend{{display:flex;flex-wrap:wrap;gap:.35rem 1.1rem;padding-top:.4rem}}
.lg{{display:inline-flex;align-items:center;gap:.4rem;font-family:Archivo,sans-serif;
  font-size:.82rem;font-weight:600}}
.lg .sub{{font-weight:400}}
.key{{width:11px;height:11px;border-radius:2px;display:inline-block;flex:0 0 auto}}
.key.blank{{background:transparent;border:1px dashed var(--rule)}}
.key.dot{{border-radius:50%}}
.key.kaug{{width:18px;height:0;border-top:2px dashed var(--muted);border-radius:0;background:none}}
#tip{{position:fixed;pointer-events:none;opacity:0;transition:opacity .1s;z-index:9;
  background:var(--surface);border:1px solid var(--rule);border-radius:5px;padding:.55rem .7rem;
  box-shadow:var(--shadow);font-family:"IBM Plex Mono",monospace;font-size:.76rem;
  font-variant-numeric:tabular-nums;line-height:1.5;color:var(--ink)}}
#tip b{{font-family:Archivo,sans-serif;font-size:.78rem;display:block;margin-bottom:.3rem;
  color:var(--muted);letter-spacing:.06em;text-transform:uppercase}}
#tip .r{{display:flex;align-items:center;gap:.45rem;justify-content:space-between}}
#tip .r span:first-child{{display:flex;align-items:center;gap:.4rem}}
.scroll{{overflow-x:auto;border:1px solid var(--rule);border-radius:6px;background:var(--surface);
  box-shadow:var(--shadow)}}
/* FROZEN PANES -- the matrix only.
   `overflow-x:auto` computes overflow-y to `auto` as well, which makes .scroll
   the nearest scrolling ancestor. A sticky header therefore sticks to THIS box,
   not the page -- and with no height limit the box never scrolls vertically, so
   `top:0` would do nothing. Giving it a max-height is what makes the sticky
   header actually work; without it the column freeze works and the header does
   not. */
.scroll.frozen{{max-height:78vh;overflow:auto}}
/* border-collapse:collapse drops the borders of sticky cells while scrolling in
   several browsers, because collapsed borders belong to the table, not the cell.
   separate + zero spacing looks identical here (only border-bottom is set, so
   nothing doubles) and keeps the rules attached to the cells that carry them. */
table.matrix{{border-collapse:separate;border-spacing:0}}
/* Sticky cells need an opaque ground or the scrolled numbers pass under them. */
table.matrix tbody th,table.matrix tbody td{{background:var(--surface)}}
table.matrix thead th{{position:sticky;top:0;z-index:2}}
table.matrix .c1,table.matrix .c2,table.matrix .c3,table.matrix .c4{{position:sticky}}
table.matrix tbody .c1,table.matrix tbody .c2,
table.matrix tbody .c3,table.matrix tbody .c4{{z-index:1}}
/* The four corner cells are sticky on BOTH axes and must outrank either alone. */
table.matrix thead .c1,table.matrix thead .c2,
table.matrix thead .c3,table.matrix thead .c4{{z-index:3}}
/* Widths are fixed because `left` offsets are their running total. */
table.matrix .c1{{left:0;width:186px;min-width:186px}}
table.matrix .c2{{left:186px;width:88px;min-width:88px}}
table.matrix .c3{{left:274px;width:104px;min-width:104px}}
table.matrix .c4{{left:378px;width:96px;min-width:96px;
  box-shadow:1px 0 0 var(--rule)}}
table{{border-collapse:collapse;width:100%;font-size:.84rem}}
th,td{{padding:.4rem .6rem;text-align:left;border-bottom:1px solid var(--rule);white-space:nowrap}}
thead th{{font-family:"IBM Plex Mono",monospace;font-size:.68rem;letter-spacing:.07em;
  text-transform:uppercase;color:var(--muted);background:var(--sunk)}}
tbody tr:last-child>*{{border-bottom:none}}
.num{{text-align:right}}
/* A table cell must stay a table cell. `display:flex` here took the row header
   out of the table's column model, so the Board column no longer shared a box
   model with its own <th> in the thead and the first column sat misaligned.
   The swatch is spaced with a margin instead of a flex gap; the legend and the
   tooltip keep their own flex gap, so the margin is scoped to this table. */
th[scope=row]{{font-family:Archivo,sans-serif;font-weight:600}}
th[scope=row] .key{{margin-right:.4rem;vertical-align:-1px}}
.sub{{color:var(--muted);font-size:.8rem;font-family:"Source Serif 4",serif;white-space:normal}}
.note{{font-size:.78rem;color:var(--muted);margin:.45rem 0 0}}
table.mini{{width:auto;margin:.2rem 0 .4rem}}
table.mini th,table.mini td{{padding:.25rem .7rem .25rem 0;border-bottom:1px solid var(--rule)}}
/* A table is stretched to full width as a flex item; `tight` keeps a short
   numeric table at its natural width so its columns stay next to each other. */
table.mini.tight{{align-self:flex-start}}
table.mini.tight th,table.mini.tight td{{padding-left:1.1rem}}
tr.r2>*{{border-bottom:2px solid var(--rule)}}
tr.r2 td{{color:var(--muted)}}
.panel{{background:var(--surface);border:1px solid var(--rule);border-left:3px solid var(--warn);
  border-radius:5px;padding:1rem 1.2rem;display:flex;flex-direction:column;gap:.5rem;box-shadow:var(--shadow)}}
.panel.crit{{border-left-color:var(--bad)}}
.panel p{{font-size:.94rem;color:var(--ink-2)}}
.pill{{display:inline-block;font-family:"IBM Plex Mono",monospace;font-size:.68rem;font-weight:600;
  letter-spacing:.08em;text-transform:uppercase;padding:.18rem .45rem;border-radius:3px;margin-right:.4rem}}
.pill.bad{{background:var(--bad-soft);color:var(--bad)}}
.pill.warn,.pill.wait{{background:var(--warn-soft);color:var(--warn)}}
.pill.ok{{background:var(--ok-soft);color:var(--ok)}}
ul{{margin:0;padding-left:1.1rem;display:flex;flex-direction:column;gap:.45rem;max-width:66ch}}
code{{font-family:"IBM Plex Mono",monospace;font-size:.85em;background:var(--sunk);padding:.1rem .3rem;border-radius:3px}}
footer{{border-top:1px solid var(--rule);padding-top:1.1rem;color:var(--muted);font-size:.84rem}}
@media (prefers-reduced-motion:reduce){{*{{transition:none!important}}}}
</style>
</head>
<body>

<div class="wrap">

<header>
  <div class="eyebrow">Offband &middot; RF bench &middot; conducted power &middot; 2026-12-11</div>
  <h1>{done} of {total} radios measured the same way</h1>
  <p class="lede">A comparison is only a comparison when every board was measured at the same
  levels by the same method. {done} are, and they are compared below. The other {waiting} are
  listed with no numbers until they have been.</p>
</header>

<div class="stats">
  <div class="stat"><span class="v">{done}/{total}</span><span class="k">on canonical method</span></div>
  <div class="stat"><span class="v">32</span><span class="k">levels, &minus;9 to 22</span></div>
  <div class="stat"><span class="v">2</span><span class="k">runs per board</span></div>
  <div class="stat"><span class="v">0.50</span><span class="k">dB instrument step</span></div>
</div>

<figure>
  {build_chart(data)}
  <div class="legend">{legend}</div>
  <figcaption>Run 1 of each board, median of 11 gated single-burst captures per level.
  SF7 / BW&nbsp;62.5&nbsp;kHz / CR&nbsp;4:5 at 910.525&nbsp;MHz,
  repeater role; <code>offband-v1.5.0-beta6</code> for the four September boards,
  <code>offband-v1.5.0-beta7-6-ge8490b1</code> (<code>heltec_v4_r8_repeater_diag</code>) for the
  V4-R8 SAW, Offband <code>{ph["fw"]}</code> for the Photon-1W ({ph_day}). Hover for values.
  Run 2 is in the matrix below: the September four agree at every
  level to within one 0.5&nbsp;dB step, except at drive &minus;9; the V4-R8 SAW run differs by up to
  1.0&nbsp;dB at 11 levels, see its Method note; the Photon-1W's two runs differ at
  {ph["n"] - ph["agree"]} levels, by up to {ph["dev"]:.2f}&nbsp;dB (tx {tx_spans(ph_dev_tx)}),
  see its section.</figcaption>
</figure>

<section>
  <h2>What the three KCT8103L curves show</h2>
  <p>Two boards with the <strong>same KCT8103L front end and different MCU families</strong>
  &mdash; ESP32-S3 and nRF52840. They are indistinguishable, identical or within one instrument
  step, from &minus;9 to 3 and again from 13 to 22. Everything separating them lives in
  <strong>drives 4 to 12</strong>.</p>
  <p><strong>Heltec V4.3 overshoots at drive 4</strong> (+17.30) and falls back at drive 5
  (+14.80). <strong>T096 climbs straight through</strong> (+14.30, then +14.80). Both land on
  the same +14.80. MeshSmith Photon-1W also overshoots at drive 4 ({fmt_db(ph_r1[4])}) and
  falls back at drive 5 ({fmt_db(ph_r1[5])}).</p>
  <p>All three run the identical RadioLib PA table, so <strong>the table alone does not explain
  it</strong> &mdash; something board-side gates whether that configuration overshoots. That
  makes T096 the control for the <code>optimize=false</code> experiment in
  <a href="https://github.com/OffbandMesh/meshcore-firmware/issues/1021">#1021</a>: a board that
  already behaves, alongside two that do not.</p>
  <p><strong>Heltec V4-R8 SAW joined on 2026-10-09</strong> and sits on top of V4.3: within one
  instrument step at 27 of 32 levels, the same +17.30 overshoot at drive 4 with the same fall-back
  at drive 5 (+14.30 against V4.3's +14.80), and the same +27.30 plateau from drive 18. It parts from
  V4.3 by 1.0&nbsp;dB at drives 6, 10 and 11 (lower), by 1.5&nbsp;dB at drive 15 (higher) and by
  2.5&nbsp;dB at drive &minus;9 (+5.31 against +2.81). The SAW sits in the receive filter loop
  (<a href="https://github.com/OffbandMesh/meshcore-firmware/issues/1322">#1322</a>, schematic
  read), so equal transmit curves are the expected result, and this is the first measurement that
  says so. One recorded deviation: the repeater's <code>repeat</code> stayed on for the whole run,
  which is why its two runs agree at only 21 of 32 levels (max 1.0&nbsp;dB) where V4.3's agree at
  25; the medians are unaffected. Whether the row stands as canonical with that note is the owner's
  ruling (<a href="https://github.com/OffbandMesh/meshcore-firmware/issues/1347">#1347</a>).</p>
  <p><strong>Heltec RCC6 and RC32 joined the canonical set on 2026-09-01 and 2026-09-02 and are
  not part of that comparison.</strong> Neither carries <strong>any front-end module</strong>, so
  their curves sit roughly 9&nbsp;dB below the pair &mdash; +18.30 and +18.30 against V4.3's
  +27.30 at drive 20. Reading that gap as the KCT8103L's contribution is the obvious
  interpretation, but it is a <em>between-board</em> difference, not a measurement of FEM gain;
  that would need one board measured with its FEM on and off.</p>
  <p><strong>Both FEM-less boards do the same third thing at drive 4</strong>, and they do it to
  each other's precision: RCC6 steps +3.0&nbsp;dB into drive 4 and RC32 +3.5&nbsp;dB, then both
  hold <strong>flat across drives 4, 5 and 6</strong> &mdash; RCC6 at +4.31/+4.31/+4.31, RC32 at
  +3.81/+4.31/+4.31. Neither overshoots-and-falls-back like V4.3, and neither climbs through
  like T096. No mechanism is claimed here &mdash; it is recorded because
  <a href="https://github.com/OffbandMesh/meshcore-firmware/issues/1021">#1021</a> is about that
  region, and two FEM-less boards agreeing with each other and disagreeing with both KCT8103L
  boards is a sharper fact than one board doing something odd.</p>
  <p><strong>MeshSmith Photon-1W joined the comparison on 2026-12-11</strong>, by the owner's
  ruling of that day. It carries the E22 1&nbsp;W module and is the highest curve at every level,
  by {m_lo:.2f}&nbsp;dB at the least (tx {tx_spans(m_lo_tx)}) and {m_hi:.2f}&nbsp;dB at the most
  (tx {tx_spans(m_hi_tx)}). Its peak is {fmt_db(ph_top)}&nbsp;dBm against {fmt_db(next_top)} for
  the next highest board. Both of its runs stay within 1.0&nbsp;dB of that peak from tx
  {fmt_tx(ph_flat_from)} up, so its top {CANON_HI - ph_flat_from + 1} settings give close to one
  power level. Its own section below sets this sweep beside its earlier one.</p>
  <div class="panel">
    <h3>Do not trust a single run at &minus;9 or &minus;8</h3>
    <p>Run-to-run disagreement at the bottom two levels, measured on the six boards in the comparison:</p>
    <table class="mini"><thead><tr><th>Board</th><th class="num">tx &minus;9</th><th class="num">tx &minus;8</th></tr></thead><tbody>
{panel_rows}
    </tbody></table>
    <p><strong>Only T096 exceeds one quantisation step, and only at &minus;9.</strong> An earlier
    version of this panel said both KCT8103L boards showed "a full 1&nbsp;dB swing" &mdash; V4.3's
    is 0.50 at both levels, so that was overstated and is corrected here. A backward step seen at
    the bottom of a single run is quantisation, not the radio; but the effect is neither
    universal nor large, and the two FEM-less boards do not show it at all.</p>
  </div>
</section>

{photon_html}

<section>
  <h2>Full matrix &mdash; every board</h2>
  <p>Every board and every level it has actually been measured at. A blank
  <span class="mono">&middot;</span> means that level was never swept on that board &mdash; not
  zero, not assumed. Nothing is interpolated or carried over: a cell exists only where a run
  produced it.</p>
  <p>The <strong>Method</strong> column is what makes the table safe to read as one thing. Two rows
  can only be compared level-for-level when their methods match &mdash; the canonical rows can be
  compared to each other, and everything else is readable but not comparable to them.</p>
  <div class="scroll frozen"><table class="matrix">{matrix(rows_all)}</table></div>
  <p class="note">Board, Silicon, FEM and Status stay put when you scroll right; the header
  row stays put when you scroll down. Method scrolls away with the levels.</p>
</section>

<section>
  <h2>What each board still needs</h2>
  <p>Rows here are updated as boards are re-measured, never removed.</p>
  <div class="scroll"><table>{status_html}</table></div>
</section>

<section>
  <h2>Read before quoting any number</h2>
  <div class="panel crit">
    <h3><span class="pill bad">no control</span>No reference board on the chain since 2026-08-25</h3>
    <p>The <code>ext_gain -40.2</code> chain figure dates from that day, and every absolute reading
    since was taken without a known-good board measured alongside it. <strong>Shape conclusions
    hold</strong> &mdash; they are same-chain, same-session comparisons, and the T096 result
    independently rules the bench out as the cause of the Heltec V4.3 offset below. Absolute dBm
    carries the caveat.</p>
  </div>
  <div class="panel">
    <h3><span class="pill wait">unexplained</span>Heltec V4.3 reads 1.00 dB above its own August run</h3>
    <p><code>[verified: same board, same chain, this session]</code> drives 6&ndash;10 differ by
    +1.00&nbsp;dB, drives 5/11/12/20/21 by +0.50, drives 16&ndash;19 and 22 by 0.00. T096 reproduced
    <em>its</em> August run at 14 of 15 levels on the same chain in the same session, which removes
    the bench as an explanation. <code>[hypothesis: untested]</code> cause &mdash; firmware, chain
    and board state are all untested.</p>
  </div>
  <p class="sub">Single bench, one chain, one instrument, one operator; not independently reproduced.
  Chain loss 40.2&nbsp;dB &plusmn;0.6&nbsp;dB; the instrument quantises at 0.5&nbsp;dB. Differences
  below about 1&nbsp;dB between any two boards are not meaningful.</p>
</section>

<section>
  <h2>Reading the Method column</h2>
  <div class="hist">
    <p><span class="pill ok">canonical</span> &minus;9..22, all 32 levels, 2 runs, repeater,
    11 cycles, 3.0&nbsp;s settle, RBW 100&nbsp;kHz, on the firmware the row's Method cell names
    (<code>offband-v1.5.0-beta6</code> for the September four,
    <code>offband-v1.5.0-beta7-6-ge8490b1</code> diag build for the V4-R8 SAW,
    Offband <code>{ph["fw"]}</code> for the Photon-1W).
    <strong>These rows are comparable to each other.</strong> A canonical row with a recorded
    deviation carries it in its Method cell and in the status table; it is not hidden and not
    silently demoted.</p>
    <p><span class="pill wait">old method</span> either a runner sweep on a level set that is not
    canonical, or a pre-runner reading with no recorded RBW, cycles, settle, chain or instrument
    firmware. <strong>Real measurements, kept, but not comparable to the canonical rows</strong>
    &mdash; and in RAK3401's case taken before its PA module was replaced.</p>
  </div>
</section>

<footer>
  Generated by <code>scripts/build_rf_fleet_report.py</code> from <code>docs/measurements/*.jsonl</code>.
  <strong>The build refuses to place a board in the comparison unless its run covers the full
  canonical &minus;9..22 set.</strong> Method of record: <code>docs/rf-bench-measurement.md</code>
  &sect;0. Series colours are slots 1&ndash;6 of the validated categorical palette, checked as a
  six-colour set in both modes on 2026-12-11; light mode carries contrast warnings on three slots, so
  every series is direct-labelled and the full matrix is present as relief.
</footer>

</div>

<div id="tip" role="status" aria-live="polite"></div>
<script>
(function(){{
  var CHARTS = {payload};
  var tip=document.getElementById('tip');
  CHARTS.forEach(function(D){{
    var svg=document.getElementById(D.svg), hit=document.getElementById(D.hit),
        cross=document.getElementById(D.cross);
    if(!svg||!hit||!cross) return;
    var g=D.geom;
    function txAt(clientX){{
      var r=svg.getBoundingClientRect(), sx=(clientX-r.left)/r.width*g.W;
      var t=Math.round(g.X0+(sx-g.L)/g.PW*(g.X1-g.X0));
      return Math.max(g.X0,Math.min(g.X1,t));
    }}
    function show(e){{
      var t=txAt(e.clientX), rows='', k=String(t);
      D.series.forEach(function(n,i){{
        var v=D.curves[n][k];
        if(v===undefined) return;
        rows+='<div class="r"><span><i class="key '+D.keys[i]+'"></i>'+n+'</span><span>'+
              (v>=0?'+':'')+v.toFixed(2)+'</span></div>';
      }});
      if(!rows){{ hide(); return; }}
      tip.innerHTML='<b>set tx '+t+'</b>'+rows;
      tip.style.opacity=1;
      var r=svg.getBoundingClientRect(), x=r.left+(g.L+(t-g.X0)/(g.X1-g.X0)*g.PW)/g.W*r.width;
      var tw=tip.offsetWidth;
      tip.style.left=Math.min(window.innerWidth-tw-12,Math.max(12,x+14))+'px';
      tip.style.top=Math.max(12,e.clientY-tip.offsetHeight/2)+'px';
      var cx=g.L+(t-g.X0)/(g.X1-g.X0)*g.PW;
      cross.setAttribute('x1',cx); cross.setAttribute('x2',cx); cross.style.opacity=1;
    }}
    function hide(){{ tip.style.opacity=0; cross.style.opacity=0; }}
    hit.addEventListener('mousemove',show);
    hit.addEventListener('mouseleave',hide);
    hit.addEventListener('touchmove',function(e){{ if(e.touches[0]) show(e.touches[0]); }},{{passive:true}});
  }});
}})();
</script>
</body>
</html>
"""
    OUT.write_text(html, encoding="utf-8")
    print(f"wrote {OUT}  ({len(html):,} bytes)")
    for n, _l, _d in SERIES:
        d = data[n]
        print(f"  {n:19} {d['n']} levels  {d['agree']}/{d['n']} identical  "
              f"max {d['dev']:.2f} dB  span {d['span']:.2f} dB "
              f"({d['lo']:+.2f} to {d['hi']:+.2f})")
    print(f"  pending: {len(PENDING)} board(s), no numbers published")


if __name__ == "__main__":
    main()
