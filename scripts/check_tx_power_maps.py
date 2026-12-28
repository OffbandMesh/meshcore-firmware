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
a table that goes backward and on a missing measurement.
"""
import json
import re
import sys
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


def load_curves(paths):
    """list of (label, {raw: median_dbm}) -- one curve per run per file."""
    curves = []
    for p in paths:
        runs = {}
        with open(ROOT / p, encoding="utf-8") as f:
            for line in f:
                rec = json.loads(line)
                if rec.get("kind") == "level" and rec.get("median_dbm") is not None:
                    runs.setdefault(rec["run"], {})[int(rec["tx"])] = float(rec["median_dbm"])
        for run, levels in sorted(runs.items()):
            curves.append((f"{Path(p).name} run {run}", levels))
    return curves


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
    ]
    bad = [n for n, ok in results if not ok]
    for n, ok in results:
        print(("ok:   " if ok else "FAIL: ") + n)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(self_test() if "--self-test" in sys.argv else run_check())
