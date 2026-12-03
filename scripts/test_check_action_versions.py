#!/usr/bin/env python3
"""Self-test for check_action_versions.py (#2454).

A guard that cannot fail is worse than no guard: it reports PASS forever and
everyone believes it. Every rule here is exercised in BOTH directions -- a
planted violation must be caught, and clean input must not be flagged.

The planted drift cases are the real ones from 2026-12-03:
`actions/upload-artifact` at v4, v6 and v7 at once, and `release.yml` pairing a
v6 upload with a v7 download. A change that stops detecting those fails here
rather than at the next release.

Case 5 is a regression test for a bug in this guard's first draft: it resolved a
local action reference with `ref.lstrip("./")`, which strips the dot of
`.github` as well and looked for `<root>/github/actions/<name>`. Every one of
the repository's nine local references was reported missing. `lstrip` takes a
set of characters, not a prefix.
"""

from __future__ import annotations

import importlib.util
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("cav", HERE / "check_action_versions.py")
cav = importlib.util.module_from_spec(spec)
assert spec.loader is not None
spec.loader.exec_module(cav)

failures: list[str] = []


def check(name: str, cond: bool, detail: str = "") -> None:
    if cond:
        print(f"  ok   {name}")
    else:
        print(f"  FAIL {name} {detail}")
        failures.append(name)


def tree(workflows: dict[str, str], local_actions: tuple[str, ...] = ()) -> Path:
    """Materialize a throwaway repo root with the given workflow files."""
    root = Path(tempfile.mkdtemp(prefix="cav-"))
    wf = root / ".github" / "workflows"
    wf.mkdir(parents=True)
    for name, body in workflows.items():
        (wf / name).write_text(body, encoding="utf-8")
    for name in local_actions:
        d = root / ".github" / "actions" / name
        d.mkdir(parents=True)
        (d / "action.yml").write_text("name: stub\nruns:\n  using: composite\n", encoding="utf-8")
    return root


def findings(workflows, local_actions=()):
    f, _, _ = cav.findings_for(str(tree(workflows, local_actions)))
    return f


JOB = """name: t
jobs:
  j:
    runs-on: ubuntu-latest
    steps:
{steps}
"""


def job(*steps: str) -> str:
    return JOB.format(steps="\n".join(f"      - uses: {s}" for s in steps))


# ------------------------------------------------------------------ 1. clean input

check(
    "a single version of each action is not flagged",
    findings({"a.yml": job("actions/checkout@v6", "actions/upload-artifact@v7")}) == [],
)

check(
    "the same version in two files is not flagged",
    findings(
        {"a.yml": job("actions/checkout@v6"), "b.yml": job("actions/checkout@v6")}
    )
    == [],
)

# ------------------------------------------------------------------ 2. version drift

f = findings({"a.yml": job("actions/upload-artifact@v4", "actions/upload-artifact@v7")})
check("drift inside ONE file is caught", len(f) == 1, f"got {f}")
check("the drift finding names the action", f and "actions/upload-artifact" in f[0], f"got {f}")
check("the drift finding names both versions", f and "v4" in f[0] and "v7" in f[0], f"got {f}")

f = findings({"a.yml": job("actions/checkout@v5"), "b.yml": job("actions/checkout@v6")})
check("drift ACROSS files is caught", len(f) == 1, f"got {f}")
check(
    "the drift finding names both files",
    f and "a.yml" in f[0] and "b.yml" in f[0],
    f"got {f}",
)

f = findings(
    {
        "a.yml": job(
            "actions/upload-artifact@v4",
            "actions/upload-artifact@v6",
            "actions/upload-artifact@v7",
        )
    }
)
check("three majors of one action is still ONE finding", len(f) == 1, f"got {f}")
check("it reports the count", f and "3 different versions" in f[0], f"got {f}")

f = findings({"a.yml": job("actions/upload-artifact@v6", "actions/download-artifact@v7")})
check(
    "a mismatched upload/download PAIR is not drift -- different actions",
    f == [],
    f"got {f}",
)

# ------------------------------------------------------------------ 3. unpinned refs

f = findings({"a.yml": job("actions/checkout")})
check("a reference with no @version is caught", len(f) == 1, f"got {f}")
check("the finding says why that is dangerous", f and "default branch" in f[0], f"got {f}")

f = findings({"a.yml": job("actions/checkout@v6", "softprops/action-gh-release")})
check("one bare reference among pinned ones is still caught", len(f) == 1, f"got {f}")

check(
    "a pinned full semver is accepted",
    findings({"a.yml": job("actions/checkout@v6.0.1")}) == [],
)

check(
    "a commit-SHA pin is accepted",
    findings({"a.yml": job("actions/checkout@8f4b7f84864484a7bf31766abe9204da3cbe65b3")}) == [],
)

# ------------------------------------------------------------------ 4/5. local actions

check(
    "a local action that exists on disk is NOT flagged (lstrip regression)",
    findings({"a.yml": job("./.github/actions/setup-build-environment")},
             local_actions=("setup-build-environment",)) == [],
)

f = findings({"a.yml": job("./.github/actions/does-not-exist")})
check("a local action missing from disk is caught", len(f) == 1, f"got {f}")
check("that finding names the reference", f and "does-not-exist" in f[0], f"got {f}")

check(
    "a local action is exempt from the version rules",
    findings(
        {
            "a.yml": job("./.github/actions/x"),
            "b.yml": job("./.github/actions/x"),
        },
        local_actions=("x",),
    )
    == [],
)

# ------------------------------------------------------------------ 6. parsing

check(
    "a docker:// reference is ignored",
    findings({"a.yml": job("docker://alpine:3.20")}) == [],
)

check(
    "a trailing comment is not read as part of the ref",
    findings({"a.yml": job("actions/checkout@v6  # pinned deliberately")}) == [],
)

f = findings({"a.yml": job("actions/checkout@v6  # keep", "actions/checkout@v5")})
check("a commented ref still participates in drift detection", len(f) == 1, f"got {f}")

check(
    "a quoted reference parses",
    findings({"a.yml": job("'actions/checkout@v6'")}) == [],
)

f = findings({"a.yml": job('"actions/checkout@v6"'), "b.yml": job("actions/checkout@v5")})
check("quoting does not hide drift", len(f) == 1, f"got {f}")

# A `uses:` nested under `with:` or in a comment must not be picked up.
check(
    "a commented-out uses line is ignored",
    findings({"a.yml": JOB.format(steps="      # - uses: actions/checkout@v5\n"
                                        "      - uses: actions/checkout@v6")}) == [],
)

# ------------------------------------------------------------------ 7. composite actions

root = tree({"a.yml": job("actions/setup-python@v6")})
comp = root / ".github" / "actions" / "setup-build-environment"
comp.mkdir(parents=True)
(comp / "action.yml").write_text(
    "name: setup\nruns:\n  using: composite\n  steps:\n"
    "    - uses: actions/setup-python@v5\n",
    encoding="utf-8",
)
f, _, _ = cav.findings_for(str(root))
check("a composite action.yml is scanned for drift too", len(f) == 1, f"got {f}")
check(
    "that finding names the composite action file",
    f and "actions/setup-build-environment/action.yml" in f[0],
    f"got {f}",
)

# ------------------------------------------------------------------ 8. the real tree

repo = HERE.parent
real, versions, local_refs = cav.findings_for(str(repo))
check("the repository itself passes", real == [], f"got {real}")
check("it found the repository's actions", len(versions) >= 8, f"got {len(versions)}")
check("it found the repository's local actions", len(local_refs) >= 1, f"got {len(local_refs)}")
check(
    "every action in the repository resolves to exactly one version",
    all(len(v) == 1 for v in versions.values()),
    f"got { {a: sorted(v) for a, v in versions.items() if len(v) != 1} }",
)

# ------------------------------------------------------------------ 9. YAML shapes
# Every case in this group defeated the guard's first draft, which scanned lines
# with a regex. They came out of an adversarial review, not from this repository,
# so none of them exists here today -- which is the point: the guard has to catch
# the workflow somebody writes next, not only the ones already committed.

FOLDED = """name: t
jobs:
  j:
    steps:
      - uses:
          actions/checkout@v5
      - uses: actions/checkout@v6
"""
f = findings({"a.yml": FOLDED})
check("a `uses:` whose value folds onto the next line is still read",
      len(f) == 1 and "2 different versions" in f[0], f"got {f}")

FLOW = """name: t
jobs:
  j:
    steps: [{uses: actions/checkout@v5}, {uses: actions/checkout@v6}]
"""
f = findings({"a.yml": FLOW})
check("a flow-style mapping is still read", len(f) == 1, f"got {f}")

f = findings({"a.yml": job("actions/checkout@v1@v2", "actions/checkout@v6")})
check("a malformed action@v1@v2 groups under the action, not as its own name",
      len(f) == 1 and "actions/checkout is referenced" in f[0], f"got {f}")

MULTIDOC = """---
name: one
jobs:
  j:
    steps:
      - uses: actions/checkout@v5
---
name: two
jobs:
  k:
    steps:
      - uses: actions/checkout@v6
"""
f = findings({"a.yml": MULTIDOC})
check("a second YAML document in the same file is read", len(f) == 1, f"got {f}")

root = tree({})
(root / ".github" / "workflows" / "a.yaml").write_text(job("actions/checkout@v5"), encoding="utf-8")
(root / ".github" / "workflows" / "b.yml").write_text(job("actions/checkout@v6"), encoding="utf-8")
f, _, _ = cav.findings_for(str(root))
check("a .yaml workflow participates as well as a .yml one", len(f) == 1, f"got {f}")

f = findings({"a.yml": job("org/repo/.github/workflows/a.yml@v1",
                           "org/repo/.github/workflows/b.yml@v2")})
check("two reusable workflows from ONE repo at different refs is drift",
      len(f) == 1 and "org/repo" in f[0], f"got {f}")

check(
    "two reusable workflows from one repo at the SAME ref is fine",
    findings({"a.yml": job("org/repo/.github/workflows/a.yml@v1",
                           "org/repo/.github/workflows/b.yml@v1")}) == [],
)

check(
    "reusable workflows from DIFFERENT repos are independent",
    findings({"a.yml": job("org/one/.github/workflows/a.yml@v1",
                           "org/two/.github/workflows/b.yml@v2")}) == [],
)

check(
    "a local reference with a trailing slash still resolves",
    findings({"a.yml": job("./.github/actions/x/")}, local_actions=("x",)) == [],
)

f = findings({"a.yml": "jobs:\n  j:\n   steps:\n  - uses: actions/checkout@v6\n"})
check("a file that is not parseable YAML is reported, not skipped",
      len(f) == 1 and "not parseable YAML" in f[0], f"got {f}")

# ------------------------------------------------------------------ result

print()
if failures:
    print(f"FAIL: {len(failures)} check(s) failed: {', '.join(failures)}")
    sys.exit(1)
print("OK: check_action_versions self-test passed.")
