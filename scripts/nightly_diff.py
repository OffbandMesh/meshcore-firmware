#!/usr/bin/env python3
"""Diff two nightly survey documents and render the comment worth notifying on (#2736).

Epic A (#2538) surveys the whole env set nightly and rewrites issue #2558's body with
the current state. That body rewrite notifies NOBODY: GitHub generates notifications
for new issues, comments, assignments, mentions and state changes -- not for issue body
edits. The run conclusion carries no signal either, because nightly_collect.py exits 1
whenever any env fails (deliberately, so a failing survey cannot read as clean), so
every scheduled run to date concluded `failure`. A newly-broken board was therefore
indistinguishable from a healthy night.

This computes the one thing worth being woken for: which envs CHANGED STATE since the
previous run. The caller posts it as a comment, because comments notify.

Silence is a feature. A nightly alert that fires every night is the same as no alert,
which is the failure mode this exists to fix -- so when nothing changed state, this
renders nothing and the caller posts nothing.

What counts as a state change
-----------------------------
A survey row's status is one of `pass`, `fail`, `skipped`.

  regression  pass -> fail     reported, and triggers the comment
  recovery    fail -> pass     reported, and triggers the comment
  coverage    anything involving `skipped`, or an env present in only one of the
              two runs -- COUNTED but never reported as a health change, and never
              enough on its own to post a comment.

The coverage split is the load-bearing decision here. `skipped` means the survey did
not learn this env's state (a chunk died, the matrix was narrowed, `--only-chunk` was
used), which is not the same as the board being broken. Treating skipped as red would
fire a regression alert every time the chunking changed, and an alert that cries wolf
is one the owner learns to ignore. An env appearing or disappearing is the same kind of
event: Epic B (#2738) graduates envs into the release set, so new names arriving is
expected and routine, not news.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

# Enough to act on without being a wall. A toolchain change can red hundreds of envs at
# once, and that is precisely when the comment must still post, so the list is capped
# and the full count is always stated rather than the comment being dropped.
MAX_LISTED = 50

GREEN = "pass"
RED = "fail"


def statuses(doc: dict) -> dict[str, str]:
    """Map env name -> status from a survey document.

    Tolerates a malformed or partial document rather than raising: a predecessor that
    cannot be read must degrade to "no predecessor", never break the nightly.
    """
    out: dict[str, str] = {}
    if not isinstance(doc, dict):
        return out
    rows = doc.get("results")
    if not isinstance(rows, list):
        return out
    for row in rows:
        if not isinstance(row, dict):
            continue
        env = row.get("env")
        status = row.get("status")
        if isinstance(env, str) and env and isinstance(status, str):
            out[env] = status
    return out


def error_classes(doc: dict) -> dict[str, str]:
    """Map env name -> error_class, for naming WHY a regression is red."""
    out: dict[str, str] = {}
    if not isinstance(doc, dict) or not isinstance(doc.get("results"), list):
        return out
    for row in doc["results"]:
        if isinstance(row, dict) and isinstance(row.get("env"), str):
            cls = row.get("error_class")
            if isinstance(cls, str) and cls:
                out[row["env"]] = cls
    return out


def diff(previous: dict, current: dict) -> dict:
    """Compare two survey documents.

    Returns regressions and recoveries as sorted env-name lists, plus the counts of the
    coverage changes that are deliberately NOT health changes.
    """
    prev = statuses(previous)
    cur = statuses(current)

    regressions = sorted(e for e, s in cur.items()
                         if s == RED and prev.get(e) == GREEN)
    recoveries = sorted(e for e, s in cur.items()
                        if s == GREEN and prev.get(e) == RED)

    shared = set(prev) & set(cur)
    coverage = sorted(
        e for e in shared
        if prev[e] != cur[e] and (prev[e] not in (GREEN, RED) or cur[e] not in (GREEN, RED))
    )

    return {
        "regressions": regressions,
        "recoveries": recoveries,
        "coverage_changes": coverage,
        "added_envs": sorted(set(cur) - set(prev)),
        "removed_envs": sorted(set(prev) - set(cur)),
        "compared": len(shared),
    }


def _listing(envs: list[str], classes: dict[str, str]) -> list[str]:
    lines = []
    for env in envs[:MAX_LISTED]:
        cls = classes.get(env)
        lines.append(f"- `{env}`" + (f" — {cls}" if cls else ""))
    if len(envs) > MAX_LISTED:
        lines.append(f"- …and {len(envs) - MAX_LISTED} more "
                     f"({len(envs)} in total; see the issue body for the full state).")
    return lines


def render(result: dict, current: dict, run_url: str | None = None) -> str | None:
    """Render the comment, or None when nothing changed state.

    Returning None is the normal, healthy outcome and the caller must treat it as
    "post nothing" rather than as an error.
    """
    regressions = result["regressions"]
    recoveries = result["recoveries"]
    if not regressions and not recoveries:
        return None

    classes = error_classes(current)
    out: list[str] = []

    if regressions:
        out.append(f"## {len(regressions)} env(s) went red since the previous nightly")
        out.append("")
        out += _listing(regressions, classes)
        out.append("")
        out.append("These built on the previous run and do not build now. "
                   "`release.yml` fail-closes on a red leg, so an env left here "
                   "surfaces as a blocked release at tag time.")
        out.append("")

    if recoveries:
        out.append(f"## {len(recoveries)} env(s) recovered")
        out.append("")
        out += _listing(recoveries, {})
        out.append("")

    footnotes = []
    if result["coverage_changes"]:
        footnotes.append(
            f"{len(result['coverage_changes'])} env(s) changed to or from `skipped` — "
            "a coverage change, not a health change, so not counted above."
        )
    if result["added_envs"]:
        footnotes.append(f"{len(result['added_envs'])} env(s) newly surveyed.")
    if result["removed_envs"]:
        footnotes.append(f"{len(result['removed_envs'])} env(s) no longer surveyed.")
    footnotes.append(f"{result['compared']} env(s) present in both runs were compared.")

    out.append("---")
    out.append("")
    out += [f"- {f}" for f in footnotes]
    if run_url:
        out.append(f"- [This run]({run_url})")
    out.append("")
    out.append("The issue body above is the full current state. This comment is only "
               "what changed, and is posted only when something did.")
    return "\n".join(out)


def _read(path: str | None) -> dict | None:
    """Read a survey document, or None when it is absent, empty or unreadable.

    Every failure here means "no usable predecessor", which is the first-run path. The
    first run must not report every current failure as a regression, so this returning
    None is a correctness requirement, not defensiveness.
    """
    if not path:
        return None
    p = Path(path)
    if not p.is_file() or p.stat().st_size == 0:
        return None
    try:
        doc = json.loads(p.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, UnicodeDecodeError, OSError):
        return None
    return doc if isinstance(doc, dict) else None


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--current", required=True,
                    help="this run's nightly-results.json")
    ap.add_argument("--previous",
                    help="the previous run's nightly-results.json; absent, empty or "
                         "unreadable all mean 'no predecessor'")
    ap.add_argument("--comment-out", required=True,
                    help="where to write the comment; NOT written when nothing changed")
    ap.add_argument("--run-url", help="link back to this run")
    ap.add_argument("--github-output",
                    help="append post=true|false here for the workflow to branch on")
    args = ap.parse_args(argv)

    current = _read(args.current)
    if current is None:
        print(f"ERROR: --current {args.current} is missing or unreadable", file=sys.stderr)
        return 1

    previous = _read(args.previous)
    post = False

    if previous is None:
        # First run, or the predecessor artifact expired (90-day retention). Identical
        # paths on purpose: with nothing to compare against there are no transitions,
        # and inventing 100 regressions from a cold start is the exact failure this
        # guards against.
        print("no usable predecessor: reporting no transitions")
    else:
        result = diff(previous, current)
        body = render(result, current, args.run_url)
        print(f"compared {result['compared']} env(s): "
              f"{len(result['regressions'])} regression(s), "
              f"{len(result['recoveries'])} recovery(ies), "
              f"{len(result['coverage_changes'])} coverage change(s)")
        if body is None:
            print("no env changed health state: posting nothing")
        else:
            Path(args.comment_out).write_text(body, encoding="utf-8")
            post = True
            print(f"wrote {args.comment_out}")

    if args.github_output:
        with open(args.github_output, "a", encoding="utf-8") as fh:
            fh.write(f"post={'true' if post else 'false'}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
