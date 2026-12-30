#!/usr/bin/env python
"""Offband #2839: compiler flags must live in a key that is actually a flag list.

Why this exists
---------------
PlatformIO's INI format continues a value onto any following indented line. So a block
of `-D` defines appended one line too low lands INSIDE the preceding key's value, and
nothing complains: the file parses, the build is clean, `ci-green` is green, and the
flags simply never reach the compiler.

That is not hypothetical. Two variants shipped that way for months:

  * `variants/ikoka_nano_nrf/platformio.ini` put seven SafeBoot defines under
    `upload_protocol`, so its value was `"nrfutil\\n-D SAFEBOOT_..."` rather than
    `"nrfutil"`. The nordicnrf52 builder compares that string literally to decide
    whether to run `PackageDfu`, so **all twelve ikoka release envs shipped with no DFU
    .zip** and the web flasher's Flash button had no asset to fetch.
  * `variants/minewsemi_me25ls01/platformio.ini` put five of them under `lib_ignore`,
    where they became library names to ignore.

In both cases the SafeBoot pre-init power guard was silently absent from every image.
The missing .zip is what got noticed; a safety feature compiled out of four board
families is the more serious half, and nothing in CI could see either one.

What it checks
--------------
Every `platformio.ini` in the tree. For each section, each key that is NOT a flag list
must contain no line that begins with `-D` or `-U`. Those two prefixes are the Offband
define style and are unambiguous at the start of a continuation line; matching only
them keeps this free of false positives on version specifiers, URLs and library names.

It deliberately does not try to decide whether a flag is *correct*, only whether it is
somewhere a compiler will ever see it.

Run:  python scripts/check_ini_flags.py [--root <dir>]
Exit: 0 clean, 1 on any misplaced flag, 2 on a file that cannot be parsed.
"""

from __future__ import annotations

import argparse
import configparser
import sys
from pathlib import Path

# Keys whose values ARE flag lists, so a `-D` line in them is correct.
FLAG_KEYS = frozenset(
    {
        "build_flags",
        "build_unflags",
        "build_src_flags",
        "debug_build_flags",
        "upload_flags",
    }
)

# A continuation line starting with one of these is a compiler flag that has gone
# astray. Kept narrow on purpose -- see the module docstring.
FLAG_PREFIXES = ("-D", "-U")


def misplaced_flags(ini_path: Path) -> list[tuple[str, str, list[str]]]:
    """Return [(section, key, [offending lines])] for one ini file."""
    parser = configparser.ConfigParser(strict=False)
    # PlatformIO allows duplicate sections across includes and keys with no value;
    # strict=False matches what it tolerates so this never fails a file pio accepts.
    parser.read_string(ini_path.read_text(encoding="utf-8"))

    findings: list[tuple[str, str, list[str]]] = []
    for section in parser.sections():
        for key, value in parser[section].items():
            if key in FLAG_KEYS or not value:
                continue
            stray = [
                line.strip()
                for line in value.splitlines()
                if line.strip().startswith(FLAG_PREFIXES)
            ]
            if stray:
                findings.append((section, key, stray))
    return findings


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--root",
        default=".",
        help="Repository root to scan (default: current directory)",
    )
    args = ap.parse_args(argv)

    root = Path(args.root).resolve()
    inis = sorted(root.rglob("platformio.ini"))
    # Anything PlatformIO itself downloaded is not ours to police.
    inis = [p for p in inis if ".pio" not in p.parts and ".git" not in p.parts]

    if not inis:
        print(f"ERROR: no platformio.ini found under {root}", file=sys.stderr)
        return 2

    total = 0
    for ini in inis:
        rel = ini.relative_to(root).as_posix()
        try:
            findings = misplaced_flags(ini)
        except (configparser.Error, UnicodeDecodeError) as exc:
            print(f"ERROR: cannot parse {rel}: {exc}", file=sys.stderr)
            return 2

        for section, key, stray in findings:
            total += len(stray)
            print(
                f"{rel}: [{section}] '{key}' contains {len(stray)} compiler "
                f"flag(s) that will never reach the compiler:",
                file=sys.stderr,
            )
            for line in stray:
                print(f"    {line}", file=sys.stderr)
            print(
                f"    -> move these into this section's build_flags. Indented lines "
                f"continue the preceding key, so they are part of '{key}' right now.",
                file=sys.stderr,
            )

    if total:
        print(
            f"\ncheck_ini_flags: FAIL -- {total} misplaced compiler flag(s). "
            f"See #2839 for the bug class.",
            file=sys.stderr,
        )
        return 1

    print(f"check_ini_flags: OK -- {len(inis)} ini file(s), no misplaced flags.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
