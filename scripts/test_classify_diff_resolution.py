#!/usr/bin/env python3
"""Self-test for the DIFF RESOLUTION in .github/actions/classify-changes.

Why this file exists
--------------------
`scripts/test_classify_changes.py` tests `classify_changes.py` -- the part that
turns a list of paths into `docs_only`. The part that decides WHICH paths, the
shell in the composite action, had no test on any event path until #2547 added
the `merge_group` branch.

That gap matters most for exactly the branch being added. A merge-queue run
that is falsely classified docs-only lands UNBUILT code on `firmware-base` with
no pull request left open to catch it. That is OffbandMesh/meshcore-client#904
with the one remaining safety net removed, which is why #1707 made `ci-green`
recompute the classification instead of trusting `classify` -- and both
computations call this same shell, so a defect here defeats both.

How it tests the real thing
---------------------------
It does not re-implement the shell. It reads the action's YAML, extracts the
step's actual `run:` block, and executes it against a throwaway git repository
with the event environment GitHub would supply. If someone edits the action,
this test runs the edited text.

`python3` in that block is rewritten to this interpreter: the runner image
guarantees `python3`, a Windows dev box generally does not, and the action is
deliberately right to use it (see its own comment). The rewrite is confined to
the invocation line so the logic under test is untouched.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml

REPO = Path(__file__).resolve().parent.parent
ACTION = REPO / ".github" / "actions" / "classify-changes" / "action.yml"

failures = []


def check(name, cond, detail=""):
    print(f"  {'ok  ' if cond else 'FAIL'} {name}" + (f"  [{detail}]" if detail and not cond else ""))
    if not cond:
        failures.append(name)


def extract_run_block():
    doc = yaml.safe_load(ACTION.read_text(encoding="utf-8"))
    steps = [s for s in doc["runs"]["steps"] if "run" in s]
    assert len(steps) == 1, f"expected exactly one run step, got {len(steps)}"
    return steps[0]["run"]


def git(*args, cwd):
    subprocess.run(["git", *args], cwd=cwd, check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def build_repo(tmp):
    """base -> docs-only commit -> source commit. Returns the three shas."""
    git("init", "-q", cwd=tmp)
    git("config", "user.email", "ci@example.com", cwd=tmp)
    git("config", "user.name", "ci", cwd=tmp)
    git("config", "commit.gpgsign", "false", cwd=tmp)

    # The action invokes scripts/classify_changes.py by repo-relative path.
    (tmp / "scripts").mkdir()
    shutil.copy(REPO / "scripts" / "classify_changes.py", tmp / "scripts")
    (tmp / "README.md").write_text("base\n", encoding="utf-8")
    git("add", "-A", cwd=tmp)
    git("commit", "-qm", "base", cwd=tmp)
    base = subprocess.run(["git", "rev-parse", "HEAD"], cwd=tmp,
                          capture_output=True, text=True, check=True).stdout.strip()

    (tmp / "docs").mkdir()
    (tmp / "docs" / "guide.md").write_text("docs\n", encoding="utf-8")
    git("add", "-A", cwd=tmp)
    git("commit", "-qm", "docs only", cwd=tmp)
    docs_head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=tmp,
                               capture_output=True, text=True, check=True).stdout.strip()

    (tmp / "src").mkdir()
    (tmp / "src" / "MyMesh.cpp").write_text("// code\n", encoding="utf-8")
    git("add", "-A", cwd=tmp)
    git("commit", "-qm", "source", cwd=tmp)
    src_head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=tmp,
                              capture_output=True, text=True, check=True).stdout.strip()
    return base, docs_head, src_head


def run_block(block, tmp, env_extra):
    out = tmp / "gh_output"
    out.write_text("", encoding="utf-8")
    env = dict(os.environ)
    env.update({
        "EVENT_NAME": "", "PR_BASE_SHA": "", "PR_HEAD_SHA": "",
        "PUSH_BEFORE": "", "PUSH_AFTER": "", "MG_BASE_SHA": "", "MG_HEAD_SHA": "",
        "GITHUB_OUTPUT": str(out),
    })
    env.update(env_extra)
    # See the module docstring: confine the rewrite to the invocation line.
    # A lambda, not a replacement string: on Windows sys.executable contains
    # backslashes, which re.sub would read as escapes in the template. Forward
    # slashes because the script is handed to bash.
    interp = sys.executable.replace("\\", "/")
    script = re.sub(r"\bpython3\b", lambda _m: f'"{interp}"', block)
    proc = subprocess.run(["bash", "-e", "-c", script], cwd=tmp, env=env,
                          capture_output=True, text=True)
    changed = (tmp / "changed.txt")
    return (
        proc.returncode,
        changed.read_text(encoding="utf-8").split() if changed.exists() else [],
        out.read_text(encoding="utf-8"),
    )


print("classify-changes diff resolution self-test")
block = extract_run_block()

with tempfile.TemporaryDirectory() as td:
    tmp = Path(td)
    base, docs_head, src_head = build_repo(tmp)

    # --- the branch #2547 adds -------------------------------------------
    rc, paths, out = run_block(block, tmp, {
        "EVENT_NAME": "merge_group", "MG_BASE_SHA": base, "MG_HEAD_SHA": docs_head})
    check("merge_group resolves a real diff from base_sha/head_sha",
          rc == 0 and paths == ["docs/guide.md"], f"rc={rc} paths={paths}")
    check("a docs-only merge group classifies as docs_only=true",
          "docs_only=true" in out, out.strip())

    rc, paths, out = run_block(block, tmp, {
        "EVENT_NAME": "merge_group", "MG_BASE_SHA": base, "MG_HEAD_SHA": src_head})
    check("a merge group touching src/ classifies as NOT docs-only",
          rc == 0 and "docs_only=false" in out, f"rc={rc} out={out.strip()}")
    check("that diff carries both the docs and the source path",
          sorted(paths) == ["docs/guide.md", "src/MyMesh.cpp"], str(paths))

    # --- negative: every way the shas can be absent must BUILD ------------
    # This is the fail-closed contract. An empty list classifies as not
    # docs-only, so a merge group we cannot resolve compiles everything rather
    # than skipping 94 legs on a guess.
    for label, extra in [
        ("both shas empty", {"EVENT_NAME": "merge_group"}),
        ("base sha empty", {"EVENT_NAME": "merge_group", "MG_HEAD_SHA": src_head}),
        ("head sha empty", {"EVENT_NAME": "merge_group", "MG_BASE_SHA": base}),
    ]:
        rc, paths, out = run_block(block, tmp, extra)
        check(f"merge_group with {label} falls through and BUILDS",
              rc == 0 and paths == [] and "docs_only=false" in out,
              f"rc={rc} paths={paths} out={out.strip()}")

    # --- the pre-existing paths must not have regressed -------------------
    rc, paths, out = run_block(block, tmp, {
        "EVENT_NAME": "pull_request", "PR_BASE_SHA": base, "PR_HEAD_SHA": docs_head})
    check("pull_request still resolves its own diff",
          rc == 0 and paths == ["docs/guide.md"] and "docs_only=true" in out,
          f"rc={rc} paths={paths}")

    rc, paths, out = run_block(block, tmp, {
        "EVENT_NAME": "push", "PUSH_BEFORE": base, "PUSH_AFTER": src_head})
    check("push still resolves its own diff",
          rc == 0 and sorted(paths) == ["docs/guide.md", "src/MyMesh.cpp"],
          f"rc={rc} paths={paths}")

    rc, paths, out = run_block(block, tmp, {
        "EVENT_NAME": "push",
        "PUSH_BEFORE": "0" * 40, "PUSH_AFTER": src_head})
    check("push on a brand-new branch (all-zero before) BUILDS",
          rc == 0 and paths == [] and "docs_only=false" in out, f"rc={rc} paths={paths}")

    rc, paths, out = run_block(block, tmp, {"EVENT_NAME": "workflow_dispatch"})
    check("workflow_dispatch BUILDS",
          rc == 0 and paths == [] and "docs_only=false" in out, f"rc={rc} paths={paths}")

print()
if failures:
    print(f"FAIL: {len(failures)} check(s) failed: {', '.join(failures)}")
    sys.exit(1)
print("OK: classify-changes diff resolution self-test passed.")
