#!/usr/bin/env python3
"""Generate the fleet TX-power comparison page from the measurement JSONL.

The board comparison is the deliverable. Photon-1W is held out of the tested
tables while #1021 is open and appears only in the preliminary section. Every
figure a board contributed is read from docs/measurements/ at build time where
a machine-readable run exists. The older boards predate the runner and their
figures are transcribed from docs/rf-tx-power-results.md -- those are marked
`doc` in the coverage table so nobody mistakes a transcription for a re-read.

    python scripts/build_rf_fleet_report.py      # writes docs/rf-fleet-report.html
"""
from __future__ import annotations

import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
MEAS = ROOT / "docs" / "measurements"
OUT = ROOT / "docs" / "rf-fleet-report.html"

# Categorical slots 1-5 of the validated default palette, in fixed order.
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
SERIES = [
    ("Heltec V4.3",      "#2a78d6", "#3987e5"),
    ("Heltec T096",      "#eb6834", "#d95926"),
    ("Heltec RCC6",      "#1baf7a", "#199e70"),
    ("Heltec RC32",      "#eda100", "#c98500"),
    ("Heltec V4-R8 SAW", "#e87ba4", "#d55181"),
]

CANON_FILES = {
    "Heltec V4.3":      "heltec-v43-beta6-canonical-20260831.jsonl",
    "Heltec T096":      "heltec-t096-beta6-canonical-20260831.jsonl",
    "Heltec RCC6":      "heltec-rcc6-beta6-canonical-20260901.jsonl",
    "Heltec RC32":      "heltec-rc32-beta6-canonical-20260902.jsonl",
    "Heltec V4-R8 SAW": "hv4-r8-saw-1-e8490b1-canonical-20261009.jsonl",
}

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
    ("MeshSmith Photon-1W",
     "covers every level on beta6, but as two single-run sweeps rather than one "
     "2-run canonical run -- per-level repeatability was never established"),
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

# Full canonical level coverage, but assembled from two single-run sweeps rather
# than one 2-run canonical run, so per-level repeatability was never established.
PHOTON = [("photon-1w-beta6-lowsweep-20260830.jsonl", 1),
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
    out: dict[str, dict] = {}
    for name, _l, _d in SERIES:
        runs: dict[int, dict[int, float]] = {}
        fw = "firmware unrecorded"
        for line in (MEAS / CANON_FILES[name]).open(encoding="utf-8"):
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
        levels = sorted(set(r1) | set(r2))
        if levels != list(range(CANON_LO, CANON_HI + 1)):
            raise SystemExit(
                f"{name}: {len(levels)} levels ({levels[0]}..{levels[-1]}) is not the "
                f"canonical {CANON_LO}..{CANON_HI} set -- refusing to put a "
                "non-canonical run in the comparison")
        agree = sum(1 for t in r1 if t in r2 and abs(r1[t] - r2[t]) < 0.01)
        dev = max((abs(r1[t] - r2[t]) for t in r1 if t in r2), default=0.0)
        out[name] = {"r1": r1, "r2": r2, "agree": agree, "n": len(r1), "dev": dev, "fw": fw,
                     "span": max(r1.values()) - min(r1.values()),
                     "lo": min(r1.values()), "hi": max(r1.values())}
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
    photon = {}
    for fn, run in PHOTON:
        photon.update(read_curve(fn, run))
    rows.append({"name": "MeshSmith Photon-1W", "curve": dict(sorted(photon.items())),
                 "r2": None, "status": "partial",
                 "method": "-9..22 but as two single-run sweeps"})
    for name, (fn, run, method) in NON_CANON.items():
        rows.append({"name": name, "curve": read_curve(fn, run), "r2": None,
                     "status": "old", "method": method})
    for name, curve in PRE_RUNNER.items():
        rows.append({"name": name, "curve": curve, "r2": None, "status": "old",
                     "method": "pre-runner, method unrecorded"})
    return rows


W, H = 860, 430
L, R, T, B = 62, 108, 26, 52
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
    gx = "".join(
        f'<line class="grid" x1="{px(t):.1f}" y1="{T}" x2="{px(t):.1f}" y2="{T+PH}"/>'
        f'<text class="tick" x="{px(t):.1f}" y="{T+PH+18}" text-anchor="middle">{t}</text>'
        for t in range(X0, X1 + 1, 3))
    gy = "".join(
        f'<line class="grid" x1="{L}" y1="{py(v):.1f}" x2="{L+PW}" y2="{py(v):.1f}"/>'
        f'<text class="tick" x="{L-10}" y="{py(v)+4:.1f}" text-anchor="end">{v}</text>'
        for v in range(0, 31, 5))
    return f"""<svg id="chart" viewBox="0 0 {W} {H}" role="img"
     aria-label="Conducted output power against commanded tx level for the boards measured on the canonical method">
  {gx}{gy}
  {''.join(parts)}
  <line id="cross" class="cross" x1="0" y1="{T}" x2="0" y2="{T+PH}" style="opacity:0"/>
  <rect id="hit" x="{L}" y="{T}" width="{PW}" height="{PH}" fill="transparent"/>
  <text class="axis" x="{L+PW/2:.1f}" y="{H-10}" text-anchor="middle">commanded set tx</text>
  <text class="axis" transform="translate(16,{T+PH/2:.1f}) rotate(-90)" text-anchor="middle">dBm at antenna port</text>
</svg>"""


PILL = {"canonical": ("ok", "canonical"),
        "partial":   ("wait", "partial"),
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
    allser = SERIES
    # Two families of class, because SVG and HTML colour through different
    # properties:
    #   .s* / .s*f / .s*t  -> SVG marks     (stroke / fill)
    #   .k*                -> HTML swatches (background)
    # `fill` does nothing on an HTML <i>, so the legend, the table row keys and
    # the tooltip need background rules of their own or they render invisible
    # while the chart itself looks correct.
    series_css_l = "".join(
        f".s{i}{{stroke:{l}}} .s{i}f{{fill:{l}}} .s{i}t{{fill:{l}}} .k{i}{{background:{l}}}\n"
        for i, (_n, l, _d) in enumerate(allser, start=1))

    # Fully-qualified descendant selectors rather than CSS nesting: a bare
    # `.s1 {}` nested inside a `:root[...]` block relies on native nesting and
    # silently does nothing where that is unsupported, which would render the
    # dark chart with the light palette's strokes.
    def dark_rules(scope: str) -> str:
        return "".join(
            f"{scope} .s{i}{{stroke:{d}}} {scope} .s{i}f{{fill:{d}}} "
            f"{scope} .s{i}t{{fill:{d}}} {scope} .k{i}{{background:{d}}}\n"
            for i, (_n, _l, d) in enumerate(allser, start=1))

    series_css_media = dark_rules(':root:not([data-theme="light"])')
    series_css_stamp = dark_rules(':root[data-theme="dark"]')
    legend = "".join(
        f"<span class='lg'><i class='key k{i}'></i>{n}"
        f"<span class='sub'>{META[n][1]}</span></span>"
        for i, (n, _l, _d) in enumerate(SERIES, start=1))

    payload = json.dumps({
        "series": [n for n, _l, _d in SERIES],
        "curves": {n: {str(k): v for k, v in data[n]["r1"].items()}
                   for n, _l, _d in SERIES},
        "geom": {"L": L, "T": T, "PW": PW, "PH": PH, "X0": X0, "X1": X1, "W": W},
    })
    done, waiting = len(SERIES), len(PENDING)
    _r8 = data["Heltec V4-R8 SAW"]
    r8_dev9 = abs(_r8["r1"][-9] - _r8["r2"][-9])
    r8_dev8 = abs(_r8["r1"][-8] - _r8["r2"][-8])

    html = f"""<title>Offband Radio TX Power</title>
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

<div class="wrap">

<header>
  <div class="eyebrow">Offband &middot; RF bench &middot; conducted power &middot; 2026-10-09</div>
  <h1>{done} of {done + waiting} radios measured the same way</h1>
  <p class="lede">A comparison is only a comparison when every board was measured at the same
  levels by the same method. {done} are. The other {waiting} are listed with no numbers until
  they have been.</p>
</header>

<div class="stats">
  <div class="stat"><span class="v">{done}/{done + waiting}</span><span class="k">on canonical method</span></div>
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
  V4-R8 SAW. Hover for values. Run 2 is in the matrix below: the September four agree at every
  level to within one 0.5&nbsp;dB step, except at drive &minus;9; the V4-R8 SAW run differs by up to
  1.0&nbsp;dB at 11 levels, see its Method note.</figcaption>
</figure>

<section>
  <h2>What the three KCT8103L curves show</h2>
  <p>Two boards with the <strong>same KCT8103L front end and different MCU families</strong>
  &mdash; ESP32-S3 and nRF52840. They are indistinguishable, identical or within one instrument
  step, from &minus;9 to 3 and again from 13 to 22. Everything separating them lives in
  <strong>drives 4 to 12</strong>.</p>
  <p><strong>Heltec V4.3 overshoots at drive 4</strong> (+17.30) and falls back at drive 5
  (+14.80). <strong>T096 climbs straight through</strong> (+14.30, then +14.80). Both land on
  the same +14.80. MeshSmith Photon-1W, measured earlier, also overshoots at drive 4.</p>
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
  <div class="panel">
    <h3>Do not trust a single run at &minus;9 or &minus;8</h3>
    <p>Run-to-run disagreement at the bottom two levels, measured on all five canonical boards:</p>
    <table class="mini"><thead><tr><th>Board</th><th class="num">tx &minus;9</th><th class="num">tx &minus;8</th></tr></thead><tbody>
    <tr><th scope="row">Heltec T096</th><td class="num">1.00</td><td class="num">0.50</td></tr>
    <tr><th scope="row">Heltec V4.3</th><td class="num">0.50</td><td class="num">0.50</td></tr>
    <tr><th scope="row">Heltec RC32</th><td class="num">0.00</td><td class="num">0.42</td></tr>
    <tr><th scope="row">Heltec RCC6</th><td class="num">0.00</td><td class="num">0.00</td></tr>
    <tr><th scope="row">Heltec V4-R8 SAW</th><td class="num">{r8_dev9:.2f}</td><td class="num">{r8_dev8:.2f}</td></tr>
    </tbody></table>
    <p><strong>Only T096 exceeds one quantisation step, and only at &minus;9.</strong> An earlier
    version of this panel said both KCT8103L boards showed "a full 1&nbsp;dB swing" &mdash; V4.3's
    is 0.50 at both levels, so that was overstated and is corrected here. A backward step seen at
    the bottom of a single run is quantisation, not the radio; but the effect is neither
    universal nor large, and the two FEM-less boards do not show it at all.</p>
  </div>
</section>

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
  <div class="scroll"><table>{status_table(rows_all, data)}</table></div>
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
    <code>offband-v1.5.0-beta7-6-ge8490b1</code> diag build for the V4-R8 SAW).
    <strong>These rows are comparable to each other.</strong> A canonical row with a recorded
    deviation carries it in its Method cell and in the status table; it is not hidden and not
    silently demoted.</p>
    <p><span class="pill wait">partial</span> full level coverage, but assembled from two
    single-run sweeps, so per-level repeatability was never established.</p>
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
  &sect;0. Series colours are slots 1&ndash;5 of the validated categorical palette, re-checked as a
  five-colour set in both modes on 2026-10-09; light mode carries contrast warnings on three slots, so
  every series is direct-labelled and the full matrix is present as relief.
</footer>

</div>

<div id="tip" role="status" aria-live="polite"></div>
<script>
(function(){{
  var D = {payload};
  var svg=document.getElementById('chart'), hit=document.getElementById('hit'),
      cross=document.getElementById('cross'), tip=document.getElementById('tip');
  if(!svg||!hit) return;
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
      rows+='<div class="r"><span><i class="key k'+(i+1)+'"></i>'+n+'</span><span>'+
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
}})();
</script>
"""
    OUT.write_text(html, encoding="utf-8")
    print(f"wrote {OUT}  ({len(html):,} bytes)")
    for n, _l, _d in SERIES:
        d = data[n]
        print(f"  {n:14} {d['n']} levels  {d['agree']}/{d['n']} identical  "
              f"max {d['dev']:.2f} dB  span {d['span']:.2f} dB "
              f"({d['lo']:+.2f} to {d['hi']:+.2f})")
    print(f"  pending: {len(PENDING)} board(s), no numbers published")


if __name__ == "__main__":
    main()
