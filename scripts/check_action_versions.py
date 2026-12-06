#!/usr/bin/env python
"""Offband #2454: every GitHub Action is referenced at exactly one version.

Why this exists
---------------
Action references drift silently. Nothing in CI reads them, so a new workflow
copies an old `uses:` line and the repository ends up running several majors of
the same action at once. When this guard was written `actions/upload-artifact`
was pinned at `v4` in two `ci.yml` steps, `v6` in four workflows and `v7` in
`firmware-builder.yml` -- three majors of one action, one of them on the release
path -- and `actions/checkout` was at `v5` and `v6`.

Three majors of one action means three different behaviours in one build line,
and nobody can say which of them a given artifact came from. A drifted
`checkout` means the job that builds a release fetched code under different
rules than the job that tested it.

Pairing `upload-artifact` with `download-artifact` deserves one precise
sentence, because it is easy to state too strongly. The hard incompatibility is
the **v4 boundary**: v4 changed the artifact backend, and GitHub documents that
artifacts written by v3 and earlier cannot be read by v4 actions, so uploads and
downloads must use the same major across that boundary. From v4 onward the two
actions are versioned independently against the same `@actions/artifact`
backend, so this repository's previous `v6`-upload/`v7`-download pair did
interoperate. The reason to pin them together is feature generation, not
protocol: upload v7 added direct unzipped uploads (`archive: false`) and
download v8 shipped the same day to handle them, skipping decompression based on
`Content-Type`. Keeping the pair on one generation is what stops a future
`archive: false` upload meeting a download that unconditionally unzips.

A bare reference (`uses: actions/checkout`, no `@`) is a different problem and a
worse one: it follows the action's default branch, so a release can change this
repository's build with no commit here at all.

What it checks
--------------
Over `.github/workflows/*.yml`, `*.yaml` and `.github/actions/**/action.yml`:

1. Every reference to a remote action names a version after `@`.
2. Each action repository is referenced at exactly ONE version everywhere.
3. Every local composite action (`./.github/actions/<name>`) exists on disk.

How it reads them
-----------------
The files are PARSED as YAML and walked structurally, not scanned line by line.
A regex over lines misses a `uses:` whose value folds onto the next line and a
flow mapping such as `steps: [{uses: x}]`, and both are legal YAML that GitHub
accepts -- a guard that silently skips them is the failure mode this guard
exists to prevent. `safe_load_all` is used so a multi-document file is read in
full. A file that is not parseable YAML is reported, never skipped.

A reusable-workflow call (`owner/repo/.github/workflows/x.yml@ref`) is grouped
by its SOURCE REPOSITORY, so two reusable workflows from one repository pinned
to different refs is drift rather than two unrelated actions. The split on `@`
is leftmost, so a malformed `action@v1@v2` still groups under `action` instead
of hiding as an action name of its own.

Local composite references are exempt from 1 and 2 -- they have no version to
name, because they are read from the commit already checked out.

Keeping them current is Dependabot's job (`.github/dependabot.yml`, #2453).
This guard only asserts there is one answer per action to keep current.

Exit: 0 clean, 1 on any finding.
"""

import glob
import os
import re
import sys
from collections import defaultdict

import yaml

# A docker:// reference is versioned by its own tag and is not a GitHub Action repo.
DOCKER = re.compile(r"^docker://", re.I)

# A reusable-workflow call: owner/repo/.github/workflows/<file>@ref. One ref per
# SOURCE REPOSITORY is the invariant, so two reusable workflows from the same
# repository pinned to different refs is drift, not two independent actions.
REUSABLE = re.compile(r"^(?P<repo>[^/]+/[^/]+)/\.github/workflows/")


def workflow_files(root):
    files = glob.glob(os.path.join(root, ".github", "workflows", "*.yml"))
    files += glob.glob(os.path.join(root, ".github", "workflows", "*.yaml"))
    files += glob.glob(os.path.join(root, ".github", "actions", "**", "action.yml"), recursive=True)
    files += glob.glob(os.path.join(root, ".github", "actions", "**", "action.yaml"), recursive=True)
    return sorted(set(files))


def _walk_uses(node, out):
    """Collect every `uses:` string value anywhere in a parsed YAML document.

    Structure-based rather than line-based so a folded scalar
    (`uses:` with the value on the next line) and a flow mapping
    (`steps: [{uses: x}]`) are both seen. A key literally named `uses`
    nested somewhere harmless is still a `uses` value, which is the safe
    direction to be wrong in: an extra reference is reported, never a
    missed one.
    """
    if isinstance(node, dict):
        for key, value in node.items():
            if key == "uses" and isinstance(value, str):
                out.append(value.strip())
            else:
                _walk_uses(value, out)
    elif isinstance(node, list):
        for item in node:
            _walk_uses(item, out)


def _line_of(text, ref):
    """1-based line where `ref` first appears, or 0. Reporting aid only."""
    for lineno, line in enumerate(text.splitlines(), 1):
        if ref in line:
            return lineno
    return 0


def collect(root):
    """Return (versions, local_refs, unversioned, unparseable).

    versions:    {action_key: {version: [(file, line), ...]}}
    local_refs:  [(ref, file, line), ...] for ./.github/actions/... references
    unversioned: [(ref, file, line), ...] remote references with no @version
    unparseable: [(file, error), ...]
    """
    versions = defaultdict(lambda: defaultdict(list))
    local_refs = []
    unversioned = []
    unparseable = []

    for path in workflow_files(root):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
        refs = []
        try:
            # safe_load_all: a multi-document file is read in full, not just
            # its first document.
            for doc in yaml.safe_load_all(text):
                _walk_uses(doc, refs)
        except yaml.YAMLError as exc:
            unparseable.append((rel, str(exc).splitlines()[0]))
            continue

        for ref in refs:
            lineno = _line_of(text, ref)
            if ref.startswith("."):
                local_refs.append((ref, rel, lineno))
                continue
            if DOCKER.match(ref):
                continue
            if "@" not in ref:
                unversioned.append((ref, rel, lineno))
                continue
            # split, NOT rsplit: a malformed `action@v1@v2` must still group
            # under `action`, or it hides as a separate action name.
            action, version = ref.split("@", 1)
            m = REUSABLE.match(action)
            key = m.group("repo") if m else action
            versions[key][version].append((rel, lineno))

    return versions, local_refs, unversioned, unparseable


def findings_for(root):
    """Return (findings, versions, local_refs) for the tree at `root`."""
    versions, local_refs, unversioned, unparseable = collect(root)

    findings = []

    for rel, exc in unparseable:
        findings.append(
            f"{rel}: is not parseable YAML, so its `uses:` references are "
            f"unknown: {exc}. A file this guard cannot read is a hole in it."
        )

    for ref, rel, lineno in unversioned:
        findings.append(
            f"{rel}:{lineno}: `uses: {ref}` names no version. A bare reference "
            f"follows the action's default branch, so its next release changes "
            f"this repository's CI with no commit here. Pin it."
        )

    for action in sorted(versions):
        seen = versions[action]
        if len(seen) > 1:
            where = "; ".join(
                f"{v} at " + ", ".join(f"{f}:{n}" for f, n in sorted(locs))
                for v, locs in sorted(seen.items())
            )
            findings.append(
                f"{action} is referenced at {len(seen)} different versions: {where}. "
                f"Pick one and use it everywhere."
            )

    for ref, rel, lineno in local_refs:
        # ./.github/actions/<name> -> <root>/.github/actions/<name>.
        # Only the single leading "./" is removed: str.lstrip("./") would strip
        # the dot of ".github" too and look for <root>/github/actions/<name>.
        # A trailing slash is stripped too, or os.path.join yields a doubled
        # separator and the isfile test can miss.
        rest = ref[2:] if ref.startswith("./") else ref
        target = os.path.join(root, rest.rstrip("/").replace("/", os.sep))
        if not (
            os.path.isfile(os.path.join(target, "action.yml"))
            or os.path.isfile(os.path.join(target, "action.yaml"))
        ):
            findings.append(
                f"{rel}:{lineno}: local action `{ref}` has no action.yml on disk."
            )

    return findings, versions, local_refs


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    findings, versions, local_refs = findings_for(root)

    total = sum(len(locs) for a in versions for locs in versions[a].values())
    print(
        f"check_action_versions: {len(versions)} remote action(s) over "
        f"{total} reference(s), {len(local_refs)} local reference(s)."
    )
    for action in sorted(versions):
        only = sorted(versions[action])
        count = sum(len(v) for v in versions[action].values())
        print(f"  {action}@{','.join(only)}  ({count} reference(s))")

    if findings:
        print(f"\nFAIL: {len(findings)} finding(s).")
        for f in findings:
            print(f"  - {f}")
        return 1

    print("\nOK: one version per action, every remote reference pinned.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
