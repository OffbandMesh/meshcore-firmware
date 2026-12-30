#!/usr/bin/env python
"""Offband #2839: every file the flasher catalog promises must exist in the release.

Why this exists
---------------
`.github/flasher-config.json` tells the web flasher which asset to fetch for a given
board and role. Each entry is a regex anchored to a filename the release is expected to
carry. Nothing checked that the release actually carries it.

So a board could sit in the catalog, offering a Flash button, while the asset behind
that button was never built. That is exactly what happened: twelve `ikoka_nano_nrf`
envs and three `wio_wm1110` envs produced a `.uf2` and no DFU `.zip`, and the catalog's
`flash` pattern -- the serial-DFU package the browser sends -- matched nothing. The
build was green, every env "succeeded", and `build_firmware` copies outputs with
`2>/dev/null || true`, so a missing file was never an error anywhere.

It is the same hole the erase images fell into: a catalog promising a file no release
carries. Both were found by hand, after shipping.

What it checks
--------------
For every catalog entry whose `env` is in the release env list, every pattern under
`github.files` must match at least one file in the asset directory. A pattern that
matches nothing is a Flash or Download button that 404s.

Entries whose env is NOT in the release list are reported as a separate, non-fatal
note: the catalog may legitimately describe a board that this release does not build.

Run:  python scripts/check_release_assets.py --assets-dir out
Exit: 0 clean, 1 if any promised asset is missing, 2 on bad inputs.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path


def load_release_envs(path: Path) -> set[str]:
    envs: set[str] = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        s = line.strip()
        if s and not s.startswith("#"):
            envs.add(s)
    return envs


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--assets-dir", required=True, help="Directory of built release assets")
    ap.add_argument("--catalog", default=".github/flasher-config.json")
    ap.add_argument("--envs", default=".github/release-envs.txt")
    args = ap.parse_args(argv)

    assets_dir = Path(args.assets_dir)
    if not assets_dir.is_dir():
        print(f"ERROR: --assets-dir {assets_dir} is not a directory", file=sys.stderr)
        return 2

    names = sorted(p.name for p in assets_dir.iterdir() if p.is_file())
    if not names:
        print(f"ERROR: no files in {assets_dir}", file=sys.stderr)
        return 2

    catalog = json.loads(Path(args.catalog).read_text(encoding="utf-8"))
    release_envs = load_release_envs(Path(args.envs))

    missing: list[tuple[str, str, str, str]] = []  # device, env, purpose, pattern
    bad_patterns: list[tuple[str, str, str, str, str]] = []  # ..., regex error
    skipped: set[str] = set()
    checked = 0

    for device in catalog.get("device", []):
        did = device.get("id", "<no id>")
        for fw in device.get("firmware", []):
            env = fw.get("env")
            files = (fw.get("github") or {}).get("files") or {}
            if not env or not files:
                continue
            if env not in release_envs:
                skipped.add(env)
                continue
            for purpose, pattern in files.items():
                checked += 1
                # A bad pattern is a catalog defect, not a crash: report it with the
                # device and purpose that own it so it is actionable, and keep going
                # so one typo does not hide every other gap in the same run.
                try:
                    rx = re.compile(pattern)
                except re.error as exc:
                    bad_patterns.append((did, env, purpose, pattern, str(exc)))
                    continue
                if not any(rx.search(n) for n in names):
                    missing.append((did, env, purpose, pattern))

    for did, env, purpose, pattern in missing:
        print(
            f"MISSING: device '{did}' env '{env}' purpose '{purpose}' matches no asset.",
            file=sys.stderr,
        )
        print(f"    pattern: {pattern}", file=sys.stderr)

    if skipped:
        print(
            f"note: {len(skipped)} catalog env(s) are not in {args.envs} and were not "
            f"checked (a catalog may describe boards this release does not build)."
        )

    for did, env, purpose, pattern, err in bad_patterns:
        print(
            f"BAD PATTERN: device '{did}' env '{env}' purpose '{purpose}' is not a "
            f"valid regex: {err}",
            file=sys.stderr,
        )
        print(f"    pattern: {pattern}", file=sys.stderr)

    if bad_patterns:
        print(
            f"\ncheck_release_assets: FAIL -- {len(bad_patterns)} catalog pattern(s) "
            f"do not compile. Fix them in .github/flasher-devices.yml and regenerate.",
            file=sys.stderr,
        )
        return 1

    if missing:
        envs_hit = sorted({m[1] for m in missing})
        print(
            f"\ncheck_release_assets: FAIL -- {len(missing)} promised asset(s) missing "
            f"across {len(envs_hit)} env(s): {', '.join(envs_hit)}",
            file=sys.stderr,
        )
        print(
            "The flasher offers these boards a button whose asset was never built. "
            "See #2839.",
            file=sys.stderr,
        )
        return 1

    print(
        f"check_release_assets: OK -- {checked} catalog pattern(s) all matched, "
        f"against {len(names)} asset(s)."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
