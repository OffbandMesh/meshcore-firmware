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
SERIES = [
    ("T096",    "#2a78d6", "#3987e5"),
    ("ST-P",    "#eb6834", "#d95926"),
    ("HV4.3",   "#1baf7a", "#199e70"),
    ("RAK3401", "#eda100", "#c98500"),
]

# Held out of the tested set by owner decision 2026-08-30 while its transmit
# dial is unresolved (#1021). Kept visible in its own preliminary section
# rather than dropped, because the data is real -- what is unsettled is the
# firmware behaviour behind it, not the measurement. Slot 5 of the same fixed
# categorical order; drawn dashed so it can never read as a tested result.
PRELIM = ("Photon-1W", "#e87ba4", "#d55181")

# The four bare-SX1262 boards are indistinguishable at every level they share,
# so they are drawn as one envelope rather than four cycled hues.
BARE = {
    "RC52":    {16: 13.30, 17: 14.80, 18: 14.80, 19: 17.30, 20: 18.30, 21: 19.30, 22: 20.30},
    "RC32":    {16: 13.30, 17: 14.30, 18: 14.30, 19: 17.30, 20: 18.30, 21: 19.30, 22: 20.30},
    "RCC6":    {16: 13.30, 17: 14.80, 18: 15.30, 19: 17.30, 20: 18.30, 21: 19.30, 22: 20.30},
    "RAK4631": {16: 14.30, 17: 18.30, 18: 18.30, 19: 18.80, 20: 19.30, 21: 20.30, 22: 20.30},
}

# Transcribed from the per-board note + matrix in rf-tx-power-results.md.
T096 = {5: 14.80, 6: 15.30, 7: 17.80, 8: 18.80, 9: 19.30, 10: 21.30, 11: 21.30,
        12: 22.30, 16: 26.30, 17: 27.30, 18: 27.30, 19: 27.30, 20: 27.30,
        21: 27.30, 22: 27.30}

# Display names are the board TYPE, spelled out -- never the bench unit's
# nickname. "ST-P" is one operator's label for a Heltec V4.2; a reader outside
# this bench cannot resolve it, and it hides which product the number describes.
# The unit id stays in UNIT so a figure can still be traced to the board it came
# from.
NAMES = {
    "RC52":      "Heltec RC52",
    "RC32":      "Heltec RC32",
    "RCC6":      "Heltec RCC6",
    "RAK4631":   "RAK4631",
    "T096":      "Heltec T096",
    "ST-P":      "Heltec V4.2",
    "HV4.3":     "Heltec V4.3",
    "RAK3401":   "RAK3401",
    "Photon-1W": "MeshSmith Photon-1W",
}

UNIT = {
    "ST-P":      "ST-P",
    "HV4.3":     "hv4-bench-1",
    "RAK3401":   "RAK3401-radio-3",
    "Photon-1W": "photon-c6",
}

# (silicon, FEM, source, run). Silicon and FEM are separate columns in every
# table -- they are independent facts and the published matrix has always shown
# them apart. A single merged "front end" column both loses the MCU and forces
# inconsistent values down the same column ("none" beside a part number).
META = {
    "RC52":      ("nRF52840", "HT-RA62A",    "doc",  "run 1"),
    "RC32":      ("ESP32-S3", "none",        "doc",  "run 1"),
    "RCC6":      ("ESP32-C6", "none",        "doc",  "run 1"),
    "RAK4631":   ("nRF52840", "none",        "doc",  "run 1"),
    "T096":      ("nRF52840", "KCT8103L",    "doc",  "run 2"),
    "ST-P":      ("ESP32-S3", "GC1109",      "data", "run 3"),
    "HV4.3":     ("ESP32-S3", "KCT8103L",    "data", "run 1"),
    "RAK3401":   ("nRF52840", "SKY66122 1W", "data", "beta6 run 1"),
    "Photon-1W": ("ESP32-C6", "E22 1W",      "data", "beta6, 2 sweeps"),
}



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


def collect() -> dict[str, dict[int, float]]:
    # Runs chosen to match the columns published in rf-tx-power-results.md.
    return {
        "T096": T096,
        "ST-P": read_curve("ST-P-hv42-20260826.jsonl", 3),
        "HV4.3": read_curve("hv4-bench-1-v43-20260826.jsonl", 1),
        "RAK3401": read_curve("rak3401-bench-3-beta6-full-20260830.jsonl", 1),
    }


def collect_prelim() -> dict[int, float]:
    photon = {**read_curve("photon-1w-beta6-lowsweep-20260830.jsonl", 1),
              **read_curve("photon-1w-beta6-full-postcycle-20260830.jsonl", 1)}
    return dict(sorted(photon.items()))


W, H = 860, 430
L, R, T, B = 62, 108, 26, 52
Y0, Y1 = 6.0, 32.0
PW, PH = W - L - R, H - T - B

# The tested set was never swept below tx 5; the preliminary board reaches -9.
# Two x-domains rather than one padded domain, so neither chart shows a wide
# empty margin implying data that was never taken.
X0, X1 = 5, 22
X0P, X1P = -9, 22


def px(tx: float, x0: int = X0, x1: int = X1) -> float:
    return L + (tx - x0) * PW / (x1 - x0)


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


def build_chart(curves: dict[str, dict[int, float]]) -> str:
    parts: list[str] = []

    lo = {t: min(b[t] for b in BARE.values() if t in b) for t in range(16, 23)}
    hi = {t: max(b[t] for b in BARE.values() if t in b) for t in range(16, 23)}
    band = (" ".join(f"{px(t):.1f},{py(hi[t]):.1f}" for t in sorted(hi))
            + " " + " ".join(f"{px(t):.1f},{py(lo[t]):.1f}" for t in sorted(lo, reverse=True)))
    parts.append(f'<polygon class="band" points="{band}"/>')
    parts.append(f'<text class="bandlab" x="{px(22)+6:.1f}" y="{py(20.30)+4:.1f}">'
                 f'bare SX1262 &times;4</text>')

    for i, (name, light, _dark) in enumerate(SERIES, start=1):
        curve = curves[name]
        for seg in segments(curve):
            pts = " ".join(f"{px(t):.1f},{py(v):.1f}" for t, v in seg)
            parts.append(f'<polyline class="s{i}" points="{pts}"/>')
        last = max(curve)
        parts.append(f'<circle class="cap s{i}f" cx="{px(last):.1f}" cy="{py(curve[last]):.1f}" r="4"/>')
        parts.append(f'<text class="dlab s{i}t" x="{px(last)+9:.1f}" y="{py(curve[last])+4:.1f}">{NAMES[name]}</text>')

    gx = "".join(
        f'<line class="grid" x1="{px(t):.1f}" y1="{T}" x2="{px(t):.1f}" y2="{T+PH}"/>'
        f'<text class="tick" x="{px(t):.1f}" y="{T+PH+18}" text-anchor="middle">{t}</text>'
        for t in range(X0, X1 + 1, 3))
    gy = "".join(
        f'<line class="grid" x1="{L}" y1="{py(v):.1f}" x2="{L+PW}" y2="{py(v):.1f}"/>'
        f'<text class="tick" x="{L-10}" y="{py(v)+4:.1f}" text-anchor="end">{v}</text>'
        for v in range(10, 33, 5))

    return f"""<svg id="chart" viewBox="0 0 {W} {H}" role="img"
     aria-label="Conducted output power against commanded tx level for the tested Offband boards">
  {gx}{gy}
  {''.join(parts)}
  <line id="cross" class="cross" x1="0" y1="{T}" x2="0" y2="{T+PH}" style="opacity:0"/>
  <rect id="hit" x="{L}" y="{T}" width="{PW}" height="{PH}" fill="transparent"/>
  <text class="axis" x="{L+PW/2:.1f}" y="{H-10}" text-anchor="middle">commanded set tx</text>
  <text class="axis" transform="translate(16,{T+PH/2:.1f}) rotate(-90)" text-anchor="middle">dBm at antenna port</text>
</svg>"""


def build_prelim_chart(curve: dict[int, float]) -> str:
    """Single series, so no legend box -- the heading names it."""
    def x(t: float) -> float:
        return px(t, X0P, X1P)

    pts = " ".join(f"{x(t):.1f},{py(v):.1f}" for t, v in sorted(curve.items()))
    base = curve[X0P]
    ideal = " ".join(f"{x(t):.1f},{py(min(Y1, base + (t - X0P))):.1f}"
                     for t in range(X0P, X1P + 1))
    dips = "".join(
        f'<circle class="dip" cx="{x(t):.1f}" cy="{py(curve[t]):.1f}" r="4.5"/>'
        for t in sorted(curve) if t - 1 in curve and curve[t] < curve[t - 1] - 0.01)
    gx = "".join(
        f'<line class="grid" x1="{x(t):.1f}" y1="{T}" x2="{x(t):.1f}" y2="{T+PH}"/>'
        f'<text class="tick" x="{x(t):.1f}" y="{T+PH+18}" text-anchor="middle">{t}</text>'
        for t in range(X0P, X1P + 1, 3))
    gy = "".join(
        f'<line class="grid" x1="{L}" y1="{py(v):.1f}" x2="{L+PW}" y2="{py(v):.1f}"/>'
        f'<text class="tick" x="{L-10}" y="{py(v)+4:.1f}" text-anchor="end">{v}</text>'
        for v in range(10, 33, 5))
    sx = x(16)
    return f"""<svg viewBox="0 0 {W} {H}" role="img"
     aria-label="Preliminary Photon-1W output power against commanded tx level, drive -9 to 22">
  <rect class="satband" x="{sx:.1f}" y="{T}" width="{L+PW-sx:.1f}" height="{PH}"/>
  <text class="satlabel" x="{sx+8:.1f}" y="{T+16}">saturated &mdash; tx 16&ndash;22 are the same radio</text>
  {gx}{gy}
  <polyline class="ideal" points="{ideal}"/>
  <polyline class="prelim" points="{pts}"/>
  {dips}
  <text class="axis" x="{L+PW/2:.1f}" y="{H-10}" text-anchor="middle">commanded set tx</text>
  <text class="axis" transform="translate(16,{T+PH/2:.1f}) rotate(-90)" text-anchor="middle">dBm at antenna port</text>
</svg>"""


def prelim_table(curve: dict[int, float]) -> str:
    txs = sorted(curve)
    head = "".join(f"<th class='num'>{t}</th>" for t in txs)
    vals, prev = [], None
    for t in txs:
        v = curve[t]
        cls = " class='num back'" if prev is not None and v < prev - 0.01 else " class='num'"
        vals.append(f"<td{cls}>{v:+.2f}</td>")
        prev = v
    return (f"<thead><tr><th>set tx</th>{head}</tr></thead>"
            f"<tbody><tr><th scope='row'><i class='key k5'></i>{NAMES['Photon-1W']}</th>"
            f"{''.join(vals)}</tr></tbody>")


def matrix(curves: dict[str, dict[int, float]]) -> str:
    txs = list(range(X0, X1 + 1))
    head = "".join(f"<th class='num'>{t}</th>" for t in txs)
    rows = []

    def row(name: str, c: dict[int, float], key: str) -> str:
        """Every row carries a key, including the bare boards.

        `th[scope=row]` is a flex container, so a swatch on only some rows
        shifts those names right and reads as a meaningless indent. The key is
        also the honest link back to the chart: the four bare boards share the
        band colour because they are drawn as one band, not four lines.
        """
        si, fem, _src, _run = META[name]
        tds = "".join(f"<td class='num'>{c[t]:+.2f}</td>" if t in c else "<td class='na'>&middot;</td>"
                      for t in txs)
        femcls = " class='sub none'" if fem == "none" else " class='sub'"
        return (f"<tr><th scope='row'><i class='key {key}'></i>{NAMES[name]}</th>"
                f"<td class='sub'>{si}</td><td{femcls}>{fem}</td>{tds}</tr>")

    for name in BARE:
        rows.append(row(name, BARE[name], "bandkey"))
    for i, (name, _l, _d) in enumerate(SERIES, start=1):
        rows.append(row(name, curves[name], f"k{i}"))
    return (f"<thead><tr><th>Board</th><th>Silicon</th><th>FEM</th>{head}</tr></thead>"
            f"<tbody>{''.join(rows)}</tbody>")


def coverage(curves: dict[str, dict[int, float]], prelim: dict[int, float]) -> str:
    """Extent, on the full -9..22 domain so the unswept region is visible.

    Photon appears here even though it is out of the tested set: coverage is a
    statement about what was measured, not about whether the result is settled,
    and its extent is the whole point of the section.
    """
    rows = []
    allb = [(n, BARE[n], False) for n in BARE] + \
           [(n, curves[n], False) for n, _l, _d in SERIES] + \
           [(PRELIM[0], prelim, True)]
    for name, c, is_prelim in allb:
        si, fem, src, _run = META[name]
        a, b = min(c), max(c)
        x = px(a, X0P, X1P)
        w = max(3.0, px(b, X0P, X1P) - x)
        tag = "prelim" if is_prelim else ("data" if src == "data" else "doc")
        badge = " <span class='pill warn'>prelim</span>" if is_prelim else ""
        femcls = " class='sub none'" if fem == "none" else " class='sub'"
        rows.append(
            f"<tr><th scope='row'>{NAMES[name]}{badge}</th>"
            f"<td class='sub'>{si}</td><td{femcls}>{fem}</td>"
            f"<td class='mono num'>{a}</td><td class='mono num'>{b}</td>"
            f"<td class='mono num'>{len(c)}</td>"
            f"<td class='cov'><span class='covbar {tag}' style='margin-left:{(x-L)/PW*100:.1f}%;"
            f"width:{w/PW*100:.1f}%'></span></td></tr>")
    return ("<thead><tr><th>Board</th><th>Silicon</th><th>FEM</th><th class='num'>from</th>"
            "<th class='num'>to</th><th class='num'>levels</th>"
            "<th>swept range &nbsp;<span class='sub mono'>-9 &rarr; 22</span></th></tr></thead>"
            f"<tbody>{''.join(rows)}</tbody>")


def main() -> None:
    curves = collect()
    prelim = collect_prelim()
    allser = SERIES + [PRELIM]          # slot 5 exists only for the prelim section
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
        f"<span class='lg'><i class='key k{i}'></i>{NAMES[n]}"
        f"<span class='sub'>{META[n][1]}</span></span>"
        for i, (n, _l, _d) in enumerate(SERIES, start=1))

    payload = json.dumps({
        "series": [NAMES[n] for n, _l, _d in SERIES],
        "curves": {NAMES[n]: {str(k): v for k, v in curves[n].items()} for n, _l, _d in SERIES},
        "bare": {NAMES[n]: {str(k): v for k, v in BARE[n].items()} for n in BARE},
        "geom": {"L": L, "T": T, "PW": PW, "PH": PH, "X0": X0, "X1": X1, "W": W},
    })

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
  --shadow:0 1px 2px rgba(15,21,25,.06),0 8px 24px -16px rgba(15,21,25,.26);
}}
{series_css_l}
@media (prefers-color-scheme: dark) {{
  :root:not([data-theme="light"]) {{
    --ground:#0C1114; --surface:#1A1A19; --sunk:#141B1F;
    --ink:#E4EDF0; --ink-2:#B3C2C8; --muted:#82969E; --rule:#26343A;
    --accent:#59B6D4; --accent-soft:#16323D; --band:#5C6B72;
    --bad:#E4837A; --bad-soft:#341E1C; --warn:#D7A748; --warn-soft:#2E2611;
    --shadow:0 1px 2px rgba(0,0,0,.5),0 10px 30px -18px rgba(0,0,0,.85);
  }}
}}
{series_css_media}
:root[data-theme="dark"] {{
  --ground:#0C1114; --surface:#1A1A19; --sunk:#141B1F;
  --ink:#E4EDF0; --ink-2:#B3C2C8; --muted:#82969E; --rule:#26343A;
  --accent:#59B6D4; --accent-soft:#16323D; --band:#5C6B72;
  --bad:#E4837A; --bad-soft:#341E1C; --warn:#D7A748; --warn-soft:#2E2611;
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
.band{{fill:var(--band);opacity:.25}}
.bandlab,.dlab{{font-family:Archivo,sans-serif;font-size:12px;font-weight:600}}
.bandlab{{fill:var(--muted)}}
.cap{{stroke:var(--surface);stroke-width:2}}
.cross{{stroke:var(--ink-2);stroke-width:1;stroke-dasharray:3 3}}
.prelim{{fill:none;stroke-width:2.5;stroke-dasharray:7 4;stroke-linejoin:round;stroke-linecap:round}}
.ideal{{fill:none;stroke:var(--muted);stroke-width:1.5;stroke-dasharray:4 4;opacity:.7}}
.dip{{fill:var(--bad);stroke:var(--surface);stroke-width:1.5}}
.satband{{fill:var(--accent-soft);opacity:.5}}
.satlabel{{font-family:"IBM Plex Mono",monospace;font-size:11px;fill:var(--muted)}}
td.back{{background:var(--bad-soft);color:var(--bad);font-weight:600}}
.covbar.prelim{{background:repeating-linear-gradient(45deg,var(--warn) 0 4px,transparent 4px 8px);
  border:1px solid var(--warn)}}
.prelim-wrap{{border:1px dashed var(--warn);border-radius:7px;padding:1.1rem;
  background:color-mix(in srgb,var(--warn-soft) 40%,transparent);
  display:flex;flex-direction:column;gap:1rem}}
.legend{{display:flex;flex-wrap:wrap;gap:.35rem 1.1rem;padding-top:.4rem}}
.lg{{display:inline-flex;align-items:center;gap:.4rem;font-family:Archivo,sans-serif;
  font-size:.82rem;font-weight:600}}
.lg .sub{{font-weight:400}}
.key{{width:11px;height:11px;border-radius:2px;display:inline-block;flex:0 0 auto}}
.key.bandkey{{background:var(--band);opacity:.55}}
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
table{{border-collapse:collapse;width:100%;font-size:.84rem}}
th,td{{padding:.4rem .6rem;text-align:left;border-bottom:1px solid var(--rule);white-space:nowrap}}
thead th{{font-family:"IBM Plex Mono",monospace;font-size:.68rem;letter-spacing:.07em;
  text-transform:uppercase;color:var(--muted);background:var(--sunk)}}
tbody tr:last-child>*{{border-bottom:none}}
.num{{text-align:right}}
th[scope=row]{{font-family:Archivo,sans-serif;font-weight:600;display:flex;align-items:center;gap:.4rem}}
.sub{{color:var(--muted);font-size:.8rem;font-family:"Source Serif 4",serif}}
.na{{color:var(--rule);text-align:right}}
.sub.none{{font-style:italic;opacity:.65}}
.cov{{width:46%;min-width:14rem}}
.covbar{{display:block;height:9px;border-radius:2px;background:var(--accent)}}
.covbar.doc{{background:var(--band)}}
.panel{{background:var(--surface);border:1px solid var(--rule);border-left:3px solid var(--warn);
  border-radius:5px;padding:1rem 1.2rem;display:flex;flex-direction:column;gap:.5rem;box-shadow:var(--shadow)}}
.panel.crit{{border-left-color:var(--bad)}}
.panel p{{font-size:.94rem;color:var(--ink-2)}}
.pill{{display:inline-block;font-family:"IBM Plex Mono",monospace;font-size:.68rem;font-weight:600;
  letter-spacing:.08em;text-transform:uppercase;padding:.18rem .45rem;border-radius:3px;margin-right:.4rem}}
.pill.bad{{background:var(--bad-soft);color:var(--bad)}}
.pill.warn{{background:var(--warn-soft);color:var(--warn)}}
ul{{margin:0;padding-left:1.1rem;display:flex;flex-direction:column;gap:.45rem;max-width:66ch}}
code{{font-family:"IBM Plex Mono",monospace;font-size:.85em;background:var(--sunk);padding:.1rem .3rem;border-radius:3px}}
footer{{border-top:1px solid var(--rule);padding-top:1.1rem;color:var(--muted);font-size:.84rem}}
@media (prefers-reduced-motion:reduce){{*{{transition:none!important}}}}
</style>

<div class="wrap">

<header>
  <div class="eyebrow">Offband &middot; RF bench &middot; conducted power &middot; 2026-08-30</div>
  <h1>Eight radios, three tiers, and a dial that only sometimes turns</h1>
  <p class="lede">Conducted output at the antenna port for every Offband board with a settled result,
  measured on one chain. Peak power sorts them into three clean tiers. How well they respond to
  <code>set tx</code> does not sort them at all.</p>
</header>

<figure>
  {build_chart(curves)}
  <div class="legend">{legend}
    <span class="lg"><i class="key" style="background:var(--band)"></i>bare SX1262 &times;4
    <span class="sub">RC52 / RC32 / RCC6 / RAK4631</span></span></div>
  <figcaption>Median of gated single-burst captures per level, SF7 / BW&nbsp;62.5&nbsp;kHz / CR&nbsp;4:5
  at 910.525&nbsp;MHz. The four bare-SX1262 boards are drawn as one envelope because they are
  indistinguishable at every level they share. Breaks in a line are unswept ranges, not interpolation.
  Hover for values at any level.</figcaption>
</figure>

<section>
  <h2>Peak power sorts the fleet. Controllability doesn't.</h2>
  <p>Three tiers by peak: bare SX1262 lands at <span class="mono">+20.30</span>, the FEM boards at
  <span class="mono">+27.30</span>, the two 1&nbsp;W boards at <span class="mono">+29.30</span>. That part
  is orderly and matches the hardware.</p>
  <p>Response to the setting is not orderly at all. The bare boards track their commanded level roughly 1:1
  above tx&nbsp;19. All three FEM boards are saturated across the entire 16&ndash;22 range and do essentially
  nothing there. <strong>A board's peak output tells you nothing about whether its dial works.</strong></p>
  <p>The practical consequence: on four of these eight boards, the range every client exposes is the range
  where the setting has least effect.</p>
</section>

<section>
  <h2>Where each board has actually been measured</h2>
  <p>Coverage is uneven, and the gap matters more than any single number here.</p>
  <div class="scroll"><table>{coverage(curves, prelim)}</table></div>
  <div class="panel">
    <h3>Only one board has ever been swept below drive&nbsp;5</h3>
    <p>Photon-1W is the sole board taken down to &minus;9, and that is exactly where its problems live &mdash;
    a 3&nbsp;dB backward step, a sawtooth, and the whole of its usable range. Every other board stops at
    tx&nbsp;5 or tx&nbsp;16. If a Heltec V4 or a RAK3401 misbehaves down there, this data set could not show it.</p>
  </div>
</section>

<section>
  <h2>Full matrix</h2>
  <p>Every measured level, every board with a settled result.
  <span class="mono">&middot;</span> means not swept.</p>
  <div class="scroll"><table>{matrix(curves)}</table></div>
</section>

<section>
  <h2>Preliminary &mdash; not part of the tested set</h2>
  <p>Held out of the tables above while its behaviour is unresolved. The measurements are sound; what is
  unsettled is the firmware underneath them, so these figures must not be quoted as a board result yet.
  Tracked in <span class="mono">#1021</span>.</p>

  <div class="prelim-wrap">
    <h3><span class="pill warn">preliminary</span>MeshSmith Photon-1W &mdash; ESP32-C6 + E22-900M30S, 1&nbsp;W</h3>
    <figure>
      {build_prelim_chart(prelim)}
      <figcaption>Dashed line is the measured curve, drawn dashed throughout so it can never be mistaken
      for a tested series. The faint dashed line is 1:1 tracking anchored at the floor &mdash; what a working
      dial would look like. Red points go <em>backwards</em>: more commanded power, less output.</figcaption>
    </figure>
    <div class="scroll"><table>{prelim_table(prelim)}</table></div>
    <p class="sub">It reaches {prelim[22]:+.2f}&nbsp;dBm, the highest figure on this bench &mdash; and moves
    only {prelim[22]-prelim[10]:+.2f}&nbsp;dB across tx&nbsp;10&ndash;22, the entire range clients expose.
    Its {max(prelim.values())-min(prelim.values()):.1f}&nbsp;dB of real range lives below drive&nbsp;10, and
    four drive points return <em>less</em> power than a lower setting. Those backward steps track RadioLib's
    PA lookup table rather than the amplifier, which is what #1021 tests first.</p>
  </div>
</section>

<section>
  <h2>Read before quoting any number</h2>
  <div class="panel crit">
    <h3><span class="pill bad">no control</span>No reference board since 2026-08-25</h3>
    <p>The <code>ext_gain -40.2</code> chain figure and the four-board <span class="mono">+20.30</span>
    agreement both date from that day. Every absolute reading since was taken with no known-good board
    measured alongside it. If the chain moved, all of these figures drift together and nothing in the data
    would show it. <strong>Shape conclusions hold</strong> &mdash; they are same-chain, same-session
    comparisons. Absolute dBm carries the caveat.</p>
  </div>
  <div class="panel">
    <h3><span class="pill warn">provisional</span>The RAK3401 row is the board with the failed amplifier</h3>
    <p>There is one RAK3401 in the registry. Its <span class="mono">+29.30</span> figures were captured
    during a good interval while the same board read <span class="mono">&minus;17.60</span> for most of that
    session. The faulty module has since been swapped and the fault cleared &mdash; but it has not been
    re-measured since.</p>
  </div>
  <p class="sub">Single bench, one chain, one instrument, one operator; not independently reproduced.
  Chain loss 40.2&nbsp;dB &plusmn;0.6&nbsp;dB; the instrument quantises at 0.5&nbsp;dB. Differences below
  about 1&nbsp;dB between any two boards are not meaningful. Rows marked <span class="sub">doc</span> in the
  coverage table are transcribed from the written record; the rest are read from raw run files at build time.</p>
</section>

<footer>
  Generated by <code>scripts/build_rf_fleet_report.py</code> from <code>docs/measurements/*.jsonl</code>.
  Series colours are slots 1&ndash;5 of the validated categorical palette, fixed order, checked in both
  modes; light mode carries a contrast warning, so every series is direct-labelled and the full table
  is present as relief.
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
    var bare=[];
    Object.keys(D.bare).forEach(function(n){{ var v=D.bare[n][k]; if(v!==undefined) bare.push(v); }});
    if(bare.length) rows+='<div class="r"><span><i class="key" style="background:var(--band)"></i>bare &times;'+
      bare.length+'</span><span>'+Math.min.apply(null,bare).toFixed(2)+' &ndash; '+
      Math.max.apply(null,bare).toFixed(2)+'</span></div>';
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
    for n in curves:
        c = curves[n]
        print(f"  {n:12} {min(c):>3}..{max(c):<3} n={len(c):<3} peak {max(c.values()):+.2f}")


if __name__ == "__main__":
    main()
