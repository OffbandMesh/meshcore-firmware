#!/usr/bin/env python3
"""#1021: every shipped TX power map must give output that never goes backward.

The native test (test/test_tx_power_map) checks the shipped table against its own
copy of the agreed table. That cannot catch a table that was wrong when agreed or
a transcription error copied into both. This check goes to the evidence instead:
it reads the shipped table out of src/helpers/radiolib/TxPowerMaps.h and the
canonical sweeps the table was built from, and for every run in every sweep it
looks up the measured output at each user setting's raw drive. A user step that
reads lower than the step below it fails the check.

A table may use raw drives that read out of order (the E22 table uses raw 5 and 7,
which read below lower raws), because only the output at the selected drives
matters. That is exactly what this measures.

Run with no arguments to check the tree. `--self-test` proves the check fails on
a table that goes backward and on a missing measurement, and compiles the header
to prove that two table flags in one build are a compile error.
"""
import itertools
import json
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MAPS_H = ROOT / "src/helpers/radiolib/TxPowerMaps.h"

# Each shipped table, and the canonical sweeps (scripts/rf_sweep.py output) that
# measured the module it is for. A new table must be listed here, or the check
# fails: an unmeasured table is not allowed to ship.
EVIDENCE = {
    "kE22_900M30S": [
        "docs/measurements/photon-1w-canonical-20261207.jsonl",
        "docs/measurements/photon-1w-canonical-20261211.jsonl",
    ],
    "kWIO_L1_1W": [
        "docs/measurements/2734-wio-l1pro-1w-sweep-20261227.jsonl",
    ],
}

# Sweeps whose runs each measure one drive instead of the whole dial (#2734 ran
# every drive as its own run, two to ten times over). No single run is a curve,
# so the runs are pooled into one: the median of every run at each drive.
POOLED = {
    "docs/measurements/2734-wio-l1pro-1w-sweep-20261227.jsonl",
}

# Strict: no drop at all, in any run. The agreed E22 table meets this in every
# curve on file, so allowing slack would only hide a real regression.
TOLERANCE_DB = 0.0


def parse_tables(text):
    """name -> list of raw drives, for every `constexpr int8_t kX[kEntries] = {...};`."""
    out = {}
    for m in re.finditer(r"constexpr\s+int8_t\s+(k\w+)\s*\[\s*kEntries\s*\]\s*=\s*\{([^}]*)\}", text):
        body = re.sub(r"//[^\n]*", "", m.group(2))
        out[m.group(1)] = [int(v) for v in re.findall(r"-?\d+", body)]
    return out


def pool_levels(records):
    """{raw: median dBm over every record at that raw}, from level records."""
    by_raw = {}
    for rec in records:
        by_raw.setdefault(int(rec["tx"]), []).append(float(rec["median_dbm"]))
    return {raw: statistics.median(v) for raw, v in by_raw.items()}


def load_curves(paths):
    """list of (label, {raw: median_dbm}) -- one curve per run per file, or one
    pooled curve per file listed in POOLED."""
    curves = []
    for p in paths:
        runs = {}
        records = []
        with open(ROOT / p, encoding="utf-8") as f:
            for line in f:
                rec = json.loads(line)
                if rec.get("kind") == "level" and rec.get("median_dbm") is not None:
                    records.append(rec)
                    runs.setdefault(rec["run"], {})[int(rec["tx"])] = float(rec["median_dbm"])
        if p in POOLED:
            curves.append((f"{Path(p).name} pooled medians", pool_levels(records)))
            continue
        for run, levels in sorted(runs.items()):
            curves.append((f"{Path(p).name} run {run}", levels))
    return curves


def map_flags(text):
    """(flags counted on the guard line, flags that select a table).

    Backslash-continued lines are joined first, so a guard wrapped over several
    lines still reads. A guard that cannot be found counts nothing, which fails
    the self-test's "every table flag is counted" step rather than passing it."""
    text = text.replace("\\\n", " ")
    guard = re.search(r"#if\s+\(([^\n]*)\)\s*>\s*1", text)
    counted = set(re.findall(r"defined\s*\(\s*(OFFBAND_TX_MAP_\w+)\s*\)", guard.group(1))) if guard else set()
    selecting = set(re.findall(r"#\s*(?:el)?if\s+\(?\s*defined\s*\(\s*(OFFBAND_TX_MAP_\w+)\s*\)", text))
    return counted, selecting


def compile_with(flags):
    """Compile TxPowerMaps.h alone with these flags defined; (ok, stderr)."""
    cxx = shutil.which("g++") or shutil.which("c++")
    if cxx is None:
        return None, "no C++ compiler on PATH"
    with tempfile.TemporaryDirectory() as d:
        src = Path(d) / "maps.cpp"
        src.write_text('#include "helpers/radiolib/TxPowerMaps.h"\nint main() { return OFFBAND_HAS_TX_POWER_MAP; }\n',
                       encoding="utf-8")
        cmd = [cxx, "-std=c++17", "-fsyntax-only", "-I", str(ROOT / "src")] + [f"-D{f}" for f in flags] + [str(src)]
        r = subprocess.run(cmd, capture_output=True, text=True)
        return r.returncode == 0, r.stderr


def check_table(name, table, curves):
    """Return a list of failure strings; empty means the table passes."""
    fails = []
    if len(table) != 23:
        return [f"{name}: {len(table)} entries, expected 23 (user 0..22)"]
    if not curves:
        return [f"{name}: no measurements listed in EVIDENCE"]
    for label, levels in curves:
        prev = None
        for user, raw in enumerate(table):
            if raw not in levels:
                fails.append(f"{name} user {user}: raw {raw} was never measured in {label}")
                prev = None
                continue
            dbm = levels[raw]
            if prev is not None and dbm < prev[1] - TOLERANCE_DB:
                fails.append(f"{name} user {user} (raw {raw}) reads {dbm:+.2f} dBm, below user "
                             f"{prev[0]}'s {prev[1]:+.2f} dBm in {label}")
            prev = (user, dbm)
    return fails


def run_check():
    tables = parse_tables(MAPS_H.read_text(encoding="utf-8"))
    if not tables:
        print(f"FAIL: no tables found in {MAPS_H.relative_to(ROOT)}; the parser no longer matches it")
        return 1
    fails = []
    for name, table in tables.items():
        if name not in EVIDENCE:
            fails.append(f"{name}: shipped with no measurements listed in EVIDENCE")
            continue
        curves = load_curves(EVIDENCE[name])
        f = check_table(name, table, curves)
        fails += f
        if not f:
            print(f"ok: {name} never goes backward in {len(curves)} measured curves")
    for f in fails:
        print("FAIL:", f)
    return 1 if fails else 0


def self_test():
    curve = [("synthetic", {r: float(r) for r in range(-9, 23)})]
    good = list(range(0, 23))
    backward = list(range(0, 23))
    backward[10], backward[11] = 11, 10
    unmeasured = list(range(0, 23))
    unmeasured[5] = 99
    results = [
        ("monotone table passes", check_table("good", good, curve) == []),
        ("backward step fails", any("below user" in f for f in check_table("bwd", backward, curve))),
        ("unmeasured raw fails", any("never measured" in f for f in check_table("unm", unmeasured, curve))),
        ("wrong length fails", check_table("short", good[:22], curve) != []),
        ("no evidence fails", check_table("none", good, []) != []),
        ("parser reads the shipped header", "kE22_900M30S" in parse_tables(MAPS_H.read_text(encoding="utf-8"))),
        ("pooled runs give the median at each drive",
         pool_levels([{"tx": 4, "median_dbm": 25.9}, {"tx": 4, "median_dbm": 25.4}, {"tx": 4, "median_dbm": 25.9},
                      {"tx": 6, "median_dbm": 25.4}]) == {4: 25.9, 6: 25.4}),
    ]

    # The flag reader itself: a wrapped guard and spaced `defined (X)` still read,
    # and a table flag missing from the guard is reported as uncounted.
    wrapped = ("#if (defined(OFFBAND_TX_MAP_A) + \\\n     defined (OFFBAND_TX_MAP_B)) > 1\n#error x\n#endif\n"
               "#if defined(OFFBAND_TX_MAP_A)\n#elif defined (OFFBAND_TX_MAP_B)\n#elif defined(OFFBAND_TX_MAP_C)\n#endif\n")
    c, s = map_flags(wrapped)
    results.append(("a wrapped, spaced guard reads every flag", c == {"OFFBAND_TX_MAP_A", "OFFBAND_TX_MAP_B"}))
    results.append(("a table flag missing from the guard is caught", s - c == {"OFFBAND_TX_MAP_C"}))

    # The guard against two tables in one build: every flag that selects a table
    # must be counted on the guard line, and the compiler must reject each pair.
    text = MAPS_H.read_text(encoding="utf-8")
    counted, selecting = map_flags(text)
    results.append(("every table flag is counted on the guard line", bool(selecting) and selecting <= counted))
    for flag in sorted(selecting):
        ok, err = compile_with([flag])
        results.append((f"{flag} alone compiles" + (f" ({err.strip()})" if ok is None else ""), ok is True))
    ok, err = compile_with([])
    results.append(("no flag compiles" + (f" ({err.strip()})" if ok is None else ""), ok is True))
    for a, b in itertools.combinations(sorted(selecting), 2):
        ok, err = compile_with([a, b])
        results.append((f"{a} + {b} is a compile error",
                        ok is False and "more than one TX power map flag" in err))
    bad = [n for n, ok in results if not ok]
    for n, ok in results:
        print(("ok:   " if ok else "FAIL: ") + n)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(self_test() if "--self-test" in sys.argv else run_check())
