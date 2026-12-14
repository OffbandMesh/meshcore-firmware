#!/usr/bin/env python3
"""Self-test for scripts/nightly_collect.py (#2538).

The negative cases carry the weight. This script's whole reason to exist is that
a chunk killed mid-way leaves envs with NO row, and a report that omits them
reads as "those are fine." Several checks below exist specifically to fail if
someone later "simplifies" this into a concatenation of the chunk files.
"""

from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
from pathlib import Path

_spec = importlib.util.spec_from_file_location(
    "nightly_collect", Path(__file__).with_name("nightly_collect.py")
)
assert _spec and _spec.loader
nc = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(nc)

failures: list[str] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    if cond:
        print(f"  ok   {name}")
    else:
        print(f"  FAIL {name} {detail}")
        failures.append(name)


def raises(fn, exc=Exception) -> bool:
    try:
        fn()
    except exc:
        return True
    except Exception:
        return False
    return False


ENVS = [f"e{i:02d}" for i in range(10)]


def rec(env, status="pass", err=None):
    return {"env": env, "status": status, "release_eligible": not env.endswith("_diag"),
            "duration_s": 1, "flash_bytes": 10, "ram_bytes": 5, "error_class": err}


def dir_with(lines: list[str]):
    d = Path(tempfile.mkdtemp(prefix="nc-"))
    (d / "chunk-0.jsonl").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return d


# ------------------------------------------------------------ 1. expected_envs

check("expected_envs covers every env when no chunk is singled out",
      sorted(nc.expected_envs(ENVS, 3, None)) == sorted(ENVS))
check("expected_envs with only_chunk returns just that slice",
      nc.expected_envs(ENVS, 5, 0) == nc.ne.partition(ENVS, 5)[0])
check("expected_envs rejects an out-of-range chunk",
      raises(lambda: nc.expected_envs(ENVS, 5, 99), ValueError))
check("expected_envs tolerates chunks > env count",
      sorted(nc.expected_envs(ENVS, 50, None)) == sorted(ENVS))

# ------------------------------------------------------------ 2. the core guarantee

partial = dir_with([json.dumps(rec(e)) for e in ENVS[:4]])
rows, notes = nc.reconcile(*(lambda r: (r[0], ENVS))(nc.load_records(partial)))
by = {r["env"]: r["status"] for r in rows}

check("A DEAD CHUNK'S UNREACHED ENVS APPEAR AS skipped, NOT MISSING",
      all(by.get(e) == "skipped" for e in ENVS[4:]),
      f"got {by}")
check("every expected env has exactly one row",
      len(rows) == len(ENVS) and len({r['env'] for r in rows}) == len(ENVS))
check("the envs that did build keep their reported status",
      all(by[e] == "pass" for e in ENVS[:4]))
check("a skipped row is not counted as a pass",
      nc.summarize(rows)["pass"] == 4 and nc.summarize(rows)["skipped"] == 6)

# ------------------------------------------------------------ 3. robustness

junk = dir_with(["{not json", json.dumps(rec("e00")), "", json.dumps({"no": "env"})])
recs, load_notes = nc.load_records(junk)
check("an unparseable line is noted and skipped, not fatal",
      len(recs) == 1 and any("unparseable" in n for n in load_notes), f"{load_notes}")
check("a row missing env/status is noted and skipped",
      any("missing env/status" in n for n in load_notes))

dupes = dir_with([json.dumps(rec("e00", "pass")), json.dumps(rec("e00", "fail", "compile"))])
rows_d, notes_d = nc.reconcile(nc.load_records(dupes)[0], ENVS)
check("a duplicated env is counted once, not twice",
      sum(1 for r in rows_d if r["env"] == "e00") == 1)
check("the duplicate is noted rather than silently dropped",
      any("duplicate row" in n for n in notes_d))

extra = dir_with([json.dumps(rec("not_in_this_run"))])
rows_x, notes_x = nc.reconcile(nc.load_records(extra)[0], ENVS)
check("an unexpected env is reported AND noted, never discarded",
      any(r["env"] == "not_in_this_run" for r in rows_x)
      and any("not expected" in n for n in notes_x))

check("a missing results directory yields no rows rather than raising",
      nc.load_records(Path(tempfile.mkdtemp()) / "nope") == ([], []))

# ------------------------------------------------------------ 4. summarize

mixed = [rec("a"), rec("b", "fail", "compile"), rec("c", "fail", "link"),
         rec("d", "fail", None), rec("e_diag", "pass"), rec("f", "skipped")]
s = nc.summarize(mixed)
check("summarize counts each status", (s["pass"], s["fail"], s["skipped"]) == (2, 3, 1),
      f"got {s}")
check("an unclassified failure is grouped as unclassified, not dropped",
      s["by_error_class"].get("unclassified") == 1, f"got {s['by_error_class']}")
check("release_eligible_pass excludes _diag envs",
      s["release_eligible_pass"] == 1, f"got {s['release_eligible_pass']}")

# ------------------------------------------------------------ 5. issue body

doc = nc.build_document(partial, ENVS, 1, None, "999", "c" * 40, "2026-12-14T07:00:00Z")
body = nc.render_issue_body(doc)
check("the issue body warns that skipped envs are unknown, not passing",
      "not passing" in body or "unknown" in body.lower())
check("the issue body says it is machine-maintained and not to edit it",
      "overwritten" in body)
check("the issue body links the run", "/actions/runs/999" in body)
check("the schema version is recorded in the document", doc["schema"] == nc.SCHEMA == 1)

check("a run with skips but no failures does NOT claim every env built",
      "Every expected env built" not in body
      and "not a complete survey" in body,
      f"body said: {body[:400]}")

clean = dir_with([json.dumps(rec(e)) for e in ENVS])
doc_ok = nc.build_document(clean, ENVS, 1, None, "1", "a" * 40, "t")
check("an all-green run reports no failures", doc_ok["summary"]["fail"] == 0)
check("an all-green run's body says so", "No failures" in nc.render_issue_body(doc_ok))

# ------------------------------------------------------------ 6. exit status

with tempfile.TemporaryDirectory() as td:
    cfg = Path(td) / "cfg.json"
    cfg.write_text(json.dumps([[f"env:{e}", []] for e in ENVS]), encoding="utf-8")
    out = Path(td) / "out.json"

    check("a complete, all-passing run exits 0",
          nc.main(["--results-dir", str(clean), "--config", str(cfg), "--chunks", "1",
                   "--out", str(out), "--timestamp", "t"]) == 0)
    check("a run with unmeasured envs exits non-zero, so it cannot read as clean",
          nc.main(["--results-dir", str(partial), "--config", str(cfg), "--chunks", "1",
                   "--out", str(out), "--timestamp", "t"]) == 1)
    failing = dir_with([json.dumps(rec(e, "fail", "compile")) for e in ENVS])
    check("a run with failures exits non-zero",
          nc.main(["--results-dir", str(failing), "--config", str(cfg), "--chunks", "1",
                   "--out", str(out), "--timestamp", "t"]) == 1)
    check("the written document is valid JSON carrying every expected env",
          len(json.loads(out.read_text(encoding="utf-8"))["results"]) == len(ENVS))

    # --tolerate-env-failures: the PR smoke run's narrow exemption (#2543).
    # Both directions are pinned, because the whole value of the flag is that it
    # relaxes EXACTLY ONE of the two failure classes.
    check("tolerate-env-failures lets a build failure pass",
          nc.main(["--results-dir", str(failing), "--config", str(cfg), "--chunks", "1",
                   "--out", str(out), "--timestamp", "t",
                   "--tolerate-env-failures"]) == 0)
    check("tolerate-env-failures does NOT excuse a skipped env",
          nc.main(["--results-dir", str(partial), "--config", str(cfg), "--chunks", "1",
                   "--out", str(out), "--timestamp", "t",
                   "--tolerate-env-failures"]) == 1)
    check("tolerate-env-failures still reports the failure in the document",
          sum(1 for r in json.loads(out.read_text(encoding="utf-8"))["results"]
              if r["status"] in ("fail", "skipped")) > 0)
    check("without the flag the same failing results still exit non-zero",
          nc.main(["--results-dir", str(failing), "--config", str(cfg), "--chunks", "1",
                   "--out", str(out), "--timestamp", "t"]) == 1)

    empty_cfg = Path(td) / "empty.json"
    empty_cfg.write_text(json.dumps([["platformio", []]]), encoding="utf-8")
    check("an empty env list refuses to produce a report",
          nc.main(["--results-dir", str(clean), "--config", str(empty_cfg),
                   "--chunks", "1", "--out", str(out)]) == 1)

print()
if failures:
    print(f"FAIL: {len(failures)} check(s) failed: {', '.join(failures)}")
    sys.exit(1)
print("OK: nightly_collect self-test passed.")
