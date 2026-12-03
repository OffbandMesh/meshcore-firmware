#!/usr/bin/env python
"""Offband #2454: every GitHub Action is referenced at exactly one version.

Why this exists
---------------
Action references drift silently. Nothing in CI reads them, so a new workflow
copies an old `uses:` line and the repository ends up running several majors of
the same action at once. When this guard was written `actions/upload-artifact`
was pinned at `v4` in two `ci.yml` steps, `v6` in four workflows and `v7` in
`firmware-builder.yml` -- three majors of one action, one of them on the release
path, and `release.yml` paired a `v6` upload with a `v7` download.

That is not cosmetic. Artifact upload and download majors have to agree to see
each other's artifacts, so a mismatched pair fails at release time rather than
on the PR that introduced it, and a drifted `checkout` means the job that builds
a release ran on different code-fetch behaviour than the job that tested it.

A bare reference (`uses: actions/checkout`, no `@`) is worse again: it follows
the action's default branch, so a release can change this repository's build
with no commit here at all.

What it checks
--------------
Over `.github/workflows/*.yml`, `*.yaml` and `.github/actions/**/action.yml`:

1. Every reference to a remote action names a version after `@`.
2. Each action repository is referenced at exactly ONE version everywhere.
3. Every local composite action (`./.github/actions/<name>`) exists on disk.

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

# `uses:` value, up to the first whitespace or comment.
USES = re.compile(r"^\s*(?:-\s*)?uses:\s*(?P<ref>[^\s#]+)")

# A docker:// reference is versioned by its own tag and is not a GitHub Action repo.
DOCKER = re.compile(r"^docker://", re.I)


def workflow_files(root):
    files = glob.glob(os.path.join(root, ".github", "workflows", "*.yml"))
    files += glob.glob(os.path.join(root, ".github", "workflows", "*.yaml"))
    files += glob.glob(os.path.join(root, ".github", "actions", "**", "action.yml"), recursive=True)
    files += glob.glob(os.path.join(root, ".github", "actions", "**", "action.yaml"), recursive=True)
    return sorted(set(files))


def collect(root):
    """Return (versions, local_refs, unversioned).

    versions:    {action_repo: {version: [(file, line), ...]}}
    local_refs:  [(ref, file, line), ...] for ./.github/actions/... references
    unversioned: [(ref, file, line), ...] remote references with no @version
    """
    versions = defaultdict(lambda: defaultdict(list))
    local_refs = []
    unversioned = []

    for path in workflow_files(root):
        rel = os.path.relpath(path, root).replace(os.sep, "/")
        with open(path, encoding="utf-8") as fh:
            for lineno, line in enumerate(fh, 1):
                m = USES.match(line)
                if not m:
                    continue
                ref = m.group("ref").strip("'\"")
                if ref.startswith("./") or ref.startswith("."):
                    local_refs.append((ref, rel, lineno))
                    continue
                if DOCKER.match(ref):
                    continue
                if "@" not in ref:
                    unversioned.append((ref, rel, lineno))
                    continue
                action, version = ref.rsplit("@", 1)
                versions[action][version].append((rel, lineno))

    return versions, local_refs, unversioned


def findings_for(root):
    """Return (findings, versions, local_refs) for the tree at `root`."""
    versions, local_refs, unversioned = collect(root)

    findings = []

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
        rest = ref[2:] if ref.startswith("./") else ref
        target = os.path.join(root, rest.replace("/", os.sep))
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
