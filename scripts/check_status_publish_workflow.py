#!/usr/bin/env python
"""Offband #2985 (Epic B of #2737): the status-publish workflow's invariants.

Why this exists
---------------
`status-publish.yml` holds a write credential to another repository and is the
only thing that carries the public dashboard's data across the boundary. Every
rule it has to obey is a rule about a *failure nobody would notice*, which is
exactly the class of rule a comment does not enforce.

The one that matters most is the conclusion filter. EVERY scheduled nightly
since 2026-12-28 concludes `failure` -- a build chunk fails when an env in it
fails to compile, and 84 of 687 do -- and every one of those runs still produced
a complete, valid survey artifact. So an `if:` on
`github.event.workflow_run.conclusion` does not publish "only good data": it
publishes nothing, forever, and the page renders a blank document that reads as
a healthy empty fleet. A reviewer adding that line would believe they were
hardening the workflow. Nothing would go red. The dashboard would simply stop
being true, and the next person to look would be debugging the page.

The rest are the same shape:

- A `workflow_dispatch` trigger runs a BRANCH's copy of the file with the PAT,
  which is why `docs-notify.yml` (#2046) refuses one too.
- A `pull_request` trigger on a job holding a cross-repository write token is
  wrong whether or not forked PRs can read secrets.
- `|| true` or `continue-on-error` on the push turns a publish failure into a
  green run. The page's staleness banner then becomes the ONLY signal, and
  nobody watches a banner.
- The PAT leaking into extra jobs or steps widens what a compromise of it does.
  Its scope does not change; the number of places holding it does.

What it checks
--------------
Over `.github/workflows/status-publish.yml`:

1. `workflow_run` (types including `completed`) and `release` (`published`) are
   both triggers.
2. `workflow_dispatch` and `pull_request` are not.
3. No expression anywhere references `workflow_run.conclusion`.
4. `secrets.PROJECT_PAT` appears in exactly one job, which declares an
   `environment:` and no `strategy:`.
5. No step reading `secrets.PROJECT_PAT` also reads `github.token` /
   `secrets.GITHUB_TOKEN`: the artifact read uses the job token, the site push
   uses the PAT, and mixing them in one step is how a later edit hands `gh` the
   wrong one.
6. Nothing swallows a failure: no `continue-on-error`, no `|| true` / `|| :` /
   `|| exit 0`, no `||` of any kind on a push, no `if ! git push`, and no
   `set +e` or `set +o errexit`.
7. The logic stays in this file -- no local composite action, no shell script --
   and an inline `git push` actually exists. Every rule above is vacuous if the
   push moved somewhere unchecked, or if nothing publishes at all.
8. Nothing overrides `shell:`, at workflow, job or step level. GitHub's default
   on `ubuntu-latest` is `bash -eo pipefail`, and an override removes the `-e`
   silently.
9. The pushing step carries an ACTIVE `set -e`. Checked over non-comment lines,
   because a commented-out copy satisfies a substring test.

`test_status_publish_workflow.py` runs this module's predicate against both the
real file and mutated copies, so each rule is proven to fail when broken rather
than merely to pass today.

Run:  python scripts/check_status_publish_workflow.py
Exit: 0 all invariants hold; 1 one or more are broken.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

import yaml

WORKFLOW = Path(".github/workflows/status-publish.yml")

# `on` is a YAML 1.1 boolean, and PyYAML's safe loader parses an unquoted `on:`
# key as True. Every workflow in this repo writes it bare, so read the key
# through this rather than doc["on"], which returns None and silently reports
# every trigger as missing.
ON_KEYS = ("on", True)

# The word `conclusion`, anywhere in executable content. Deliberately blunt.
#
# A pattern tied to `workflow_run.conclusion` catches the obvious spelling and
# misses every indirect one. An adversarial review produced three that all blank
# the page identically and all passed a targeted pattern:
#
#     env: {D: "${{ toJson(github.event.workflow_run) }}"}
#     run: echo "$D" | jq -e '.conclusion == "success"'
#
#     run: gh run view "${{ github.event.workflow_run.id }}" --json conclusion
#
#     run: test "$(gh api .../runs/$ID --jq .conclusion)" = success
#
# Each reads the conclusion without the two tokens ever being adjacent. Rather
# than chase spellings, this workflow simply has no legitimate reason to read a
# run conclusion at all -- so the word is banned outright in anything that runs.
# Comments are exempt because PyYAML drops them before the walk, which is what
# lets the workflow explain the rule without breaking it.
CONCLUSION_REF = re.compile(r"conclusion", re.IGNORECASE)

# Shell idioms that turn a failing command into a successful step. `|| true` at
# end-of-line was the first version and was not enough: `|| :`, `|| exit 0`, a
# trailing comment after `|| true`, and `set +e` all mask a failed push exactly
# as well, and three of them are idioms a shell-literate reviewer would write
# without a second thought.
FAILURE_MASK = re.compile(
    r"\|\|\s*(?:true\b|:|/bin/true\b|exit\s+0\b|return\s+0\b)"
)

# Turning `set -e` back off. `set +e` was the first spelling checked and
# `set +o errexit` does the same thing and was missed. Anchored to the start of
# a line so a string literal mentioning it is not a finding.
SET_RELAXED = re.compile(r"^set\s+\+(?:[a-z]*e|o\s+errexit)\b")

# Any `||` on a line that pushes. There is exactly one legitimate way to push in
# this file -- `if git push …; then` -- so every alternative short-circuit is a
# finding, and this catches the ones no enumeration would:
#
#     git push … || { echo "failed"; }     # the brace group exits 0
#     git push … || echo "ignoring"        # so does echo
#     git push … || eval true
#
# `if git push … || true; then` is the nastiest of them: it looks like a guarded
# push and always takes the success branch.
PUSH_SHORT_CIRCUIT = re.compile(r"git\s+push\b[^|]*\|\|")

# `if ! git push …; then echo …; fi` swallows the failure in the body with no
# `||` anywhere, so the pattern above cannot see it.
PUSH_NEGATED = re.compile(r"if\s+!\s+git\s+push\b")


def triggers(doc: dict) -> dict:
    for key in ON_KEYS:
        if key in doc:
            value = doc[key]
            return value if isinstance(value, dict) else {}
    return {}


def walk(node, path: str = ""):
    """Every string value in the parsed document, with a dotted path to it.

    The conclusion check runs over THIS rather than the raw file, and the
    difference is not cosmetic. A raw-text scan flags the header comment that
    explains the rule -- it necessarily spells out the line it forbids -- so the
    guard would fail on a correct file and the obvious fix would be to delete
    the explanation. Comments do not execute; PyYAML drops them; what is left is
    exactly the surface a condition could hide in.

    The walk covers the whole tree, not a list of likely keys, because a
    conclusion filter blanks the page identically from a job `if:`, a step
    `if:`, an `env:` value or a `run:` line, and a key-name allowlist is a
    promise to have thought of all of them.
    """
    if isinstance(node, dict):
        for key, value in node.items():
            yield from walk(value, f"{path}.{key}" if path else str(key))
    elif isinstance(node, list):
        for i, value in enumerate(node):
            yield from walk(value, f"{path}[{i}]")
    elif isinstance(node, str):
        yield path or "(root)", node


def _as_list(value) -> list[str]:
    if value is None:
        return []
    if isinstance(value, str):
        return [value]
    if isinstance(value, list):
        return [str(v) for v in value]
    return []


def findings(text: str) -> list[str]:
    """Every broken invariant in one workflow document, as plain sentences."""
    out: list[str] = []
    try:
        doc = yaml.safe_load(text)
    except yaml.YAMLError as exc:
        return [f"the workflow is not parseable YAML: {exc}"]
    if not isinstance(doc, dict):
        return ["the workflow is not a YAML mapping"]

    on = triggers(doc)

    # 1 -- the two triggers that must be there.
    run_on = on.get("workflow_run")
    if not isinstance(run_on, dict):
        out.append("no `workflow_run` trigger: the nightly is the data source")
    else:
        if "completed" not in _as_list(run_on.get("types")):
            out.append(
                "`workflow_run` does not include type `completed`; any narrower "
                "type set drops the runs that carry the survey"
            )
        if "Nightly wide build" not in _as_list(run_on.get("workflows")):
            out.append("`workflow_run` does not watch the \"Nightly wide build\" workflow")

    rel = on.get("release")
    if not isinstance(rel, dict) or "published" not in _as_list(rel.get("types")):
        out.append("no `release: types: [published]` trigger: download counts go stale for a day")

    # 2 -- the two that must not.
    for forbidden, why in (
        ("workflow_dispatch", "it would run a branch's own copy of this file with the PAT"),
        ("pull_request", "a forked PR cannot read secrets, and a PR job must not hold a cross-repo write token"),
    ):
        if forbidden in on:
            out.append(f"`{forbidden}` trigger present -- {why}")

    # 3 -- any read of a run conclusion, over every executable string in the tree.
    for where, value in walk(doc):
        if CONCLUSION_REF.search(value):
            out.append(
                f"`{where}` references a run `conclusion`. Every nightly since "
                "2026-12-28 concludes `failure` with a complete artifact, so this "
                "publishes nothing, forever, and the page reads as a healthy empty fleet"
            )

    jobs = doc.get("jobs")
    if not isinstance(jobs, dict) or not jobs:
        out.append("the workflow declares no jobs")
        return out

    # 4 -- the PAT is held by exactly one job, and that job is environment-scoped.
    pat = "secrets.PROJECT_PAT"
    holders = [name for name, job in jobs.items() if pat in yaml.safe_dump(job)]
    if len(holders) == 0:
        out.append("no job references `secrets.PROJECT_PAT`; nothing can push to offband-site")
    elif len(holders) > 1:
        out.append(
            f"{len(holders)} jobs reference `secrets.PROJECT_PAT` ({', '.join(sorted(holders))}); "
            "exactly one may, to keep the blast radius of a compromise at one job"
        )
    for name in holders:
        if not jobs[name].get("environment"):
            out.append(
                f"job `{name}` holds `secrets.PROJECT_PAT` without an `environment:`; "
                "the environment is what makes the scoping reviewable outside this file"
            )

    # 5 and 6 -- per-step rules.
    job_token = ("github.token", "secrets.GITHUB_TOKEN")
    for name, job in jobs.items():
        if job.get("continue-on-error"):
            out.append(f"job `{name}` sets continue-on-error; a failed publish must fail the job")
        for i, step in enumerate(job.get("steps") or []):
            if not isinstance(step, dict):
                continue
            label = step.get("name") or step.get("uses") or f"step {i}"
            dumped = yaml.safe_dump(step)
            if step.get("continue-on-error"):
                out.append(
                    f"step `{label}` sets continue-on-error; a failed publish must fail the job"
                )
            if pat in dumped and any(t in dumped for t in job_token):
                out.append(
                    f"step `{label}` reads both `secrets.PROJECT_PAT` and the job token; "
                    "keep them in separate steps so a later edit cannot hand `gh` the wrong one"
                )
            run = step.get("run") or ""
            if pat in dumped or "git push" in run:
                for raw in run.splitlines():
                    stripped = raw.strip()
                    if stripped.startswith("#"):
                        continue
                    # Strip a trailing comment: `git push … || true  # why` ends
                    # with prose, so an end-of-line test reads it as clean.
                    code = stripped.split(" #", 1)[0].rstrip()
                    for pattern, how in (
                        (FAILURE_MASK, "a short-circuit to success"),
                        (SET_RELAXED, "turning `set -e` back off"),
                        (PUSH_SHORT_CIRCUIT, "a `||` on the push itself"),
                        (PUSH_NEGATED, "`if ! git push`, whose body exits 0"),
                    ):
                        hit = pattern.search(code)
                        if hit:
                            out.append(
                                f"step `{label}` swallows a failure with {how} "
                                f"(`{hit.group(0).strip()}`): {stripped!r}"
                            )

    # 7 -- the logic must stay IN THIS FILE, because this file is all the guard
    # reads. `uses: ./.github/actions/push-status` or `run: python
    # scripts/publish_site.py` moves every rule above into a file nothing checks:
    # that script can read a conclusion, swallow a push failure and hold the PAT,
    # and this guard would report the workflow as clean. Allowing only the
    # repo's pinned third-party actions keeps the reviewable surface here.
    for name, job in jobs.items():
        if job.get("strategy"):
            out.append(
                f"job `{name}` declares a `strategy:`; a matrix would expand the "
                "pushing job into several copies racing each other for one branch"
            )
        for step in job.get("steps") or []:
            if not isinstance(step, dict):
                continue
            uses = str(step.get("uses") or "")
            if uses.startswith("./") or uses.startswith(".github/"):
                out.append(
                    f"job `{name}` uses the local composite action `{uses}`; this guard "
                    "reads only this file, so any rule it enforces moves out of view"
                )
            run = step.get("run") or ""
            # Keyed on the job holding the PAT, NOT on the presence of `git
            # push` -- replacing the inline push with `bash scripts/push.sh`
            # removes the very string a push-conditioned rule keys on, so such a
            # rule goes quiet exactly when it is needed.
            if name in holders and re.search(r"(?:^|[\s;&|])(?:(?:ba)?sh|\./)\s*\S+\.sh\b", run):
                out.append(
                    f"job `{name}` runs a shell script; keep the push and its guards "
                    "inline so they stay inside the checked surface"
                )

    # An inline push must actually exist. Every rule about how the push behaves
    # is vacuous if nothing pushes: a workflow that generates the dataset and
    # quietly never publishes it passes all of them.
    if holders and not any(
        "git push" in (step.get("run") or "")
        for name in holders
        for step in (jobs[name].get("steps") or [])
        if isinstance(step, dict)
    ):
        out.append(
            "the job holding `secrets.PROJECT_PAT` contains no inline `git push`; "
            "either nothing publishes, or the push moved somewhere this guard cannot read"
        )

    # 8 -- nothing may swap the shell out from under the push. GitHub's default
    # on ubuntu-latest is `bash -eo pipefail`; `defaults.run.shell: bash {0}` or a
    # step-level `shell: sh` silently removes `-e`, so rule 9's `set -e` check
    # would be the only remaining protection and a future edit could drop both.
    defaults_shell = ((doc.get("defaults") or {}).get("run") or {}).get("shell")
    if defaults_shell:
        out.append(
            f"workflow-level `defaults.run.shell: {defaults_shell}` overrides the "
            "runner's `bash -eo pipefail`; leave the default in place"
        )
    for name, job in jobs.items():
        if ((job.get("defaults") or {}).get("run") or {}).get("shell"):
            out.append(f"job `{name}` overrides `defaults.run.shell`; leave the default in place")
        for step in job.get("steps") or []:
            if isinstance(step, dict) and step.get("shell"):
                label = step.get("name") or step.get("uses") or "a step"
                out.append(
                    f"step `{label}` overrides `shell:` ({step['shell']}); the runner's "
                    "default already carries `-eo pipefail`"
                )

    # 9 -- the push step must abort on the first failing command, actively.
    # `"set -euo pipefail" in run` is satisfied by a COMMENTED-OUT copy of the
    # line, which is how this would most plausibly get disabled.
    for name, job in jobs.items():
        for step in job.get("steps") or []:
            if not isinstance(step, dict):
                continue
            run = step.get("run") or ""
            if "git push" not in run:
                continue
            label = step.get("name") or f"the pushing step in `{name}`"
            active = [ln.strip() for ln in run.splitlines()
                      if ln.strip() and not ln.strip().startswith("#")]
            # `set -e` with the flags spelled out, not `startswith("set -e")`,
            # which `set -echo "x"` would satisfy.
            if not any(re.match(r"set\s+-[a-z]*e[a-z]*(?:\s|$)", ln) for ln in active):
                out.append(
                    f"step `{label}` pushes without an active `set -e`; a failing "
                    "command before the push would be stepped over"
                )
    return out


def main(argv: list[str] | None = None) -> int:
    path = Path(argv[0]) if argv else WORKFLOW
    if not path.is_file():
        print(f"check_status_publish_workflow: {path} not found.")
        return 1

    problems = findings(path.read_text(encoding="utf-8"))
    print(f"check_status_publish_workflow: {path}")
    if problems:
        print(f"\nFAIL: {len(problems)} finding(s).")
        for p in problems:
            print(f"  - {p}")
        return 1

    print("\nOK: triggers, credential scoping and failure handling all as required.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
