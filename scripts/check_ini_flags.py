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
Every `.ini` in the tree -- not just `platformio.ini`, because the root
`[platformio] extra_configs` can name any file. For each section, each key that is NOT
a flag list must contain no compiler flag, whether the flag starts a continuation line
or sits mid-line after the value. See FLAG_PREFIXES for which prefixes count and which
are deliberately left out; the set is chosen to stay free of false positives on
version specifiers, URLs, library names and paths.

It deliberately does not try to decide whether a flag is *correct*, only whether it is
somewhere a compiler will ever see it.

Run:  python scripts/check_ini_flags.py [--root <dir>]
Exit: 0 clean, 1 on any misplaced flag, 2 on a file that cannot be parsed.
"""

from __future__ import annotations

import argparse
import configparser
import re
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
# astray. `-D`/`-U` are the bug class #2839 actually hit; the rest are included
# because a misplaced include path or linker flag is the same silent failure and
# scanning for them costs nothing -- verified zero hits across all 98 ini files, so
# this adds coverage without adding false positives.
#
# Deliberately NOT included: -O, -f and -m. Those are one letter plus anything, so
# they would match far more future values than they would catch real flags, and a
# guard that blocks CI on a legitimate value is worse than one that misses a shape
# nobody has written yet.
FLAG_PREFIXES = ("-D", "-U", "-I", "-Wl,", "-include", "-std")

# The same flags appearing mid-line, e.g. `upload_protocol = nrfutil -D FOO=1`, which
# the line-start test above cannot see. Matched as a whole token after whitespace so a
# lib_deps URL, a version specifier or a path containing "-D" is not mistaken for one.
INLINE_FLAG_RE = re.compile(r"(?:^|\s)(-[DU])(?=\s*\S)")


def misplaced_flags(ini_path: Path) -> list[tuple[str, str, list[str]]]:
    """Return [(section, key, [offending lines])] for one ini file."""
    # inline_comment_prefixes matches PlatformIO's own parser
    # (platformio/project/config.py: ConfigParser(inline_comment_prefixes=("#", ";"))),
    # so this guard sees each value exactly as pio resolves it rather than with
    # trailing comment text appended.
    #
    # strict is NOT relaxed to match pio -- pio leaves it at the default True and so
    # rejects a duplicate key outright. strict=False here only keeps the guard from
    # raising on a file pio would already have refused to build; it is not a claim
    # that pio tolerates duplicates. It does mean a duplicated key hides the earlier
    # copy's flags from this guard, which is unreachable in practice: such a file
    # fails `pio run` before it can ship.
    parser = configparser.ConfigParser(strict=False, inline_comment_prefixes=("#", ";"))
    parser.read_string(ini_path.read_text(encoding="utf-8"))

    findings: list[tuple[str, str, list[str]]] = []
    # parser.sections() omits [DEFAULT], whose values configparser inherits into every
    # section -- so a key defined ONLY there still surfaces below, but one also set in
    # each section would not. PlatformIO uses [env] rather than [DEFAULT] and the tree
    # has none, so this is a latent shape, checked here so it cannot become a gap.
    for section in ["DEFAULT", *parser.sections()]:
        for key, value in parser[section].items():
            if key in FLAG_KEYS or not value:
                continue
            stray = [
                line.strip()
                for line in value.splitlines()
                if line.strip().startswith(FLAG_PREFIXES)
                or INLINE_FLAG_RE.search(line)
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
    # Every *.ini, not just platformio.ini: the root [platformio] extra_configs can name
    # any file, so a flag misplaced in an included config would otherwise go unscanned.
    # Today that glob resolves to the same set -- the tree holds no other .ini -- so this
    # costs nothing now and closes the gap before someone adds one.
    inis = sorted(root.rglob("*.ini"))
    # Anything PlatformIO itself downloaded is not ours to police.
    inis = [p for p in inis if ".pio" not in p.parts and ".git" not in p.parts]

    if not inis:
        print(f"ERROR: no .ini file found under {root}", file=sys.stderr)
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
