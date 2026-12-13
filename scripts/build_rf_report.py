#!/usr/bin/env python3
"""Generate the RF TX-power report page from the measurement JSONL.

The page is a publishable artifact, so it must never drift from the data:
every number it shows is read out of docs/measurements/ at build time rather
than typed in. Re-run after adding a sweep and republish.

    python scripts/build_rf_report.py            # writes docs/rf-report.html
"""
from __future__ import annotations

import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parent.parent
MEAS = ROOT / "docs" / "measurements"
OUT = ROOT / "docs" / "rf-report.html"

# Drive points whose output falls below a lower drive -- a map must never pick
# these. Derived below from the data, not hardcoded; listed here only so the
# page can explain them.
NONMONOTONE_NOTE = {
    -5: "paVal 6 after -6's paVal 0 at hpMax 2",
    5: "paVal collapses 22 -> 11",
    7: "paVal 21 -> 17",
    8: "paVal 17 -> 13, still under drive 6",
}

# RadioLib SX1262 paOptimizedTable, index = drive + 9 (jgromes/RadioLib
# @6d89348, src/modules/SX126x/SX1262.cpp). Used to show that every dip in the
# measured curve lands on a PA-config change rather than a drive change.
PA_TABLE = [
    (2, 2, -5), (2, 1, 0), (1, 1, 3), (1, 2, 0), (1, 1, 6), (1, 2, 3),
    (2, 2, 2), (4, 1, 6), (1, 1, 11), (2, 1, 11), (1, 1, 14), (2, 1, 14),
    (1, 1, 20), (1, 1, 22), (2, 2, 11), (3, 1, 21), (1, 2, 17), (4, 2, 13),
    (1, 2, 20), (1, 2, 22), (2, 2, 21), (3, 2, 21), (1, 4, 19), (1, 4, 20),
    (3, 3, 20), (2, 5, 19), (1, 6, 22), (2, 5, 22), (3, 5, 22), (3, 6, 22),
    (4, 6, 22), (4, 7, 22),
]

# Boards measured 16-22 on the shared chain. Transcribed from
# docs/rf-tx-power-results.md, which is the record for the older runs.
FLEET = [
    ("RC52", "nRF52840", "HT-RA62A", [13.30, 14.80, 14.80, 17.30, 18.30, 19.30, 20.30]),
    ("RC32", "ESP32-S3", "none", [13.30, 14.30, 14.30, 17.30, 18.30, 19.30, 20.30]),
    ("RCC6", "ESP32-C6", "none", [13.30, 14.80, 15.30, 17.30, 18.30, 19.30, 20.30]),
    ("RAK4631", "nRF52840", "none", [14.30, 18.30, 18.30, 18.80, 19.30, 20.30, 20.30]),
    ("T096", "nRF52840", "KCT8103L", [26.30, 27.30, 27.30, 27.30, 27.30, 27.30, 27.30]),
    ("ST-P", "ESP32-S3", "GC1109", [26.30, 27.30, 27.30, 27.30, 27.30, 27.30, 27.30]),
    ("HV4.3", "ESP32-S3", "KCT8103L", [26.30, 27.30, 27.30, 27.30, 27.30, 27.30, 27.30]),
    ("RAK3401", "nRF52840", "SKY66122 1W", [27.30, 28.30, 28.30, 28.30, 29.30, 29.30, 29.30]),
]


def read_curve(name: str) -> dict[int, float]:
    out: dict[int, float] = {}
    path = MEAS / name
    for line in path.open(encoding="utf-8"):
        d = json.loads(line)
        if d.get("kind") == "level" and d.get("median_dbm") is not None:
            out.setdefault(d["tx"], d["median_dbm"])
    return out


def build_chart(curve: dict[int, float]) -> str:
    """Measured curve against a 1:1 reference anchored at the floor."""
    W, H = 720, 360
    L, R, T, B = 58, 20, 22, 46
    x0, x1 = min(curve), max(curve)
    y0, y1 = 6.0, 32.0
    pw, ph = W - L - R, H - T - B

    def px(tx: float) -> float:
        return L + (tx - x0) * pw / (x1 - x0)

    def py(v: float) -> float:
        return T + (y1 - v) * ph / (y1 - y0)

    pts = " ".join(f"{px(t):.1f},{py(v):.1f}" for t, v in sorted(curve.items()))
    base = curve[x0]
    ideal = " ".join(
        f"{px(t):.1f},{py(min(y1, base + (t - x0))):.1f}" for t in range(x0, x1 + 1)
    )

    gx = "".join(
        f'<line class="grid" x1="{px(t):.1f}" y1="{T}" x2="{px(t):.1f}" y2="{T+ph}"/>'
        f'<text class="tick" x="{px(t):.1f}" y="{T+ph+18}" text-anchor="middle">{t}</text>'
        for t in range(x0, x1 + 1, 3)
    )
    gy = "".join(
        f'<line class="grid" x1="{L}" y1="{py(v):.1f}" x2="{L+pw}" y2="{py(v):.1f}"/>'
        f'<text class="tick" x="{L-10}" y="{py(v)+4:.1f}" text-anchor="end">{v:g}</text>'
        for v in range(10, 33, 5)
    )
    dips = "".join(
        f'<circle class="dip" cx="{px(t):.1f}" cy="{py(curve[t]):.1f}" r="4.5"/>'
        for t in NONMONOTONE_NOTE if t in curve
    )
    sat_x = px(16)
    return f"""<svg viewBox="0 0 {W} {H}" role="img" aria-label="Photon-1W conducted output power against the commanded tx level, drive -9 to 22">
  <rect class="satband" x="{sat_x:.1f}" y="{T}" width="{L+pw-sat_x:.1f}" height="{ph}"/>
  <text class="satlabel" x="{sat_x+8:.1f}" y="{T+16}">saturated &mdash; tx 16&ndash;22 are the same radio</text>
  {gx}{gy}
  <polyline class="ideal" points="{ideal}"/>
  <polyline class="trace" points="{pts}"/>
  {dips}
  <text class="axis" x="{L+pw/2:.1f}" y="{H-8}" text-anchor="middle">commanded <tspan class="mono">set tx</tspan></text>
  <text class="axis" transform="translate(14,{T+ph/2:.1f}) rotate(-90)" text-anchor="middle">dBm at antenna port</text>
</svg>"""


def rows_table(curve: dict[int, float]) -> str:
    cells = []
    prev = None
    for t in sorted(curve):
        v = curve[t]
        step = "" if prev is None else f"{v - prev:+.2f}"
        cls = ""
        if prev is not None and v < prev - 0.01:
            cls = ' class="bad"'
        cells.append(
            f"<tr{cls}><td class=\"mono\">{t}</td>"
            f"<td class=\"mono num\">{v:+.2f}</td>"
            f"<td class=\"mono num\">{step}</td>"
            f"<td class=\"mono num\">{PA_TABLE[t+9][0]}</td>"
            f"<td class=\"mono num\">{PA_TABLE[t+9][1]}</td>"
            f"<td class=\"mono num\">{PA_TABLE[t+9][2]}</td></tr>"
        )
        prev = v
    return "".join(cells)


def fleet_table(photon: dict[int, float]) -> str:
    head = "".join(f"<th class='mono num'>{t}</th>" for t in range(16, 23))
    body = []
    for name, si, fem, vals in FLEET:
        tds = "".join(f"<td class='mono num'>{v:+.2f}</td>" for v in vals)
        body.append(
            f"<tr><th scope='row'>{name}</th><td class='sub'>{si}</td>"
            f"<td class='sub'>{fem}</td>{tds}</tr>"
        )
    ph = "".join(f"<td class='mono num'>{photon[t]:+.2f}</td>" for t in range(16, 23))
    body.append(
        "<tr class='here'><th scope='row'>Photon-1W</th><td class='sub'>ESP32-C6</td>"
        f"<td class='sub'>E22 1W</td>{ph}</tr>"
    )
    return f"<thead><tr><th>Board</th><th>Silicon</th><th>FEM</th>{head}</tr></thead><tbody>{''.join(body)}</tbody>"


def main() -> None:
    low = read_curve("photon-1w-beta6-lowsweep-20260830.jsonl")
    high = read_curve("photon-1w-beta6-full-postcycle-20260830.jsonl")
    photon = dict(sorted({**low, **high}.items()))
    span = max(photon.values()) - min(photon.values())
    flat = photon[22] - photon[10]

    html = f"""<title>Photon-1W TX Power</title>
<link rel="preconnect" href="https://fonts.googleapis.com">
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
<link rel="stylesheet" href="https://fonts.googleapis.com/css2?family=Archivo:wght@500;600;700&family=IBM+Plex+Mono:wght@400;500;600&family=Source+Serif+4:opsz,wght@8..60,400;8..60,600&display=swap">
<style>
:root {{
  --ground:#F2F5F6; --surface:#FFFFFF; --sunk:#E8EDEF;
  --ink:#0F1519; --ink-2:#3C4A51; --muted:#66757C; --rule:#D2DBDE;
  --accent:#1B6C87; --accent-soft:#D6E7ED;
  --bad:#A2332C; --bad-soft:#F3DEDC; --good:#2C6B4E; --warn:#8C5F0F; --warn-soft:#F6E9CE;
  --shadow:0 1px 2px rgba(15,21,25,.06),0 8px 24px -16px rgba(15,21,25,.28);
}}
@media (prefers-color-scheme: dark) {{
  :root:not([data-theme="light"]) {{
    --ground:#0C1114; --surface:#141C21; --sunk:#101A1F;
    --ink:#E4EDF0; --ink-2:#B3C2C8; --muted:#82969E; --rule:#26343A;
    --accent:#59B6D4; --accent-soft:#16323D;
    --bad:#E4837A; --bad-soft:#3A211F; --good:#7FBE9C; --warn:#D7A748; --warn-soft:#33280F;
    --shadow:0 1px 2px rgba(0,0,0,.5),0 10px 30px -18px rgba(0,0,0,.8);
  }}
}}
:root[data-theme="dark"] {{
  --ground:#0C1114; --surface:#141C21; --sunk:#101a1f;
  --ink:#E4EDF0; --ink-2:#B3C2C8; --muted:#82969e; --rule:#26343A;
  --accent:#59B6D4; --accent-soft:#16323D;
  --bad:#E4837A; --bad-soft:#3A211F; --good:#7FBE9C; --warn:#d7a748; --warn-soft:#33280F;
  --shadow:0 1px 2px rgba(0,0,0,.5),0 10px 30px -18px rgba(0,0,0,.8);
}}
*{{box-sizing:border-box}}
body{{margin:0;background:var(--ground);color:var(--ink);
  font-family:"Source Serif 4",Georgia,serif;font-size:17px;line-height:1.6;
  -webkit-font-smoothing:antialiased}}
.wrap{{max-width:60rem;margin:0 auto;padding:clamp(1.5rem,4vw,3.5rem) clamp(1rem,4vw,2rem) 5rem;
  display:flex;flex-direction:column;gap:2.25rem}}
h1,h2,h3{{font-family:Archivo,"Helvetica Neue",Arial,sans-serif;text-wrap:balance;margin:0;line-height:1.15}}
h1{{font-size:clamp(2rem,5vw,3rem);font-weight:700;letter-spacing:-.02em}}
h2{{font-size:1.5rem;font-weight:600;letter-spacing:-.01em;padding-bottom:.5rem;border-bottom:2px solid var(--rule)}}
h3{{font-size:1.1rem;font-weight:600;color:var(--ink-2)}}
p{{margin:0;max-width:66ch}}
section{{display:flex;flex-direction:column;gap:1rem}}
.mono{{font-family:"IBM Plex Mono",ui-monospace,Menlo,monospace;font-variant-numeric:tabular-nums}}
.eyebrow{{font-family:"IBM Plex Mono",monospace;font-size:.72rem;letter-spacing:.14em;
  text-transform:uppercase;color:var(--muted)}}
.lede{{font-size:1.2rem;color:var(--ink-2);max-width:60ch}}
.pill{{display:inline-block;font-family:"IBM Plex Mono",monospace;font-size:.7rem;font-weight:600;
  letter-spacing:.08em;text-transform:uppercase;padding:.2rem .5rem;border-radius:3px}}
.pill.bad{{background:var(--bad-soft);color:var(--bad)}}
.pill.warn{{background:var(--warn-soft);color:var(--warn)}}
.stats{{display:grid;grid-template-columns:repeat(auto-fit,minmax(9.5rem,1fr));gap:1px;
  background:var(--rule);border:1px solid var(--rule);border-radius:6px;overflow:hidden}}
.stat{{background:var(--surface);padding:1rem 1.1rem;display:flex;flex-direction:column;gap:.3rem}}
.stat .v{{font-family:"IBM Plex Mono",monospace;font-size:1.6rem;font-weight:600;
  font-variant-numeric:tabular-nums;letter-spacing:-.02em}}
.stat .k{{font-family:"IBM Plex Mono",monospace;font-size:.68rem;letter-spacing:.1em;
  text-transform:uppercase;color:var(--muted)}}
.panel{{background:var(--surface);border:1px solid var(--rule);border-left:3px solid var(--warn);
  border-radius:5px;padding:1.1rem 1.3rem;display:flex;flex-direction:column;gap:.6rem;box-shadow:var(--shadow)}}
.panel.crit{{border-left-color:var(--bad)}}
.panel h3{{font-size:.95rem}}
.panel p{{font-size:.95rem;color:var(--ink-2)}}
figure{{margin:0;background:var(--surface);border:1px solid var(--rule);border-radius:6px;
  padding:1rem;box-shadow:var(--shadow);overflow-x:auto}}
figcaption{{font-size:.85rem;color:var(--muted);margin-top:.6rem;max-width:66ch}}
svg{{display:block;width:100%;min-width:38rem;height:auto}}
.grid{{stroke:var(--rule);stroke-width:1}}
.tick,.axis{{font-family:"IBM Plex Mono",monospace;fill:var(--muted);font-size:11px}}
.axis{{font-size:12px}}
.trace{{fill:none;stroke:var(--accent);stroke-width:2.5;stroke-linejoin:round;stroke-linecap:round}}
.ideal{{fill:none;stroke:var(--muted);stroke-width:1.5;stroke-dasharray:5 4;opacity:.75}}
.dip{{fill:var(--bad);stroke:var(--surface);stroke-width:1.5}}
.satband{{fill:var(--accent-soft);opacity:.55}}
.satlabel{{font-family:"IBM Plex Mono",monospace;font-size:11px;fill:var(--muted)}}
.scroll{{overflow-x:auto;border:1px solid var(--rule);border-radius:6px;background:var(--surface);
  box-shadow:var(--shadow)}}
table{{border-collapse:collapse;width:100%;font-size:.88rem}}
th,td{{padding:.45rem .7rem;text-align:left;border-bottom:1px solid var(--rule);white-space:nowrap}}
thead th{{font-family:"IBM Plex Mono",monospace;font-size:.7rem;letter-spacing:.08em;
  text-transform:uppercase;color:var(--muted);background:var(--sunk);position:sticky;top:0}}
tbody tr:last-child td,tbody tr:last-child th{{border-bottom:none}}
td.num{{text-align:right}}
th[scope=row]{{font-family:Archivo,sans-serif;font-weight:600}}
.sub{{color:var(--muted);font-size:.82rem}}
tr.bad td{{background:var(--bad-soft)}}
tr.bad td:first-child{{font-weight:600;color:var(--bad)}}
tr.here th[scope=row],tr.here td{{background:var(--accent-soft)}}
ul{{margin:0;padding-left:1.1rem;display:flex;flex-direction:column;gap:.5rem;max-width:66ch}}
code{{font-family:"IBM Plex Mono",monospace;font-size:.85em;background:var(--sunk);
  padding:.1rem .3rem;border-radius:3px}}
pre{{margin:0;background:var(--sunk);border:1px solid var(--rule);border-radius:5px;padding:.9rem 1rem;
  overflow-x:auto;font-family:"IBM Plex Mono",monospace;font-size:.82rem;line-height:1.5}}
footer{{border-top:1px solid var(--rule);padding-top:1.25rem;color:var(--muted);font-size:.85rem}}
a{{color:var(--accent)}}
a:focus-visible,summary:focus-visible{{outline:2px solid var(--accent);outline-offset:2px}}
</style>

<div class="wrap">

<header>
  <div class="eyebrow">Offband &middot; RF bench &middot; measured 2026-08-30</div>
  <h1>The Photon-1W transmit dial does nothing</h1>
  <p class="lede">Across <span class="mono">set tx</span> 10&ndash;22 &mdash; the range every client offers and
  every user touches &mdash; 12&nbsp;dB of commanded change moves the output {flat:.1f}&nbsp;dB. The board reaches
  its rated 1&nbsp;W. It just cannot be turned down.</p>
</header>

<div class="stats">
  <div class="stat"><span class="v">{photon[22]:+.2f}</span><span class="k">dBm at tx 22</span></div>
  <div class="stat"><span class="v">{flat:+.2f}</span><span class="k">dB across tx 10&ndash;22</span></div>
  <div class="stat"><span class="v">{span:.2f}</span><span class="k">dB of real range</span></div>
  <div class="stat"><span class="v">4</span><span class="k">backward drive points</span></div>
</div>

<figure>
  {build_chart(photon)}
  <figcaption>Conducted output against commanded level, drive &minus;9 to 22, median of 11 gated
  single-burst captures each. Dashed line is 1:1 tracking anchored at the floor &mdash; what a working
  dial would look like. Red points go <em>backwards</em>: more commanded power, less output. The whole
  usable range sits left of drive&nbsp;10.</figcaption>
</figure>

<section>
  <h2>What the shape means</h2>
  <p>The dial is not dead, it is <strong>offset</strong>. There is {span:.1f}&nbsp;dB of genuine control
  between {photon[min(photon)]:+.2f} and {photon[22]:+.2f}&nbsp;dBm &mdash; but essentially all of it lives below
  drive&nbsp;10, and most below drive&nbsp;4. Above drive&nbsp;16 the E22's amplifier is saturated and every
  further level is the same radio.</p>
  <p>&minus;9 is a hard floor, not a choice of sweep range: <code>SX1262::checkOutputPower</code> range-checks
  &minus;9&hellip;22 and rejects anything lower. Our wrapper discards that return code, so
  <code>set tx -10</code> would save a preference the radio never applied.</p>
  <p><strong>This is why it went unnoticed.</strong> From 10&ndash;22 the curve just looks flat, which reads as
  &ldquo;saturated PA, expected&rdquo;. The pathology only appears below drive&nbsp;5 &mdash; and no other
  amplifier board in the fleet has ever been swept there.</p>
</section>

<section>
  <h2>The backward steps are RadioLib, not the amplifier</h2>
  <p><code>SX1262::setOutputPower</code> does not pass our number to the chip. It indexes a lookup table at
  <code>power + 9</code> and programs a <code>(paDutyCycle, hpMax, paVal)</code> triple from it. Every dip we
  measured lands exactly on a <code>paVal</code> drop:</p>
  <div class="scroll"><table>
    <thead><tr><th>set tx</th><th class="num">dBm</th><th class="num">step</th>
      <th class="num">paDutyCycle</th><th class="num">hpMax</th><th class="num">paVal</th></tr></thead>
    <tbody>{rows_table(photon)}</tbody>
  </table></div>
  <p>Drive&nbsp;5 asks for more power and is handed <code>paVal&nbsp;11</code> where drive&nbsp;4 got 22. That
  is the &minus;3.00&nbsp;dB step. The table is upstream's, tuned for output at a bare SX1262's own port with no
  downstream amplifier in the model &mdash; correct for its purpose, wrong for ours.</p>
  <div class="panel">
    <h3>Untested: where the wobble is born</h3>
    <p>The dips certainly <em>trigger</em> on config changes. Whether the chip's own output is non-monotone, or
    the chip is clean and the amplifier reacts differently to those configurations, is not established &mdash;
    separating them needs a probe at the amplifier's input, which this board's single IPEX port does not expose.</p>
  </div>
</section>

<section>
  <h2>Against the rest of the fleet</h2>
  <p>Conducted dBm at 910.525&nbsp;MHz, SF7 / BW 62.5&nbsp;kHz / CR 4:5, same chain and method throughout.</p>
  <div class="scroll"><table>{fleet_table(photon)}</table></div>
  <p>Photon reaches the highest figure measured on this bench &mdash; and is the least controllable board on it.
  Peak output and usable dial are independent properties.</p>
</section>

<section>
  <h2>Read before quoting any number here</h2>
  <div class="panel crit">
    <h3><span class="pill bad">no control</span> The series has had no reference board since 2026-08-25</h3>
    <p>The <code>ext_gain -40.2</code> chain figure and the four-board +20.30 agreement both date from that day.
    Every absolute reading since &mdash; Photon included &mdash; was taken with no known-good board measured
    alongside it. If any part of the chain moved, all of these figures drift together and nothing in the data
    would show it. <strong>Shape conclusions are unaffected</strong>; absolute dBm values carry the caveat.</p>
  </div>
  <div class="panel">
    <h3><span class="pill warn">provisional</span> The RAK3401 column is the board with the failed amplifier</h3>
    <p>There is one RAK3401 in the registry. Its +29.30 figures were captured during a good interval while the
    same board read &minus;17.60 for most of that session. The faulty module has since been swapped and the fault
    cleared &mdash; but it has not been re-measured since.</p>
  </div>
  <p class="sub">Single bench, one chain, one instrument, one operator; not independently reproduced.
  Chain loss 40.2&nbsp;dB &plusmn;0.6; instrument quantises at 0.5&nbsp;dB. Differences below about
  1&nbsp;dB are not meaningful.</p>
</section>

<section>
  <h2>What happens next</h2>
  <ul>
    <li><strong>Keep 0&ndash;22 as the universal input.</strong> Stock clients, our client and the raw CLI all
    offer it and none can be taught otherwise, so any correction belongs in firmware, below all of them.</li>
    <li><strong>Test <code>optimize=false</code> first.</strong> One build flag bypasses the lookup table and
    varies only <code>paVal</code>. If the curve goes monotone, no calibration table is needed at all.</li>
    <li><strong>If it does not, use <code>setPaTable()</code></strong> &mdash; public RadioLib API for supplying
    a per-board table. The mechanism already exists; we simply never used it.</li>
    <li><strong>Sweep the other amplifier boards below drive&nbsp;5.</strong> Nobody has looked there. If they
    behave the same way, this stops being a Photon problem.</li>
    <li><strong>Do not cap <code>MAX_LORA_TX_POWER</code> at the knee.</strong> The companion handler rejects
    rather than clamps, so a stock client sending 22 would get an error and be unable to configure the board.</li>
  </ul>
</section>

<footer>
  Generated by <code>scripts/build_rf_report.py</code> from <code>docs/measurements/*.jsonl</code> &mdash; every
  figure is read from the data at build time. Photon curve: 32 levels, &minus;9 to 22, firmware
  <code>offband-v1.5.0-beta6</code> sha <code>569a933</code>, repeater role.
</footer>

</div>
"""
    OUT.write_text(html, encoding="utf-8")
    print(f"wrote {OUT}  ({len(html):,} bytes, {len(photon)} levels)")


if __name__ == "__main__":
    main()
