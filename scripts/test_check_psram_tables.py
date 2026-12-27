#!/usr/bin/env python3
"""Offband #2665: tests for check_psram_tables.py.

Run:  python scripts/test_check_psram_tables.py
Exit: 0 on pass, nonzero with a clear failure message otherwise.
Stdlib only, no PlatformIO: each case feeds the REAL evaluate() a resolved config
in the shape `pio project config --json-output` returns.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_psram_tables as chk  # noqa: E402

FAILURES = []
ESP = "platformio/espressif32@6.11.0"
ALLOWED = {"tdeck": "test evidence"}


def expect(condition, label):
    if condition:
        print("  pass  %s" % label)
    else:
        print("  FAIL  %s" % label)
        FAILURES.append(label)


def env(name, flags, platform=ESP):
    return ["env:" + name, [["platform", platform], ["build_flags", flags]]]


def run(*envs):
    return chk.evaluate(list(envs), allowed=ALLOWED)


def main():
    print("positive: the patterns that must pass")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(n == 1 and f == [], "a listed variant that opts in is clean")
    n, f = run(env("a", ["-I variants/tdeck -DOFFBAND_TABLES_IN_PSRAM=1"]),
               env("b", ["-I variants/heltec_v3", "-D OTHER=1"]))
    expect(n == 2 and f == [], "joined -D/-I spelling; an unlisted variant without the flag")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM"]))
    expect(f == [], "a bare -D counts as on, as it does for the compiler")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1"]),
               env("native_tdeck", ["-I variants/tdeck"], platform="native"))
    expect(n == 1 and f == [], "native host-test envs borrowing a variant path are skipped")
    n, f = run(env("a", ["-I variants/tdeck", "-D X=1 ; -D OFFBAND_TABLES_IN_PSRAM=0",
                         "-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(f == [], "an ini ; comment is not read as a flag")

    print("negative: the patterns that must fail")
    n, f = run(env("a", ["-I variants/tdeck"]))
    expect(len(f) == 1 and "doesn't set" in f[0], "a listed variant's env that lost the flag")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=0"]))
    expect(len(f) == 1 and "doesn't set" in f[0], "a listed variant's env that sets it to 0")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1",
                         "-U OFFBAND_TABLES_IN_PSRAM"]))
    expect(len(f) == 1, "a later -U undoes it, as it does for the compiler")
    n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1"]),
               env("b", ["-I variants/station_g2", "-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(len(f) == 1 and "station_g2" in f[0] and "not on the" in f[0],
           "an unlisted variant that turns it on")
    n, f = run(env("b", ["-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(any("(none)" in x for x in f), "an env with no variant path that turns it on")
    n, f = run(env("b", ["-I variants/heltec_v3"]))
    expect(len(f) == 1 and "stale" in f[0], "a listed variant no env builds is a stale list")
    for word in ("false", "off", "true"):
        n, f = run(env("a", ["-I variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=%s" % word]))
        expect(any("not a number" in x for x in f),
               "=%s is refused: the preprocessor reads an identifier as 0" % word)
    n, f = run(env("a", ["-I ./variants/tdeck", "-D OFFBAND_TABLES_IN_PSRAM=1"]))
    expect(f == [], "a ./variants/ include path names the same variant")

    print("the real list")
    expect(len(chk.ALLOWED) == 7 and all(chk.ALLOWED.values()),
           "seven variants, each with its evidence written down")
    for risky in ("station_g2", "station_g3_esp32", "thinknode_m7", "thinknode_m9",
                  "meshnology_w12", "lilygo_tbeam_1w", "lilygo_teth_elite", "ebyte_eora_s3",
                  "lilygo_tbeam_SX1262", "lilygo_tbeam_SX1276"):
        expect(risky not in chk.ALLOWED, "%s stays off until a unit is tested" % risky)

    if FAILURES:
        print("\n%d failure(s)" % len(FAILURES))
        return 1
    print("\nall passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
