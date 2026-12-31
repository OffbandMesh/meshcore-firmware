#!/usr/bin/env python3
"""No build config may set OFFBAND_DIAG_FORCED_CRASH (#2268).

That flag builds an image that resets itself on purpose, three times, so a
bench can prove the reset trace (#2263) on real hardware. It is set from the
bench command line for one flash and must never reach a committed env or
workflow, which are what CI, releases and diag-builds build from. A local,
uncommitted build can still set it -- that is the bench's use -- and this
check does not, and cannot, police that.

The source refuses it without the diag boot beacon (ForcedCrash.cpp #error),
but a diag env HAS the beacon -- so that guard alone would let a diag env
carry it to testers, whose boards would then reset three times after every
power-up. This check closes that gap: the flag must not appear in any
platformio.ini or workflow at all.

OFFBAND_BENCH_SOAK (#2674 E1) is held to the same rule: it keeps the T-Deck
Pro's screen redrawing and its card writing for hours after a boot.

Exit 0 when clean, 1 with every offending file and line when not.
"""
from __future__ import annotations

import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
FLAGS = ("OFFBAND_DIAG_FORCED_CRASH", "OFFBAND_BENCH_SOAK")


def config_files(root: Path) -> list[Path]:
    files = [root / "platformio.ini"]
    files += sorted((root / "variants").glob("**/platformio.ini"))
    files += sorted((root / ".github" / "workflows").glob("*.yml"))
    return [f for f in files if f.is_file()]


def offending_lines(path: Path) -> list[tuple[int, str]]:
    hits = []
    for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        code = line.split(";", 1)[0] if path.suffix == ".ini" else line.split("#", 1)[0]
        if any(flag in code for flag in FLAGS):
            hits.append((n, line.strip()))
    return hits


def check(root: Path) -> list[str]:
    problems = []
    for f in config_files(root):
        for n, text in offending_lines(f):
            problems.append(f"{f.relative_to(root)}:{n}: {text}")
    return problems


def main() -> int:
    files = config_files(REPO)
    if len(files) < 10:
        print(f"check_forced_crash_absent: only {len(files)} config files found; the scan is broken")
        return 1
    problems = check(REPO)
    if problems:
        print("bench-only flags must never be set in a build config; they make a board reset or wear itself on purpose:")
        for p in problems:
            print(f"  {p}")
        return 1
    print(f"check_forced_crash_absent: OK ({len(files)} config files, none set {' or '.join(FLAGS)})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
