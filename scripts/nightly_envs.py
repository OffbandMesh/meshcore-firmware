#!/usr/bin/env python3
"""Enumeration, chunking and result-record helpers for the nightly wide build (#2538).

WHY THIS EXISTS AS A SCRIPT AND NOT INLINE SHELL
------------------------------------------------
Three different jobs in `nightly-build.yml` need to agree about which envs exist
and which chunk an env belongs to: `enumerate` sizes the matrix, each `build` leg
re-derives its own slice, and `collect` reconciles what came back against what was
expected. Inline shell in three places would drift. One definition, called three
times, cannot.

It is also where the parsing lives. A regex over PlatformIO output embedded in a
workflow `run:` block is untestable; here it has positive and negative tests in
scripts/test_nightly_envs.py.

WHY THE MATRIX IS OVER CHUNKS AND NOT ENVS
------------------------------------------
GitHub caps a job matrix at 256 jobs per workflow run
(https://docs.github.com/en/actions/reference/limits). The tree resolves ~680
envs, so one leg per env is not expressible at all -- not slow, impossible.

Chunking is also the better shape on its own merits: a leg pays checkout and the
PlatformIO toolchain install ONCE and then builds its whole slice warm. Chunking
replaces ~680 toolchain installs with one per chunk.

The cost is that a chunk which dies -- runner OOM, timeout, infrastructure --
takes its unbuilt envs' results with it. That is why the caller appends each
result as the env finishes rather than writing one file at the end, and why
`collect` records unreached envs as "skipped" instead of omitting them. An env
missing from the report would read as "not a problem"; "skipped" reads as "no
answer", which is the truth.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys

# GitHub's hard limit. Not a tuning knob -- exceeding it does not degrade, it
# fails the run.
GITHUB_MATRIX_JOB_CAP = 256

# Chosen to sit far below the cap so adding boards never silently approaches it,
# and slightly above the Free-plan concurrency (~20) so a slow chunk does not
# leave the other legs idle while it finishes.
DEFAULT_CHUNK_COUNT = 30

_SIZE_RE = re.compile(
    r"^(?P<kind>RAM|Flash):\s*\[[^\]]*\]\s*[\d.]+%\s*\(used (?P<used>\d+) bytes",
    re.MULTILINE,
)


def resolve_envs(config: object) -> list[str]:
    """Env names from a parsed `pio project config --json-output` document.

    The document is a list of [section_name, [[option, value], ...]] pairs. Only
    sections named `env:<name>` are build targets; PlatformIO has already
    resolved `extra_configs` and dropped anything abstract, so every name
    returned is a target `pio run -e` will accept.

    Sorted, because the partition must be deterministic: `enumerate` and each
    `build` leg compute it independently and have to agree.
    """
    if not isinstance(config, list):
        raise ValueError("pio project config document must be a list of sections")
    names: list[str] = []
    for section in config:
        if not isinstance(section, (list, tuple)) or not section:
            continue
        name = section[0]
        if isinstance(name, str) and name.startswith("env:"):
            names.append(name[len("env:") :])
    return sorted(names)


def release_eligible(env: str) -> bool:
    """False for diagnostic envs.

    Carried into every result record so Epic B's graduation step cannot promote a
    `_diag` env into .github/release-envs.txt by accident. They are built -- a
    rotted diag env means a tester cannot be given an image -- but they are not
    release material.
    """
    return not env.endswith("_diag")


def partition(envs: list[str], chunk_count: int) -> list[list[str]]:
    """Split envs into `chunk_count` balanced, contiguous slices.

    Contiguous rather than round-robin: sorted env names group by variant, and
    same-variant envs share framework and library dependencies, so a leg building
    them back to back reuses a warm build tree.

    Balanced to within one env, so no leg becomes the long pole.
    """
    if chunk_count < 1:
        raise ValueError(f"chunk_count must be >= 1, got {chunk_count}")
    if chunk_count > GITHUB_MATRIX_JOB_CAP:
        raise ValueError(
            f"chunk_count {chunk_count} exceeds GitHub's {GITHUB_MATRIX_JOB_CAP}-job "
            "matrix cap"
        )
    base, extra = divmod(len(envs), chunk_count)
    out: list[list[str]] = []
    start = 0
    for i in range(chunk_count):
        size = base + (1 if i < extra else 0)
        out.append(envs[start : start + size])
        start += size
    return out


def parse_sizes(build_log: str) -> tuple[int | None, int | None]:
    """(flash_bytes, ram_bytes) from PlatformIO's size report, or Nones.

    A board silently crossing its flash ceiling is a real failure mode, and size
    trend reporting can never be a merge gate -- so it is captured here, where it
    is free, rather than built later as its own thing.

    Returns Nones rather than raising when the log has no size report: a failed
    build legitimately has none, and a missing measurement must not turn into a
    crash that costs the rest of the chunk.
    """
    flash = ram = None
    for m in _SIZE_RE.finditer(build_log):
        used = int(m.group("used"))
        if m.group("kind") == "Flash":
            flash = used
        else:
            ram = used
    return flash, ram


def classify_error(build_log: str) -> str | None:
    """Coarse failure class, for grouping in the triage issue.

    Deliberately coarse. The point is to answer "is tonight's red a toolchain
    problem or 400 separate compile errors" at a glance; the detail is in the log.
    Order matters -- the checks run most-specific first, because a toolchain
    failure also prints text a compile-error check would match.
    """
    if not build_log:
        return None
    low = build_log.lower()
    if "unknown environment" in low or "error: unknown" in low:
        return "config"
    if "platformioerror" in low or "could not find the package" in low or "tool-" in low and "not found" in low:
        return "toolchain"
    if "undefined reference" in low or "ld returned" in low or "region `" in low:
        return "link"
    if "error:" in low or "fatal error:" in low:
        return "compile"
    return None


def result_record(
    env: str,
    status: str,
    duration_s: int,
    build_log: str = "",
) -> dict:
    """One schema-1 result row. See docs/plans/2026-12-14-... section 3.4."""
    if status not in {"pass", "fail", "skipped"}:
        raise ValueError(f"status must be pass|fail|skipped, got {status!r}")
    flash, ram = parse_sizes(build_log)
    return {
        "env": env,
        "status": status,
        "release_eligible": release_eligible(env),
        "duration_s": duration_s,
        "flash_bytes": flash,
        "ram_bytes": ram,
        "error_class": classify_error(build_log) if status == "fail" else None,
    }


def _load_config(path: str | None) -> object:
    if path:
        with open(path, encoding="utf-8") as fh:
            return json.load(fh)
    proc = subprocess.run(
        ["pio", "project", "config", "--json-output"],
        capture_output=True,
        text=True,
        check=True,
    )
    return json.loads(proc.stdout)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("command", choices=["envs", "matrix", "chunk", "summary", "record"])
    ap.add_argument("--config", help="path to a saved pio project config JSON (else runs pio)")
    ap.add_argument("--chunks", type=int, default=DEFAULT_CHUNK_COUNT)
    ap.add_argument("--index", type=int, help="chunk index, for `chunk`")
    ap.add_argument("--env", help="env name, for `record`")
    ap.add_argument("--status", help="pass|fail|skipped, for `record`")
    ap.add_argument("--duration", type=int, default=0, help="seconds, for `record`")
    ap.add_argument("--log", help="path to the build log, for `record`")
    args = ap.parse_args(argv)

    if args.command == "record":
        if not args.env or not args.status:
            ap.error("record requires --env and --status")
        log = ""
        if args.log:
            try:
                with open(args.log, encoding="utf-8", errors="replace") as fh:
                    log = fh.read()
            except OSError:
                # A missing log must not cost the chunk its remaining envs.
                log = ""
        print(json.dumps(result_record(args.env, args.status, args.duration, log)))
        return 0

    envs = resolve_envs(_load_config(args.config))
    if not envs:
        print("no envs resolved -- refusing to emit an empty matrix", file=sys.stderr)
        return 1

    if args.command == "envs":
        print(json.dumps(envs))
    elif args.command == "matrix":
        # Only the indices. Each build leg re-derives its own slice from the same
        # function, so the partition is single-sourced rather than shipped
        # through the matrix as data that could be truncated or reordered.
        chunks = partition(envs, min(args.chunks, len(envs)))
        print(json.dumps([i for i, c in enumerate(chunks) if c]))
    elif args.command == "chunk":
        if args.index is None:
            ap.error("chunk requires --index")
        chunks = partition(envs, min(args.chunks, len(envs)))
        if not 0 <= args.index < len(chunks):
            ap.error(f"index {args.index} out of range for {len(chunks)} chunks")
        print("\n".join(chunks[args.index]))
    elif args.command == "summary":
        diag = [e for e in envs if not release_eligible(e)]
        print(f"envs: {len(envs)}  _diag: {len(diag)}  release-eligible: {len(envs) - len(diag)}")
        print(f"chunks: {min(args.chunks, len(envs))}  (cap {GITHUB_MATRIX_JOB_CAP})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
