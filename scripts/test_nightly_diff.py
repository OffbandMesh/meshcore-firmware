#!/usr/bin/env python3
"""Self-test for scripts/nightly_diff.py (#2736).

The negative cases carry the weight, and one of them is the whole reason this file
exists: with no usable predecessor the diff must report NOTHING. The survey currently
finds ~100 envs that do not build, so a cold start that treats "absent from the
predecessor" as "went red" would open with a hundred false regressions and teach the
owner to ignore the alert on day one.

The second load-bearing group is silence. `render` returning None, and the comment file
NOT being written, are the healthy outcome on a night where nothing changed. Several
checks below exist to fail if someone later "simplifies" this into always posting.
"""

from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
from pathlib import Path

_spec = importlib.util.spec_from_file_location(
    "nightly_diff", Path(__file__).with_name("nightly_diff.py")
)
assert _spec and _spec.loader
nd = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(nd)

failures: list[str] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    if cond:
        print(f"  ok   {name}")
    else:
        print(f"  FAIL {name} {detail}")
        failures.append(name)


def doc(**envs: str) -> dict:
    """A survey document with the given env -> status mapping."""
    return {
        "schema": 1,
        "run_id": "1",
        "results": [{"env": e, "status": s} for e, s in envs.items()],
    }


print("transitions")

d = nd.diff(doc(a="pass", b="pass"), doc(a="fail", b="pass"))
check("a green->red env is a regression", d["regressions"] == ["a"], d)
check("an unchanged env is not reported", d["recoveries"] == [] and d["coverage_changes"] == [])

d = nd.diff(doc(a="fail"), doc(a="pass"))
check("a red->green env is a recovery", d["recoveries"] == ["a"], d)
check("a recovery is not also a regression", d["regressions"] == [])

d = nd.diff(doc(a="pass", b="fail"), doc(a="pass", b="fail"))
check("nothing changed means nothing reported",
      d["regressions"] == [] and d["recoveries"] == [], d)

d = nd.diff(doc(a="fail", b="pass"), doc(a="pass", b="fail"))
check("a regression and a recovery in the same run are both reported",
      d["regressions"] == ["b"] and d["recoveries"] == ["a"], d)

print()
print("skipped is a coverage change, not a health change")

d = nd.diff(doc(a="pass"), doc(a="skipped"))
check("green->skipped is NOT a regression", d["regressions"] == [], d)
check("green->skipped is counted as coverage", d["coverage_changes"] == ["a"], d)

d = nd.diff(doc(a="skipped"), doc(a="fail"))
check("skipped->red is NOT a regression", d["regressions"] == [], d)
check("skipped->red is counted as coverage", d["coverage_changes"] == ["a"], d)

d = nd.diff(doc(a="skipped"), doc(a="pass"))
check("skipped->green is NOT a recovery", d["recoveries"] == [], d)

check("a coverage change alone renders no comment",
      nd.render(nd.diff(doc(a="pass"), doc(a="skipped")), doc(a="skipped")) is None)

print()
print("envs appearing and disappearing")

d = nd.diff(doc(a="pass"), doc(a="pass", b="fail"))
check("a newly surveyed failing env is NOT a regression", d["regressions"] == [], d)
check("a newly surveyed env is counted as added", d["added_envs"] == ["b"], d)
check("a new failing env alone renders no comment",
      nd.render(d, doc(a="pass", b="fail")) is None)

d = nd.diff(doc(a="pass", b="fail"), doc(a="pass"))
check("an env that left the survey is not a recovery", d["recoveries"] == [], d)
check("an env that left the survey is counted as removed", d["removed_envs"] == ["b"], d)

d = nd.diff(doc(a="pass"), doc(a="pass", b="fail"))
check("only envs in both runs are counted as compared", d["compared"] == 1, d)

print()
print("rendering")

body = nd.render(nd.diff(doc(a="pass"), doc(a="fail")), doc(a="fail"))
check("the comment names the env that went red", body is not None and "`a`" in body)
check("the comment says how many went red", body is not None and "1 env(s) went red" in body)

cur = {"schema": 1, "results": [{"env": "a", "status": "fail",
                                 "error_class": "DRAM overflow"}]}
body = nd.render(nd.diff(doc(a="pass"), cur), cur)
check("a regression carries its error_class so the comment is actionable",
      body is not None and "DRAM overflow" in body, body)

body = nd.render(nd.diff(doc(a="fail"), doc(a="pass")), doc(a="pass"))
check("a recovery is reported separately from a regression",
      body is not None and "recovered" in body and "went red" not in body, body)

many_prev = doc(**{f"env{i:03d}": "pass" for i in range(nd.MAX_LISTED + 25)})
many_cur = doc(**{f"env{i:03d}": "fail" for i in range(nd.MAX_LISTED + 25)})
body = nd.render(nd.diff(many_prev, many_cur), many_cur)
check("a mass regression still posts rather than being dropped", body is not None)
check("a mass regression is capped but states the true total",
      body is not None and f"{nd.MAX_LISTED + 25} env(s) went red" in body
      and "and 25 more" in body, (body or "")[:200])

print()
print("malformed input degrades to 'no predecessor', it does not raise")

check("a non-dict document yields no statuses", nd.statuses([1, 2, 3]) == {})
check("a document with no results key yields no statuses", nd.statuses({"schema": 1}) == {})
check("results that is not a list yields no statuses", nd.statuses({"results": "x"}) == {})
check("rows that are not dicts are ignored",
      nd.statuses({"results": ["a", {"env": "b", "status": "pass"}]}) == {"b": "pass"})
check("a row missing its status is ignored",
      nd.statuses({"results": [{"env": "a"}]}) == {})

print()
print("the CLI, and the first-run path that must not cry wolf")

with tempfile.TemporaryDirectory() as td:
    t = Path(td)
    # The real shape of a cold start: a hundred envs, every one of them failing.
    cold = t / "cold.json"
    cold.write_text(json.dumps(doc(**{f"env{i:03d}": "fail" for i in range(100)})),
                    encoding="utf-8")
    out = t / "comment.md"
    gho = t / "gh-output"

    rc = nd.main(["--current", str(cold), "--comment-out", str(out),
                  "--github-output", str(gho)])
    check("no --previous at all exits 0", rc == 0, rc)
    check("the first run writes NO comment despite 100 failing envs",
          not out.exists(),
          "a cold start reported regressions -- this is the #2736 failure mode")
    check("the first run tells the workflow not to post",
          "post=false" in gho.read_text(encoding="utf-8"))

    missing = t / "nope.json"
    out.unlink(missing_ok=True)
    check("a --previous path that does not exist exits 0",
          nd.main(["--current", str(cold), "--previous", str(missing),
                   "--comment-out", str(out)]) == 0)
    check("a missing predecessor writes no comment", not out.exists())

    empty = t / "empty.json"
    empty.write_text("", encoding="utf-8")
    check("an empty predecessor artifact exits 0",
          nd.main(["--current", str(cold), "--previous", str(empty),
                   "--comment-out", str(out)]) == 0)
    check("an empty predecessor writes no comment", not out.exists())

    garbage = t / "garbage.json"
    garbage.write_text("{not json at all", encoding="utf-8")
    check("an unreadable predecessor exits 0",
          nd.main(["--current", str(cold), "--previous", str(garbage),
                   "--comment-out", str(out)]) == 0)
    check("an unreadable predecessor writes no comment", not out.exists())

    # A real transition, end to end.
    prev = t / "prev.json"
    prev.write_text(json.dumps(doc(a="pass", b="pass")), encoding="utf-8")
    cur = t / "cur.json"
    cur.write_text(json.dumps(doc(a="fail", b="pass")), encoding="utf-8")
    gho2 = t / "gh-output-2"
    check("a real regression exits 0",
          nd.main(["--current", str(cur), "--previous", str(prev),
                   "--comment-out", str(out), "--github-output", str(gho2),
                   "--run-url", "https://example.invalid/run/1"]) == 0)
    check("a real regression writes the comment", out.exists())
    check("a real regression tells the workflow to post",
          "post=true" in gho2.read_text(encoding="utf-8"))
    check("the run link is carried into the comment",
          "https://example.invalid/run/1" in out.read_text(encoding="utf-8"))

    # An unchanged night must leave no comment file behind.
    out.unlink(missing_ok=True)
    same = t / "same.json"
    same.write_text(json.dumps(doc(a="fail", b="pass")), encoding="utf-8")
    gho3 = t / "gh-output-3"
    check("an unchanged night exits 0",
          nd.main(["--current", str(same), "--previous", str(same),
                   "--comment-out", str(out), "--github-output", str(gho3)]) == 0)
    check("an unchanged night writes NO comment", not out.exists(),
          "a nightly alert that fires every night is the same as no alert")
    check("an unchanged night tells the workflow not to post",
          "post=false" in gho3.read_text(encoding="utf-8"))

    # A missing CURRENT document is a real error, unlike a missing predecessor.
    check("a missing --current fails loudly",
          nd.main(["--current", str(t / "absent.json"), "--previous", str(prev),
                   "--comment-out", str(out)]) == 1)

print()
if failures:
    print(f"FAIL: {len(failures)} check(s) failed: {', '.join(failures)}")
    sys.exit(1)
print("OK: nightly_diff self-test passed.")
