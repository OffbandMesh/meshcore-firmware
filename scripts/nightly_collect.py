#!/usr/bin/env python3
"""Aggregate the nightly build's per-chunk results into one document (#2538).

WHY RECONCILIATION IS THE POINT
-------------------------------
The naive version of this script concatenates the chunk files and calls it a
report. That is wrong in the one case that matters: a chunk killed by OOM,
timeout or infrastructure never writes results for the envs it did not reach,
so those envs are simply ABSENT. An absent env reads, to anyone skimming, as an
env with nothing wrong with it.

So this script does not report what came back. It reports what came back
RECONCILED AGAINST WHAT WAS EXPECTED, and turns every gap into an explicit
`skipped` row. "No answer" and "fine" are different states and the report has to
distinguish them -- the same reason the repo's standing rule prefers a visible
error to silent data loss.

It also refuses to report a duplicate env twice, because two rows for one env
would quietly double-count in the pass/fail totals that Epic B's graduation
decision reads.
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import sys
from collections import Counter
from pathlib import Path

_spec = importlib.util.spec_from_file_location(
    "nightly_envs", Path(__file__).with_name("nightly_envs.py")
)
assert _spec and _spec.loader
ne = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ne)

SCHEMA = 1


def expected_envs(all_envs: list[str], chunks: int, only_chunk: int | None) -> list[str]:
    """The envs this run was supposed to build."""
    parts = ne.partition(all_envs, min(chunks, len(all_envs)))
    if only_chunk is not None:
        if not 0 <= only_chunk < len(parts):
            raise ValueError(f"only_chunk {only_chunk} out of range for {len(parts)} chunks")
        return list(parts[only_chunk])
    return [e for part in parts for e in part]


def load_records(results_dir: Path) -> tuple[list[dict], list[str]]:
    """Every result row found, plus notes about anything unreadable.

    A malformed line is NOTED, never fatal. One corrupt row must not discard a
    night's worth of results for 681 other envs.
    """
    records: list[dict] = []
    notes: list[str] = []
    for path in sorted(results_dir.glob("*.jsonl")) if results_dir.is_dir() else []:
        for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            line = line.strip()
            if not line:
                continue
            try:
                rec = json.loads(line)
            except json.JSONDecodeError:
                notes.append(f"{path.name}:{n}: unparseable line, ignored")
                continue
            if not isinstance(rec, dict) or "env" not in rec or "status" not in rec:
                notes.append(f"{path.name}:{n}: row missing env/status, ignored")
                continue
            records.append(rec)
    return records, notes


def reconcile(records: list[dict], expected: list[str]) -> tuple[list[dict], list[str]]:
    """Merge reported rows with explicit `skipped` rows for everything missing."""
    notes: list[str] = []
    seen: dict[str, dict] = {}
    for rec in records:
        env = rec["env"]
        if env in seen:
            notes.append(f"duplicate row for {env}, keeping the first")
            continue
        seen[env] = rec
    exp = set(expected)
    for env in sorted(set(seen) - exp):
        notes.append(f"{env} reported but was not expected in this run")
    rows = [seen.get(e) or ne.result_record(e, "skipped", 0, "") for e in expected]
    for e in sorted(set(seen) - exp):
        rows.append(seen[e])
    return rows, notes


def summarize(rows: list[dict]) -> dict:
    by_status = Counter(r.get("status", "?") for r in rows)
    by_error = Counter(
        r.get("error_class") or "unclassified" for r in rows if r.get("status") == "fail"
    )
    return {
        "total": len(rows),
        "pass": by_status.get("pass", 0),
        "fail": by_status.get("fail", 0),
        "skipped": by_status.get("skipped", 0),
        "release_eligible_pass": sum(
            1 for r in rows if r.get("status") == "pass" and r.get("release_eligible")
        ),
        "by_error_class": dict(sorted(by_error.items())),
    }


def render_issue_body(doc: dict) -> str:
    s = doc["summary"]
    rows = doc["results"]
    out = [
        "_Maintained automatically by `.github/workflows/nightly-build.yml` (#2538)._",
        "_Rewritten on every run. Do not edit by hand — edits are overwritten._",
        "",
        f"**Run** [{doc['run_id']}](../../actions/runs/{doc['run_id']}) · "
        f"**commit** `{doc['commit'][:8]}` · **{doc['timestamp']}**",
        "",
        "| | count |",
        "|---|---|",
        f"| envs expected | {s['total']} |",
        f"| pass | {s['pass']} |",
        f"| **fail** | **{s['fail']}** |",
        f"| skipped (chunk never reached them) | {s['skipped']} |",
        f"| release-eligible and passing | {s['release_eligible_pass']} |",
        "",
    ]
    if s["skipped"]:
        out += [
            f"> **{s['skipped']} env(s) have no result.** A chunk did not reach them — "
            "killed, timed out, or never started. These are *unknown*, not passing.",
            "",
        ]
    if s["fail"]:
        out.append("## Failing, grouped by class")
        out.append("")
        for cls, n in doc["summary"]["by_error_class"].items():
            out.append(f"### `{cls}` — {n}")
            out.append("")
            names = [r["env"] for r in rows if r.get("status") == "fail"
                     and (r.get("error_class") or "unclassified") == cls]
            out += [f"- `{e}`" for e in sorted(names)[:200]]
            if len(names) > 200:
                out.append(f"- …and {len(names) - 200} more (see the run artifact)")
            out.append("")
    elif s["skipped"]:
        # NOT "every expected env built" -- some were never measured. A report
        # that claims completeness it does not have is worse than no report.
        out += ["## No failures among the envs that ran", "",
                f"Nothing that ran failed, but {s['skipped']} env(s) were never "
                "measured. This run is not a complete survey.", ""]
    else:
        out += ["## No failures", "", "Every expected env built.", ""]
    if s["skipped"]:
        out.append("## No result")
        out.append("")
        out += [f"- `{r['env']}`" for r in rows if r.get("status") == "skipped"][:200]
        out.append("")
    if doc.get("notes"):
        out += ["## Notes", ""] + [f"- {n}" for n in doc["notes"]] + [""]
    return "\n".join(out)


def build_document(
    results_dir: Path, all_envs: list[str], chunks: int, only_chunk: int | None,
    run_id: str, commit: str, timestamp: str,
) -> dict:
    records, load_notes = load_records(results_dir)
    expected = expected_envs(all_envs, chunks, only_chunk)
    rows, rec_notes = reconcile(records, expected)
    return {
        "schema": SCHEMA,
        "run_id": run_id,
        "commit": commit,
        "timestamp": timestamp,
        "chunks": chunks,
        "only_chunk": only_chunk,
        "summary": summarize(rows),
        "notes": load_notes + rec_notes,
        "results": rows,
    }


def main(argv: list[str] | None = None) -> int:
    import datetime as _dt

    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--results-dir", required=True)
    ap.add_argument("--config", help="saved pio project config JSON")
    ap.add_argument("--chunks", type=int, required=True)
    ap.add_argument("--only-chunk", type=int)
    ap.add_argument("--run-id", default="0")
    ap.add_argument("--commit", default="0" * 40)
    ap.add_argument("--out", required=True)
    ap.add_argument("--summary-out")
    ap.add_argument("--issue-body-out")
    ap.add_argument("--timestamp")
    ap.add_argument(
        "--tolerate-env-failures",
        action="store_true",
        help=(
            "Exit 0 even when envs FAILED to build, as long as every expected env "
            "was actually measured. For the pull_request smoke run only: there the "
            "sampled chunk is arbitrary, so a genuinely broken env in it says "
            "nothing about the change under review. A SKIPPED env still fails -- "
            "that is the pipeline not working, which is exactly what the smoke "
            "run is for. Never pass this on a scheduled run."
        ),
    )
    args = ap.parse_args(argv)

    with open(args.config, encoding="utf-8") as fh:
        all_envs = ne.resolve_envs(json.load(fh))
    if not all_envs:
        print("no envs resolved -- cannot reconcile", file=sys.stderr)
        return 1

    doc = build_document(
        Path(args.results_dir), all_envs, args.chunks, args.only_chunk,
        args.run_id, args.commit,
        args.timestamp or _dt.datetime.now(_dt.timezone.utc).isoformat(timespec="seconds"),
    )
    Path(args.out).write_text(json.dumps(doc, indent=2), encoding="utf-8")

    s = doc["summary"]
    line = (f"nightly: {s['pass']} pass, {s['fail']} fail, {s['skipped']} skipped "
            f"of {s['total']} expected")
    print(line)
    body = render_issue_body(doc)
    if args.issue_body_out:
        Path(args.issue_body_out).write_text(body, encoding="utf-8")
    if args.summary_out:
        with open(args.summary_out, "a", encoding="utf-8") as fh:
            fh.write(body)

    # A skipped env is an unanswered question, so it fails the job too -- the run
    # must not read as a clean survey when part of the fleet went unmeasured.
    #
    # --tolerate-env-failures drops only the `fail` half of that, and only for the
    # PR smoke run. Rationale: the smoke run exists to prove the pipeline works,
    # and it samples ONE arbitrary chunk. On 2026-12-14 that chunk happened to
    # hold Ebyte_EoRa-S3_Repeater, which is 4,608 bytes over its app slot -- a
    # real defect the nightly found, but one that has nothing to do with any PR
    # touching this workflow. Left as-is the check is red on every such PR
    # forever, and a permanently red check is one people stop reading.
    #
    # `skipped` is deliberately NOT tolerated: a chunk that died, a loop that
    # aborted or an enumerator that under-reported all surface as skipped rows,
    # and those are pipeline faults the smoke run must still catch.
    if args.tolerate_env_failures:
        return 1 if s["skipped"] else 0
    return 1 if (s["fail"] or s["skipped"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
