#!/usr/bin/env python3
"""Self-test for check_forced_crash_absent.py (#2268): it must catch the flag
where it would ship, and must not flag a comment that only names it."""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_forced_crash_absent as c  # noqa: E402


def tree(files: dict[str, str]) -> Path:
    root = Path(tempfile.mkdtemp())
    for rel, text in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")
    return root


def run() -> int:
    failures = 0

    def expect(name: str, ok: bool) -> None:
        nonlocal failures
        print(("PASS " if ok else "FAIL ") + name)
        if not ok:
            failures += 1

    clean = tree({"platformio.ini": "[env:a]\nbuild_flags = -D FOO\n",
                  "variants/x/platformio.ini": "[env:x]\nbuild_flags = -D BAR\n"})
    expect("clean tree passes", c.check(clean) == [])

    in_env = tree({"platformio.ini": "[env:a]\n",
                   "variants/x/platformio.ini": "[env:x_diag]\nbuild_flags =\n  -D OFFBAND_DIAG_FORCED_CRASH\n"})
    hits = c.check(in_env)
    expect("flag in a variant env is caught", len(hits) == 1 and "variants" in hits[0] and ":3:" in hits[0])

    in_root = tree({"platformio.ini": "[esp32_base]\nbuild_flags = -DOFFBAND_DIAG_FORCED_CRASH=1\n"})
    expect("flag in the root ini is caught, any spelling", len(c.check(in_root)) == 1)

    in_wf = tree({"platformio.ini": "",
                  ".github/workflows/diag.yml": "env:\n  PLATFORMIO_BUILD_FLAGS: -D OFFBAND_DIAG_FORCED_CRASH\n"})
    expect("flag injected by a workflow is caught", len(c.check(in_wf)) == 1)

    soak = tree({"platformio.ini": "[env:a]\n",
                 "variants/x/platformio.ini": "[env:x_diag]\nbuild_flags =\n  -D OFFBAND_BENCH_SOAK\n"})
    expect("the soak flag in a variant env is caught (#2674)", len(c.check(soak)) == 1)

    commented = tree({"platformio.ini": "[env:a]\n; never set OFFBAND_DIAG_FORCED_CRASH here\n",
                      ".github/workflows/ci.yml": "# OFFBAND_DIAG_FORCED_CRASH stays out\n"})
    expect("a comment that names the flag is not a hit", c.check(commented) == [])

    expect("the real repo is clean", c.main() == 0)

    print(f"{failures} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(run())
